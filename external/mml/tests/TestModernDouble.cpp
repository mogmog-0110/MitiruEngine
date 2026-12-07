/// @file TestModernDouble.cpp
/// @brief ダブリング (#track の double=) の検査
/// @details 指定の読み取りと誤りの報告 (行と列)、複製のイベント、鳴り方 (遅れ、離調、音量、定位、低域のカット)、
///          チャンネルが足りないときのエラー、ダッキングの合図に複製を数えないこと、ストリーミングが一括とビットまで同じなこと。

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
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

std::string oneTrack(const std::string& track, const std::string& mml, const std::string& directives = "")
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n" + directives + "#track t " + track + " group=g\n" + mml + "\n";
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
	FAIL("no stem named " << name);
	return result.stems.front().audio;
}

} // namespace

TEST_CASE("double= is read with its defaults, and mistakes carry a line and a column", "[double][modern]")
{
	SECTION("values")
	{
		const auto read = SongText::parse(
			"#track a chip=synth double=10,-6,-9,-40,150\nO4 C\n#track b chip=synth double=on\nO4 C\n#track c chip=synth double=20\nO4 C\n");
		REQUIRE(read.errors.empty());
		REQUIRE(read.tracks.size() == 3);
		const DoubleSpec& a = read.tracks[0].doubling;
		CHECK(a.enabled);
		CHECK(a.delayMs == 10.0f);
		CHECK(a.detuneCents == -6.0f);
		CHECK(a.gainDb == -9.0f);
		CHECK(a.pan == -40.0f);
		CHECK(a.lowCutHz == 150.0f);
		const DoubleSpec& b = read.tracks[1].doubling;
		CHECK(b.enabled);
		CHECK(b.delayMs == 12.0f);
		CHECK(b.detuneCents == 7.0f);
		CHECK(b.gainDb == -6.0f);
		CHECK(b.pan == 60.0f);
		CHECK(b.lowCutHz == 0.0f);
		const DoubleSpec& c = read.tracks[2].doubling;
		CHECK(c.delayMs == 20.0f);
		CHECK(c.detuneCents == 7.0f);   // 書かなかった項目は既定の値
		CHECK_FALSE(read.tracks[0].humanize.off);
	}
	SECTION("bad numbers")
	{
		const std::string text = "#track a chip=synth double=500,x,-90,300,10,1\nO4 C\n";
		const auto problems = SongText::parse(text).problems;
		REQUIRE(problems.size() >= 5);
		for (const SongProblem& problem : problems)
		{
			CHECK(problem.line == 1);
			CHECK(problem.column == 21);   // double= の語の頭
		}
		CHECK(problems[0].message.find("遅れ") != std::string::npos);
		CHECK(problems[1].message.find("デチューン") != std::string::npos);
		CHECK(problems[2].message.find("音量") != std::string::npos);
		CHECK(problems[3].message.find("定位") != std::string::npos);
	}
	SECTION("a low cut below 20 Hz")
	{
		const auto problems = SongText::parse("#track a chip=synth double=12,7,-6,60,5\nO4 C\n").problems;
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].message.find("低域のカット") != std::string::npos);
	}
	SECTION("drums, percussion and rhythm tracks cannot be doubled")
	{
		const std::string text =
			"#track a chip=drums drum=kick double=on\nO4 C\n"
			"#track b chip=sampler drum=kit double=on\nO2 C\n"
			"#track c chip=sampler rhythm double=on\nB4\n"
			"#track d chip=opm voice=lead double=on\nO4 C\n";
		const auto problems = SongText::parse(text).problems;
		REQUIRE(problems.size() == 4);
		for (std::size_t i = 0; i < problems.size(); ++i)
		{
			CHECK(problems[i].line == static_cast<int>(1 + i * 2));
			CHECK(problems[i].column > 0);
			CHECK(problems[i].message.find("double=") != std::string::npos);
		}
	}
}

TEST_CASE("makeDoubleEvents copies the events of the source track", "[double][modern]")
{
	std::vector<SeqEvent> source;
	const auto add = [&source](std::int64_t tick, SeqEventType type, int a, int b = 0)
	{
		SeqEvent ev;
		ev.tick = tick;
		ev.track = 3;
		ev.chip = 0;
		ev.order = static_cast<std::uint32_t>(source.size());
		ev.channel = 2;
		ev.type = type;
		ev.a = a;
		ev.b = b;
		source.push_back(ev);
	};
	add(0, SeqEventType::Tempo, 90);
	add(0, SeqEventType::Pan, 0);
	add(0, SeqEventType::Param, modern_param::PAN, 10);
	add(0, SeqEventType::Param, modern_param::TUNE, 20);
	add(0, SeqEventType::NoteOn, 60, 12);
	add(10, SeqEventType::Param, modern_param::TUNE, 2395);
	add(20, SeqEventType::NoteOff, 0);
	add(20, SeqEventType::LoopPoint, 0);

	DoubleSpec spec;
	spec.enabled = true;
	spec.detuneCents = 7.0f;
	spec.pan = -100.0f;
	spec.lowCutHz = 120.0f;
	const auto out = makeDoubleEvents(source, spec, 8, 0, 5);

	// 先頭: 離調、定位、低域のカット。そのあと、写した NoteOn、TUNE 2 つ、NoteOff
	REQUIRE(out.size() == 3 + 4);
	CHECK(out[0].a == modern_param::TUNE);
	CHECK(out[0].b == 7);
	CHECK(out[1].a == modern_param::PAN);
	CHECK(out[1].b <= 1);
	CHECK(out[2].a == modern_param::HPF);
	CHECK(out[2].b == 120);
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		CHECK(out[i].track == 8);
		CHECK(out[i].channel == 5);
		CHECK(out[i].order == i);
		CHECK(out[i].type != SeqEventType::Tempo);
		CHECK(out[i].type != SeqEventType::LoopPoint);
		CHECK(out[i].type != SeqEventType::Pan);
	}
	CHECK(out[3].a == modern_param::TUNE);
	CHECK(out[3].b == 27);       // 元の Xtune に離調を足す
	CHECK(out[4].type == SeqEventType::NoteOn);
	CHECK(out[5].b == 2400);     // 範囲の端で止まる
	CHECK(out[6].type == SeqEventType::NoteOff);
}

TEST_CASE("A doubled track plays a delayed, quieter copy", "[double][modern]")
{
	const std::string mml = "O3 L1 C R1";
	const std::string track = "chip=synth voice=sub-bass";
	const auto plain = renderText(oneTrack(track, mml));

	SECTION("the copy starts after the delay")
	{
		for (const int delay : {6, 25})
		{
			CAPTURE(delay);
			const auto doubled = renderText(oneTrack(track + " double=" + std::to_string(delay) + ",0,0,0", mml));
			REQUIRE(doubled.mix.frames() >= plain.mix.frames());
			std::vector<float> diff(plain.mix.samples.size());
			for (std::size_t i = 0; i < diff.size(); ++i)
			{
				diff[i] = doubled.mix.samples[i] - plain.mix.samples[i];
			}
			const std::size_t plainOnset = firstAbove(plain.mix.samples, 1.0e-5) / 2;
			const std::size_t copyOnset = firstAbove(diff, 1.0e-5) / 2;
			const std::int64_t expected = std::llround(static_cast<double>(delay) * 44.1);
			CHECK(std::llabs(static_cast<std::int64_t>(copyOnset) - static_cast<std::int64_t>(plainOnset) - expected) <= 1);
		}
	}
	SECTION("the copy is as loud as the volume says, and sits on its side")
	{
		const double plainPeak = peakOf(plain.mix.samples);
		const auto quiet = renderText(oneTrack(track + " double=0,0,-6,100", mml));
		// 右に振った複製は、右のチャンネルだけに足されて 6 dB 低い。左は元のまま
		const auto left = channelOf(quiet.mix, 0);
		const auto right = channelOf(quiet.mix, 1);
		const auto plainLeft = channelOf(plain.mix, 0);
		CHECK(peakOf(left) == peakOf(plainLeft));
		CHECK(peakOf(right) > peakOf(left) * 1.3);
		CHECK(peakOf(right) < peakOf(left) * 2.0);
		static_cast<void>(plainPeak);
	}
	SECTION("the copy is detuned")
	{
		const std::string held = "O4 L1 A R1";
		const auto detuned = renderText(oneTrack(track + " double=0,100,0,0", held));
		// 100 セント上の複製は、半音上の周波数 (466.16 Hz) を持つ。元は 440 Hz
		const auto mono = monoOf(detuned.mix);
		const double a440 = toneAmplitude(mono, 8192, 32768, 440.0, RATE);
		const double a466 = toneAmplitude(mono, 8192, 32768, 440.0 * std::pow(2.0, 1.0 / 12.0), RATE);
		CHECK(a440 > 0.01);
		CHECK(a466 > 0.01);
		const auto single = renderText(oneTrack(track, held));
		CHECK(toneAmplitude(monoOf(single.mix), 8192, 32768, 440.0 * std::pow(2.0, 1.0 / 12.0), RATE) < 0.001);
	}
	SECTION("a track without double= renders as it did")
	{
		CHECK(sameBits(renderText(oneTrack(track, mml)).mix.samples, plain.mix.samples));
	}
}

TEST_CASE("A low cut keeps the bass from thinning out in mono", "[double][modern]")
{
	// E1 (41.2 Hz) を 12 ミリ秒遅らせた複製は、ほぼ逆位相 (0.49 周期) になり、モノラルで打ち消し合う
	const std::string track = "chip=synth voice=sub-bass";
	const std::string mml = "O1 L1 E R1";
	const double hz = 440.0 * std::pow(2.0, (28.0 - 69.0) / 12.0);
	const auto fundamental = [&](const std::string& extra)
	{
		const auto result = renderText(oneTrack(track + extra, mml));
		return toneAmplitude(monoOf(result.mix), 8192, 32768, hz, RATE);
	};
	const double alone = fundamental("");
	const double thin = fundamental(" double=12,0,0,0");
	const double kept = fundamental(" double=12,0,0,0,200");
	REQUIRE(alone > 0.005);
	CHECK(thin < alone * 0.35);     // 低域の切り落としが無いと、基音が痩せる
	CHECK(kept > alone * 0.85);     // 複製の低域を切ると、元の基音が残る
	CHECK(kept < alone * 1.15);
}

TEST_CASE("The channel limit of a doubled group is reported with the track and double=", "[double][modern]")
{
	// synth は 16 チャンネル。9 本の複製つきのトラックは 18 チャンネル要る
	std::string text = "#tempo 120\n";
	for (int i = 0; i < 9; ++i)
	{
		text += "#track s" + std::to_string(i) + " chip=synth voice=pluck group=g double=10\nO4 C\n";
	}
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.errors.empty());
	CHECK(parsed.song.trackCount() == 18);
	try
	{
		static_cast<void>(parsed.song.render());
		FAIL("render() should reject a group that needs more than 16 synth channels");
	}
	catch (const std::invalid_argument& error)
	{
		const std::string message = error.what();
		CHECK(message.find("no free channel") != std::string::npos);
		CHECK(message.find("double=") != std::string::npos);
		CHECK(message.find("s8") != std::string::npos);
	}

	const SongValidation lint = MmlValidator::validateSong(text);
	const auto errors = lint.texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 1);
	CHECK(errors[0].find("double=") != std::string::npos);
	CHECK(errors[0].find("18 本") != std::string::npos);
	// 位置は、チャンネルを溢れさせたトラック (s8) の double=
	CHECK(errors[0].find("18 行目 ") == 0);

	// 9 本ぶんを別のグループに分ければ足りる
	std::string split = "#tempo 120\n";
	for (int i = 0; i < 9; ++i)
	{
		split += "#track s" + std::to_string(i) + " chip=synth voice=pluck group=g" + std::to_string(i % 2) + " double=10\nO4 C\n";
	}
	auto fine = ModernSongScript::parse(split);
	REQUIRE(fine.errors.empty());
	CHECK_NOTHROW(fine.song.render());
	CHECK(MmlValidator::validateSong(split).texts(DiagnosticSeverity::Error).empty());
}

TEST_CASE("API: double= on a drum track is rejected", "[double][modern]")
{
	ModernSong song;
	ModernSong::TrackSpec spec;
	spec.name = "kick";
	spec.chip = ModernSong::ChipKind::Drums;
	spec.drum = 0;
	spec.mml = "O4 C";
	spec.doubling.enabled = true;
	song.addTrack(spec);
	CHECK_THROWS_AS(song.render(), std::invalid_argument);
}

TEST_CASE("SongLint warns about doubling a bass without a low cut", "[double][lint][modern]")
{
	const std::string text =
		"#track bass chip=synth voice=sub-bass double=12\nO2 C\n"
		"#track cut chip=synth voice=sub-bass double=12,7,-6,60,150\nO2 C\n"
		"#track lead chip=synth voice=square-lead double=12\nO5 C\n";
	const auto warnings = MmlValidator::validateSong(text).texts(DiagnosticSeverity::Warning);
	REQUIRE(warnings.size() == 1);
	CHECK(warnings[0].find("1 行目 ") == 0);
	CHECK(warnings[0].find("lowcut") != std::string::npos);
}

namespace
{

/// @brief テンポの変化、ループ、スウィング、ダッキング、送りを含む短い曲。ベースとリードとパッドを double= で複製する
std::string doubleSong(const std::string& directives = "")
{
	return std::string(
		"#tempo 140\n"
		"#loop 2\n"
		"#swing 0.56 grid=8\n"
		"#limiter ceiling=-9 release=60\n"
		"#master gain=7 width=1.3\n"
		"#tail 0.35\n"
		"#duck target=bass by=kick depth=-9 attack=3 release=140\n"
		"#duck target=pad,retro by=lead mode=signal threshold=-30 ratio=6 lowpass=200 attack=2 release=120\n"
		"#group kick gain=2\n"
		"#group bass gain=-1\n"
		"#group pad gain=-4\n")
		+ directives
		+ "#track kick chip=drums drum=kick group=kick send=reverb:10\n"
		  "O4 L4 [CCCC]2\n"
		  "#track bass chip=synth voice=saw-bass group=bass send=reverb:35,delay:12 double=12,7,-6,50,160\n"
		  "O2 L8 [C C >C< C]2 $ T170 [A- A- >A-< A-]2\n"
		  "#track pad chip=synth voice=supersaw group=pad double=18,-9,-4,-70\n"
		  "O4 'CEG'1 'ACE'1\n"
		  "#track lead chip=synth voice=square-lead group=lead send=delay:30 double=25,12,-8,80 humanize=time:5,vel:10\n"
		  "O5 L8 E G A B >C4 <B A G E4 R4\n"
		  "#track beep chip=sn76489 pan=right group=retro\n"
		  "O4 L16 [C E G >C< G E]4\n";
}

} // namespace

TEST_CASE("The streaming of a doubled song equals the batch render for any chunk size", "[double][stream][modern]")
{
	auto parsed = ModernSongScript::parse(doubleSong("#humanize time=4 vel=8 seed=3\n"));
	REQUIRE(parsed.errors.empty());
	REQUIRE(parsed.song.trackCount() == 8);   // kick、bass と複製、pad と複製、lead と複製、beep
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 100000);

	const std::vector<std::pair<std::string, ChunkPlan>> plans = {
		{"1 frame", fixedChunk(1)},
		{"3 frames", fixedChunk(3)},
		{"512", fixedChunk(512)},
		{"4096", fixedChunk(4096)},
		{"whole", fixedChunk(WHOLE_SONG)},
		{"random A", randomChunks(11, 3000)},
		{"random B", randomChunks(77, 50)},
	};
	for (const auto& [planName, plan] : plans)
	{
		CAPTURE(planName);
		ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
		REQUIRE(stream.limiterReductionDb() == batch.limiterReductionDb);
	}

	// 複製を作らない同じ曲とは別の音で、2 回描いても同じ
	std::string plain = doubleSong();
	for (const char* key : {" double=12,7,-6,50,160", " double=18,-9,-4,-70", " double=25,12,-8,80"})
	{
		const std::size_t at = plain.find(key);
		REQUIRE(at != std::string::npos);
		plain.erase(at, std::string(key).size());
	}
	auto plainParsed = ModernSongScript::parse(plain);
	REQUIRE(plainParsed.errors.empty());
	CHECK_FALSE(sameBits(plainParsed.song.render().mix.samples, parsed.song.render().mix.samples));
	CHECK(sameBits(batch.mix.samples, parsed.song.render().mix.samples));
}

TEST_CASE("A double is not a duck trigger", "[double][modern]")
{
	// lead のグループを合図に pad を下げる。lead を複製しても、pad の下がる時刻と量は変わらない
	const auto make = [](const std::string& leadExtra)
	{
		return std::string(
			"#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
			"#duck target=pad by=lead depth=-12 attack=3 release=140\n"
			"#track lead chip=synth voice=pluck group=lead" + leadExtra + "\nO4 L4 C R E R G R C R\n"
			"#track pad chip=synth voice=pad group=pad\nO3 L1 'CEG' 'ACE'\n");
	};
	const auto base = renderText(make(""));
	const auto doubled = renderText(make(" double=40,0,-20,50"));
	REQUIRE(sameBits(stemNamed(base, "pad").samples, stemNamed(doubled, "pad").samples));
	CHECK_FALSE(sameBits(stemNamed(base, "lead").samples, stemNamed(doubled, "lead").samples));
}

TEST_CASE("A sampler track can be doubled too", "[double][modern]")
{
	const std::string text = oneTrack("chip=sampler voice=0", "O4 L4 C E G R");
	const auto base = renderText(text, testSoundFont());
	const auto doubled = renderText(oneTrack("chip=sampler voice=0 double=15,10,-6,-50", "O4 L4 C E G R"), testSoundFont());
	CHECK_FALSE(sameBits(base.mix.samples, doubled.mix.samples));
	CHECK(peakOfStereo(doubled.mix) > 0.01);
}

TEST_CASE("The example song double_lead lints clean, streams the same bits and renders the recorded PCM", "[double][modern][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/double_lead.mml", std::ios::binary);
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
	std::cout << "example double_lead " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash("double_lead");
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);
}

TEST_CASE("The channel limit points at the last double= when a plain track tips it over", "[double][lint][modern]")
{
	std::string text = "#tempo 120\n";
	for (int i = 0; i < 8; ++i)
	{
		text += "#track s" + std::to_string(i) + " chip=synth voice=pluck group=g double=10\nO4 C\n";
	}
	text += "#track plain chip=synth voice=pluck group=g\nO4 C\n";
	const auto errors = MmlValidator::validateSong(text).texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 1);
	CHECK(errors[0].find("16 行目 ") == 0);   // s7 の double=。複製が 16 チャンネルを使い切っている
	CHECK(errors[0].find("17 本") != std::string::npos);
}

TEST_CASE("API: numbers outside the range of double= and humanize are rejected", "[double][modern]")
{
	const auto make = []()
	{
		ModernSong::TrackSpec spec;
		spec.name = "lead";
		spec.chip = ModernSong::ChipKind::Synth;
		spec.voice = 0;
		spec.mml = "O4 C";
		return spec;
	};
	const auto renders = [](const ModernSong::TrackSpec& spec)
	{
		ModernSong song;
		song.addTrack(spec);
		return song.render().mix.frames() > 0;
	};
	CHECK(renders(make()));
	{
		auto spec = make();
		spec.doubling.enabled = true;
		CHECK(renders(spec));
		spec.doubling.delayMs = std::nanf("");
		CHECK_THROWS_AS(renders(spec), std::invalid_argument);
		spec.doubling.delayMs = 12.0f;
		spec.doubling.gainDb = 40.0f;
		CHECK_THROWS_AS(renders(spec), std::invalid_argument);
	}
	{
		auto spec = make();
		spec.humanize.biasMs = 1000.0f;
		CHECK_THROWS_AS(renders(spec), std::invalid_argument);
		spec.humanize.biasMs = 0.0f;
		spec.humanize.timeMs = -1.0f;
		CHECK_THROWS_AS(renders(spec), std::invalid_argument);
	}
}

TEST_CASE("A second double= on a track line starts from the defaults again", "[double][modern]")
{
	const auto read = SongText::parse("#track a chip=synth double=20,-30,-12,-90,200 double=on\nO4 C\n");
	REQUIRE(read.errors.empty());
	const DoubleSpec& spec = read.tracks[0].doubling;
	CHECK(spec.delayMs == 12.0f);
	CHECK(spec.lowCutHz == 0.0f);
}
