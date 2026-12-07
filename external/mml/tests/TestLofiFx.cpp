/// @file TestLofiFx.cpp
/// @brief 質を落とす処理 (ビットクラッシャー、サンプルレート低下)、テープの揺れ、サチュレーションの型、逆再生リバーブの検査。
///        聞く代わりに、段数、折り返しの位置、ピッチの揺れの周波数と深さ、高調波の割合、膨らみのピークの時刻を数字で確かめる。
///        ストリーミングとのビット一致と、使わない曲の出力が変わらないことも確かめる

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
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

std::vector<float> sineWave(double amplitude, double hz, std::size_t frames)
{
	std::vector<float> x(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		x[i] = static_cast<float>(amplitude * std::sin(TWO_PI * hz * static_cast<double>(i) / RATE));
	}
	return x;
}

GroupLofi lofiFrom(const std::string& words)
{
	GroupLofi lofi;
	std::size_t at = 0;
	while (at < words.size())
	{
		const std::size_t end = std::min(words.find(' ', at), words.size());
		const std::string word = words.substr(at, end - at);
		const std::size_t eq = word.find('=');
		if (eq != std::string::npos)
		{
			std::string message;
			applyGroupLofiWord(word.substr(0, eq), word.substr(eq + 1), lofi, message);
			INFO(word << " -> " << message);
			REQUIRE(message.empty());
		}
		at = end + 1;
	}
	return lofi;
}

std::vector<float> throughCrusher(const GroupLofi& lofi, const std::vector<float>& in)
{
	BitCrusher crusher(lofi, 44100, 0);
	std::vector<float> out(in.size());
	for (std::size_t i = 0; i < in.size(); ++i)
	{
		float l = in[i];
		float r = in[i];
		crusher.process(l, r);
		out[i] = l;
	}
	return out;
}

std::vector<float> throughSaturator(SaturationType type, float driveDb, int oversample, const std::vector<float>& in)
{
	ShapedSaturator sat(type, driveDb, oversample, RATE);
	std::vector<float> out(in.size());
	for (std::size_t i = 0; i < in.size(); ++i)
	{
		out[i] = sat.process(in[i]);
	}
	return out;
}

std::vector<float> throughTape(const GroupLofi& lofi, const std::vector<float>& in, std::uint32_t seed = 0)
{
	WowFlutter tape(lofi, 44100, seed);
	std::vector<float> out(in.size());
	for (std::size_t i = 0; i < in.size(); ++i)
	{
		float l = in[i];
		float r = in[i];
		tape.process(l, r);
		out[i] = l;
	}
	return out;
}

/// @brief 正の向きの零交差の間隔から、時刻ごとの周波数 (基準の周波数からの cent) を作る
struct PitchTrack
{
	std::vector<double> seconds;
	std::vector<double> cents;
};

PitchTrack pitchTrack(const std::vector<float>& x, double carrierHz, std::size_t from)
{
	PitchTrack track;
	double previous = -1.0;
	for (std::size_t i = std::max<std::size_t>(from, 1); i < x.size(); ++i)
	{
		if (x[i - 1] < 0.0f && x[i] >= 0.0f)
		{
			const double frac = static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]);
			const double crossing = static_cast<double>(i - 1) + frac;
			if (previous >= 0.0)
			{
				const double hz = RATE / (crossing - previous);
				track.seconds.push_back(0.5 * (crossing + previous) / RATE);
				track.cents.push_back(1200.0 * std::log2(hz / carrierHz));
			}
			previous = crossing;
		}
	}
	return track;
}

double rmsOfVector(const std::vector<double>& v)
{
	double acc = 0.0;
	for (const double x : v) acc += x * x;
	return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

/// @brief cent の列に含まれる周波数 hz の成分の振幅 (cent)
double trackAmplitudeAt(const PitchTrack& track, double hz)
{
	double re = 0.0;
	double im = 0.0;
	for (std::size_t i = 0; i < track.cents.size(); ++i)
	{
		re += track.cents[i] * std::cos(TWO_PI * hz * track.seconds[i]);
		im += track.cents[i] * std::sin(TWO_PI * hz * track.seconds[i]);
	}
	return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(track.cents.size());
}

const StereoBuffer& stemNamed(const ModernSong::Result& result, const std::string& name)
{
	for (const auto& stem : result.stems)
	{
		if (stem.name == name)
		{
			return stem.audio;
		}
	}
	FAIL("no stem " << name);
	return result.mix;
}

bool hasStem(const ModernSong::Result& result, const std::string& name)
{
	return std::any_of(result.stems.begin(), result.stems.end(), [&](const ModernSong::Stem& s) { return s.name == name; });
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	INFO(text);
	REQUIRE(parsed.ok());
	return parsed.song.render();
}

const char* const HEAD = "#tempo 120\n#limiter off\n#dither off\n#tail 0.5\n";

/// @brief 全項目を使う曲。ダッキング、送り、ループ、複数のグループ
const char* const FULL_SONG =
	"#tempo 132\n#loop 2\n#limiter ceiling=-3 release=60\n#tail 1.0\n#reverb type=plate hpf=200\n"
	"#duck target=bass by=kick depth=-8 attack=3 release=140\n"
	"#group kick drive=6 sat=hard os=2\n#group bass sat=tape drive=9 os=2 wow=10 flutter=3 wander=2\n"
	"#group pad bits=10 srate=16000 crushdither=on revsend=40 revtime=0.6 width=1.2\n"
	"#group lead revsend=30 revtime=1.2 sat=tube os=1 hpf=100 bits=6.5\n"
	"#track kick chip=drums drum=kick group=kick\nO4 L4 [CCCC]2\n"
	"#track bass chip=synth voice=saw-bass group=bass send=delay:20\nO2 L8 [C C >C< C]2 $ T150 [A- A- >A-< A-]2\n"
	"#track pad chip=synth voice=supersaw group=pad send=reverb:50\nO4 'CEG'1 'ACE'1\n"
	"#track lead chip=opm voice=lead pan=left group=lead\nO5 L8 E G A B >C4 <B A G E4 R4\n";

} // namespace

TEST_CASE("Bit crusher quantizes to 2^bits levels and keeps silence at zero", "[lofi][crush][modern]")
{
	const std::vector<float> input = sineWave(0.99, 441.0, 44100);
	// 段をすべて通る、ゆっくりした上り (正弦は 100 点しか値を取らず、段数を数えられない)
	std::vector<float> ramp(44100);
	for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<float>(-0.99 + 1.98 * static_cast<double>(i) / 44099.0);
	for (const int bits : {2, 3, 4, 8, 12})
	{
		const auto out = throughCrusher(lofiFrom("bits=" + std::to_string(bits)), ramp);
		const std::set<float> levels(out.begin(), out.end());
		INFO("bits " << bits << " levels " << levels.size());
		CHECK(levels.size() <= static_cast<std::size_t>(1) << bits);
		CHECK(levels.size() >= (static_cast<std::size_t>(1) << bits) * 3 / 4 - 1);
		CHECK(*levels.begin() >= -1.0f);
		CHECK(*levels.rbegin() < 1.0f);
	}
	// 小数のビット数は、段数が 2^bits を超えない
	const auto fractional = throughCrusher(lofiFrom("bits=4.5"), ramp);
	CHECK(std::set<float>(fractional.begin(), fractional.end()).size() <= static_cast<std::size_t>(std::ceil(std::exp2(4.5))));
	CHECK(std::set<float>(fractional.begin(), fractional.end()).size() > 16);
	// 無音は 0 のまま
	const auto silent = throughCrusher(lofiFrom("bits=3"), std::vector<float>(1000, 0.0f));
	CHECK(peakOf(silent) == 0.0);
	// 量子化の誤差は半段以内 (範囲内の値)
	const auto eight = throughCrusher(lofiFrom("bits=8"), input);
	double worst = 0.0;
	for (std::size_t i = 0; i < input.size(); ++i)
	{
		worst = std::max(worst, std::fabs(static_cast<double>(eight[i] - input[i])));
	}
	CHECK(worst <= 0.5 / 128.0 + 1.0e-6);
}

TEST_CASE("Bit crusher dither is deterministic and changes the quantization noise", "[lofi][crush][modern]")
{
	const std::vector<float> input = sineWave(0.3, 441.0, 22050);
	const auto plain = throughCrusher(lofiFrom("bits=5"), input);
	const auto dithered = throughCrusher(lofiFrom("bits=5 crushdither=on"), input);
	CHECK_FALSE(sameBits(plain, dithered));
	CHECK(sameBits(dithered, throughCrusher(lofiFrom("bits=5 crushdither=on"), input)));
	// ディザは段の境目をぼかすので、低い音量の正弦の量子化の歪み (高調波) が、ノイズに散る
	const auto h3 = [&](const std::vector<float>& x) { return toneAmplitude(x, 0, 22050, 1323.0, RATE); };
	INFO("3rd harmonic " << h3(plain) << " -> " << h3(dithered));
	CHECK(h3(dithered) < h3(plain));
}

TEST_CASE("Sample rate reduction holds each captured sample and keeps the aliases", "[lofi][crush][modern]")
{
	// 44100 / 11025 = 4: 4 サンプルごとにサンプリングして保持する
	const std::vector<float> input = sineWave(0.5, 3000.0, 44100);
	const auto held = throughCrusher(lofiFrom("srate=11025"), input);
	for (std::size_t i = 0; i < held.size(); ++i)
	{
		REQUIRE(held[i] == input[(i / 4) * 4]);
	}
	// 3 kHz の ZOH は、11025 Hz の周期の両側 (11025 - 3000 = 8025 Hz、11025 + 3000 = 14025 Hz) に像を残す
	const double fundamental = toneAmplitude(held, 0, 40000, 3000.0, RATE);
	const double image1 = toneAmplitude(held, 0, 40000, 8025.0, RATE);
	const double image2 = toneAmplitude(held, 0, 40000, 14025.0, RATE);
	const double nearby = toneAmplitude(held, 0, 40000, 6000.0, RATE);
	INFO("fundamental " << fundamental << ", 8025 Hz " << image1 << ", 14025 Hz " << image2 << ", 6000 Hz " << nearby);
	CHECK(toDb(image1 / fundamental) > -12.0);
	CHECK(toDb(image2 / fundamental) > -22.0);
	CHECK(toDb(nearby / fundamental) < -60.0);

	// 割り切れない 8000 Hz: 1 秒の間に、ちょうど 8000 回サンプリングする
	const std::vector<float> ramp = [] { std::vector<float> r(44100); for (std::size_t i = 0; i < r.size(); ++i) r[i] = 1.0e-5f * static_cast<float>(i); return r; }();
	const auto stepped = throughCrusher(lofiFrom("srate=8000"), ramp);
	std::size_t captures = 1;
	for (std::size_t i = 1; i < stepped.size(); ++i)
	{
		if (stepped[i] != stepped[i - 1]) ++captures;
	}
	CHECK(captures == 8000);
	// 塊の切り方に依らない (1 サンプルずつ流しているので、2 回描いて同じ)
	CHECK(sameBits(stepped, throughCrusher(lofiFrom("srate=8000"), ramp)));
}

TEST_CASE("Saturation types differ in the even and odd harmonics they make", "[lofi][saturation][modern]")
{
	// 周期が 40 サンプルちょうどの 1102.5 Hz。高調波がビンの中心に乗る
	const double f0 = RATE / 40.0;
	const std::vector<float> input = sineWave(0.5, f0, 44100);
	struct Result
	{
		double h2 = 0.0;
		double h3 = 0.0;
		double dc = 0.0;
	};
	const auto measure = [&](SaturationType type, float drive)
	{
		const auto out = throughSaturator(type, drive, 4, input);
		const double h1 = toneAmplitude(out, 8000, 32000, f0, RATE);
		Result r;
		r.h2 = toneAmplitude(out, 8000, 32000, 2.0 * f0, RATE) / h1;
		r.h3 = toneAmplitude(out, 8000, 32000, 3.0 * f0, RATE) / h1;
		double sum = 0.0;
		for (std::size_t i = 8000; i < 8000 + 32000; ++i) sum += static_cast<double>(out[i]);
		r.dc = std::fabs(sum / 32000.0);
		return r;
	};
	const Result tanhR = measure(SaturationType::Tanh, 12.0f);
	const Result hard = measure(SaturationType::Hard, 12.0f);
	const Result tube = measure(SaturationType::Tube, 12.0f);
	const Result tape = measure(SaturationType::Tape, 12.0f);
	const Result fold = measure(SaturationType::Fold, 12.0f);
	std::cout << "harmonics H2/H1 H3/H1 (dB) at drive 12: tanh " << toDb(tanhR.h2) << " " << toDb(tanhR.h3)
		<< ", hard " << toDb(hard.h2) << " " << toDb(hard.h3) << ", tube " << toDb(tube.h2) << " " << toDb(tube.h3)
		<< ", tape " << toDb(tape.h2) << " " << toDb(tape.h3) << ", fold " << toDb(fold.h2) << " " << toDb(fold.h3) << std::endl;
	// 対称な曲線 (tanh、hard、fold) は奇数次だけ
	for (const Result* r : {&tanhR, &hard, &fold})
	{
		CHECK(toDb(r->h2) < -80.0);
		CHECK(toDb(r->h3) > -40.0);
	}
	// tube は偶数次が主
	CHECK(toDb(tube.h2) > -30.0);
	CHECK(tube.h2 > tube.h3);
	// tape は両方が出る
	CHECK(toDb(tape.h2) > -50.0);
	CHECK(toDb(tape.h3) > -50.0);
	// 非対称な型が作る直流は取り除かれている
	CHECK(tube.dc < 2.0e-3);
	CHECK(tape.dc < 2.0e-3);
}

TEST_CASE("Saturation types keep small signals at unity gain", "[lofi][saturation][modern]")
{
	const std::vector<float> input = sineWave(0.005, 1102.5, 44100);
	for (const SaturationType type : {SaturationType::Tanh, SaturationType::Tape, SaturationType::Tube, SaturationType::Hard, SaturationType::Fold})
	{
		const auto out = throughSaturator(type, 12.0f, 4, input);
		const double gain = toneAmplitude(out, 8000, 32000, 1102.5, RATE) / 0.005;
		INFO("type " << static_cast<int>(type) << " gain " << gain);
		CHECK(std::fabs(toDb(gain)) < 0.5);
	}
}

TEST_CASE("Oversampling lowers the aliasing of hard clipping", "[lofi][saturation][modern]")
{
	// 9.5 kHz を強く切ると 3 次 (28.5 kHz) が 44100 - 28500 = 15600 Hz に折り返す
	const std::vector<float> input = sineWave(0.8, 9500.0, 44100);
	const auto alias = [&](int oversample)
	{
		const auto out = throughSaturator(SaturationType::Hard, 18.0f, oversample, input);
		return toneAmplitude(out, 8000, 32000, 15600.0, RATE);
	};
	const double a1 = alias(1);
	const double a2 = alias(2);
	const double a4 = alias(4);
	std::cout << "alias at 15600 Hz (dB) os1 " << toDb(a1) << " os2 " << toDb(a2) << " os4 " << toDb(a4) << std::endl;
	CHECK(a1 > a2);
	CHECK(a2 > a4);
	CHECK(toDb(a1 / a4) > 10.0);
}

TEST_CASE("Group saturation without a type or an oversampling choice is the original Saturator", "[lofi][saturation][modern]")
{
	const std::string tracks = "#track a chip=synth voice=saw-bass group=g\nO2 L2 C G\n";
	const auto plain = renderText(std::string(HEAD) + "#group g drive=12\n" + tracks);
	const auto sameType = renderText(std::string(HEAD) + "#group g drive=12 sat=tanh os=4\n" + tracks);
	CHECK(sameBits(plain.mix.samples, sameType.mix.samples));
	const auto tape = renderText(std::string(HEAD) + "#group g drive=12 sat=tape\n" + tracks);
	CHECK_FALSE(sameBits(plain.mix.samples, tape.mix.samples));
	// sat= だけを書くと、既定の drive (6 dB) で通る
	const auto defaultDrive = renderText(std::string(HEAD) + "#group g sat=hard\n" + tracks);
	const auto explicitDrive = renderText(std::string(HEAD) + "#group g sat=hard drive=6\n" + tracks);
	CHECK(sameBits(defaultDrive.mix.samples, explicitDrive.mix.samples));
}

TEST_CASE("Wow and flutter move the pitch at the written rate and depth", "[lofi][tape][modern]")
{
	// wow: 1500 Hz の正弦。1 Hz、20 cent
	{
		const auto out = throughTape(lofiFrom("wow=20 wowrate=1"), sineWave(0.5, 1500.0, 44100 * 6));
		const PitchTrack track = pitchTrack(out, 1500.0, 22050);
		REQUIRE(track.cents.size() > 4000);
		const double depth = trackAmplitudeAt(track, 1.0);
		std::cout << "wow 20 cent 1 Hz: measured " << depth << " cent" << std::endl;
		CHECK(std::fabs(depth - 20.0) < 2.0);
		// 周波数: 0.5〜2 Hz を 0.05 Hz 刻みで探した最大の山
		double bestHz = 0.0;
		double best = 0.0;
		for (double hz = 0.5; hz <= 2.0; hz += 0.05)
		{
			const double a = trackAmplitudeAt(track, hz);
			if (a > best) { best = a; bestHz = hz; }
		}
		CHECK(std::fabs(bestHz - 1.0) < 0.06);
	}
	// flutter: 2000 Hz の正弦。9 Hz、6 cent
	{
		const auto out = throughTape(lofiFrom("flutter=6 flutterrate=9"), sineWave(0.5, 2000.0, 44100 * 4));
		const PitchTrack track = pitchTrack(out, 2000.0, 8000);
		const double depth = trackAmplitudeAt(track, 9.0);
		std::cout << "flutter 6 cent 9 Hz: measured " << depth << " cent" << std::endl;
		CHECK(std::fabs(depth - 6.0) < 0.8);
		double bestHz = 0.0;
		double best = 0.0;
		for (double hz = 5.0; hz <= 14.0; hz += 0.1)
		{
			const double a = trackAmplitudeAt(track, hz);
			if (a > best) { best = a; bestHz = hz; }
		}
		CHECK(std::fabs(bestHz - 9.0) < 0.3);
	}
}

TEST_CASE("The random wander is deterministic, differs by seed, and has the written depth", "[lofi][tape][modern]")
{
	const GroupLofi lofi = lofiFrom("wander=4 wanderrate=2");
	const auto input = sineWave(0.5, 1500.0, 44100 * 30);
	const auto a = throughTape(lofi, input, 0);
	CHECK(sameBits(a, throughTape(lofi, input, 0)));
	CHECK_FALSE(sameBits(a, throughTape(lofi, input, 1)));
	const PitchTrack track = pitchTrack(a, 1500.0, 22050);
	const double rms = rmsOfVector(track.cents);
	std::cout << "wander 4 cent rms: measured " << rms << " cent" << std::endl;
	CHECK(rms > 4.0 * 0.5);
	CHECK(rms < 4.0 * 1.6);
}

TEST_CASE("Tape wobble delays the group by a known number of frames and keeps high frequencies", "[lofi][tape][modern]")
{
	const GroupLofi lofi = lofiFrom("wow=20 wowrate=1 flutter=4 flutterrate=9");
	WowFlutter tape(lofi, 44100, 0);
	// 単発のインパルスは、中心の遅れの近くに出る
	std::vector<float> impulse(2000, 0.0f);
	impulse[0] = 1.0f;
	const auto out = throughTape(lofi, impulse);
	std::size_t peakAt = 0;
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		if (std::fabs(out[i]) > std::fabs(out[peakAt])) peakAt = i;
	}
	INFO("latency " << tape.latencyFrames() << ", impulse came out at " << peakAt);
	CHECK(std::llabs(static_cast<long long>(peakAt) - static_cast<long long>(tape.latencyFrames())) <= 4);
	// 3 次補間なので、10 kHz の正弦の全体の大きさ (揺れでサイドバンドに散った分も含めた RMS) がほとんど落ちない
	const auto source = sineWave(0.5, 10000.0, 44100);
	const auto hf = throughTape(lofiFrom("flutter=4 flutterrate=9"), source);
	const double ratio = rmsOf(hf, 8000, 32000) / rmsOf(source, 8000, 32000);
	INFO("10 kHz RMS " << toDb(ratio) << " dB");
	CHECK(std::fabs(toDb(ratio)) < 1.0);
}

TEST_CASE("Reverse tail swells toward the note head and is silent after it", "[lofi][reverse][modern]")
{
	// 3 秒の位置に 50 ms の雑音
	const std::size_t total = 44100 * 6;
	const std::size_t head = 44100 * 3;
	std::vector<float> input(total, 0.0f);
	ModernRng rng(7);
	for (std::size_t i = 0; i < 2205; ++i) input[head + i] = 0.5f * rng.nextSigned();

	ReverseTail tail(1.0f, 0.4f, 44100);
	tail.push(input.data(), input.size());
	tail.finish();
	REQUIRE(tail.available() == total);
	const std::vector<float> left(tail.peekLeft(), tail.peekLeft() + total);

	// 区間ごとの RMS が最大になる位置は、音の頭の手前 (残響の最短の遅れ 25 ms とウィンドウの幅の分)
	const std::size_t window = 441;
	std::size_t peakWindow = 0;
	double peak = 0.0;
	for (std::size_t s = 0; s + window <= total; s += window)
	{
		const double r = rmsOf(left, s, window);
		if (r > peak) { peak = r; peakWindow = s; }
	}
	const double peakMs = (static_cast<double>(peakWindow) - static_cast<double>(head)) * 1000.0 / RATE;
	std::cout << "reverse tail peak at " << peakMs << " ms from the note head, level " << toDb(peak) << " dB" << std::endl;
	CHECK(peakMs <= 0.0);
	CHECK(peakMs >= -80.0);
	// 音のあとには、その音から出る wet が無い (厳密に 0)
	for (std::size_t i = head + 2205; i < total; ++i)
	{
		REQUIRE(left[i] == 0.0f);
	}
	// 膨らみ: 1.0 秒前、0.5 秒前、0.2 秒前、0.05 秒前と、大きくなる
	const auto levelAt = [&](double secondsBefore)
	{
		return rmsDbOf(left, head - static_cast<std::size_t>(secondsBefore * RATE) - 2205, 4410);
	};
	std::cout << "swell (dB) 0.9s " << levelAt(0.9) << " 0.5s " << levelAt(0.5) << " 0.2s " << levelAt(0.2) << " 0.06s " << levelAt(0.06) << std::endl;
	CHECK(levelAt(0.9) < levelAt(0.5));
	CHECK(levelAt(0.5) < levelAt(0.2));
	CHECK(levelAt(0.2) < levelAt(0.06));
	// 尾の長さの外 (1.4 秒前) は 55 dB 以上小さい
	CHECK(levelAt(1.4) < toDb(peak) - 55.0);

	// 入力の渡し方に依らない
	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(777), randomChunks(3, 20000)})
	{
		ReverseTail chunked(1.0f, 0.4f, 44100);
		std::size_t at = 0;
		for (std::size_t call = 0; at < total; ++call)
		{
			const std::size_t n = std::min(plan(call), total - at);
			chunked.push(input.data() + at, n);
			at += n;
		}
		chunked.finish();
		REQUIRE(chunked.available() == total);
		CHECK(std::memcmp(chunked.peekLeft(), left.data(), total * sizeof(float)) == 0);
	}
}

TEST_CASE("Reverse return of a song makes a send_reverse stem that swells before the hit", "[lofi][reverse][modern]")
{
	const std::string track = "#track k chip=drums drum=kick group=g\nO4 L1 R R C4\n";
	const auto plain = renderText(std::string(HEAD) + "#tail 1.5\n" + track);
	CHECK_FALSE(hasStem(plain, "send_reverse"));
	const auto reversed = renderText(std::string(HEAD) + "#tail 1.5\n#group g revsend=100 revtime=1.0\n" + track);
	REQUIRE(hasStem(reversed, "send_reverse"));
	// dry のステムは変わらない
	CHECK(sameBits(stemNamed(reversed, "g").samples, stemNamed(plain, "g").samples));
	const std::vector<float> dry = monoOf(stemNamed(reversed, "g"));
	const std::vector<float> wet = monoOf(stemNamed(reversed, "send_reverse"));
	const std::size_t hit = firstAbove(dry, 0.01);
	REQUIRE(hit != static_cast<std::size_t>(-1));
	std::size_t peakWindow = 0;
	double peak = 0.0;
	for (std::size_t s = 0; s + 441 <= wet.size(); s += 441)
	{
		const double r = rmsOf(wet, s, 441);
		if (r > peak) { peak = r; peakWindow = s; }
	}
	const double peakMs = (static_cast<double>(peakWindow) - static_cast<double>(hit)) * 1000.0 / RATE;
	std::cout << "kick hit at " << hit << ", reverse swell peak " << peakMs << " ms from it" << std::endl;
	CHECK(peakMs < 20.0);
	CHECK(peakMs > -150.0);
	CHECK(peak > 0.001);
	// mix = dry のステム + 戻り
	for (std::size_t i = 0; i < reversed.mix.samples.size(); ++i)
	{
		REQUIRE(reversed.mix.samples[i] == stemNamed(reversed, "g").samples[i] + stemNamed(reversed, "send_reverse").samples[i]);
	}
	// 予約した名前のグループ
	auto parsed = ModernSongScript::parse(std::string(HEAD) + "#group g revsend=50\n#group send_reverse gain=0\n"
		"#track k chip=drums drum=kick group=send_reverse\nO4 C4\n" + track);
	REQUIRE(parsed.ok());
	CHECK_THROWS_AS(parsed.song.render(), std::invalid_argument);
}

TEST_CASE("Lofi directives read the written values, reject bad ones, and keep earlier lines", "[lofi][directive][modern]")
{
	auto parsed = ModernSongScript::parse("#group a sat=fold os=2 wow=12.5 wowrate=0.8 flutter=4 flutterrate=9 wander=3 wanderrate=1.5 "
		"bits=7.5 srate=11025 crushdither=on revsend=35 revtime=1.4 revdamp=0.2\n");
	REQUIRE(parsed.ok());
	const GroupLofi& l = parsed.song.groups()[0].lofi;
	CHECK(l.sat == SaturationType::Fold);
	CHECK(l.oversample == 2);
	CHECK(l.wowCents == 12.5f);
	CHECK(l.flutterHz == 9.0f);
	CHECK(l.wanderHz == 1.5f);
	CHECK(*l.bits == 7.5f);
	CHECK(*l.srate == 11025.0f);
	CHECK(l.crushDither);
	CHECK(l.revSend == 0.35f);
	CHECK(l.revTime == 1.4f);

	// あとの行は、書いた項目だけを変える。off で切れる
	auto lines = ModernSongScript::parse("#group a bits=6 srate=8000 wow=10\n#group a bits=off\n#group a wow=0 revsend=20\n");
	REQUIRE(lines.ok());
	const GroupLofi& m = lines.song.groups()[0].lofi;
	CHECK_FALSE(m.bits.has_value());
	CHECK(*m.srate == 8000.0f);
	CHECK(m.wowCents == 0.0f);
	CHECK(m.revSend == 0.2f);
	CHECK(m.hasCrush());
	CHECK_FALSE(m.hasTape());

	for (const char* bad : {"#group a sat=wobble\n", "#group a os=3\n", "#group a bits=0.5\n", "#group a bits=17\n", "#group a bits=x\n",
			"#group a srate=50\n", "#group a wow=101\n", "#group a wowrate=9\n", "#group a flutterrate=1\n", "#group a revtime=5\n",
			"#group a revsend=120\n", "#group a crushdither=maybe\n", "#group a os=2\n"})
	{
		INFO(bad);
		const auto result = ModernSongScript::parse(bad);
		REQUIRE(result.errors.size() == 1);
		CHECK(result.errors[0].find("1 行目") == 0);
	}
	// 描くときのエラー: サンプルレート以上の srate
	auto high = ModernSongScript::parse(std::string(HEAD) + "#rate 22050\n#group g srate=30000\n#track a chip=synth voice=pad group=g\nO4 C4\n");
	REQUIRE(high.ok());
	CHECK_THROWS_AS(high.song.render(), std::invalid_argument);
}

TEST_CASE("Lofi group keys are reported with line and column by the lint", "[lofi][directive][lint][modern]")
{
	const std::string text = "#tempo 120\n  #group a bits=20 wow=5 speed=3 srate=11025\n#track t chip=synth voice=pad group=a\nO4 C4\n";
	const SongValidation lint = MmlValidator::validateSong(text);
	const SongDiagnostic* bits = nullptr;
	const SongDiagnostic* unknown = nullptr;
	for (const auto& d : lint.diagnostics)
	{
		if (d.message.find("'bits'") != std::string::npos) bits = &d;
		if (d.message.find("'speed='") != std::string::npos) unknown = &d;
	}
	REQUIRE(bits != nullptr);
	CHECK(bits->severity == DiagnosticSeverity::Error);
	CHECK(bits->line == 2);
	CHECK(bits->column == 12);   // 行頭の空白 2 つ + "#group a " の 9 文字のあと
	REQUIRE(unknown != nullptr);
	CHECK(unknown->severity == DiagnosticSeverity::Warning);
	CHECK(unknown->line == 2);
	CHECK(unknown->column == 26);
	const SongValidation clean = MmlValidator::validateSong("#group a sat=tape drive=6 os=2 bits=8 srate=11025 wow=8 revsend=20\n"
		"#track t chip=synth voice=pad group=a\nO4 C4\n");
	for (const auto& d : clean.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
}

TEST_CASE("Songs that do not use the lofi keys are unchanged by the new stages", "[lofi][modern]")
{
	const std::string tracks = "#track a chip=synth voice=saw-bass group=bass\nO2 L2 C G\n#track b chip=synth voice=supersaw group=lead\nO4 L2 C G\n";
	const auto before = renderText(std::string(HEAD) + "#group bass hpf=80 drive=9\n#group lead width=1.3\n" + tracks);
	const auto explicitOff = renderText(std::string(HEAD) + "#group bass hpf=80 drive=9 bits=off srate=off wow=0 revsend=0\n#group lead width=1.3\n" + tracks);
	CHECK(sameBits(before.mix.samples, explicitOff.mix.samples));
	CHECK_FALSE(hasStem(before, "send_reverse"));
}

TEST_CASE("Lofi chain and reverse return match the streaming output for any chunk size", "[lofi][stream][modern]")
{
	auto parsed = ModernSongScript::parse(FULL_SONG);
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100);
	REQUIRE(hasStem(batch, "send_reverse"));
	CHECK(peakOfStereo(stemNamed(batch, "send_reverse")) > 1.0e-4);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(512), fixedChunk(1000), randomChunks(11, 900), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(stream.latencyFrames() > 44100);
		REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
	}
	// PCM でも同じ
	ModernSongStream pcmStream(parsed.song);
	std::vector<std::int16_t> pcm(batch.mix.frames() * 2 + 16);
	const std::size_t got = pcmStream.readPcm16(pcm.data(), batch.mix.frames() + 8);
	REQUIRE(got == batch.mix.frames());
	pcm.resize(got * 2);
	CHECK(pcm == batch.toPcm16(true));
}

TEST_CASE("Layer gains still apply with the reverse return, and stay aligned to the notation", "[lofi][stream][modern]")
{
	auto parsed = ModernSongScript::parse(FULL_SONG);
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	ModernSongStream silenced(parsed.song);
	const std::size_t padLayer = silenced.findLayer("pad");
	REQUIRE(padLayer < silenced.layerCount());
	silenced.scheduleLayerGain(padLayer, 0, 0.0f, 1);
	const auto muted = drain(silenced, fixedChunk(4096));
	REQUIRE(muted.size() == batch.mix.samples.size());
	// pad (逆再生リバーブつき) を切ると、全体は変わる。尾も、入力の層のゲインを通って消える
	CHECK_FALSE(sameBits(muted, batch.mix.samples));
	ModernSongStream unity(parsed.song);
	unity.scheduleLayerGain(padLayer, 0, 1.0f, 1);
	CHECK(sameBits(drain(unity, fixedChunk(333)), batch.mix.samples));
}

TEST_CASE("Lofi example song lints clean, renders the recorded PCM and streams the same bits", "[lofi][examples][hash][modern]")
{
	const char* const name = "lofi_tape";
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	REQUIRE(!text.empty());
	const SongValidation lint = MmlValidator::validateSong(text);
	for (const auto& d : lint.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const ModernSong::Result result = parsed.song.render();
	const PcmBuffer pcm = result.toPcm16(true);
	const std::string hash = hashPcm16(pcm);
	std::cout << "example " << name << " " << pcm.size() / 2 << " " << hash << std::endl;
	CHECK(hash == hashPcm16(parsed.song.render().toPcm16(true)));
	CHECK(peakOfStereo(result.mix) > 0.05);
	CHECK(peakOfStereo(result.mix) <= 0.9999);
	const ModernHashEntry* expected = findModernHash(name);
	if (expected == nullptr)
	{
		FAIL_CHECK("no recorded hash for " << name);
	}
	else
	{
		CHECK(expected->frames == pcm.size() / 2);
		CHECK(expected->sha256 == hash);
	}
	ModernSongStream stream(parsed.song);
	REQUIRE(sameBits(drain(stream, randomChunks(5, 1500)), result.mix.samples));
}

TEST_CASE("Lofi stage cost per group", "[.lofi_bench]")
{
	const std::size_t frames = 44100 * 20;
	std::vector<float> buffer(frames * 2);
	for (std::size_t i = 0; i < frames; ++i)
	{
		buffer[i * 2] = buffer[i * 2 + 1] = static_cast<float>(0.4 * std::sin(0.05 * static_cast<double>(i)) + 0.2 * std::sin(0.31 * static_cast<double>(i)));
	}
	const auto time = [&](const char* label, const std::string& words)
	{
		std::vector<float> work = buffer;
		const GroupLofi lofi = lofiFrom(words);
		GroupFx fx(0.0f, std::nullopt, std::nullopt, lofi, 44100, 0);
		const auto start = std::chrono::steady_clock::now();
		processFrames(fx, work.data(), frames);
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		std::cout << "BENCH " << label << ": " << ms << " ms for 20 s of audio (" << ms / 20.0 / 10.0 << " % of one core)" << std::endl;
	};
	time("hpf only baseline (empty GroupFx)", "");
	time("drive tanh os4 (Saturator)", "sat=tanh os=4");
	time("sat=tape os4", "sat=tape os=4");
	time("sat=hard os2", "sat=hard os=2");
	time("sat=fold os1", "sat=fold os=1");
	time("wow+flutter+wander", "wow=15 flutter=4 wander=3");
	time("bits=8 srate=11025", "bits=8 srate=11025");
	for (const float seconds : {0.5f, 1.0f, 2.0f})
	{
		const GroupLofi lofi = lofiFrom("revsend=50 revtime=" + std::to_string(seconds));
		std::vector<float> mono(frames);
		for (std::size_t i = 0; i < frames; ++i) mono[i] = buffer[i * 2];
		const auto start = std::chrono::steady_clock::now();
		ReverseTail tail(lofi.revTime, lofi.revDamp, 44100);
		for (std::size_t at = 0; at < frames; at += 512) tail.push(mono.data() + at, std::min<std::size_t>(512, frames - at));
		tail.finish();
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		std::cout << "BENCH reverse tail time=" << seconds << " s: " << ms << " ms for 20 s of audio (" << ms / 20.0 / 10.0 << " % of one core)" << std::endl;
	}
}
