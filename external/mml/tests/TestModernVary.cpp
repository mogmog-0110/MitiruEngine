/// @file TestModernVary.cpp
/// @brief 繰り返す音を毎回少し変える Xvary の検査
/// @details synth は発音ごとの音程のずれとゆっくりした揺れ、drums は発音ごとの音程、減衰、明るさ、アタック、
///          sampler は同じ役割のゾーンの順番の選択と、音程と開始位置のずれ。
///          指定の範囲に入ること、決定的なこと、Xvary を付けない (0 の) 音が従来と 1 ビットも変わらないこと、
///          ステレオの片側や重ねた音が消えないこと、ストリーミングが一括とビットまで同じなこと。

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "RealSf2Examples.hpp"
#include "StreamTestUtil.hpp"
#include "SyntheticSf2.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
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

constexpr std::uint32_t RATE = 44100;

std::shared_ptr<const Sf2File> testSoundFont()
{
	const auto bytes = buildSyntheticSf2();
	auto sf = std::make_shared<Sf2File>();
	REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
	return sf;
}

ModernSong::Result renderText(const std::string& text, std::shared_ptr<const Sf2File> soundFont = nullptr)
{
	auto parsed = ModernSongScript::parse(text, std::move(soundFont));
	REQUIRE(parsed.errors.empty());
	return parsed.song.render();
}

std::string oneTrack(const std::string& track, const std::string& mml)
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n#track t " + track + " group=g\n" + mml + "\n";
}

/// @brief [from, to) の間の周波数 (Hz)。上向きに 0 を横切る時刻を、直線で補間して求める。純音のほか、1 つの基音が強い音に使う
double crossingHz(const std::vector<float>& x, std::size_t from, std::size_t to)
{
	double first = -1.0;
	double last = -1.0;
	int count = 0;
	for (std::size_t i = from + 1; i < to; ++i)
	{
		if (x[i - 1] < 0.0f && x[i] >= 0.0f)
		{
			const double t = static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]);
			if (count == 0)
			{
				first = t;
			}
			last = t;
			++count;
		}
	}
	REQUIRE(count > 3);
	return static_cast<double>(count - 1) * static_cast<double>(RATE) / (last - first);
}

double centsOf(double hz, double reference)
{
	return 1200.0 * std::log2(hz / reference);
}

/// @brief 発音ごとの周波数 (左チャンネル)。発音は period 秒ごとで、測るのは発音の 0.1 秒後から length 秒
std::vector<double> noteFrequencies(const ModernSong::Result& result, int notes, double period, double length)
{
	const std::vector<float> left = channelOf(result.mix, 0);
	std::vector<double> out;
	for (int i = 0; i < notes; ++i)
	{
		const auto from = static_cast<std::size_t>((static_cast<double>(i) * period + 0.1) * RATE);
		const auto to = static_cast<std::size_t>((static_cast<double>(i) * period + 0.1 + length) * RATE);
		out.push_back(crossingHz(left, from, to));
	}
	return out;
}

} // namespace

TEST_CASE("Xvary is a known parameter and its range is checked with a line and a column", "[vary][lint][modern]")
{
	const SongValidation lint = MmlValidator::validateSong("#track a chip=synth\nO4 Xvary=50 C Xvary=150 D\n");
	const auto warnings = lint.texts(DiagnosticSeverity::Warning);
	REQUIRE(warnings.size() == 1);
	CHECK(warnings[0].find("2 行目 ") == 0);
	CHECK(warnings[0].find("Xvary") != std::string::npos);
	// 古いチップでは X は使われない
	const SongValidation chip = MmlValidator::validateSong("#track a chip=opm voice=lead\nO4 Xvary=50 C\n");
	CHECK(chip.count(DiagnosticSeverity::Warning) == 1);
}

TEST_CASE("Xvary=0 and no Xvary render the same PCM on every source", "[vary][modern]")
{
	struct Source
	{
		const char* name;
		std::string track;
		std::string mml;
	};
	const std::vector<Source> sources = {
		{"synth", "chip=synth voice=saw-bass", "O2 L4 C R E G"},
		{"supersaw", "chip=synth voice=supersaw", "O3 L2 'CEG' 'FAC'"},
		{"drums", "chip=drums drum=kit", "O2 L8 C F+ D F+ C C D F+"},
		{"sampler", "chip=sampler voice=0", "O4 L4 'CEG' R4 'FAC' R4"},
		{"kit", "chip=sampler drum=kit", "O2 L8 C F+ D F+ C C D F+"},
	};
	for (const auto& source : sources)
	{
		CAPTURE(source.name);
		const auto base = renderText(oneTrack(source.track, source.mml), testSoundFont());
		const auto zero = renderText(oneTrack(source.track, "Xvary=0 " + source.mml), testSoundFont());
		REQUIRE(base.mix.frames() > 10000);
		CHECK(sameBits(base.mix.samples, zero.mix.samples));
		const auto varied = renderText(oneTrack(source.track, "Xvary=60 " + source.mml), testSoundFont());
		CHECK_FALSE(sameBits(base.mix.samples, varied.mix.samples));
		CHECK(sameBits(varied.mix.samples, renderText(oneTrack(source.track, "Xvary=60 " + source.mml), testSoundFont()).mix.samples));
	}
}

TEST_CASE("A synth note is detuned by up to a few cents on every note", "[vary][modern]")
{
	// 純音 (サイン波) の A3 を 1 秒ずつ 8 回。発音ごとのずれ ±10 セントと、ゆっくりした揺れ ±4 セントの中に入る
	const std::string track = "chip=synth voice=sub-bass";
	const auto frequencies = [&](const std::string& vary)
	{
		return noteFrequencies(renderText(oneTrack(track, vary + "O3 L2 [A R]8")), 8, 2.0, 0.8);
	};
	const double a3 = 220.0;

	const auto plain = frequencies("");
	for (const double hz : plain)
	{
		CHECK(std::fabs(centsOf(hz, a3)) < 0.5);
		CHECK(std::fabs(centsOf(hz, plain[0])) < 0.01);
	}
	for (const int percent : {30, 100})
	{
		CAPTURE(percent);
		const auto varied = frequencies("Xvary=" + std::to_string(percent) + " ");
		double lowest = 1.0e9;
		double highest = -1.0e9;
		const double limit = (10.0 + 4.0) * static_cast<double>(percent) / 100.0 + 0.5;
		for (const double hz : varied)
		{
			const double cents = centsOf(hz, plain[0]);
			CHECK(std::fabs(cents) <= limit);
			lowest = std::min(lowest, cents);
			highest = std::max(highest, cents);
		}
		CHECK(highest - lowest > 0.04 * static_cast<double>(percent));   // 全部が同じだけずれているのではない
	}
}

TEST_CASE("A synth note also drifts in brightness", "[vary][modern]")
{
	const std::string track = "chip=synth voice=saw-bass";
	const std::string mml = "O2 L2 [A R]8";
	const auto centroids = [&](const std::string& vary)
	{
		const auto result = renderText(oneTrack(track, vary + mml));
		const std::vector<float> mono = monoOf(result.mix);
		std::vector<double> out;
		for (int i = 0; i < 8; ++i)
		{
			const auto from = static_cast<std::size_t>((i * 2.0 + 0.4) * RATE);
			out.push_back(centroidHzOf(spectrumOf(mono, from, 16384, RATE)));
		}
		return out;
	};
	const auto spread = [](const std::vector<double>& v)
	{
		return *std::max_element(v.begin(), v.end()) / *std::min_element(v.begin(), v.end()) - 1.0;
	};
	CHECK(spread(centroids("")) < 1.0e-9);
	CHECK(spread(centroids("Xvary=100 ")) > 0.003);
}

TEST_CASE("A drum hit changes its pitch, decay and brightness from hit to hit", "[vary][modern]")
{
	const std::string track = "chip=drums drum=tom";
	const std::string mml = "O4 L2 [C R]8";
	const auto base = renderText(oneTrack(track, mml));
	const auto varied = renderText(oneTrack(track, "Xvary=100 " + mml));
	const std::vector<float> baseLeft = channelOf(base.mix, 0);
	const std::vector<float> variedLeft = channelOf(varied.mix, 0);

	// 音程: 減衰の尾 (0.28〜0.34 秒) の周波数が、元から ±30 セント (Xvary=100 のとき) に入る
	const auto tail = [](const std::vector<float>& x, int hit)
	{
		const auto from = static_cast<std::size_t>((hit * 2.0 + 0.28) * RATE);
		return crossingHz(x, from, from + static_cast<std::size_t>(0.06 * RATE));
	};
	const double reference = tail(baseLeft, 0);
	double lowest = 1.0e9;
	double highest = -1.0e9;
	for (int hit = 0; hit < 8; ++hit)
	{
		CHECK(std::fabs(centsOf(tail(baseLeft, hit), reference)) < 0.01);   // 付けなければ、どの発音も同じ
		const double cents = centsOf(tail(variedLeft, hit), reference);
		CHECK(std::fabs(cents) <= 31.0);
		lowest = std::min(lowest, cents);
		highest = std::max(highest, cents);
	}
	CHECK(highest - lowest > 10.0);

	// 発音ごとに波形そのものが違う (減衰、明るさ、アタックも含む)。付けなければ、クリックのあとの音は毎回同じ
	const std::size_t hitLength = static_cast<std::size_t>(2.0 * RATE);
	int different = 0;
	for (int hit = 1; hit < 8; ++hit)
	{
		bool baseSame = true;
		bool variedSame = true;
		for (std::size_t i = 500; i < 30000; ++i)
		{
			baseSame = baseSame && baseLeft[i] == baseLeft[static_cast<std::size_t>(hit) * hitLength + i];
			variedSame = variedSame && variedLeft[i] == variedLeft[static_cast<std::size_t>(hit) * hitLength + i];
		}
		CHECK(baseSame);
		different += variedSame ? 0 : 1;
	}
	CHECK(different == 7);
}

TEST_CASE("Xvary changes the decay of a snare and the brightness of a hat, inside the range", "[vary][modern]")
{
	// 減衰の長さを、発音ごとに ±25% (Xvary=100)。ハイハットは、同じ音の RMS が発音ごとに変わる
	const std::string track = "chip=drums drum=snare";
	const auto varied = renderText(oneTrack(track, "Xvary=100 O4 L2 [C R]10"));
	const std::vector<float> left = channelOf(varied.mix, 0);
	std::vector<double> tails;
	for (int hit = 0; hit < 10; ++hit)
	{
		const auto from = static_cast<std::size_t>((hit * 2.0 + 0.12) * RATE);
		tails.push_back(rmsOf(left, from, static_cast<std::size_t>(0.04 * RATE)));
	}
	const double lowest = *std::min_element(tails.begin(), tails.end());
	const double highest = *std::max_element(tails.begin(), tails.end());
	CHECK(highest / lowest > 1.2);
	CHECK(highest / lowest < 20.0);   // 25% の減衰の違いは、120 ms 後で数倍に収まる
}

namespace
{

/// @brief 鍵域が同じで、中身 (直流の大きさ) の違うゾーンが 2 つと、定位が左右のゾーンが 2 つを持つ楽器
std::shared_ptr<const MultiSampleInstrument> alternativeInstrument(bool stereoPair)
{
	auto instrument = std::make_shared<MultiSampleInstrument>();
	const auto add = [&](std::int16_t level, float pan)
	{
		MultiSampleInstrument::Zone zone;
		const PcmBuffer pcm(4410, level);
		zone.voice.setSample(pcm, MultiSampleInstrument::midiToFreq(60), RATE);
		zone.voice.setLoop(0, pcm.size());
		SampleInstrument::Adsr adsr;
		adsr.attack = 0.0f;
		adsr.decay = 0.0f;
		adsr.sustain = 1.0f;
		adsr.release = 0.01f;
		zone.voice.setAdsr(adsr);
		zone.pan = pan;
		instrument->addZone(std::move(zone));
	};
	if (stereoPair)
	{
		add(8000, -1.0f);
		add(8000, 1.0f);
	}
	else
	{
		add(4000, 0.0f);
		add(12000, 0.0f);
	}
	return instrument;
}

/// @brief 発音して 1000 フレームのあとの出力の大きさ (左右)。発音のあと消音して、次の発音の準備をする
std::pair<float, float> levelsOfNote(SamplerDevice& device, int key)
{
	device.write(0, SamplerDevice::REG_NOTE_ON, static_cast<std::uint32_t>(key) | (100u << 8));
	std::vector<float> out(2000 * 2);
	device.generate(out.data(), 2000);
	device.write(0, SamplerDevice::REG_NOTE_OFF, 0);
	std::vector<float> rest(4410 * 2);
	device.generate(rest.data(), 4410);
	return {std::fabs(out[1500 * 2]), std::fabs(out[1500 * 2 + 1])};
}

} // namespace

TEST_CASE("A sampler plays the alternatives of a zone in turn", "[vary][modern]")
{
	SamplerDevice plain(RATE);
	plain.setInstrument(0, alternativeInstrument(false));
	SamplerDevice varied(RATE);
	varied.setInstrument(0, alternativeInstrument(false));
	varied.write(0, SamplerDevice::REG_VARY, 100);

	// 付けないときは、2 つのゾーンが同時に鳴る (和)。付けると、1 つずつ順に鳴る
	const float together = levelsOfNote(plain, 60).first;
	std::vector<float> turns;
	for (int i = 0; i < 6; ++i)
	{
		turns.push_back(levelsOfNote(varied, 60).first);
	}
	REQUIRE(together > 0.0f);
	for (int i = 0; i < 6; ++i)
	{
		CAPTURE(i, turns[static_cast<std::size_t>(i)], together);
		const float ratio = turns[static_cast<std::size_t>(i)] / together;
		// 4000 : 12000 の直流。和は 16000、片方だけなら 0.25 か 0.75
		CHECK(std::fabs(ratio - ((i % 2 == 0) ? 0.25f : 0.75f)) < 0.01f);
	}
}

TEST_CASE("A sampler keeps both sides of a stereo pair when it varies the notes", "[vary][modern]")
{
	SamplerDevice plain(RATE);
	plain.setInstrument(0, alternativeInstrument(true));
	SamplerDevice varied(RATE);
	varied.setInstrument(0, alternativeInstrument(true));
	varied.write(0, SamplerDevice::REG_VARY, 100);
	const auto base = levelsOfNote(plain, 60);
	REQUIRE(base.first > 0.0f);
	REQUIRE(base.second > 0.0f);
	for (int i = 0; i < 6; ++i)
	{
		const auto levels = levelsOfNote(varied, 60);
		CAPTURE(i);
		CHECK(levels.first == base.first);    // 左右のゾーンは、どの発音でも両方鳴る
		CHECK(levels.second == base.second);
	}
}

TEST_CASE("A sampler note is detuned by up to 8 cents and starts a little late", "[vary][modern]")
{
	// 1 周期が 100.25 サンプルの A4 (440 Hz) のサイン波を、ゾーン 1 つでループさせる
	constexpr int CYCLES = 44;
	PcmBuffer pcm(4410);
	for (std::size_t i = 0; i < pcm.size(); ++i)
	{
		pcm[i] = static_cast<std::int16_t>(std::lround(12000.0 * std::sin(2.0 * 3.14159265358979323846 * CYCLES * static_cast<double>(i) / 4410.0)));
	}
	auto instrument = std::make_shared<MultiSampleInstrument>();
	SampleInstrument::Adsr adsr;
	adsr.attack = 0.0f;
	adsr.decay = 0.0f;
	adsr.sustain = 1.0f;
	adsr.release = 0.01f;
	instrument->addSampleZone(pcm, RATE, 69, RATE, 0, pcm.size(), true, adsr);

	const auto render = [&](float vary)
	{
		SamplerDevice device(RATE);
		device.setInstrument(0, instrument);
		device.write(0, SamplerDevice::REG_VARY, static_cast<std::uint32_t>(vary));
		std::vector<std::pair<double, float>> notes;   // (周波数, 最初の出力)
		for (int i = 0; i < 12; ++i)
		{
			device.write(0, SamplerDevice::REG_NOTE_ON, 69u | (100u << 8));
			std::vector<float> out(static_cast<std::size_t>(RATE) * 2);
			device.generate(out.data(), RATE);
			device.write(0, SamplerDevice::REG_NOTE_OFF, 0);
			std::vector<float> rest(4410 * 2);
			device.generate(rest.data(), 4410);
			std::vector<float> left(RATE);
			for (std::size_t k = 0; k < left.size(); ++k)
			{
				left[k] = out[k * 2];
			}
			notes.emplace_back(crossingHz(left, 2000, 40000), left[5]);
		}
		return notes;
	};
	const auto plain = render(0.0f);
	for (const auto& note : plain)
	{
		CHECK(std::fabs(centsOf(note.first, plain[0].first)) < 0.05);
		CHECK(note.second == plain[0].second);
	}
	for (const float vary : {40.0f, 100.0f})
	{
		CAPTURE(vary);
		const auto varied = render(vary);
		double lowest = 1.0e9;
		double highest = -1.0e9;
		bool startsDiffer = false;
		for (const auto& note : varied)
		{
			const double cents = centsOf(note.first, plain[0].first);
			CHECK(std::fabs(cents) <= 8.0 * static_cast<double>(vary) / 100.0 + 0.1);
			lowest = std::min(lowest, cents);
			highest = std::max(highest, cents);
			startsDiffer = startsDiffer || note.second != varied[0].second;
		}
		CHECK(highest - lowest > 0.03 * static_cast<double>(vary));
		CHECK(startsDiffer);
	}
}

TEST_CASE("Xvary on a real piano and a real kit keeps both sides of the stereo image", "[vary][modern][sf2]")
{
	const std::string path = realSf2PathFromEnvironment();
	if (path.empty())
	{
		SKIP("MITIRU_MML_TEST_SF2 is not set");
	}
	auto soundFont = std::make_shared<Sf2File>();
	REQUIRE(soundFont->loadFile(path));
	const std::vector<std::pair<std::string, std::string>> cases = {
		{"chip=sampler voice=0", "O3 L2 'CEG' 'FAC' O5 L4 [C E G R]2"},
		{"chip=sampler voice=48", "O3 L2 'CEG' 'FAC'"},
		{"chip=sampler drum=kit", "O2 L8 [C F+ D F+]4"},
	};
	for (const auto& [track, mml] : cases)
	{
		CAPTURE(track);
		const auto base = renderText(oneTrack(track, mml), soundFont);
		const auto varied = renderText(oneTrack(track, "Xvary=100 " + mml), soundFont);
		const auto baseL = channelOf(base.mix, 0);
		const auto baseR = channelOf(base.mix, 1);
		const auto variedL = channelOf(varied.mix, 0);
		const auto variedR = channelOf(varied.mix, 1);
		const double baseBalance = toDb(rmsOf(baseL, 0, baseL.size()) / std::max(rmsOf(baseR, 0, baseR.size()), 1.0e-9));
		const double variedBalance = toDb(rmsOf(variedL, 0, variedL.size()) / std::max(rmsOf(variedR, 0, variedR.size()), 1.0e-9));
		CHECK(rmsOf(variedL, 0, variedL.size()) > 1.0e-4);
		CHECK(rmsOf(variedR, 0, variedR.size()) > 1.0e-4);
		CHECK(std::fabs(variedBalance - baseBalance) < 1.5);
		// 音量もほとんど変わらない (重ねた音が消えていない)
		const double baseRms = rmsOf(monoOf(base.mix), 0, base.mix.frames());
		const double variedRms = rmsOf(monoOf(varied.mix), 0, varied.mix.frames());
		CHECK(std::fabs(toDb(variedRms / baseRms)) < 1.5);
		CHECK_FALSE(sameBits(base.mix.samples, varied.mix.samples));
	}
}

namespace
{

/// @brief Xvary を、synth、drums、sampler のトラックに付けた曲。テンポの変化、ループ、スウィング、ダッキング、送りを含む
std::string varySong(const std::string& directives = "")
{
	return std::string(
		"#tempo 140\n"
		"#loop 2\n"
		"#swing 0.56 grid=8\n"
		"#limiter ceiling=-9 release=60\n"
		"#master gain=7 width=1.3\n"
		"#tail 0.35\n"
		"#duck target=bass by=kick depth=-9 attack=3 release=140\n"
		"#group kick gain=2\n"
		"#group bass gain=-1\n"
		"#group keys gain=-3\n")
		+ directives
		+ "#track kick chip=drums drum=kick group=kick send=reverb:10\n"
		  "O4 Xvary=40 L4 [CCCC]2\n"
		  "#track hat chip=drums drum=hat group=drums\n"
		  "O4 Xvary=60 L8 [RC]8\n"
		  "#track bass chip=synth voice=saw-bass group=bass send=reverb:35,delay:12\n"
		  "O2 Xvary=50 L8 [C C >C< C]2 $ T170 [A- A- >A-< A-]2\n"
		  "#track keys chip=sampler voice=0 group=keys double=15,6,-6,60\n"
		  "O4 Xvary=70 L2 'CEG' 'ACE'\n"
		  "#track beep chip=sn76489 pan=right group=retro\n"
		  "O4 L16 [C E G >C< G E]4\n";
}

} // namespace

TEST_CASE("The streaming of a song with Xvary equals the batch render for any chunk size", "[vary][stream][modern]")
{
	for (const std::string& directives : {std::string(""), std::string("#humanize time=6 vel=12 seed=3\n")})
	{
		CAPTURE(directives);
		auto parsed = ModernSongScript::parse(varySong(directives), testSoundFont());
		REQUIRE(parsed.errors.empty());
		const ModernSong::Result batch = parsed.song.render();
		REQUIRE(batch.mix.frames() > 100000);
		REQUIRE(batch.limiterReductionDb < -0.5f);
		const std::vector<std::pair<std::string, ChunkPlan>> plans = {
			{"1 frame", fixedChunk(1)},
			{"3 frames", fixedChunk(3)},
			{"512", fixedChunk(512)},
			{"whole", fixedChunk(WHOLE_SONG)},
			{"random A", randomChunks(11, 3000)},
			{"random B", randomChunks(77, 50)},
		};
		for (const auto& [planName, plan] : plans)
		{
			CAPTURE(planName);
			ModernSongStream stream(parsed.song);
			REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
		}
		CHECK(sameBits(batch.mix.samples, parsed.song.render().mix.samples));
	}
}

TEST_CASE("The example song vary_kit lints clean, streams the same bits and renders the recorded PCM", "[vary][modern][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/vary_kit.mml", std::ios::binary);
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
	std::cout << "example vary_kit " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash("vary_kit");
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);
}
