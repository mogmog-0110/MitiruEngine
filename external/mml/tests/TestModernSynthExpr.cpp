/// @file TestModernSynthExpr.cpp
/// @brief synth の表現 (レガートのグライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先) の検査
/// @details 音の高さと時刻は、純音のゼロ交差から 1 周期ごとの周波数を求めて、書いた値と比べる。
///          書かない曲が 1 ビットも変わらないこと、ストリームと一括の描画が同じビットになること、決定的なことも確かめる。

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifndef MITIRU_MML_EXAMPLES_DIR
#define MITIRU_MML_EXAMPLES_DIR "."
#endif

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr double RATE = 44100.0;

/// @brief 正弦波だけを素直に鳴らす土台。フィルターは開き、エンベロープは立ち上がり 2 ミリ秒の持続音
const char* const SINE =
	"Xwave=sine Xwave2=sine Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xcutoff=20000 Xres=0 Xfkey=0 Xfenv=0 "
	"Xatk=2 Xdec=0 Xsus=100 Xrel=10 Xlfop=0 Xlfof=0 Xlfoa=0 Xgain=100 Xvol=127 ";

std::string oneTrack(const std::string& mml, const std::string& directives = "")
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n" + directives
		+ "#track t chip=synth voice=sub-bass group=g\n" + mml + "\n";
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.errors.empty());
	return parsed.song.render();
}

std::vector<float> renderMono(const std::string& mml, const std::string& directives = "")
{
	return monoOf(renderText(oneTrack(mml, directives)).mix);
}

std::vector<float> renderAtTempo(int bpm, const std::string& mml)
{
	const std::string text = "#tempo " + std::to_string(bpm) + "\n#limiter off\n#dither off\n#tail 0.3\n#track t chip=synth voice=sub-bass group=g\n" + mml + "\n";
	return monoOf(renderText(text).mix);
}

std::vector<float> renderSine(const std::string& extra, const std::string& notes)
{
	return renderMono(std::string(SINE) + extra + " " + notes);
}

struct CyclePoint
{
	double t = 0.0;    ///< 1 周期の真ん中の時刻 (秒)
	double hz = 0.0;
};

/// @brief 上向きのゼロ交差の間隔から、1 周期ごとの周波数を求める
std::vector<CyclePoint> cycleTrace(const std::vector<float>& x, double fromSec, double toSec)
{
	std::vector<double> crossings;
	const auto from = static_cast<std::size_t>(std::max(fromSec * RATE, 1.0));
	const auto to = std::min(static_cast<std::size_t>(toSec * RATE), x.size());
	for (std::size_t i = from; i < to; ++i)
	{
		if (x[i - 1] < 0.0f && x[i] >= 0.0f)
		{
			crossings.push_back(static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
		}
	}
	std::vector<CyclePoint> out;
	for (std::size_t i = 1; i < crossings.size(); ++i)
	{
		out.push_back({0.5 * (crossings[i] + crossings[i - 1]) / RATE, RATE / (crossings[i] - crossings[i - 1])});
	}
	return out;
}

/// @brief 時刻 t の前後の周期から、その時刻の音程 (セント。baseHz が 0)
double centsAt(const std::vector<CyclePoint>& trace, double t, double baseHz)
{
	const CyclePoint* best = nullptr;
	for (const CyclePoint& p : trace)
	{
		if (best == nullptr || std::fabs(p.t - t) < std::fabs(best->t - t))
		{
			best = &p;
		}
	}
	REQUIRE(best != nullptr);
	return 1200.0 * std::log2(best->hz / baseHz);
}

double maxAbsCents(const std::vector<CyclePoint>& trace, double fromSec, double toSec, double baseHz)
{
	double worst = 0.0;
	for (const CyclePoint& p : trace)
	{
		if (p.t >= fromSec && p.t < toSec)
		{
			worst = std::max(worst, std::fabs(1200.0 * std::log2(p.hz / baseHz)));
		}
	}
	return worst;
}

constexpr double A4 = 440.0;

/// @brief イベント列 (Xglide を許す synth のトラックとして作る)
std::vector<SeqEvent> eventsOf(const std::string& mml)
{
	TrackTarget target;
	target.caps.valid = true;
	target.caps.glideParam = true;
	target.extended = true;
	return MmlEventBuilder::fromMelodic(MmlEventBuilder::expandLoops(MmlParser::parse(mml)), target);
}

std::size_t countOf(const std::vector<SeqEvent>& events, SeqEventType type)
{
	return static_cast<std::size_t>(std::count_if(events.begin(), events.end(), [type](const SeqEvent& e) { return e.type == type; }));
}

/// @brief 区間のスペクトル重心
double centroidOf(const std::vector<float>& x, double fromSec, double lenSec)
{
	const auto start = static_cast<std::size_t>(fromSec * RATE);
	return centroidHzOf(spectrumOf(x, start, static_cast<std::size_t>(lenSec * RATE), RATE));
}

} // namespace

TEST_CASE("Glide: a tied pair of notes keeps one voice and moves the pitch in a straight line in cents", "[synth][expr][glide]")
{
	// A4 を 1 秒、E5 を 1 秒。2 つ目の音の頭から 400 ミリ秒かけて 700 セント上がる
	const auto mono = renderSine("Xglide=400", "O4 L2 A&>E");
	const auto trace = cycleTrace(mono, 0.05, 1.95);
	for (const double t : {0.3, 0.6, 0.9})
	{
		CHECK(std::fabs(centsAt(trace, t, A4)) < 2.0);
	}
	for (const double frac : {0.1, 0.25, 0.5, 0.75, 0.9})
	{
		const double t = 1.0 + 0.4 * frac;
		INFO("t " << t);
		CHECK(std::fabs(centsAt(trace, t, A4) - 700.0 * frac) < 8.0);
	}
	for (const double t : {1.5, 1.7, 1.9})
	{
		CHECK(std::fabs(centsAt(trace, t, A4) - 700.0) < 2.0);
	}
}

TEST_CASE("Glide: the exponential curve approaches the target quickly and ends exactly on it", "[synth][expr][glide]")
{
	const auto mono = renderSine("Xglide=400 Xglidecurve=exp", "O4 L2 A&>E");
	const auto trace = cycleTrace(mono, 0.05, 1.95);
	// 指数の曲線: 残りは (e^-5x - e^-5) / (1 - e^-5)
	const auto remain = [](double x) { return (std::exp(-5.0 * x) - std::exp(-5.0)) / (1.0 - std::exp(-5.0)); };
	for (const double frac : {0.1, 0.3, 0.5, 0.8})
	{
		const double t = 1.0 + 0.4 * frac;
		INFO("t " << t);
		CHECK(std::fabs(centsAt(trace, t, A4) - 700.0 * (1.0 - remain(frac))) < 12.0);
	}
	CHECK(std::fabs(centsAt(trace, 1.6, A4) - 700.0) < 2.0);
}

TEST_CASE("Glide: _ slides from the previous note, and the note before it is not released", "[synth][expr][glide]")
{
	const auto tied = renderSine("Xglide=300", "O4 L2 A&>E");
	const auto slid = renderSine("Xglide=300", "O4 L2 A >_E");
	CHECK(sameBits(tied, slid));
}

TEST_CASE("Glide: with no Xglide the same notes are two separate notes, as before", "[synth][expr][glide]")
{
	const auto events = eventsOf("O4 L2 A&>E");
	CHECK(countOf(events, SeqEventType::Pitch) == 0);
	CHECK(countOf(events, SeqEventType::NoteOn) == 2);
	CHECK(countOf(events, SeqEventType::NoteOff) == 2);
	const auto slide = eventsOf("O4 L2 A >_E");
	CHECK(countOf(slide, SeqEventType::Pitch) == 0);
	CHECK(countOf(slide, SeqEventType::NoteOn) == 2);
	// Xglide=0 に戻したときも同じ
	CHECK(countOf(eventsOf("Xglide=0 O4 L2 A&>E"), SeqEventType::Pitch) == 0);
}

TEST_CASE("Glide events: one NoteOn, a Pitch for each connected note, and one NoteOff at the end", "[synth][expr][glide]")
{
	const auto events = eventsOf("Xglide=50 O4 L4 C&E&G R C _E R");
	CHECK(countOf(events, SeqEventType::NoteOn) == 2);
	CHECK(countOf(events, SeqEventType::Pitch) == 3);
	CHECK(countOf(events, SeqEventType::NoteOff) == 2);
	std::vector<SeqEvent> sounds;
	for (const SeqEvent& e : events)
	{
		if (e.type == SeqEventType::NoteOn || e.type == SeqEventType::Pitch || e.type == SeqEventType::NoteOff)
		{
			sounds.push_back(e);
		}
	}
	REQUIRE(sounds.size() == 7);
	// C&E&G: NoteOn C (tick 0)、Pitch E (48)、Pitch G (96)、NoteOff は G の終わりの 1 tick 前 (143)
	CHECK(sounds[0].type == SeqEventType::NoteOn);
	CHECK(sounds[0].a == 60);
	CHECK(sounds[1].type == SeqEventType::Pitch);
	CHECK(sounds[1].tick == 48);
	CHECK(sounds[1].a == 64);
	CHECK(sounds[2].type == SeqEventType::Pitch);
	CHECK(sounds[2].tick == 96);
	CHECK(sounds[2].a == 67);
	CHECK(sounds[3].type == SeqEventType::NoteOff);
	CHECK(sounds[3].tick == 143);
	// 休符をはさむと、つながらない: R のあとの C は新しい NoteOn、_E はその次へ滑る
	CHECK(sounds[4].type == SeqEventType::NoteOn);
	CHECK(sounds[4].tick == 192);
	CHECK(sounds[5].type == SeqEventType::Pitch);
	CHECK(sounds[5].tick == 240);
	CHECK(sounds[6].type == SeqEventType::NoteOff);
}

TEST_CASE("Glide events: a chord, a rest, a grace note and the arpeggiator are never connected", "[synth][expr][glide]")
{
	CHECK(countOf(eventsOf("Xglide=80 O4 L4 'CEG'&'FAC'"), SeqEventType::Pitch) == 0);
	CHECK(countOf(eventsOf("Xglide=80 O4 L4 C& R E"), SeqEventType::Pitch) == 0);
	CHECK(countOf(eventsOf("Xglide=80 O4 L4 C&{DE}F"), SeqEventType::Pitch) == 0);
	CHECK(countOf(eventsOf("Xglide=80 Xarp=up O4 L4 C&E"), SeqEventType::Pitch) == 0);
	// 同じ音程のタイは、1 つの長い音になる (Pitch は出ない)
	const auto same = eventsOf("Xglide=80 O4 L4 C&C&C");
	CHECK(countOf(same, SeqEventType::Pitch) == 0);
	CHECK(countOf(same, SeqEventType::NoteOn) == 1);
	// つないだ音の途中で Xglide=0 にすると、次の音は新しい NoteOn になり、前の音は離される
	const auto off = eventsOf("Xglide=80 O4 L4 C&Xglide=0 E");
	CHECK(countOf(off, SeqEventType::NoteOn) == 2);
	CHECK(countOf(off, SeqEventType::NoteOff) >= 2);
}

TEST_CASE("Glide: Xretrig chooses whether the envelope is restarted by a legato note", "[synth][expr][glide]")
{
	// 立ち上がり 300 ミリ秒、サステイン 50%。1 秒で 2 つ目の音へつなぐ
	const std::string env = "Xatk=600 Xdec=50 Xsus=50 Xglide=50 ";
	const auto steady = renderSine(env + "Xretrig=off", "O4 L2 A&>E");
	const auto again = renderSine(env + "Xretrig=on", "O4 L2 A&>E");
	// 鳴らし直すと、レベルは 1.0 秒の 0.5 から 1.0 へ 0.3 秒で上がる (立ち上がりの 600 ミリ秒の半分)。真ん中の 1.15〜1.2 秒で測る
	const double before = rmsDbOf(steady, static_cast<std::size_t>(0.85 * RATE), 2205);
	CHECK(std::fabs(rmsDbOf(steady, static_cast<std::size_t>(1.15 * RATE), 2205) - before) < 0.5);
	CHECK(rmsDbOf(again, static_cast<std::size_t>(1.15 * RATE), 2205) > before + 3.0);
}

TEST_CASE("Glide: the pitch keeps moving from where it is when the next note arrives mid-glide", "[synth][expr][glide]")
{
	// 4 分音符 (0.5 秒) ごとに 1 オクターブ上へ。グライドは 1 秒かかるので、次の音は途中から続く
	const auto mono = renderSine("Xglide=1000", "O3 L4 A&>A&>A");
	const auto trace = cycleTrace(mono, 0.05, 1.45);
	double previous = centsAt(trace, 0.45, 220.0);
	for (double t = 0.55; t < 1.45; t += 0.1)
	{
		const double now = centsAt(trace, t, 220.0);
		CHECK(now >= previous - 3.0);   // 逆戻りしない
		CHECK(now - previous < 400.0);  // 跳ばない
		previous = now;
	}
	CHECK(centsAt(trace, 0.99, 220.0) > 300.0);
}

TEST_CASE("Pitch envelope: starts above the target by Xpenv cents and reaches it at Xpenvtime", "[synth][expr][penv]")
{
	const auto linear = renderSine("Xpenv=1200 Xpenvtime=100 Xpenvcurve=lin", "O4 L1 A");
	const auto trace = cycleTrace(linear, 0.004, 1.5);
	for (const double t : {0.01, 0.025, 0.05, 0.075, 0.09})
	{
		INFO("t " << t);
		CHECK(std::fabs(centsAt(trace, t, A4) - 1200.0 * (1.0 - t / 0.1)) < 25.0);
	}
	CHECK(maxAbsCents(trace, 0.11, 1.5, A4) < 1.5);

	const auto falling = renderSine("Xpenv=-2400 Xpenvtime=200 Xpenvcurve=exp", "O5 L1 A");
	const auto fall = cycleTrace(falling, 0.01, 1.5);
	const auto remain = [](double x) { return (std::exp(-5.0 * x) - std::exp(-5.0)) / (1.0 - std::exp(-5.0)); };
	for (const double t : {0.04, 0.08, 0.14})
	{
		INFO("t " << t);
		CHECK(std::fabs(centsAt(fall, t, 880.0) + 2400.0 * remain(t / 0.2)) < 40.0);
	}
	CHECK(maxAbsCents(fall, 0.21, 1.5, 880.0) < 1.5);
}

TEST_CASE("Pitch envelope: every note of a line starts its own drop, and a legato note does not", "[synth][expr][penv]")
{
	const auto mono = renderSine("Xpenv=1200 Xpenvtime=100 Xpenvcurve=lin", "O4 L4 A R A");
	const auto trace = cycleTrace(mono, 0.004, 1.5);
	CHECK(centsAt(trace, 0.015, A4) > 900.0);
	CHECK(centsAt(trace, 1.015, A4) > 900.0);
	const auto legato = renderSine("Xpenv=1200 Xpenvtime=100 Xpenvcurve=lin Xglide=20", "O4 L4 A&B");
	const auto smooth = cycleTrace(legato, 0.004, 1.0);
	CHECK(maxAbsCents(smooth, 0.52, 0.95, A4) < 260.0);   // 2 つ目の音の頭で 1200 セントへ戻らない
}

TEST_CASE("LFO 2: pitch depth and rate of a sine", "[synth][expr][lfo2]")
{
	const auto mono = renderSine("Xlfo2r=50 Xlfo2p=100", "O4 L1 A A");
	const auto trace = cycleTrace(mono, 0.05, 1.95);
	// 5 Hz、±100 セント。周期ごとの音程から、山と谷を求める
	std::vector<double> cents;
	for (const CyclePoint& p : trace)
	{
		cents.push_back(1200.0 * std::log2(p.hz / A4));
	}
	const double high = *std::max_element(cents.begin(), cents.end());
	const double low = *std::min_element(cents.begin(), cents.end());
	CHECK(std::fabs(high - 100.0) < 8.0);
	CHECK(std::fabs(low + 100.0) < 8.0);
	std::vector<double> rising;
	for (std::size_t i = 1; i < trace.size(); ++i)
	{
		if (trace[i].t > 0.1 && trace[i].t < 1.9 && cents[i - 1] < 0.0 && cents[i] >= 0.0)
		{
			rising.push_back(trace[i].t);
		}
	}
	REQUIRE(rising.size() >= 8);
	CHECK(std::fabs((rising.back() - rising.front()) / static_cast<double>(rising.size() - 1) - 0.2) < 0.004);
}

TEST_CASE("LFO 2: delay holds it still, fade-in brings it up", "[synth][expr][lfo2]")
{
	const auto mono = renderSine("Xlfo2r=60 Xlfo2p=100 Xlfo2delay=500 Xlfo2fade=1000", "O4 L1 A A");
	const auto trace = cycleTrace(mono, 0.05, 3.5);
	CHECK(maxAbsCents(trace, 0.1, 0.48, A4) < 2.0);
	const double early = maxAbsCents(trace, 0.5, 0.8, A4);
	const double mid = maxAbsCents(trace, 1.0, 1.3, A4);
	const double full = maxAbsCents(trace, 1.6, 1.95, A4);
	CHECK(early < mid);
	CHECK(mid < full);
	CHECK(std::fabs(full - 100.0) < 10.0);
	// 次の音 (2 秒) で、遅れと立ち上がりをやり直す
	CHECK(maxAbsCents(trace, 2.05, 2.48, A4) < 2.0);
}

TEST_CASE("LFO 2: smoothing removes the steps of a sample and hold", "[synth][expr][lfo2]")
{
	// 振幅を S&H で動かす。1 ミリ秒ごとの RMS の隣どうしの差が、段の大きさ
	const auto biggestStep = [](const std::vector<float>& x)
	{
		double worst = 0.0;
		const std::size_t window = 100;
		double previous = rmsOf(x, static_cast<std::size_t>(0.3 * RATE), window);
		for (std::size_t s = static_cast<std::size_t>(0.3 * RATE) + window; s + window < static_cast<std::size_t>(1.9 * RATE); s += window)
		{
			const double rms = rmsOf(x, s, window);
			worst = std::max(worst, std::fabs(rms - previous));
			previous = rms;
		}
		return worst;
	};
	const std::string base = "Xlfo2wave=sh Xlfo2r=100 Xlfo2a=100 ";
	const auto hard = renderSine(base + "Xlfo2smooth=0", "O4 L1 A A");
	const auto soft = renderSine(base + "Xlfo2smooth=40", "O4 L1 A A");
	REQUIRE(hard.size() > 44100);
	CHECK(biggestStep(soft) < 0.4 * biggestStep(hard));
	CHECK(rmsOf(soft, 44100, 44100) > 0.01);
}

TEST_CASE("LFO 2: the first LFO can smooth its output too (Xlfosmooth)", "[synth][expr][lfo2]")
{
	const auto step = [](const std::string& extra)
	{
		const auto x = renderSine("Xlfowave=sh Xlfor=100 Xlfoa=100 " + extra, "O4 L1 A A");
		double worst = 0.0;
		double previous = rmsOf(x, static_cast<std::size_t>(0.3 * RATE), 100);
		for (std::size_t s = static_cast<std::size_t>(0.3 * RATE) + 100; s + 100 < static_cast<std::size_t>(1.9 * RATE); s += 100)
		{
			const double rms = rmsOf(x, s, 100);
			worst = std::max(worst, std::fabs(rms - previous));
			previous = rms;
		}
		return worst;
	};
	CHECK(step("Xlfosmooth=40") < 0.4 * step("Xlfosmooth=0"));
}

TEST_CASE("LFO 2: tempo sync follows the tempo of the song, including a change of tempo", "[synth][expr][lfo2]")
{
	// Xlfo2sync=4: 1 拍に 1 回。120 BPM で 2 Hz、60 BPM で 1 Hz
	const auto period = [](const std::vector<float>& x, double from, double to)
	{
		const auto trace = cycleTrace(x, from, to);
		std::vector<double> crossings;
		for (std::size_t i = 1; i < trace.size(); ++i)
		{
			const double a = 1200.0 * std::log2(trace[i - 1].hz / A4);
			const double b = 1200.0 * std::log2(trace[i].hz / A4);
			if (a < 0.0 && b >= 0.0)
			{
				crossings.push_back(trace[i].t);
			}
		}
		REQUIRE(crossings.size() >= 3);
		return (crossings.back() - crossings.front()) / static_cast<double>(crossings.size() - 1);
	};
	const std::string sync = "Xlfo2sync=4 Xlfo2p=100 ";
	CHECK(std::fabs(period(renderSine(sync, "O4 L1 A"), 0.1, 1.9) - 0.5) < 0.01);
	CHECK(std::fabs(period(renderAtTempo(60, std::string(SINE) + sync + "O4 L1 A"), 0.1, 3.9) - 1.0) < 0.02);
	// 曲の途中で T が変わる (T は全トラックに効く)。2 小節目の音 (4 秒目から) が 60 BPM の周期になる
	const auto changing = renderSine(sync, "O4 L1 A T60 A");
	CHECK(std::fabs(period(changing, 0.1, 1.9) - 0.5) < 0.01);
	CHECK(std::fabs(period(changing, 2.2, 5.8) - 1.0) < 0.02);
	// 三連符の八分音符 (12 = 1 周期が 16 tick) は 1 拍に 3 回
	CHECK(std::fabs(period(renderSine("Xlfo2sync=12 Xlfo2p=100", "O4 L1 A"), 0.1, 1.9) - 0.5 / 3.0) < 0.005);
}

TEST_CASE("LFO 2: pan, cutoff and wavetable position are all destinations", "[synth][expr][lfo2]")
{
	const auto pan = renderText(oneTrack(std::string(SINE) + "Xlfo2r=20 Xlfo2pan=100 O4 L1 A A"));
	double minDb = 100.0;
	double maxDb = -100.0;
	const auto left = channelOf(pan.mix, 0);
	const auto right = channelOf(pan.mix, 1);
	for (double t = 0.1; t < 3.8; t += 0.05)
	{
		const auto s = static_cast<std::size_t>(t * RATE);
		const double db = rmsDbOf(left, s, 2205) - rmsDbOf(right, s, 2205);
		minDb = std::min(minDb, db);
		maxDb = std::max(maxDb, db);
	}
	CHECK(maxDb > 10.0);
	CHECK(minDb < -10.0);

	const auto spread = [](const std::vector<float>& x)
	{
		double low = 1.0e9;
		double high = 0.0;
		for (double t = 0.2; t < 1.8; t += 0.05)
		{
			const double c = centroidOf(x, t, 0.05);
			low = std::min(low, c);
			high = std::max(high, c);
		}
		return high / low;
	};
	const std::string saw = "Xwave=saw Xwave2=saw Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xcutoff=1500 Xres=0 Xfkey=0 Xfenv=0 Xatk=2 Xdec=0 Xsus=100 Xvol=127 Xlfop=0 Xlfof=0 ";
	const auto flat = renderMono(saw + "O3 L1 A A");
	const auto filtered = renderMono(saw + "Xlfo2r=30 Xlfo2f=24 O3 L1 A A");
	CHECK(spread(flat) < 1.08);
	CHECK(spread(filtered) > 1.4);

	const std::string table = "Xwave=wt Xtable=basic Xwtpos=20 Xwave2=sine Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xcutoff=20000 Xres=0 Xfkey=0 Xfenv=0 Xatk=2 Xdec=0 Xsus=100 Xvol=127 Xlfop=0 Xlfof=0 ";
	CHECK(spread(renderMono(table + "O3 L1 A A")) < 1.08);
	CHECK(spread(renderMono(table + "Xlfo2r=30 Xlfo2wt=60 O3 L1 A A")) > 1.3);
}

TEST_CASE("Velocity destinations: a weak note is darker with Xvelcutsemi, and louder or softer with Xvelamp", "[synth][expr][velocity]")
{
	const std::string saw = "Xwave=saw Xwave2=saw Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xcutoff=900 Xres=0 Xfkey=0 Xfenv=0 Xatk=2 Xdec=0 Xsus=100 Xrel=10 Xvol=127 Xlfop=0 Xlfof=0 ";
	const std::string notes = "O3 L2 V15 A V3 A V8 A";
	// 1 つの音は 1 秒。弱い音 (V3) の重心を、強い音 (V15) と比べる
	const auto plain = renderMono(saw + notes);
	const double strongPlain = centroidOf(plain, 0.2, 0.5);
	const double weakPlain = centroidOf(plain, 1.2, 0.5);
	CHECK(std::fabs(weakPlain / strongPlain - 1.0) < 0.03);

	const auto dark = renderMono(saw + "Xvelcutsemi=36 " + notes);
	const double strongDark = centroidOf(dark, 0.2, 0.5);
	const double weakDark = centroidOf(dark, 1.2, 0.5);
	const double midDark = centroidOf(dark, 2.2, 0.5);
	CHECK(std::fabs(strongDark / strongPlain - 1.0) < 0.03);   // 最大のベロシティは、そのまま
	CHECK(weakDark < 0.7 * strongDark);
	CHECK(weakDark < midDark);
	CHECK(midDark < strongDark);

	// Xvelamp=200: V8 の音量に (8/15)^2 を掛ける (-10.9 dB)
	const auto loud = renderMono(saw + "O3 L2 V8 A");
	const auto soft = renderMono(saw + "Xvelamp=200 O3 L2 V8 A");
	const double drop = rmsDbOf(soft, 8820, 22050) - rmsDbOf(loud, 8820, 22050);
	CHECK(std::fabs(drop - 20.0 * std::log10(std::pow(8.0 / 15.0, 2.0))) < 0.3);
	const auto full = renderMono(saw + "Xvelamp=200 O3 L2 V15 A");
	CHECK(sameBits(full, renderMono(saw + "O3 L2 V15 A")));
}

TEST_CASE("Unused expression parameters leave every sound bit for bit as before", "[synth][expr][compat]")
{
	for (int preset = 0; preset < SYNTH_ALL_PRESET_COUNT; ++preset)
	{
		const std::string track = "chip=synth voice=" + std::string(synthPreset(preset).name);
		const std::string mml = "O3 L4 'CEG' R4 C Xvary=20 L8 Xcutoff=400>6000/4 E G";
		const auto text = [&](const std::string& prefix)
		{
			return "#tempo 120\n#limiter off\n#dither off\n#tail 0.5\n#track t " + track + " group=g\n" + prefix + mml + "\n";
		};
		const auto base = renderText(text(""));
		const auto off = renderText(text("Xglide=0 Xglidecurve=lin Xretrig=off Xpenv=0 Xpenvtime=80 Xlfo2p=0 Xlfo2f=0 Xlfo2a=0 Xlfo2pan=0 "
			"Xlfo2wt=0 Xlfo2r=30 Xlfo2wave=sh Xlfo2sync=8 Xlfo2delay=200 Xlfo2smooth=10 Xlfosmooth=0 Xvelcutsemi=0 Xvelamp=0 "));
		INFO(track);
		REQUIRE(base.mix.frames() > 10000);
		CHECK(sameBits(base.mix.samples, off.mix.samples));
	}
}

TEST_CASE("Expression parameters are ranged and reported with a line and a column", "[synth][expr][lint]")
{
	const SongValidation ok = MmlValidator::validateSong(
		"#track a chip=synth\nXglide=120 Xglidecurve=exp Xretrig=on Xpenv=-1200 Xpenvtime=80 Xlfo2wave=tri Xlfo2sync=8 Xlfo2p=20 Xvelcutsemi=12 O4 C&E\n");
	CHECK(ok.diagnostics.empty());

	// 範囲の外は、値を丸めると警告する (行と列つき)
	const SongValidation range = MmlValidator::validateSong("#track a chip=synth\nO4 Xglide=9000 C Xpenv=-9000 D\n");
	const auto warnings = range.texts(DiagnosticSeverity::Warning);
	REQUIRE(warnings.size() == 2);
	CHECK(warnings[0].find("2 行目 ") == 0);
	CHECK(warnings[0].find("Xglide") != std::string::npos);
	CHECK(warnings[1].find("Xpenv") != std::string::npos);

	// 名前の打ち間違いと、読めない値は、読み捨てられるので Error にする
	const SongValidation bad = MmlValidator::validateSong("#track a chip=synth\nO4 C Xglid=100 D Xglidecurve=cubic E Xlfo2wave=zigzag F Xpenv C Xretrig=maybe\n");
	const auto errors = bad.texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 5);
	CHECK(errors[0].find("2 行目 6 列") == 0);
	CHECK(errors[0].find("Xglid") != std::string::npos);
	CHECK(errors[1].find("Xglidecurve") != std::string::npos);
	CHECK(errors[1].find("lin,exp") != std::string::npos);
	CHECK(errors[2].find("Xlfo2wave") != std::string::npos);
	CHECK(errors[2].find("sine,tri,saw,square,sh") != std::string::npos);
	CHECK(errors[3].find("Xpenv") != std::string::npos);
	CHECK(errors[4].find("Xretrig") != std::string::npos);

	// synth だけの X を、ほかのチップに書いたとき
	const SongValidation wrong = MmlValidator::validateSong("#track a chip=sampler voice=0\nXglide=100 O4 C Xlfo2p=10 D\n#track b chip=drums drum=kick\nXpenv=500 O4 C\n");
	std::size_t onlySynth = 0;
	for (const std::string& text : wrong.texts(DiagnosticSeverity::Warning))
	{
		onlySynth += (text.find("synth のトラックだけ") != std::string::npos) ? 1 : 0;
	}
	CHECK(onlySynth == 2);
}

TEST_CASE("Lint tells that _ does nothing without Xglide, and not on a chord", "[synth][expr][lint]")
{
	const SongValidation none = MmlValidator::validateSong("#track a chip=synth\nO4 C _E\n");
	const auto warnings = none.texts(DiagnosticSeverity::Warning);
	REQUIRE(warnings.size() == 1);
	CHECK(warnings[0].find("2 行目 ") == 0);
	CHECK(warnings[0].find("Xglide") != std::string::npos);
	CHECK(MmlValidator::validateSong("#track a chip=synth\nXglide=80 O4 C _E\n").diagnostics.empty());
	const SongValidation chord = MmlValidator::validateSong("#track a chip=synth\nXglide=80 O4 'CE' _'FA'\n");
	REQUIRE(chord.texts(DiagnosticSeverity::Warning).size() == 1);
	CHECK(chord.texts(DiagnosticSeverity::Warning)[0].find("和音") != std::string::npos);
	// 古いチップの _ は今までと同じで、何も言わない
	CHECK(MmlValidator::validateSong("#track a chip=opna\nO4 C _E\n").count(DiagnosticSeverity::Warning) == 0);
}

namespace
{

/// @brief 全部の機能を使い、テンポの変化、ループ、humanize、double=、ダッキング、送りを含む短い曲
std::string expressionSong(const std::string& directives = "")
{
	return "#tempo 118\n#loop 2\n#limiter ceiling=-3 release=80\n#tail 0.4\n#duck target=bass by=kick depth=-8 attack=3 release=120\n"
		+ directives +
		"#track kick chip=synth voice=sub-bass group=kick\n"
		"Xwave=sine Xatk=1 Xdec=200 Xsus=0 Xpenv=1200 Xpenvtime=60 O2 L4 [C R C R]2\n"
		"#track bass chip=synth voice=saw-bass group=bass humanize=time:6,vel:10,bias:3\n"
		"Xglide=80 Xglidecurve=exp Xretrig=on Xvary=20 O2 L8 C C _G C _E- C T96 _G >_C< $ T140 L4 _G _E- L2 C\n"
		"#track lead chip=synth voice=square-lead group=lead double=12,7,-6,50 send=reverb:20\n"
		"Xglide=50 Xvelcutsemi=24 Xvelamp=50 Xlfo2sync=8 Xlfo2p=12 Xlfo2delay=100 Xlfo2fade=200 Xlfo2wave=sh Xlfo2smooth=15 "
		"Xlfosmooth=8 O4 L4 V15 E&G&>C< V6 B&G E L2 V12 G&>C<\n"
		"#track pad chip=synth voice=pad group=pad\n"
		"Xlfo2wave=tri Xlfo2sync=4 Xlfo2pan=70 Xlfo2f=10 Xlfo2a=20 Xlfo2wt=0 O3 L1 'CEG' 'AC>E<'\n";
}

} // namespace

TEST_CASE("The streaming of a song with every expression feature equals the batch render", "[synth][expr][stream]")
{
	for (const std::string& directives : {std::string(""), std::string("#humanize time=5 vel=10 seed=4\n")})
	{
		CAPTURE(directives);
		auto parsed = ModernSongScript::parse(expressionSong(directives));
		REQUIRE(parsed.errors.empty());
		const ModernSong::Result batch = parsed.song.render();
		REQUIRE(batch.mix.frames() > 100000);
		const std::vector<std::pair<std::string, ChunkPlan>> plans = {
			{"1 frame", fixedChunk(1)},
			{"7 frames", fixedChunk(7)},
			{"512", fixedChunk(512)},
			{"whole", fixedChunk(WHOLE_SONG)},
			{"random A", randomChunks(21, 3000)},
			{"random B", randomChunks(95, 40)},
		};
		for (const auto& [planName, plan] : plans)
		{
			CAPTURE(planName);
			ModernSongStream stream(parsed.song);
			REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
		}
		// 同じ入力は、何度描いても同じ
		CHECK(sameBits(batch.mix.samples, parsed.song.render().mix.samples));
		CHECK(sameBits(batch.mix.samples, parsed.song.render().mix.samples));
	}
}

TEST_CASE("Humanize moves a legato Pitch together with the NoteOn and keeps the note length", "[synth][expr][human]")
{
	const std::string base = "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n#humanize time=10 seed=2\n"
		"#track t chip=synth voice=sub-bass group=g\n";
	const std::string mml = std::string(SINE) + "Xglide=100 O4 L4 A&B&>C< R A&B R";
	const auto plain = monoOf(renderText(base + mml + "\n").mix);
	REQUIRE(plain.size() > 44100);
	// 発音の揺れは時刻だけで、音は 2 つのまとまり (A→B→C、A→B) のどちらも鳴る
	CHECK(rmsOf(plain, static_cast<std::size_t>(0.2 * RATE), 4410) > 0.01);
	CHECK(rmsOf(plain, static_cast<std::size_t>(0.7 * RATE), 4410) > 0.01);
	CHECK(rmsOf(plain, static_cast<std::size_t>(1.2 * RATE), 4410) > 0.01);   // C
	CHECK(rmsOf(plain, static_cast<std::size_t>(1.7 * RATE), 4410) < 0.003);  // 休符
	auto parsed = ModernSongScript::parse(base + mml + "\n");
	REQUIRE(parsed.errors.empty());
	ModernSongStream stream(parsed.song);
	CHECK(sameBits(drain(stream, randomChunks(3, 777)), parsed.song.render().mix.samples));
}

TEST_CASE("The example song synth_expr lints clean, streams the same bits and renders the recorded PCM", "[synth][expr][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/synth_expr.mml", std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string text = buffer.str();
	REQUIRE_FALSE(text.empty());
	const SongValidation lint = MmlValidator::validateSong(text);
	for (const auto& d : lint.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	CHECK(peakOfStereo(first.mix) > 0.05);
	CHECK(peakOfStereo(first.mix) <= 0.9999);
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(5, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
	const auto pcm = first.toPcm16(true);
	const std::string hash = hashPcm16(pcm);
	std::cout << "example synth_expr " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash("synth_expr");
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);
}

TEST_CASE("Each expression feature renders the recorded PCM", "[synth][expr][hash]")
{
	struct Case
	{
		const char* name;
		std::string mml;
	};
	const std::vector<Case> cases = {
		{"synth_glide", "Xglide=120 Xglidecurve=exp O3 L4 C&E&G R C _E _G R"},
		{"synth_penv", "Xwave=sine Xdec=300 Xsus=0 Xpenv=1800 Xpenvtime=90 O2 L4 C R C C"},
		{"synth_lfo2", "Xlfo2wave=sh Xlfo2sync=8 Xlfo2p=15 Xlfo2f=12 Xlfo2pan=60 Xlfo2smooth=20 Xlfo2delay=100 Xlfo2fade=200 O3 L2 'CEG' 'FAC'"},
		{"synth_velcut", "Xcutoff=1200 Xvelcutsemi=30 Xvelamp=80 O3 L4 V15 C V4 E V9 G V15 >C"},
	};
	for (const Case& c : cases)
	{
		const std::string text = "#tempo 120\n#limiter off\n#tail 0.5\n#track t chip=synth voice=saw-bass group=g\n" + c.mml + "\n";
		auto parsed = ModernSongScript::parse(text);
		INFO("source " << c.name);
		REQUIRE(parsed.ok());
		const auto first = parsed.song.render();
		const std::string hash = hashPcm16(first.toPcm16(false));
		CHECK(hash == hashPcm16(parsed.song.render().toPcm16(false)));
		std::cout << "source " << c.name << " " << first.mix.frames() << " " << hash << std::endl;
		const ModernHashEntry* expected = findSourceHash(c.name);
		if (expected == nullptr)
		{
			FAIL_CHECK("no recorded hash for " << c.name);
			continue;
		}
		CHECK(expected->frames == first.mix.frames());
		CHECK(expected->sha256 == hash);
		CHECK(peakOfStereo(first.mix) > 0.0);
	}
}
