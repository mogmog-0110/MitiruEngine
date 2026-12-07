/// @file TestModernHuman.cpp
/// @brief 発音のタイミングとベロシティの揺れ (#humanize、humanize=) の検査
/// @details 揺らす関数 (humanizeEvents) を直接調べる検査と、曲として描いて調べる検査に分ける。
///          揺れが指定の範囲に入ること、決定的なこと、ストリーミングが一括とビットまで同じなこと、
///          書かない曲が今までと同じ PCM なこと、MML の検査が行と列つきで誤りを報告すること。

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

/// @brief 8 分音符 (24 tick) ごとの音。音は 23 tick 鳴らして切る
std::vector<SeqEvent> melody(int notes, int channel = 0, std::uint32_t track = 0)
{
	std::vector<SeqEvent> events;
	for (int i = 0; i < notes; ++i)
	{
		SeqEvent on;
		on.tick = static_cast<std::int64_t>(i) * 24;
		on.track = track;
		on.order = static_cast<std::uint32_t>(events.size());
		on.type = SeqEventType::NoteOn;
		on.channel = channel;
		on.a = 48 + (i * 5) % 24;
		on.b = 12;
		events.push_back(on);
		SeqEvent off = on;
		off.tick = on.tick + 23;
		off.order = static_cast<std::uint32_t>(events.size());
		off.type = SeqEventType::NoteOff;
		off.a = 0;
		off.b = 0;
		events.push_back(off);
	}
	return events;
}

std::vector<std::uint64_t> positionsFor(std::int64_t lastTick, int bpm = 120)
{
	return tickPositions({}, bpm, RATE, lastTick);
}

/// @brief 出力のイベントの、サンプル位置
std::int64_t timeOf(const SeqEvent& ev, const std::vector<std::uint64_t>& positions)
{
	return static_cast<std::int64_t>(positions[static_cast<std::size_t>(ev.tick)]) + ev.sampleOffset;
}

std::vector<SeqEvent> only(const std::vector<SeqEvent>& events, SeqEventType type)
{
	std::vector<SeqEvent> out;
	for (const SeqEvent& ev : events)
	{
		if (ev.type == type)
		{
			out.push_back(ev);
		}
	}
	return out;
}

bool sameEvents(const std::vector<SeqEvent>& a, const std::vector<SeqEvent>& b)
{
	if (a.size() != b.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		if (a[i].tick != b[i].tick || a[i].sampleOffset != b[i].sampleOffset || a[i].order != b[i].order || a[i].c != b[i].c
			|| a[i].type != b[i].type || a[i].a != b[i].a || a[i].channel != b[i].channel)
		{
			return false;
		}
	}
	return true;
}

HumanizeParams params(float timeMs, float velPercent, float biasMs = 0.0f, std::uint32_t seed = 0)
{
	HumanizeParams p;
	p.timeMs = timeMs;
	p.velPercent = velPercent;
	p.biasMs = biasMs;
	p.seed = seed;
	return p;
}

} // namespace

TEST_CASE("humanizeEvents moves every note inside the requested range and keeps its length", "[human][modern]")
{
	constexpr int NOTES = 400;
	const auto events = melody(NOTES);
	const std::int64_t lastTick = events.back().tick;
	const auto positions = positionsFor(lastTick);
	const HumanizeWindow window{-1, lastTick};

	const auto out = humanizeEvents(events, params(6.0f, 0.0f), positions, RATE, 0, window);
	REQUIRE(out.size() == events.size());
	const auto ons = only(out, SeqEventType::NoteOn);
	const auto offs = only(out, SeqEventType::NoteOff);
	REQUIRE(ons.size() == static_cast<std::size_t>(NOTES));
	REQUIRE(offs.size() == static_cast<std::size_t>(NOTES));

	const std::int64_t limit = 265;   // 6 ms = 264.6 サンプル
	std::int64_t sum = 0;
	std::int64_t lowest = 1 << 30;
	std::int64_t highest = -(1 << 30);
	for (int i = 0; i < NOTES; ++i)
	{
		const auto index = static_cast<std::size_t>(i);
		const std::int64_t nominal = static_cast<std::int64_t>(positions[static_cast<std::size_t>(i) * 24]);
		const std::int64_t shift = timeOf(ons[index], positions) - nominal;
		CAPTURE(i, shift);
		REQUIRE(std::llabs(shift) <= limit);
		if (i == 0)
		{
			REQUIRE(shift >= 0);   // tick 0 の音は、曲の頭より前に出ない
		}
		else
		{
			sum += shift;
			lowest = std::min(lowest, shift);
			highest = std::max(highest, shift);
		}
		// 音を切る時刻も同じだけ動き、鳴らす長さが変わらない
		const std::int64_t length = timeOf(offs[index], positions) - timeOf(ons[index], positions);
		REQUIRE(length == static_cast<std::int64_t>(positions[static_cast<std::size_t>(i) * 24 + 23]) - nominal);
		REQUIRE(ons[index].sampleOffset >= 0);
	}
	// 揺れは片寄らず、幅の大半を使う
	CHECK(std::llabs(sum / (NOTES - 1)) < 40);
	CHECK(lowest < -200);
	CHECK(highest > 200);
}

TEST_CASE("humanizeEvents is a pure function of the seed, the track, the tick and the key", "[human][modern]")
{
	const auto events = melody(64);
	const auto positions = positionsFor(events.back().tick);
	const HumanizeWindow window{-1, events.back().tick};
	const auto first = humanizeEvents(events, params(8.0f, 15.0f, 0.0f, 3), positions, RATE, 2, window);
	const auto second = humanizeEvents(events, params(8.0f, 15.0f, 0.0f, 3), positions, RATE, 2, window);
	CHECK(sameEvents(first, second));
	CHECK_FALSE(sameEvents(first, humanizeEvents(events, params(8.0f, 15.0f, 0.0f, 4), positions, RATE, 2, window)));
	CHECK_FALSE(sameEvents(first, humanizeEvents(events, params(8.0f, 15.0f, 0.0f, 3), positions, RATE, 3, window)));
}

TEST_CASE("humanizeEvents returns the events unchanged when nothing is requested", "[human][modern]")
{
	const auto events = melody(16);
	const auto positions = positionsFor(events.back().tick);
	const auto out = humanizeEvents(events, params(0.0f, 0.0f), positions, RATE, 0, HumanizeWindow{-1, events.back().tick});
	CHECK(sameEvents(out, events));
}

TEST_CASE("humanizeEvents keeps the order of the events of a channel", "[human][modern]")
{
	// 揺れが大きく、音の間 (1 tick = 459 サンプル) より広い
	const auto events = melody(300);
	const auto positions = positionsFor(events.back().tick);
	const auto out = humanizeEvents(events, params(40.0f, 0.0f), positions, RATE, 0, HumanizeWindow{-1, events.back().tick});
	bool expectOn = true;
	std::int64_t previous = -1;
	std::uint32_t previousOrder = 0;
	for (const SeqEvent& ev : out)
	{
		REQUIRE(ev.type == (expectOn ? SeqEventType::NoteOn : SeqEventType::NoteOff));   // 順序が入れ替わっていない
		const std::int64_t time = timeOf(ev, positions);
		REQUIRE(time >= previous);
		REQUIRE((previous < 0 || ev.order > previousOrder));
		previous = time;
		previousOrder = ev.order;
		expectOn = !expectOn;
	}
}

TEST_CASE("humanizeEvents gives a chord one offset and moves the setup events with the note", "[human][modern]")
{
	std::vector<SeqEvent> events;
	const auto add = [&events](std::int64_t tick, SeqEventType type, int a, int b)
	{
		SeqEvent ev;
		ev.tick = tick;
		ev.order = static_cast<std::uint32_t>(events.size());
		ev.type = type;
		ev.channel = 0;
		ev.a = a;
		ev.b = b;
		events.push_back(ev);
	};
	for (int i = 0; i < 40; ++i)
	{
		const std::int64_t tick = 10 + i * 24;
		add(tick, SeqEventType::Volume, 3 + i % 10, 0);   // 音の前の音量の変更
		add(tick, SeqEventType::NoteOn, 60, 12);
		add(tick, SeqEventType::NoteOn, 64, 12);
		add(tick, SeqEventType::NoteOn, 67, 12);
		add(tick + 20, SeqEventType::NoteOff, 0, 0);
	}
	const auto positions = positionsFor(events.back().tick);
	const auto out = humanizeEvents(events, params(10.0f, 0.0f), positions, RATE, 0, HumanizeWindow{-1, events.back().tick});
	const auto volumes = only(out, SeqEventType::Volume);
	const auto ons = only(out, SeqEventType::NoteOn);
	REQUIRE(volumes.size() == 40);
	REQUIRE(ons.size() == 120);
	bool moved = false;
	for (std::size_t i = 0; i < volumes.size(); ++i)
	{
		const std::int64_t volumeTime = timeOf(volumes[i], positions);
		for (std::size_t k = 0; k < 3; ++k)
		{
			REQUIRE(timeOf(ons[i * 3 + k], positions) == volumeTime);   // 和音の 3 音と、音量の変更が同じ時刻
		}
		moved = moved || volumeTime != static_cast<std::int64_t>(positions[static_cast<std::size_t>(10 + static_cast<int>(i) * 24)]);
	}
	CHECK(moved);
}

TEST_CASE("humanizeEvents never moves an event before tick 0, across the loop point or past the last tick", "[human][modern]")
{
	const auto events = melody(40);
	const std::int64_t lastTick = events.back().tick;
	const auto positions = positionsFor(lastTick);
	const std::int64_t endTime = static_cast<std::int64_t>(positions.back());

	SECTION("tick 0 is not moved earlier")
	{
		const auto out = humanizeEvents(events, params(0.0f, 0.0f, -50.0f), positions, RATE, 0, HumanizeWindow{-1, lastTick});
		const auto ons = only(out, SeqEventType::NoteOn);
		CHECK(ons.front().tick == 0);
		CHECK(ons.front().sampleOffset == 0);
		// 2 つ目以降は 50 ms (2205 サンプル) だけ先に出る
		const std::int64_t shift = timeOf(ons[10], positions) - static_cast<std::int64_t>(positions[240]);
		CHECK(shift == -2205);
	}
	SECTION("a loop point is not crossed in either direction")
	{
		const std::int64_t loopTick = 240;
		const HumanizeWindow window{loopTick, lastTick};
		const std::int64_t loopTime = static_cast<std::int64_t>(positions[static_cast<std::size_t>(loopTick)]);
		for (const float bias : {60.0f, -60.0f})
		{
			CAPTURE(bias);
			const auto out = humanizeEvents(events, params(12.0f, 0.0f, bias), positions, RATE, 0, window);
			std::size_t before = 0;
			for (const SeqEvent& ev : out)
			{
				before += (timeOf(ev, positions) < loopTime) ? 1u : 0u;
			}
			// 入力で loopTick より前にあるイベントの数だけが、ループ点より前に残る (tick 240 の音は後ろ側)
			std::size_t expectedBefore = 0;
			for (const SeqEvent& ev : events)
			{
				expectedBefore += (ev.tick < loopTick) ? 1u : 0u;
			}
			CHECK(before == expectedBefore);
		}
	}
	SECTION("the last tick is not passed")
	{
		const auto out = humanizeEvents(events, params(30.0f, 0.0f, 80.0f), positions, RATE, 0, HumanizeWindow{-1, lastTick});
		REQUIRE(out.size() == events.size());
		for (const SeqEvent& ev : out)
		{
			CHECK(ev.tick <= lastTick);
			CHECK(timeOf(ev, positions) < endTime);
		}
	}
}

TEST_CASE("humanizeEvents does not move Tempo, LoopPoint or End events", "[human][modern]")
{
	auto events = melody(8);
	SeqEvent tempo;
	tempo.tick = 48;
	tempo.order = static_cast<std::uint32_t>(events.size());
	tempo.type = SeqEventType::Tempo;
	tempo.a = 90;
	events.push_back(tempo);
	SeqEvent loop = tempo;
	loop.tick = 96;
	loop.order += 1;
	loop.type = SeqEventType::LoopPoint;
	events.push_back(loop);
	const auto positions = tickPositions({tempo}, 120, RATE, 200);
	const auto out = humanizeEvents(events, params(10.0f, 0.0f, 30.0f), positions, RATE, 0, HumanizeWindow{96, 200});
	const auto tempos = only(out, SeqEventType::Tempo);
	const auto loops = only(out, SeqEventType::LoopPoint);
	REQUIRE(tempos.size() == 1);
	REQUIRE(loops.size() == 1);
	CHECK(tempos[0].tick == 48);
	CHECK(tempos[0].sampleOffset == 0);
	CHECK(loops[0].tick == 96);
	CHECK(loops[0].sampleOffset == 0);
}

TEST_CASE("humanizeEvents varies the gain inside the requested range", "[human][modern]")
{
	const auto events = melody(300);
	const auto positions = positionsFor(events.back().tick);
	const HumanizeWindow window{-1, events.back().tick};

	const auto out = humanizeEvents(events, params(0.0f, 20.0f), positions, RATE, 1, window);
	int lowest = 1 << 30;
	int highest = 0;
	for (const SeqEvent& ev : only(out, SeqEventType::NoteOn))
	{
		REQUIRE(ev.c >= 800);
		REQUIRE(ev.c <= 1200);
		lowest = std::min(lowest, ev.c);
		highest = std::max(highest, ev.c);
	}
	CHECK(lowest < 850);
	CHECK(highest > 1150);
	// 時刻は動かさない
	for (const SeqEvent& ev : out)
	{
		REQUIRE(ev.sampleOffset == 0);
	}
	CHECK(sameEvents(out, humanizeEvents(events, params(0.0f, 20.0f), positions, RATE, 1, window)));

	// 音量の倍率だけ指定したとき
	HumanizeParams scaled;
	scaled.gainScale = 0.5f;
	for (const SeqEvent& ev : only(humanizeEvents(events, scaled, positions, RATE, 1, window), SeqEventType::NoteOn))
	{
		REQUIRE(ev.c == 500);
	}
	// 揺れを指定しないとき、ゲインは 1 倍のまま (c は 0)
	for (const SeqEvent& ev : only(humanizeEvents(events, params(5.0f, 0.0f), positions, RATE, 1, window), SeqEventType::NoteOn))
	{
		REQUIRE(ev.c == 0);
	}
}

namespace
{

std::shared_ptr<const Sf2File> testSoundFont()
{
	const auto bytes = buildSyntheticSf2();
	auto sf = std::make_shared<Sf2File>();
	REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
	return sf;
}

/// @brief テンポの変化、ループ ($ と #loop 2)、スウィング、ダッキング、送り、複数のチップを含む短い曲に、揺れの指定を足す
std::string humanSong(const std::string& directives, const std::string& trackExtra = "")
{
	return std::string(
		"#tempo 140\n"
		"#loop 2\n"
		"#swing 0.56 grid=8\n"
		"#limiter ceiling=-9 release=60\n"
		"#master gain=7 width=1.3\n"
		"#tail 0.35\n"
		"#duck target=bass by=kick depth=-9 attack=3 release=140\n"
		"#duck target=pad,retro by=drums mode=signal threshold=-30 ratio=6 lowpass=200 attack=2 release=120\n"
		"#group kick gain=2\n"
		"#group bass gain=-1\n"
		"#group pad gain=-4\n")
		+ directives
		+ "#track kick chip=drums drum=kick group=kick" + trackExtra + " send=reverb:10\n"
		  "O4 L4 [CCCC]2\n"
		  "#track hat chip=drums drum=hat group=drums" + trackExtra + "\n"
		  "O4 L8 [RC]8\n"
		  "#track bass chip=synth voice=saw-bass group=bass" + trackExtra + " send=reverb:35,delay:12\n"
		  "O2 L8 [C C >C< C]2 $ T170 [A- A- >A-< A-]2\n"
		  "#track pad chip=synth voice=supersaw group=pad" + trackExtra + "\n"
		  "O4 'CEG'1 'ACE'1\n"
		  "#track lead chip=opm voice=lead pan=left group=retro\n"
		  "O5 L8 E G A B >C4 <B A G E4 R4\n"
		  "#track beep chip=sn76489 pan=right group=retro\n"
		  "O4 L16 [C E G >C< G E]4\n";
}

ModernSong::Result renderText(const std::string& text, std::shared_ptr<const Sf2File> soundFont = nullptr)
{
	auto parsed = ModernSongScript::parse(text, std::move(soundFont));
	REQUIRE(parsed.errors.empty());
	return parsed.song.render();
}

} // namespace

TEST_CASE("A song without humanize and a song that asks for no humanize render the same PCM", "[human][modern]")
{
	const auto base = renderText(humanSong(""));
	REQUIRE(base.mix.frames() > 100000);
	for (const std::string& directives : {std::string("#humanize time=0 vel=0\n"), std::string("#humanize off\n"),
			 std::string("#humanize time=0 vel=0 seed=9\n")})
	{
		CAPTURE(directives);
		REQUIRE(sameBits(renderText(humanSong(directives)).mix.samples, base.mix.samples));
	}
	// humanize=off は、曲全体の揺れをトラックに掛けない
	REQUIRE(sameBits(renderText(humanSong("#humanize time=9 vel=20\n", " humanize=off")).mix.samples, base.mix.samples));
	REQUIRE(sameBits(renderText(humanSong("", " humanize=time:0,vel:0,bias:0")).mix.samples, base.mix.samples));
}

TEST_CASE("A humanized song renders a different, repeatable PCM", "[human][modern]")
{
	const auto base = renderText(humanSong(""));
	const auto human = renderText(humanSong("#humanize time=8 vel=20 seed=5\n"));
	const auto again = renderText(humanSong("#humanize time=8 vel=20 seed=5\n"));
	const auto otherSeed = renderText(humanSong("#humanize time=8 vel=20 seed=6\n"));
	REQUIRE(human.mix.frames() > 100000);
	CHECK_FALSE(sameBits(human.mix.samples, base.mix.samples));
	CHECK(sameBits(human.mix.samples, again.mix.samples));
	CHECK_FALSE(sameBits(human.mix.samples, otherSeed.mix.samples));
	// 長さは、1 周の最後の tick を越えないので、ほとんど変わらない
	CHECK(std::llabs(static_cast<std::int64_t>(human.mix.frames()) - static_cast<std::int64_t>(base.mix.frames())) < 2000);
	// チップ音源だけのグループは、揺れの影響を受けない
	for (std::size_t i = 0; i < human.stems.size(); ++i)
	{
		if (human.stems[i].name == "retro")
		{
			REQUIRE(base.stems[i].name == "retro");
			CHECK(peakOfStereo(human.stems[i].audio) > 0.0);
		}
	}
}

TEST_CASE("The streaming of a humanized song equals the batch render for any chunk size", "[human][stream][modern]")
{
	struct Variant
	{
		const char* name;
		std::string directives;
		std::string trackExtra;
	};
	const std::vector<Variant> variants = {
		{"global", "#humanize time=9 vel=20 seed=5\n", ""},
		{"per track", "", " humanize=time:12,vel:25,bias:6"},
		{"bias only", "", " humanize=bias:20"},
		{"32 kHz", "#humanize time=9 vel=20 seed=2\n#rate 32000\n", ""},
	};
	for (const auto& variant : variants)
	{
		CAPTURE(variant.name);
		auto parsed = ModernSongScript::parse(humanSong(variant.directives, variant.trackExtra));
		REQUIRE(parsed.errors.empty());
		const ModernSong::Result batch = parsed.song.render();
		REQUIRE(batch.mix.frames() > 100000);
		REQUIRE(batch.limiterReductionDb < -0.5f);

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
	}
}

namespace
{

/// @brief 1 トラックの短い曲。揺れの指定は引数で足す
std::string oneTrack(const std::string& track, const std::string& mml, const std::string& directives = "")
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.2\n" + directives + "#track t " + track + " group=g\n" + mml + "\n";
}

/// @brief 音の頭のサンプル位置
std::size_t onsetOf(const ModernSong::Result& result)
{
	return firstAbove(result.mix.samples, 1.0e-5) / 2;
}

} // namespace

TEST_CASE("bias moves the onset of a synth, a drum and a sampler note by that many milliseconds", "[human][modern]")
{
	struct Source
	{
		const char* name;
		std::string track;
		std::string mml;
	};
	const std::vector<Source> sources = {
		{"synth", "chip=synth voice=square-lead", "O4 L4 C R R R"},
		{"drums", "chip=drums drum=kick", "O4 L4 C R R R"},
		{"sampler", "chip=sampler voice=0", "O4 L4 C R R R"},
	};
	for (const auto& source : sources)
	{
		CAPTURE(source.name);
		const auto base = renderText(oneTrack(source.track, source.mml), testSoundFont());
		const std::size_t baseOnset = onsetOf(base);
		REQUIRE(baseOnset < 400);
		for (const int ms : {5, 25, 70})
		{
			CAPTURE(ms);
			const auto shifted = renderText(oneTrack(source.track + " humanize=bias:" + std::to_string(ms), source.mml), testSoundFont());
			const std::int64_t expected = std::llround(static_cast<double>(ms) * 44.1);
			const std::int64_t got = static_cast<std::int64_t>(onsetOf(shifted)) - static_cast<std::int64_t>(baseOnset);
			CHECK(std::llabs(got - expected) <= 1);
		}
	}
}

TEST_CASE("The onsets of a humanized drum track stay inside the requested range", "[human][modern]")
{
	// リムショットは短く、拍と拍の間に無音になる。120 BPM の 4 分音符 (22050 サンプル) を 16 回
	const std::string track = "chip=drums drum=rim";
	const std::string mml = "O4 L4 [C]16";
	const auto base = renderText(oneTrack(track, mml));
	const auto human = renderText(oneTrack(track, mml, "#humanize time=6 seed=2\n"));
	const auto onsets = [](const ModernSong::Result& result)
	{
		std::vector<std::int64_t> found;
		std::size_t quiet = 4000;
		for (std::size_t i = 0; i < result.mix.frames(); ++i)
		{
			const float level = std::max(std::fabs(result.mix.samples[i * 2]), std::fabs(result.mix.samples[i * 2 + 1]));
			if (level > 1.0e-5f)
			{
				if (quiet >= 4000)
				{
					found.push_back(static_cast<std::int64_t>(i));
				}
				quiet = 0;
			}
			else
			{
				++quiet;
			}
		}
		return found;
	};
	const auto baseOnsets = onsets(base);
	const auto humanOnsets = onsets(human);
	REQUIRE(baseOnsets.size() == 16);
	REQUIRE(humanOnsets.size() == 16);
	std::int64_t lowest = 1 << 30;
	std::int64_t highest = -(1 << 30);
	for (std::size_t i = 0; i < 16; ++i)
	{
		const std::int64_t shift = humanOnsets[i] - baseOnsets[i];
		CAPTURE(i, shift);
		CHECK(std::llabs(shift) <= 266);   // 6 ms = 264.6 サンプル。検出に 1 サンプルの余裕
		if (i > 0)
		{
			lowest = std::min(lowest, shift);
			highest = std::max(highest, shift);
		}
	}
	CHECK(highest - lowest > 150);   // 全部が同じだけずれているのではない
}

TEST_CASE("Velocity humanize changes the loudness of repeated notes inside the range", "[human][modern]")
{
	// 同じ音を 16 回。ベースの音量 (V12) からの比が、±20% (1 ± 0.2) に入る
	const std::string track = "chip=synth voice=square-lead";
	const std::string mml = "O4 L8 [C R]16";
	const auto base = renderText(oneTrack(track, mml));
	const auto human = renderText(oneTrack(track, mml, "#humanize vel=20 seed=1\n"));
	REQUIRE(base.mix.frames() == human.mix.frames());
	const std::size_t step = 22050 / 2;   // 8 分音符
	double lowest = 10.0;
	double highest = 0.0;
	for (std::size_t i = 0; i < 16; ++i)
	{
		const std::size_t from = i * step * 2 + 4000;   // 音の途中 (アタックのあと)。L8 の音と休符で 2 つぶん
		const double a = peakOf(std::vector<float>(base.mix.samples.begin() + static_cast<std::ptrdiff_t>(from * 2),
			base.mix.samples.begin() + static_cast<std::ptrdiff_t>((from + 3000) * 2)));
		const double b = peakOf(std::vector<float>(human.mix.samples.begin() + static_cast<std::ptrdiff_t>(from * 2),
			human.mix.samples.begin() + static_cast<std::ptrdiff_t>((from + 3000) * 2)));
		REQUIRE(a > 0.01);
		const double ratio = b / a;
		CAPTURE(i, ratio);
		CHECK(ratio >= 0.8 - 0.02);
		CHECK(ratio <= 1.2 + 0.02);
		lowest = std::min(lowest, ratio);
		highest = std::max(highest, ratio);
	}
	CHECK(highest - lowest > 0.1);
}

TEST_CASE("Humanize keeps the length of a looped song and shifts every pass by the same amount", "[human][loop][modern]")
{
	// 120 BPM の 1 小節は 88200 フレーム。キックは 1 拍目のあと 3 拍休む (末尾の休符つき)
	const std::string head = "#tempo 120\n#limiter off\n#dither off\n#tail 0\n#loop 2\n";
	const std::string pad = "#track pad chip=synth voice=pad group=ga\nO3 C1\n";
	const auto make = [&](const std::string& kickExtra)
	{
		return head + pad + "#track kick chip=drums drum=rim group=gb" + kickExtra + "\nO4 C4 R4 R4 R4\n";
	};
	const auto base = renderText(make(""));
	const auto shifted = renderText(make(" humanize=bias:30"));
	REQUIRE(base.mix.frames() == 2 * 88200);
	CHECK(shifted.mix.frames() == base.mix.frames());

	const auto onsets = [](const StereoBuffer& audio)
	{
		std::vector<std::int64_t> found;
		std::size_t quiet = 4000;
		for (std::size_t i = 0; i < audio.frames(); ++i)
		{
			const float level = std::max(std::fabs(audio.samples[i * 2]), std::fabs(audio.samples[i * 2 + 1]));
			if (level > 1.0e-4f)
			{
				if (quiet >= 4000)
				{
					found.push_back(static_cast<std::int64_t>(i));
				}
				quiet = 0;
			}
			else
			{
				++quiet;
			}
		}
		return found;
	};
	const auto stem = [](const ModernSong::Result& result)
	{
		for (const auto& s : result.stems)
		{
			if (s.name == "gb")
			{
				return s.audio;
			}
		}
		return StereoBuffer{};
	};
	const auto before = onsets(stem(base));
	const auto after = onsets(stem(shifted));
	REQUIRE(before.size() == 2);
	REQUIRE(after.size() == 2);
	for (std::size_t i = 0; i < 2; ++i)
	{
		CHECK(std::llabs(after[i] - before[i] - 1323) <= 1);   // 30 ms = 1323 フレーム
	}
	CHECK(after[1] - after[0] == before[1] - before[0]);

	// ループ点より前の音は、曲の頭に戻る 2 周目に入り込まない。2 周目はループ点から始まる
	const auto withLoopPoint = renderText(head + pad + "#track kick chip=drums drum=rim group=gb humanize=bias:80\nO4 C4 R4 $ C4 R4 R4\n");
	const auto looped = onsets(stem(withLoopPoint));
	CHECK(looped.size() == 3);   // 1 周目の 1 拍目と 3 拍目、2 周目の 3 拍目
}

TEST_CASE("humanize= and #humanize report mistakes with a line and a column", "[human][lint][modern]")
{
	SECTION("a track line")
	{
		const std::string text = "#track a chip=synth humanize=time:500,vel:x,bias:5,shake:1\nO4 C\n";
		const auto problems = SongText::parse(text).problems;
		REQUIRE(problems.size() == 3);
		for (const SongProblem& problem : problems)
		{
			CHECK(problem.line == 1);
			CHECK(problem.column == 21);   // humanize= の語の頭
		}
		CHECK(problems[0].message.find("time") != std::string::npos);
		CHECK(problems[1].message.find("vel") != std::string::npos);
		CHECK(problems[2].message.find("shake") != std::string::npos);
	}
	SECTION("the values are read")
	{
		const auto read = SongText::parse("#track a chip=synth humanize=time:6,vel:10,bias:-15\nO4 C\n#track b chip=drums humanize=off\nO4 C\n");
		REQUIRE(read.errors.empty());
		REQUIRE(read.tracks.size() == 2);
		CHECK(read.tracks[0].humanize.timeMs.value() == 6.0f);
		CHECK(read.tracks[0].humanize.velPercent.value() == 10.0f);
		CHECK(read.tracks[0].humanize.biasMs == -15.0f);
		CHECK_FALSE(read.tracks[0].humanize.off);
		CHECK(read.tracks[1].humanize.off);
	}
	SECTION("a directive and a chip track, through SongLint")
	{
		const std::string text =
			"#tempo 120\n"
			"  #humanize time=abc vel=10 speed=3\n"
			"#track a chip=opm humanize=time:4\n"
			"O4 C\n"
			"#track b chip=synth humanize=time:4\n"
			"O4 C\n";
		const SongValidation lint = MmlValidator::validateSong(text);
		std::vector<std::string> errors = lint.texts(DiagnosticSeverity::Error);
		REQUIRE(errors.size() == 2);
		CHECK(errors[0].find("2 行目 13 列:") == 0);   // time=abc の頭
		CHECK(errors[0].find("time") != std::string::npos);
		CHECK(errors[1].find("2 行目 29 列:") == 0);   // speed=3 の頭
		const std::vector<std::string> warnings = lint.texts(DiagnosticSeverity::Warning);
		REQUIRE(warnings.size() == 1);
		CHECK(warnings[0].find("3 行目 19 列:") == 0);   // chip=opm のトラックの humanize=
		CHECK(warnings[0].find("humanize") != std::string::npos);
	}
	SECTION("ModernSongScript reports the same mistakes by line")
	{
		const auto parsed = ModernSongScript::parse("#humanize time=500\n#track a chip=synth\nO4 C\n");
		REQUIRE(parsed.errors.size() == 1);
		CHECK(parsed.errors[0].find("1 行目") == 0);
	}
}

TEST_CASE("Chip tracks are not humanized", "[human][modern]")
{
	const std::string text =
		"#tempo 120\n#limiter off\n#dither off\n#tail 0.1\n#track a chip=opm voice=lead group=g%s\nO4 L4 C E G R\n";
	const auto make = [&text](const std::string& extra)
	{
		std::string out = text;
		out.replace(out.find("%s"), 2, extra);
		return out;
	};
	const auto base = renderText(make(""));
	const auto bias = renderText(make(" humanize=time:20,vel:50,bias:40"));
	CHECK(sameBits(base.mix.samples, bias.mix.samples));
	const auto global = ModernSongScript::parse("#humanize time=20 vel=50\n" + make(""));
	REQUIRE(global.errors.empty());
	CHECK(sameBits(global.song.render().mix.samples, base.mix.samples));
}

TEST_CASE("The example song humanize_groove lints clean, streams the same bits and renders the recorded PCM", "[human][modern][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/humanize_groove.mml", std::ios::binary);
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
	CHECK(hash == hashPcm16(parsed.song.render().toPcm16(true)));
	std::cout << "example humanize_groove " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash("humanize_groove");
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);

	// 揺れの指定を消すと別の音になる (揺れが音に入っている)
	std::string plain = text;
	for (const char* key : {"humanize=off", "humanize=time:3,vel:8", "humanize=bias:12", "humanize=time:8,vel:15,bias:-8", "#humanize time=5 vel=12 seed=7"})
	{
		const std::size_t at = plain.find(key);
		REQUIRE(at != std::string::npos);
		plain.erase(at, std::string(key).size());
	}
	auto plainParsed = ModernSongScript::parse(plain);
	REQUIRE(plainParsed.ok());
	CHECK_FALSE(sameBits(plainParsed.song.render().mix.samples, first.mix.samples));
}

TEST_CASE("#humanize reads a seed as an integer", "[human][modern]")
{
	for (const std::uint32_t seed : {0u, 16777217u, 4294967295u})
	{
		const auto parsed = ModernSongScript::parse("#humanize time=5 seed=" + std::to_string(seed) + "\n#track a chip=synth\nO4 C\n");
		REQUIRE(parsed.errors.empty());
		CHECK(parsed.song.options().humanize.seed == seed);
	}
	for (const char* bad : {"4294967296", "-1", "1.5", "x"})
	{
		CAPTURE(bad);
		const auto parsed = ModernSongScript::parse(std::string("#humanize seed=") + bad + "\n#track a chip=synth\nO4 C\n");
		CHECK(parsed.errors.size() == 1);
	}
}
