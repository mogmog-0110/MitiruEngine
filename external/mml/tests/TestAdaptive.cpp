/// @file TestAdaptive.cpp
/// @brief 適応型音楽の検査: 終わらないループ、区間の遷移、拍の通知、層の切り替え、クロスフェード

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#endif

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr std::uint64_t BAR = 88200;   // 120 BPM、4/4 拍子、44.1 kHz の 1 小節 (フレーム)
constexpr std::uint64_t BEAT = 22050;

ModernSongScript::ParseResult parseOk(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	for (const auto& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	return parsed;
}

/// @brief テンポの変化、$ のループ点、スウィング、humanize、両方のダッキング、送り、グループの処理、複数のチップを含む曲
std::string coverageSong(const std::string& loopLine)
{
	return std::string(
		"#tempo 140\n")
		+ loopLine + "\n"
		"#swing 0.56 grid=8\n"
		"#limiter ceiling=-9 release=60\n"
		"#master gain=7 width=1.3\n"
		"#reverb type=hall wet=0.3\n"
		"#humanize time=5 vel=10 seed=3\n"
		"#tail 0.35\n"
		"#duck target=bass by=kick depth=-9 attack=3 release=140\n"
		"#duck target=pad,retro by=drums mode=signal threshold=-30 ratio=6 lowpass=200 attack=2 release=120\n"
		"#group kick gain=2\n"
		"#group bass gain=-1 drive=3\n"
		"#group pad gain=-4\n"
		"#track kick chip=drums drum=kick group=kick\n"
		"O4 L4 [CCCC]2\n"
		"#track hat chip=drums drum=hat group=drums\n"
		"O4 L8 [RC]8\n"
		"#track bass chip=synth voice=saw-bass group=bass send=reverb:20\n"
		"O2 L8 [C C >C< C]2 $ T170 [A- A- >A-< A-]2\n"
		"#track pad chip=synth voice=supersaw group=pad\n"
		"O4 'CEG'1 'ACE'1\n"
		"#track lead chip=opm voice=lead pan=left group=retro\n"
		"O5 L8 E G A B >C4 <B A G E4 R4\n"
		"#track beep chip=sn76489 pan=right group=retro\n"
		"O4 L16 [C E G >C< G E]4\n";
}

template <class Stream>
std::vector<float> readPlanned(Stream& stream, std::size_t frames, const ChunkPlan& plan)
{
	std::vector<float> all;
	all.reserve(frames * 2);
	std::vector<float> buffer;
	std::size_t left = frames;
	for (std::size_t call = 0; left > 0; ++call)
	{
		const std::size_t want = std::min(plan(call), left);
		buffer.assign(want * 2, 0.0f);
		const std::size_t got = stream.read(buffer.data(), want);
		REQUIRE(got == want);
		all.insert(all.end(), buffer.begin(), buffer.end());
		left -= got;
	}
	return all;
}

template <class Stream>
std::vector<float> readFrames(Stream& stream, std::size_t frames, std::size_t chunk)
{
	std::vector<float> all;
	all.reserve(frames * 2);
	std::vector<float> buffer(chunk * 2);
	std::size_t left = frames;
	while (left > 0)
	{
		const std::size_t want = std::min(chunk, left);
		const std::size_t got = stream.read(buffer.data(), want);
		REQUIRE(got == want);
		all.insert(all.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(got * 2));
		left -= got;
	}
	return all;
}

/// @brief 音と拍の記録をいっしょに取り出す
struct Run
{
	std::vector<float> audio;
	std::vector<BeatMarker> markers;
};

template <class Stream>
void readBeats(Stream& stream, std::size_t frames, std::size_t chunk, Run& run)
{
	std::vector<float> buffer(chunk * 2);
	std::vector<BeatMarker> markers;
	std::size_t left = frames;
	while (left > 0)
	{
		const std::size_t want = std::min(chunk, left);
		const std::size_t got = stream.readWithBeats(buffer.data(), want, markers);
		REQUIRE(got == want);
		run.audio.insert(run.audio.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(got * 2));
		run.markers.insert(run.markers.end(), markers.begin(), markers.end());
		left -= got;
	}
}

std::vector<std::int16_t> toPcm(const std::vector<float>& audio)
{
	std::vector<std::int16_t> pcm(audio.size());
	for (std::size_t i = 0; i < audio.size(); ++i)
	{
		pcm[i] = StereoBuffer::floatToPcm16(audio[i]);
	}
	return pcm;
}

/// @brief 区間を使う短い曲。a (小節 1〜2)、b (3〜4)、c (5〜6) の 3 区間で、どの区間もドラムとベースの音を持つ
std::string segmentSong(const std::string& segmentLines)
{
	return std::string("#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n") + segmentLines
		+ "#track kick chip=drums drum=kick group=drums\n"
		  "O4 L4 [C]8 R1 R1 [C]8\n"
		  "#track hat chip=drums drum=hat group=drums\n"
		  "O4 R1 R1 [C]8 R1 R1\n"
		  "#track bass chip=synth voice=saw-bass group=bass\n"
		  "O2 L1 C C G G E E\n";
}

/// @brief 区間 a は無音、b だけドラムが鳴る。遷移の時刻をサンプルで測るための曲
std::string onsetSong()
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
		   "#segment a start=1 end=3\n#segment b start=3 end=5\n"
		   "#track kick chip=drums drum=kick group=drums\n"
		   "O4 L4 R1 R1 [C]8\n";
}

} // namespace

// ---------------------------------------------------------------------------------------------
// 終わらないループ
// ---------------------------------------------------------------------------------------------

TEST_CASE("A forever stream is bit-identical to the render of #loop N", "[adaptive][loop]")
{
	auto finite = parseOk(coverageSong("#loop 3"));
	const ModernSong::Result batch = finite.song.render();
	const std::size_t passFrames = batch.mix.frames() - static_cast<std::size_t>(0.35 * 44100.0);
	REQUIRE(passFrames > 3 * 44100);
	const std::size_t compare = passFrames - 4410;   // 最後の周の末尾は、一括の描画だけが尾に入る

	auto forever = parseOk(coverageSong("#loop forever"));
	REQUIRE(forever.song.options().loopCount == LOOP_FOREVER);
	for (const auto& plan : {fixedChunk(512), fixedChunk(1), randomChunks(5, 3000)})
	{
		ModernSongStream stream(forever.song);
		const std::vector<float> got = readPlanned(stream, compare, plan);
		REQUIRE(got.size() == compare * 2);
		REQUIRE(std::memcmp(got.data(), batch.mix.samples.data(), got.size() * sizeof(float)) == 0);
		REQUIRE_FALSE(stream.finished());
	}
}

TEST_CASE("A forever stream keeps going past the finite song and stays periodic", "[adaptive][loop]")
{
	auto parsed = parseOk(coverageSong("#loop forever"));
	ModernSongStream stream(parsed.song);
	const std::vector<float> audio = readFrames(stream, 44100 * 40, 4096);
	REQUIRE(peakOf(audio) > 0.01);
	REQUIRE_FALSE(stream.finished());
	// 20 秒より後ろにも、音が続いている
	REQUIRE(rmsOf(audio, 44100 * 2 * 30, 44100 * 2 * 5) > 1.0e-3);
}

TEST_CASE("MultiChipStream forever equals the render of N loops", "[adaptive][loop][multichip]")
{
	const std::string text =
		"#track chip=opna voice=piano\nT140 O4 L8 V12 E G A B >C4 <B A G E4 R4\n"
		"#track chip=opm voice=lead pan=left\nO4 L8 V11 R4 C E G >C4 <G E C4\n"
		"#track chip=sn76489\nO4 L8 V10 $ G B >D4 <B G4 R4\n"
		"#track chip=nes ch=triangle\nO3 L4 V12 [CGCG]2\n";
	auto first = ChipSong::build(text);
	REQUIRE(first.ok());
	const std::vector<float> batch = first.sequencer->render(4).samples;
	REQUIRE(batch.size() > 44100 * 2);

	auto second = ChipSong::build(text);
	REQUIRE(second.ok());
	for (const int loops : {0, -1})
	{
		CAPTURE(loops);
		MultiChipStream stream(*second.sequencer, loops);
		// 一括の描画は、最後の 1 フレームだけ、残りの入力が無いので、ウィンドウを閉じて出す。そのフレームを除いて比べる
		const std::size_t compare = batch.size() / 2 - 1;
		const std::vector<float> got = readFrames(stream, compare, 997);
		REQUIRE(sameBits(got, std::vector<float>(batch.begin(), batch.begin() + static_cast<std::ptrdiff_t>(compare * 2))));
		REQUIRE_FALSE(stream.finished());
		// さらに先も鳴り続ける
		const std::vector<float> more = readFrames(stream, 44100, 4096);
		REQUIRE(peakOf(more) > 0.001);
	}
}

TEST_CASE("TickGrid of a forever song matches the finite grid and counts in 64 bit", "[adaptive][loop][timeline]")
{
	TrackTarget target;
	target.track = 0;
	target.chip = 0;
	target.caps.valid = true;
	auto events = MmlEventBuilder::fromMelodic(
		MmlEventBuilder::expandLoops(MmlParser::parse("T120 O4 L1 C C T90 C C")), target);
	sortSeqEvents(events);
	const TickGrid finite(events, 5, 44100, 120);
	const TickGrid forever(events, LOOP_FOREVER, 44100, 120);
	for (std::uint64_t at = 0; at + 4 * 117600 < finite.endFrame(); at += 7919)
	{
		REQUIRE(forever.nextBoundary(at) == finite.nextBoundary(at));
		REQUIRE(forever.nextBoundary(at, TickGrid::TICKS_PER_BEAT) == finite.nextBoundary(at, TickGrid::TICKS_PER_BEAT));
	}
	REQUIRE(forever.endFrame() == 0);

	// 一定のテンポ (120 BPM) で 4 GiB のフレームを超えても、拍の位置は整数のまま正確
	// 8 小節の周期を作る End だけのイベント
	SeqEvent end;
	end.tick = 8 * 192 - 1;
	end.type = SeqEventType::End;
	end.track = 0xFFFFFFFFu;
	const std::vector<SeqEvent> none{end};
	Playhead::Config config;
	config.outputRate = 44100;
	config.initialBpm = 120;
	config.loopCount = LOOP_FOREVER;
	config.prune = true;
	Playhead head(config, std::make_shared<const std::vector<SeqEvent>>(none));
	const std::uint64_t beyond = (std::uint64_t{1} << 32) + 123456;
	for (std::uint64_t f = 0; f < beyond; f += BEAT * 997)
	{
		head.pruneBefore(f);
	}
	head.ensureFrame(beyond);
	const std::uint64_t beat = head.nextBoundary(beyond, TickGrid::TICKS_PER_BEAT);
	REQUIRE(beat % BEAT == 0);
	REQUIRE(beat >= beyond);
	REQUIRE(beat < beyond + BEAT);
	REQUIRE(head.retainedRecords() < 400000);
}

TEST_CASE("A forever stream does not grow its memory", "[adaptive][loop][memory]")
{
	auto parsed = parseOk("#tempo 150\n#rate 8000\n#loop forever\n#limiter ceiling=-3\n#tail 0.2\n"
		"#duck target=bass by=kick depth=-8 attack=3 release=100\n"
		"#reverb type=room wet=0.2\n"
		"#track kick chip=drums drum=kick group=kick\nO4 L4 [CCCC]4\n"
		"#track bass chip=synth voice=saw-bass group=bass send=reverb:30\nO2 L8 [C C >C< C]4\n"
		"#track lead chip=sn76489 group=lead\nO4 L16 [C E G >C< G E]8\n");
	ModernSongStream stream(parsed.song);
	std::vector<float> buffer(512 * 2);
	const std::uint64_t perMinute = 8000ull * 60;
	const auto workingSet = []() -> std::size_t
	{
#if defined(_WIN32)
		PROCESS_MEMORY_COUNTERS counters{};
		counters.cb = sizeof(counters);
		GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
		return static_cast<std::size_t>(counters.WorkingSetSize);
#else
		return 0;
#endif
	};
	std::size_t afterTwo = 0;
	std::size_t records = 0;
	while (stream.position() < perMinute * 12)
	{
		REQUIRE(stream.read(buffer.data(), 512) == 512);
		if (stream.position() >= perMinute * 2 && afterTwo == 0)
		{
			afterTwo = workingSet();
			records = stream.retainedPlayheadRecords();
		}
	}
	const std::size_t end = workingSet();
	CAPTURE(afterTwo, end, records, stream.retainedPlayheadRecords());
	REQUIRE(stream.retainedPlayheadRecords() <= records + 8);
	// 10 分で 6 MB を超えて増えない (記録の数の検査が本体。こちらは、ほかのバッファが増えていないことの粗い確認)
	REQUIRE(end < afterTwo + 6u * 1024 * 1024);
}

// ---------------------------------------------------------------------------------------------
// 区間と遷移
// ---------------------------------------------------------------------------------------------

TEST_CASE("A segment that loops on itself equals the #loop forever stream", "[adaptive][segment]")
{
	const std::string body =
		"#tempo 120\n#limiter ceiling=-6\n#tail 0.3\n#reverb type=room wet=0.25\n"
		"#duck target=bass by=kick depth=-8 attack=3 release=120\n"
		"#track kick chip=drums drum=kick group=kick\nO4 L4 [C]6 R2\n"
		"#track bass chip=synth voice=saw-bass group=bass send=reverb:30\nO2 L8 [C C >C< C]3 R2\n"
		"#track lead chip=opm voice=lead group=lead\nO5 L8 E G A B >C4 <B A G R4\n";
	auto natural = parseOk(body + "#loop forever\n");
	auto segmented = parseOk(body + "#segment all start=1 end=3\n");
	ModernSongStream a(natural.song);
	ModernSongStream b(segmented.song);
	REQUIRE(b.segmented());
	REQUIRE_FALSE(a.segmented());
	const std::size_t frames = 88200 * 7;
	REQUIRE(sameBits(readFrames(a, frames, 1000), readFrames(b, frames, 777)));
}

TEST_CASE("A transition starts the next segment on the bar line, to the sample", "[adaptive][segment]")
{
	auto parsed = parseOk(onsetSong());
	ModernSongStream stream(parsed.song);
	REQUIRE(stream.segmentCount() == 2);
	const std::size_t a = stream.findSegment("a");
	const std::size_t b = stream.findSegment("b");

	Run run;
	readBeats(stream, 30000, 1000, run);
	const std::uint64_t requestAt = stream.position();
	const TransitionTicket ticket = stream.requestTransition(b, TransitionAt::NextBar);
	REQUIRE(ticket.executeFrame == BAR);
	REQUIRE(ticket.targetTick == 2 * 192);
	REQUIRE(ticket.executeFrame >= requestAt + stream.transitionLeadFrames());
	REQUIRE(ticket.executeFrame < requestAt + stream.transitionLeadFrames() + BAR);
	readBeats(stream, 150000 - 30000, 1000, run);

	// 区間 a は無音なので、最初の音が遷移の時刻に出る。ドラムの立ち上がりの遅れだけが許される
	const std::vector<float> mono = [&]
	{
		std::vector<float> m;
		for (std::size_t i = 0; i < run.audio.size() / 2; ++i)
		{
			m.push_back(run.audio[i * 2]);
		}
		return m;
	}();
	const std::size_t onset = firstAbove(mono, 1.0e-4);
	INFO("onset " << onset << " ticket " << ticket.executeFrame);
	REQUIRE(onset >= ticket.executeFrame);
	REQUIRE(onset <= ticket.executeFrame + 8);

	// 拍の記録にも同じ位置が出る
	const auto it = std::find_if(run.markers.begin(), run.markers.end(), [](const BeatMarker& m) { return m.segmentStart && m.frame > 0; });
	REQUIRE(it != run.markers.end());
	REQUIRE(it->frame == ticket.executeFrame);
	REQUIRE(it->segment == static_cast<std::int32_t>(b));
	REQUIRE(it->barStart);
	REQUIRE(a != b);
}

TEST_CASE("Transition times for each position type are fixed", "[adaptive][segment]")
{
	struct Case
	{
		TransitionAt at;
		std::uint64_t requestAt;
		std::uint64_t expected;
	};
	// 120 BPM: 1 拍は 22050 フレーム、1 小節は 88200。lead は約 2.7k フレーム
	const std::vector<Case> cases = {
		{TransitionAt::NextBar, 0, BAR},
		{TransitionAt::NextBar, 30000, BAR},
		{TransitionAt::NextBar, BAR - 100, 2 * BAR},
		{TransitionAt::NextBeat, 0, BEAT},
		{TransitionAt::NextBeat, 30000, 2 * BEAT},
		{TransitionAt::EndOfSegment, 30000, 2 * BAR},
	};
	for (const Case& c : cases)
	{
		CAPTURE(static_cast<int>(c.at), c.requestAt);
		auto parsed = parseOk(segmentSong("#segment a start=1 end=3\n#segment b start=3 end=5\n#segment c start=5 end=7\n"));
		ModernSongStream stream(parsed.song);
		(void)readFrames(stream, c.requestAt, 1000);
		const TransitionTicket ticket = stream.requestTransition(stream.findSegment("c"), c.at);
		REQUIRE(ticket.executeFrame == c.expected);
	}
	// Immediate は、lead のあと最初の tick (1 tick = 459 か 460 フレーム)
	auto parsed = parseOk(segmentSong("#segment a start=1 end=3\n#segment b start=3 end=5\n"));
	ModernSongStream stream(parsed.song);
	(void)readFrames(stream, 5000, 1000);
	const std::uint64_t earliest = stream.position() + stream.transitionLeadFrames();
	const TransitionTicket ticket = stream.requestTransition(stream.findSegment("b"), TransitionAt::Immediate);
	REQUIRE(ticket.executeFrame >= earliest);
	REQUIRE(ticket.executeFrame < earliest + 461);
}

TEST_CASE("Playback with transitions is deterministic and independent of the chunk size", "[adaptive][segment][hash]")
{
	const std::string lines = "#segment a start=1 end=3 next=a,b\n#segment b start=3 end=5 next=b,c\n#segment c start=5 end=7 next=a\n";
	const auto play = [&](std::size_t chunk)
	{
		auto parsed = parseOk(segmentSong(lines));
		ModernSongStream stream(parsed.song);
		std::vector<float> out;
		const auto step = [&](std::size_t frames)
		{
			const std::vector<float> part = readFrames(stream, frames, chunk);
			out.insert(out.end(), part.begin(), part.end());
		};
		// 呼ぶ位置は、どの塊の大きさでも同じフレームにする
		step(30000);
		(void)stream.requestTransition(stream.findSegment("b"), TransitionAt::NextBar);
		step(200000);
		(void)stream.requestTransition(stream.findSegment("c"), TransitionAt::NextBeat, TransitionEntry::SamePosition);
		step(90000);
		stream.setNextSegment(stream.findSegment("c"), static_cast<int>(stream.findSegment("a")));
		(void)stream.requestTransition(stream.findSegment("a"), TransitionAt::EndOfSegment);
		step(400000);
		return out;
	};
	const std::vector<float> first = play(1000);
	REQUIRE(sameBits(first, play(1000)));
	REQUIRE(sameBits(first, play(250)));
	REQUIRE(sameBits(first, play(5000)));
	REQUIRE(sameBits(first, play(1)));
	REQUIRE(peakOf(first) > 0.05);

	const std::vector<std::int16_t> pcm = toPcm(first);
	const std::string hash = hashPcm16(pcm);
	std::cout << "adaptive segment_transitions " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findHash("adaptive", "segment_transitions");
	if (expected == nullptr)
	{
		FAIL_CHECK("no recorded hash for segment_transitions");
	}
	else
	{
		CHECK(expected->frames == pcm.size() / 2);
		CHECK(expected->sha256 == hash);
	}
}

TEST_CASE("Beat markers carry the exact sample of each beat", "[adaptive][beats]")
{
	auto parsed = parseOk(segmentSong("#segment a start=1 end=3\n#segment b start=3 end=5\n"));
	ModernSongStream stream(parsed.song);
	Run run;
	std::vector<BeatMarker> callbackMarkers;
	stream.setBeatCallback([&](const BeatMarker& m) { callbackMarkers.push_back(m); });
	readBeats(stream, BAR * 5 + 4000, 1234, run);

	REQUIRE(run.markers.size() == 21);   // 5 小節 + 最初の 4000 フレームの先頭の拍 = 21 拍
	REQUIRE(callbackMarkers.size() == run.markers.size());
	for (std::size_t k = 0; k < run.markers.size(); ++k)
	{
		const BeatMarker& m = run.markers[k];
		CAPTURE(k);
		REQUIRE(m.frame == k * BEAT);
		REQUIRE(m.beat == static_cast<std::int32_t>(k % 4));
		REQUIRE(m.barStart == (k % 4 == 0));
		REQUIRE(m.tick == static_cast<std::int64_t>((k % 8) * 48));   // 区間 a は 2 小節で自分の頭へ戻る
		REQUIRE(m.pass == k / 8);
		REQUIRE(callbackMarkers[k].frame == m.frame);
		REQUIRE(callbackMarkers[k].tick == m.tick);
	}
	REQUIRE(run.markers.front().segmentStart);
}

TEST_CASE("Segment graph: the game chooses where a segment goes next", "[adaptive][segment][graph]")
{
	const std::string lines = "#segment a start=1 end=3 next=b,c\n#segment b start=3 end=5 next=a\n#segment c start=5 end=7 next=a\n";
	const auto segments = [&](int choose)
	{
		auto parsed = parseOk(segmentSong(lines));
		ModernSongStream stream(parsed.song);
		if (choose >= 0)
		{
			stream.setNextSegment(stream.findSegment("a"), choose);
		}
		Run run;
		readBeats(stream, BAR * 6, 4096, run);
		std::vector<int> perBar;
		for (const BeatMarker& m : run.markers)
		{
			if (m.barStart)
			{
				perBar.push_back(m.segment);
			}
		}
		return perBar;
	};
	// 既定は next の先頭 (b)。c を選ぶと c へ行く。行き先の表にない区間は選べない
	CHECK(segments(-1) == std::vector<int>{0, 0, 1, 1, 0, 0});
	CHECK(segments(2) == std::vector<int>{0, 0, 2, 2, 0, 0});

	auto parsed = parseOk(segmentSong(lines));
	ModernSongStream stream(parsed.song);
	REQUIRE_THROWS_AS(stream.setNextSegment(stream.findSegment("b"), 2), std::invalid_argument);
}

TEST_CASE("A stinger interrupts a segment and returns to where it left", "[adaptive][segment][stinger]")
{
	const std::string lines = "#segment a start=1 end=5\n#segment hit start=5 end=6 next=return\n";
	auto parsed = parseOk(segmentSong(lines));
	ModernSongStream stream(parsed.song);
	Run run;
	readBeats(stream, BAR + 5000, 2048, run);
	const TransitionTicket ticket = stream.requestTransition(stream.findSegment("hit"), TransitionAt::NextBar);
	REQUIRE(ticket.executeFrame == 2 * BAR);
	readBeats(stream, BAR * 6, 2048, run);

	std::vector<BeatMarker> entered;
	for (const BeatMarker& m : run.markers)
	{
		if (m.segmentStart)
		{
			entered.push_back(m);
		}
	}
	REQUIRE(entered.size() >= 3);
	CHECK(entered[0].segment == 0);
	CHECK(entered[1].segment == 1);
	CHECK(entered[1].frame == 2 * BAR);
	// スティンガーは 1 小節で終わり、割り込まれた小節 (a の 2 小節目) の頭へ戻る
	CHECK(entered[2].segment == 0);
	CHECK(entered[2].frame == 3 * BAR);
	CHECK(entered[2].tick == 384);
}

TEST_CASE("A transition releases the sounding note and restores the state of the target", "[adaptive][segment]")
{
	const auto play = [](const std::string& mml, std::vector<float>& mono, std::uint64_t& executeFrame)
	{
		auto parsed = parseOk("#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
			"#segment a start=1 end=2\n#segment b start=3 end=4\n"
			"#track lead chip=synth voice=square-lead group=lead\n" + mml + "\n");
		ModernSongStream stream(parsed.song);
		std::vector<float> audio = readFrames(stream, 20000, 1000);
		executeFrame = stream.requestTransition(stream.findSegment("b"), TransitionAt::NextBar).executeFrame;
		const std::vector<float> rest = readFrames(stream, 4 * BAR, 1000);
		audio.insert(audio.end(), rest.begin(), rest.end());
		mono.clear();
		for (std::size_t i = 0; i < audio.size() / 2; ++i)
		{
			mono.push_back(audio[i * 2]);
		}
	};
	std::vector<float> mono;
	std::uint64_t at = 0;

	// 区間 a の音の NoteOff は a の終わりの tick にあり、遷移では実行されない。離さなければ、b が無音でも鳴り続ける
	play("V8 O4 L1 C R1 R1 R1", mono, at);
	REQUIRE(at == BAR);
	REQUIRE(rmsOf(mono, at - 8000, 4000) > 1.0e-3);
	CHECK(rmsOf(mono, at + 3 * BEAT, 4000) < 1.0e-4);

	// 区間 b の前の音量の変更 (V12) は、区間 a から飛んできても当たる。a の音は V4、b の音は V12
	play("V4 O4 L1 C V12 R1 C", mono, at);
	const double before = rmsOf(mono, at - 8000, 4000);
	const double after = rmsOf(mono, at + 12000, 4000);
	INFO("before " << before << " after " << after);
	REQUIRE(before > 1.0e-4);
	CHECK(after > before * 3.0);
}

TEST_CASE("A transition into a segment with layers= switches the layers at the transition frame", "[adaptive][segment][layer]")
{
	const std::string common =
		"#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
		"#track kick chip=drums drum=kick group=drums\nO4 L4 [C]16\n"
		"#track bass chip=synth voice=saw-bass group=bass\nO2 L1 C C C C\n";
	auto withLayers = parseOk(common +
		"#segment calm start=1 end=3 layers=bass\n#segment fight start=3 end=5 layers=bass,drums fade=0\n");
	auto plain = parseOk(common + "#segment calm start=1 end=3\n#segment fight start=3 end=5\n");

	ModernSongStream auto1(withLayers.song);
	ModernSongStream manual(plain.song);
	const std::size_t drums = manual.findLayer("drums");
	REQUIRE(drums < manual.layerCount());
	manual.scheduleLayerGain(drums, 0, 0.0f, 0);   // calm は drums を外した組み合わせ

	const std::size_t fight = auto1.findSegment("fight");
	(void)readFrames(auto1, 40000, 1000);
	(void)readFrames(manual, 40000, 1000);
	const TransitionTicket t1 = auto1.requestTransition(fight, TransitionAt::NextBar);
	const TransitionTicket t2 = manual.requestTransition(manual.findSegment("fight"), TransitionAt::NextBar);
	REQUIRE(t1.executeFrame == t2.executeFrame);
	manual.scheduleLayerGain(drums, t2.executeFrame, 1.0f, 0);
	const std::vector<float> a = readFrames(auto1, 3 * BAR, 1000);
	const std::vector<float> b = readFrames(manual, 3 * BAR, 1000);
	REQUIRE(sameBits(a, b));
	REQUIRE(peakOf(a) > 0.01);
}

TEST_CASE("Segment directives are read, and wrong ones are reported with their line and column", "[adaptive][script]")
{
	auto parsed = parseOk(
		"#meter 7/8\n"
		"#segment intro start=1 end=2:3 next=loop\n"
		"#segment loop start=t336 end=5 layers=a,b fade=2.5 next=loop,intro\n"
		"#transition from=intro to=loop at=beat entry=position\n"
		"#transition from=* to=intro mode=crossfade beats=4 at=end\n"
		"#track a chip=synth group=a\nO4 L1 C\n");
	const AdaptiveSpec& spec = parsed.song.adaptive();
	REQUIRE(spec.segments.size() == 2);
	const ResolvedAdaptive resolved = spec.resolve(MeterMap(parsed.song.options().meters));
	CHECK(resolved.segments[0].start == 0);
	CHECK(resolved.segments[0].end == 168 + 96);
	CHECK(resolved.segments[1].start == 336);
	CHECK(resolved.segments[1].end == 4 * 168);
	CHECK(resolved.segments[1].fadeBeats == 2.5f);
	REQUIRE(resolved.rules.size() == 2);
	CHECK(resolved.rules[0].at == TransitionAt::NextBeat);
	CHECK(resolved.rules[0].entry == TransitionEntry::SamePosition);
	CHECK(resolved.rules[1].mode == TransitionMode::Crossfade);
	CHECK(resolved.rules[1].at == TransitionAt::EndOfSegment);
	CHECK(resolved.findRule(0, 1)->at == TransitionAt::NextBeat);
	CHECK(resolved.findRule(1, 0)->mode == TransitionMode::Crossfade);

	const auto errorsOf = [](const std::string& text)
	{
		return ModernSongScript::parse(text + "#track a chip=synth group=a\nO4 L1 C\n").errors;
	};
	CHECK_FALSE(errorsOf("#segment a start=1\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=3 end=2\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=1 end=3 next=zzz\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=1 end=2\n#segment a start=2 end=3\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=1 end=2 bogus=1\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=1 end=2\n#transition from=a to=q\n").empty());
	CHECK_FALSE(errorsOf("#segment a start=1 end=2\n#transition to=a mode=crossfade\n").empty());

	// 行と列つきの検査
	const SongValidation v = MmlValidator::validateSong(
		"#segment intro start=1 end=2\n"
		"#segment loop start=2 end=zz\n"
		"#transition from=intro to=nowhere\n"
		"#track a chip=synth group=a\nO4 L1 C\n");
	REQUIRE(v.hasErrors());
	bool wordColumn = false;
	bool lineColumn = false;
	for (const SongDiagnostic& d : v.diagnostics)
	{
		if (d.line == 2 && d.column == 23)
		{
			wordColumn = true;   // end=zz の語の位置
		}
		if (d.line == 3 && d.column == 1)
		{
			lineColumn = true;
		}
	}
	CHECK(wordColumn);
	CHECK(lineColumn);

	// 無い層の名前は、ストリームを作るときに分かる
	auto badLayer = parseOk("#segment a start=1 end=2 layers=nothing\n#track a chip=synth group=a\nO4 L1 C\n");
	REQUIRE_THROWS_AS([&] { ModernSongStream stream(badLayer.song); }(), std::invalid_argument);
	// 区間を使わない曲は遷移できない
	auto none = parseOk("#track a chip=synth group=a\nO4 L1 C\n");
	ModernSongStream plain(none.song);
	REQUIRE_THROWS_AS(plain.requestTransition(0), std::logic_error);
}

TEST_CASE("Songs without #segment ignore the new directives' absence and keep their output", "[adaptive][compat]")
{
	// #loop 2 の曲の一括の描画とストリームは、これまでどおり同じビット列
	auto parsed = parseOk(coverageSong("#loop 2"));
	const ModernSong::Result batch = parsed.song.render();
	ModernSongStream stream(parsed.song);
	REQUIRE(sameBits(drain(stream, fixedChunk(512)), batch.mix.samples));
	REQUIRE(stream.finished());
}

// ---------------------------------------------------------------------------------------------
// 層の切り替え (LayerGains) とゲームの状態
// ---------------------------------------------------------------------------------------------

namespace
{

/// @brief ゲームの状態。安全、戦闘、ボス
enum class GameState
{
	Safe,
	Battle,
	Boss,
};

/// @brief 状態ごとの層のゲイン (pad、drums、bass の順)
std::array<float, 3> layerMix(GameState state)
{
	switch (state)
	{
	case GameState::Safe: return {1.0f, 0.0f, 0.0f};
	case GameState::Battle: return {0.5f, 1.0f, 0.7f};
	case GameState::Boss: return {0.35f, 1.0f, 1.0f};
	}
	return {1.0f, 1.0f, 1.0f};
}

std::string layerSong(bool withRhythm)
{
	std::string text =
		"#tempo 120\n#limiter off\n#dither off\n#tail 0.2\n#loop forever\n"
		"#group pad\n#group drums\n#group bass\n"
		"#track pad chip=synth voice=tri-lead group=pad\nO3 V12 C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1&C1\n";
	if (withRhythm)
	{
		text +=
			"#track kick chip=drums drum=kick group=drums\nO4 L4 [C]64\n"
			"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C >C< C]16\n";
	}
	return text;
}

/// @brief 状態の切り替えを、拍単位のフェードで小節の頭に合わせて予約する。戻り値は切り替えの始まるフレーム
std::uint64_t switchState(ModernSongStream& stream, GameState state, std::uint32_t fadeBeats)
{
	const std::array<float, 3> mix = layerMix(state);
	const char* names[3] = {"pad", "drums", "bass"};
	std::uint64_t start = 0;
	for (std::size_t i = 0; i < 3; ++i)
	{
		const std::size_t layer = stream.findLayer(names[i]);
		start = stream.scheduleLayerGainAtBar(layer, stream.position() + stream.transitionLeadFrames(), mix[i], fadeBeats * static_cast<std::uint32_t>(BEAT));
	}
	return start;
}

double maxStep(const std::vector<float>& audio, std::size_t from, std::size_t to)
{
	double worst = 0.0;
	for (std::size_t i = from + 1; i < to; ++i)
	{
		worst = std::max(worst, static_cast<double>(std::fabs(audio[i * 2] - audio[(i - 1) * 2])));
	}
	return worst;
}

} // namespace

TEST_CASE("Layer gains follow the game state with beat-long fades and no clicks", "[adaptive][layer][game]")
{
	auto padOnly = parseOk(layerSong(false));
	auto full = parseOk(layerSong(true));

	const auto play = [](ModernSong& song, bool hard)
	{
		ModernSongStream stream(song);
		const std::size_t pad = stream.findLayer("pad");
		std::vector<std::uint64_t> starts;
		std::vector<float> out;
		const auto chunk = [&](std::size_t frames)
		{
			const std::vector<float> part = readFrames(stream, frames, 1024);
			out.insert(out.end(), part.begin(), part.end());
		};
		const auto change = [&](GameState state)
		{
			if (hard)
			{
				// 対照: 拍のフェードなしで、フレームの途中で切り替える
				const std::array<float, 3> mix = layerMix(state);
				stream.scheduleLayerGain(pad, stream.position() + stream.transitionLeadFrames() + 777, mix[0], 0);
				starts.push_back(stream.position() + stream.transitionLeadFrames() + 777);
			}
			else
			{
				starts.push_back(switchState(stream, state, 2));
			}
		};
		chunk(BAR + 5000);
		change(GameState::Battle);
		chunk(BAR * 4);
		change(GameState::Boss);
		chunk(BAR * 4);
		change(GameState::Safe);
		chunk(BAR * 4);
		return std::make_pair(out, starts);
	};

	// pad だけの曲で、ゲイン変化による波形の段差を測る。基準は、変化のない区間の最大の隣り合う差
	auto [smooth, smoothStarts] = play(padOnly.song, false);
	const double baseline = maxStep(smooth, 2000, BAR);
	REQUIRE(baseline > 1.0e-4);
	for (const std::uint64_t start : smoothStarts)
	{
		CAPTURE(start);
		REQUIRE(start % BAR == 0);   // 小節の頭
		const double changing = maxStep(smooth, start, start + 2 * BEAT + 100);
		INFO("baseline " << baseline << " during the fade " << changing);
		REQUIRE(changing <= baseline * 1.02);
	}
	// 対照: 同じ pad をフレームの途中で一気に変えると、段差が基準を大きく超える
	auto [hard, hardStarts] = play(padOnly.song, true);
	double worstHard = 0.0;
	for (const std::uint64_t start : hardStarts)
	{
		worstHard = std::max(worstHard, maxStep(hard, start - 2, start + 4));
	}
	INFO("hard switch step " << worstHard);
	REQUIRE(worstHard > baseline * 3.0);

	// 全部の層の曲: 安全 (pad だけ) から戦闘へ。drums と bass が加わり、pad は半分になる
	ModernSongStream stream(full.song);
	stream.scheduleLayerGain(stream.findLayer("drums"), 0, 0.0f, 0);
	stream.scheduleLayerGain(stream.findLayer("bass"), 0, 0.0f, 0);
	std::vector<float> mix = readFrames(stream, BAR + 5000, 1024);
	const std::uint64_t at = switchState(stream, GameState::Battle, 2);
	REQUIRE(at == 2 * BAR);
	const std::vector<float> rest = readFrames(stream, BAR * 4, 1024);
	mix.insert(mix.end(), rest.begin(), rest.end());
	std::vector<float> mono;
	for (std::size_t i = 0; i < mix.size() / 2; ++i)
	{
		mono.push_back(mix[i * 2]);
	}
	CHECK(rmsOf(mono, at + 3 * BEAT, 20000) > rmsOf(mono, at - 30000, 20000));
}

// ---------------------------------------------------------------------------------------------
// クロスフェード
// ---------------------------------------------------------------------------------------------

TEST_CASE("A crossfade mixes the two segments with equal power", "[adaptive][crossfade]")
{
	for (std::uint64_t k = 0; k < 5000; k += 37)
	{
		float out = 0.0f;
		float in = 0.0f;
		AdaptiveSongPlayer::crossfadeGains(k, 5000, out, in);
		REQUIRE(std::fabs(static_cast<double>(out) * out + static_cast<double>(in) * in - 1.0) < 1.0e-6);
	}

	const std::string lines =
		"#segment a start=1 end=3\n#segment b start=3 end=5\n"
		"#transition from=a to=b at=bar mode=crossfade beats=2\n";
	auto parsed = parseOk(segmentSong(lines));
	AdaptiveSongPlayer player(parsed.song);
	const std::size_t b = player.findSegment("b");

	std::vector<float> got;
	const auto read = [&](std::size_t frames)
	{
		std::vector<float> part(frames * 2);
		REQUIRE(player.read(part.data(), frames) == frames);
		got.insert(got.end(), part.begin(), part.end());
	};
	read(30000);
	const TransitionTicket ticket = player.requestTransition(b);
	REQUIRE(player.crossfading());
	REQUIRE(ticket.executeFrame == BAR);
	REQUIRE_THROWS_AS(player.requestTransition(b), std::logic_error);
	const std::uint64_t length = 2 * BEAT;
	const std::size_t total = static_cast<std::size_t>(ticket.executeFrame + length) + 50000;
	read(total - 30000);
	REQUIRE_FALSE(player.crossfading());
	REQUIRE(player.currentSegment() == b);

	// 基準: 遷移しない曲のストリームと、遷移先の区間から始まるストリーム
	ModernSongStream main(parsed.song);
	ModernSongStream::StartOptions start;
	start.initialSegment = "b";
	start.initialTick = ticket.targetTick;
	ModernSongStream incoming(parsed.song, start);
	const std::vector<float> refMain = readFrames(main, total, 1000);
	const std::vector<float> refIn = readFrames(incoming, total, 1000);

	const std::size_t x = static_cast<std::size_t>(ticket.executeFrame);
	std::size_t mismatches = 0;
	for (std::size_t f = 0; f < total; ++f)
	{
		float want[2];
		for (int ch = 0; ch < 2; ++ch)
		{
			if (f < x)
			{
				want[ch] = refMain[f * 2 + static_cast<std::size_t>(ch)];
			}
			else if (f < x + length)
			{
				float gOut = 0.0f;
				float gIn = 0.0f;
				AdaptiveSongPlayer::crossfadeGains(f - x, length, gOut, gIn);
				want[ch] = refMain[f * 2 + static_cast<std::size_t>(ch)] * gOut + refIn[(f - x) * 2 + static_cast<std::size_t>(ch)] * gIn;
			}
			else
			{
				want[ch] = refIn[(f - x) * 2 + static_cast<std::size_t>(ch)];
			}
			if (std::memcmp(&want[ch], &got[f * 2 + static_cast<std::size_t>(ch)], sizeof(float)) != 0)
			{
				++mismatches;
			}
		}
	}
	REQUIRE(mismatches == 0);

	const std::vector<std::int16_t> pcm = toPcm(got);
	const std::string hash = hashPcm16(pcm);
	std::cout << "adaptive crossfade_player " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findHash("adaptive", "crossfade_player");
	if (expected == nullptr)
	{
		FAIL_CHECK("no recorded hash for crossfade_player");
	}
	else
	{
		CHECK(expected->frames == pcm.size() / 2);
		CHECK(expected->sha256 == hash);
	}
}

// ---------------------------------------------------------------------------------------------
// 長時間と CPU (遅いので、名前を指定したときだけ走る)
// ---------------------------------------------------------------------------------------------

TEST_CASE("One hour of a forever song with transitions (prints memory and CPU)", "[.hour]")
{
	auto parsed = parseOk(coverageSong("#loop forever") +
		"#segment all start=1 end=3\n");
	const auto workingSet = []() -> std::size_t
	{
#if defined(_WIN32)
		PROCESS_MEMORY_COUNTERS counters{};
		counters.cb = sizeof(counters);
		GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
		return static_cast<std::size_t>(counters.WorkingSetSize);
#else
		return 0;
#endif
	};
	ModernSongStream stream(parsed.song);
	std::vector<float> buffer(512 * 2);
	const std::uint64_t hour = 44100ull * 3600;
	const auto t0 = std::chrono::steady_clock::now();
	std::size_t atTwoMinutes = 0;
	std::size_t atTenMinutes = 0;
	std::string checksum;
	std::uint64_t nextRequest = 0;
	std::size_t transitions = 0;
	while (stream.position() < hour)
	{
		REQUIRE(stream.read(buffer.data(), 512) == 512);
		if (stream.position() >= nextRequest && stream.segmented())
		{
			// 10 秒ごとに自分の区間への遷移 (頭へ戻る) を要求し、遷移の経路も長く回す
			(void)stream.requestTransition(0, TransitionAt::NextBar);
			nextRequest += 44100ull * 10;
			++transitions;
		}
		if (atTwoMinutes == 0 && stream.position() >= 44100ull * 120)
		{
			atTwoMinutes = workingSet();
		}
		if (atTenMinutes == 0 && stream.position() >= 44100ull * 600)
		{
			atTenMinutes = workingSet();
		}
	}
	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	std::cout << "hour: " << seconds << " s of CPU wall time for 3600 s of audio (" << 3600.0 / seconds << "x real time), "
		<< transitions << " transitions, working set at 2 min " << atTwoMinutes / 1024 << " KiB, at 10 min " << atTenMinutes / 1024
		<< " KiB, at the end " << workingSet() / 1024 << " KiB, position " << stream.position() << " frames, records "
		<< stream.retainedPlayheadRecords() << std::endl;
	REQUIRE(stream.position() >= hour);
	REQUIRE(workingSet() < atTwoMinutes + 8u * 1024 * 1024);
}

TEST_CASE("Streaming cost per 512 frames: forever, segmented and plain (prints the numbers)", "[.adaptive-bench]")
{
	const auto measure = [](const char* name, auto& stream)
	{
		using Clock = std::chrono::steady_clock;
		std::vector<float> chunk(512 * 2);
		double total = 0.0;
		double worst = 0.0;
		std::size_t reads = 0;
		while (stream.position() < 44100u * 60)
		{
			const auto t0 = Clock::now();
			if (stream.read(chunk.data(), 512) == 0)
			{
				break;   // 有限の曲が終わった。終わらない曲だけが 60 秒まで進む
			}
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
			total += ms;
			worst = std::max(worst, ms);
			++reads;
		}
		const double budget = 512.0 / 44100.0 * 1000.0;
		std::cout << name << ": " << reads << " reads, mean " << total / static_cast<double>(reads) << " ms, worst " << worst
			<< " ms per 512 frames (budget " << budget << " ms), " << budget / (total / static_cast<double>(reads)) << "x real time\n";
	};
	auto finite = parseOk(coverageSong("#loop 80"));
	ModernSongStream plain(finite.song);
	measure("finite #loop 80", plain);
	auto forever = parseOk(coverageSong("#loop forever"));
	ModernSongStream infinite(forever.song);
	measure("#loop forever", infinite);
	auto segmented = parseOk(coverageSong("#loop forever") + "#segment all start=1 end=3\n");
	ModernSongStream seg(segmented.song);
	measure("one segment looping", seg);
}
