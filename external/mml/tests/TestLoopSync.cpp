/// @file TestLoopSync.cpp
/// @brief 末尾の休符を含め、#loop の 1 周の長さが全グループ、全トラックで同じになることを検査する

#include <catch2/catch_test_macros.hpp>

#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

// 120 BPM では 1 tick が 459.375 フレーム、4/4 の 1 小節 (192 tick) がちょうど 88200 フレーム (2.0 秒)
constexpr std::int64_t BAR_FRAMES = 88200;

const char* const HEAD = "#tempo 120\n#limiter off\n#dither off\n#tail 0\n";

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	return parsed.song.render();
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

/// @brief 50 ms (2205 フレーム) 以上小さい状態が続いたあと、閾値を超えた最初のフレーム
std::vector<std::int64_t> onsets(const StereoBuffer& audio)
{
	constexpr float THRESHOLD = 1.0e-3f;
	constexpr std::size_t GAP = 2205;
	std::vector<std::int64_t> found;
	std::size_t quiet = GAP;
	for (std::size_t i = 0; i < audio.frames(); ++i)
	{
		const float level = std::max(std::fabs(audio.samples[i * 2]), std::fabs(audio.samples[i * 2 + 1]));
		if (level > THRESHOLD)
		{
			if (quiet >= GAP)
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
}

/// @brief 音の頭が、最初の頭から expected フレーム離れた位置に tolerance 以内で並ぶこと
void requireOnsets(const StereoBuffer& audio, const std::vector<std::int64_t>& expected, std::int64_t tolerance = 8)
{
	const std::vector<std::int64_t> got = onsets(audio);
	REQUIRE(got.size() == expected.size());
	for (std::size_t i = 0; i < expected.size(); ++i)
	{
		CAPTURE(i, got[i], expected[i]);
		REQUIRE(std::llabs((got[i] - got[0]) - expected[i]) <= tolerance);
	}
}

void requireStreamEqualsBatch(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	for (const std::size_t chunk : {std::size_t{1}, std::size_t{511}, std::size_t{4096}, WHOLE_SONG})
	{
		CAPTURE(chunk);
		ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, fixedChunk(chunk)), batch.mix.samples));
	}
}

// ga は 1 小節の全音符。gb は 1 拍目のキックのあと 3 拍休む
const char* const TWO_GROUPS =
	"#loop 2\n"
	"#track pad chip=synth voice=pad group=ga\nO3 C1\n"
	"#track kick chip=drums drum=kick group=gb\nO4 C4 R4 R4 R4\n";

} // namespace

TEST_CASE("A trailing rest keeps the loop period the same in every group", "[loop][modern]")
{
	const ModernSong::Result result = renderText(std::string(HEAD) + TWO_GROUPS);
	CHECK(result.mix.frames() == static_cast<std::size_t>(2 * BAR_FRAMES));
	requireOnsets(stemNamed(result, "gb"), {0, BAR_FRAMES});
}

TEST_CASE("A trailing rest keeps the loop period of a song with one group", "[loop][modern]")
{
	const ModernSong::Result result = renderText(std::string(HEAD)
		+ "#loop 2\n#track kick chip=drums drum=kick group=g\nO4 C4 R4 R4 R4\n"
		  "#track hat chip=drums drum=hat group=g\nO4 C8 R8 R4 R2\n");
	CHECK(result.mix.frames() == static_cast<std::size_t>(2 * BAR_FRAMES));
	requireOnsets(stemNamed(result, "g"), {0, BAR_FRAMES});
}

TEST_CASE("Two tracks of one group keep the same period when the longer one has no rest", "[loop][modern]")
{
	// 同じグループのトラックは 1 本の時間軸を共有するので、この形は今までも揃う (リグレッションを防ぐ検査)
	const ModernSong::Result result = renderText(std::string(HEAD)
		+ "#loop 2\n#track pad chip=synth voice=pad group=g\nO3 C1\n"
		  "#track kick chip=drums drum=kick group=g\nO4 C4 R4 R4 R4\n");
	CHECK(result.mix.frames() == static_cast<std::size_t>(2 * BAR_FRAMES));
}

TEST_CASE("The period follows the longest track of the song, rests included", "[loop][modern]")
{
	// 2 小節の ga と 1 小節の gb。gb は 2 周目も 2 小節ごとに鳴る
	const ModernSong::Result result = renderText(std::string(HEAD)
		+ "#loop 2\n#track pad chip=synth voice=pad group=ga\nO3 C1 C1\n"
		  "#track kick chip=drums drum=kick group=gb\nO4 C4 R4 R4 R4 R1\n");
	CHECK(result.mix.frames() == static_cast<std::size_t>(4 * BAR_FRAMES));
	requireOnsets(stemNamed(result, "gb"), {0, 2 * BAR_FRAMES});
}

TEST_CASE("A song without a loop ends at its last event as before", "[loop][modern]")
{
	const ModernSong::Result withRests = renderText(std::string(HEAD)
		+ "#track kick chip=drums drum=kick group=gb\nO4 C4 R4 R4 R4\n"
		  "#track pad chip=synth voice=pad group=ga\nO3 C1\n");
	const ModernSong::Result lastSound = renderText(std::string(HEAD)
		+ "#track kick chip=drums drum=kick group=gb\nO4 C4\n"
		  "#track pad chip=synth voice=pad group=ga\nO3 C1\n");
	CHECK(withRests.mix.frames() == lastSound.mix.frames());
	CHECK(withRests.mix.frames() == static_cast<std::size_t>(BAR_FRAMES));

	const ModernSong::Result loopOne = renderText(std::string(HEAD) + "#loop 1\n"
		"#track kick chip=drums drum=kick group=gb\nO4 C4 R4 R4 R4\n");
	const ModernSong::Result kickOnly = renderText(std::string(HEAD)
		+ "#track kick chip=drums drum=kick group=gb\nO4 C4 R4 R4 R4\n");
	CHECK(sameBits(loopOne.mix.samples, kickOnly.mix.samples));
	CHECK(loopOne.mix.frames() < static_cast<std::size_t>(BAR_FRAMES / 2));
}

TEST_CASE("The period holds with a loop point and a tempo change", "[loop][modern]")
{
	// ga は 96 tick の音のあとに $、144 tick で T180。gb は 0 tick と 96 tick の 2 打で、192 tick まで休む。
	// 1 周目は 144 tick を 120 BPM、残り 48 tick を 180 BPM。2 周目は 96 tick で、テンポは 180 のまま
	const ModernSong::Result result = renderText(std::string(HEAD)
		+ "#loop 2\n#track pad chip=synth voice=pad group=ga\nO3 C2 $ C4 T180 C4\n"
		  "#track kick chip=drums drum=kick group=gb\nO4 C4 R4 C4 R4\n");
	CHECK(std::llabs(static_cast<std::int64_t>(result.mix.frames()) - 110250) <= 2);
	requireOnsets(stemNamed(result, "gb"), {0, 44100, 80850}, 4);
}

TEST_CASE("ModernSongStream follows the same loop period as render()", "[loop][stream][modern]")
{
	requireStreamEqualsBatch(std::string(HEAD) + TWO_GROUPS);
	requireStreamEqualsBatch(std::string(HEAD)
		+ "#loop 2\n#track pad chip=synth voice=pad group=ga\nO3 C2 $ C4 T180 C4\n"
		  "#track kick chip=drums drum=kick group=gb\nO4 C4 R4 C4 R4\n");

	auto parsed = ModernSongScript::parse(std::string(HEAD) + TWO_GROUPS);
	REQUIRE(parsed.ok());
	ModernSongStream stream(parsed.song);
	const std::vector<float> all = drain(stream, fixedChunk(4096));
	CHECK(all.size() / 2 == static_cast<std::size_t>(2 * BAR_FRAMES));
	CHECK(stream.finished());
}

TEST_CASE("A looped song equals the same song written out twice", "[loop][modern]")
{
	// 拡張文法の乱数を使わない古いチップだけの曲。#loop 2 の 2 周目は、書き下した 2 周目と同じ音になる
	const std::string looped = std::string(HEAD)
		+ "#loop 2\n#track a chip=sn76489 group=ga\nO4 C1\n"
		  "#track b chip=sn76489 group=gb\nO5 C4 R4 R4 R4\n";
	const std::string written = std::string(HEAD)
		+ "#track a chip=sn76489 group=ga\nO4 C1 C1\n"
		  "#track b chip=sn76489 group=gb\nO5 C4 R4 R4 R4 C4 R4 R4 R4\n";
	const ModernSong::Result a = renderText(looped);
	const ModernSong::Result b = renderText(written);
	REQUIRE(a.mix.frames() == b.mix.frames());
	// 書き下したほうの gb は 2 打目の音で終わり、尾の端の扱いが違うため、2 打目の途中まで比べる
	const std::size_t compared = static_cast<std::size_t>(BAR_FRAMES + BAR_FRAMES / 8) * 2;
	REQUIRE(a.mix.samples.size() >= compared);
	CHECK(std::equal(a.mix.samples.begin(), a.mix.samples.begin() + static_cast<std::ptrdiff_t>(compared), b.mix.samples.begin()));
	const StereoBuffer& gbLooped = stemNamed(a, "gb");
	const StereoBuffer& gbWritten = stemNamed(b, "gb");
	CHECK(std::equal(gbLooped.samples.begin(), gbLooped.samples.begin() + static_cast<std::ptrdiff_t>(compared), gbWritten.samples.begin()));
}
