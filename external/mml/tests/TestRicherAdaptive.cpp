/// @file TestRicherAdaptive.cpp
/// @brief 時間の扱い (3 連符、小数テンポ、トラックごとの速さ)、synth のグライド、名前付きリバーブと、
///        適応型音楽 (#loop forever、#segment、#transition、AdaptiveSongPlayer) を 1 曲で同時に使う。
///        一括の描画とストリームのビット一致、塊の大きさに依らないこと、同じ入力で SHA-256 が揃うことを確かめる

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

/// @brief 4 小節の曲。3 連符 (L12、L24)、小数テンポ、付点、synth のグライド、Xrate、名前付きリバーブを同時に使う
/// @param head 区間とループの指示の行
std::string richerAdaptiveSong(const std::string& head)
{
	return "#tempo 104.5\n#dots 2\n#limiter off\n#dither off\n#tail 0.3\n"
		"#reverb name=hall2 type=conv preset=hall rt60=0.8 predelay=10 wet=0.25\n"
		"#group drums gain=0\n#group bass gain=-2 hpf=30\n#group lead gain=-3 send=hall2:30\n"
		+ head
		+ "#track kick chip=drums drum=kick group=drums\nO4 L4 [C]16\n"
		  "#track hat chip=drums drum=hat group=drums send=hall2:10\nO4 L12 [C]48\n"
		  "#track bass chip=synth voice=saw-bass group=bass\n"
		  "Xglide=60 Xglidecurve=exp Xretrig=off O2 [L8 C _G C _E- C _G >_C<]4\n"
		  "#track lead chip=synth voice=square-lead group=lead\n"
		  "Xglide=40 Xretrig=on O4 [L12 C D E G A G E D C R R R]2 [L24 C D E C D E C D E C D E L4. G L8 R]2\n"
		  "#track fast chip=synth voice=pluck group=lead\nXrate=1.0143 O5 [L8 C E G >C< G E C R]4\n";
}

const char* const SEGMENTS =
	"#segment a start=1 end=3 next=a,b\n#segment b start=3 end=5 next=b,a\n"
	"#transition from=a to=b at=bar\n#transition from=b to=a at=end mode=crossfade beats=2\n";

ModernSongScript::ParseResult parseRicher(const std::string& head)
{
	auto parsed = ModernSongScript::parse(richerAdaptiveSong(head));
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	return parsed;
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
	return readPlanned(stream, frames, fixedChunk(chunk));
}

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

std::string hashOf(const std::vector<float>& audio)
{
	std::vector<std::int16_t> pcm(audio.size());
	for (std::size_t i = 0; i < audio.size(); ++i)
	{
		pcm[i] = StereoBuffer::floatToPcm16(audio[i]);
	}
	return hashPcm16(pcm);
}

} // namespace

TEST_CASE("A song that mixes triplets, glide and segments lints clean and streams #loop forever like render() of #loop 3", "[richer][adaptive][stream]")
{
	const SongValidation lint = MmlValidator::validateSong(richerAdaptiveSong(SEGMENTS));
	for (const auto& d : lint.diagnostics)
	{
		UNSCOPED_INFO(d.line << ":" << d.column << " " << d.message);
		CHECK(d.severity != DiagnosticSeverity::Error);
	}

	auto finite = parseRicher("#loop 3\n");
	const ModernSong::Result batch = finite.song.render();
	const std::size_t passFrames = batch.mix.frames() - static_cast<std::size_t>(0.3 * 44100.0);
	REQUIRE(passFrames > 3 * 44100);
	const std::size_t compare = passFrames - 4410;   // 最後の周の末尾は、一括の描画だけが尾に入る

	auto forever = parseRicher("#loop forever\n");
	REQUIRE(forever.song.options().loopCount == LOOP_FOREVER);
	for (const ChunkPlan& plan : {fixedChunk(512), fixedChunk(1), randomChunks(5, 3000)})
	{
		ModernSongStream stream(forever.song);
		const std::vector<float> got = readPlanned(stream, compare, plan);
		REQUIRE(got.size() == compare * 2);
		REQUIRE(std::memcmp(got.data(), batch.mix.samples.data(), got.size() * sizeof(float)) == 0);
		REQUIRE_FALSE(stream.finished());
	}
}

TEST_CASE("Transitions in a song with triplets, a fractional tempo and glide land on the bar line and repeat bit for bit", "[richer][adaptive][segment]")
{
	const auto play = [&](std::size_t chunk, TransitionTicket& ticketOut, std::vector<BeatMarker>& markersOut)
	{
		auto parsed = parseRicher(SEGMENTS);
		ModernSongStream stream(parsed.song);
		REQUIRE(stream.segmentCount() == 2);
		const std::size_t b = stream.findSegment("b");
		const std::size_t a = stream.findSegment("a");
		Run run;
		// 呼ぶ位置は、どの塊の大きさでも同じフレームにする
		readBeats(stream, 30000, chunk, run);
		ticketOut = stream.requestTransition(b, TransitionAt::NextBar);
		readBeats(stream, 400000, chunk, run);
		(void)stream.requestTransition(a, TransitionAt::EndOfSegment);
		readBeats(stream, 500000, chunk, run);
		markersOut = run.markers;
		return run.audio;
	};

	TransitionTicket ticket;
	std::vector<BeatMarker> markers;
	const std::vector<float> first = play(1000, ticket, markers);
	REQUIRE(peakOf(first) > 0.05);

	// 遷移の時刻は、拍の記録の「区間 b の最初の小節」と同じフレーム
	const auto it = std::find_if(markers.begin(), markers.end(), [](const BeatMarker& m) { return m.segmentStart && m.frame > 0; });
	REQUIRE(it != markers.end());
	CHECK(it->frame == ticket.executeFrame);
	CHECK(it->barStart);
	CHECK(it->segment == 1);
	CHECK(ticket.targetTick == 2 * 192);

	// 小数テンポでも、1 小節は 4 拍で、拍のフレームは単調に増える
	for (std::size_t k = 1; k < markers.size(); ++k)
	{
		CHECK(markers[k].frame > markers[k - 1].frame);
	}

	const std::string hash = hashOf(first);
	for (const std::size_t chunk : {std::size_t{1000}, std::size_t{250}, std::size_t{4096}, std::size_t{1}})
	{
		TransitionTicket otherTicket;
		std::vector<BeatMarker> otherMarkers;
		const std::vector<float> again = play(chunk, otherTicket, otherMarkers);
		CAPTURE(chunk);
		CHECK(otherTicket.executeFrame == ticket.executeFrame);
		CHECK(otherMarkers.size() == markers.size());
		CHECK(sameBits(first, again));
		CHECK(hashOf(again) == hash);
	}
}

TEST_CASE("One segment that spans the song equals #loop forever, and the crossfade player repeats bit for bit", "[richer][adaptive][player]")
{
	auto natural = parseRicher("#loop forever\n");
	auto segmented = parseRicher("#segment all start=1 end=5\n");
	ModernSongStream a(natural.song);
	ModernSongStream b(segmented.song);
	REQUIRE(b.segmented());
	REQUIRE_FALSE(a.segmented());
	const std::size_t frames = 44100 * 20;   // 1 周 (約 9.2 秒) を 2 回越える
	REQUIRE(sameBits(readFrames(a, frames, 1000), readFrames(b, frames, 777)));

	const auto playCrossfade = [&](std::size_t chunk)
	{
		auto parsed = parseRicher(
			"#segment a start=1 end=3 next=a,b\n#segment b start=3 end=5 next=b,a\n"
			"#transition from=a to=b at=bar mode=crossfade beats=2\n");
		AdaptiveSongPlayer player(parsed.song);
		std::vector<float> out;
		const auto read = [&](std::size_t total)
		{
			const std::vector<float> part = readFrames(player, total, chunk);
			out.insert(out.end(), part.begin(), part.end());
		};
		read(30000);
		(void)player.requestTransition(player.findSegment("b"));
		REQUIRE(player.crossfading());
		read(300000);
		return out;
	};
	const std::vector<float> first = playCrossfade(1000);
	REQUIRE(peakOf(first) > 0.05);
	CHECK(sameBits(first, playCrossfade(333)));
	CHECK(hashOf(first) == hashOf(playCrossfade(2048)));
}
