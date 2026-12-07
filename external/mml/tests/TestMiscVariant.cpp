/// @file TestMiscVariant.cpp
/// @brief `#variant` と `#part` (部品を種から決まる順に選んでつなぐ) と、終わりのない再生 (VariantStream) の検査
/// @details 同じ種で同じ並びになること、next の規則と first、last、repeat、weight が守られること、部品をつないだ音が手で書いた 1 曲と
///          ビットまで同じなこと、ストリームが一括とビットまで同じなこと、行と列つきのエラー、VariantStream が止まらず、
///          区間の継ぎ目でも規則を守り、塊の切り方によらず同じ音を返すこと。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::string header()
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.5\n";
}

/// @brief 4 つの部品 (どれも 192 tick = 120 BPM で 2 秒)。部品の番号は intro 0、a 1、b 2、outro 3
std::string partsScript(const std::string& variantLine)
{
	return header() + variantLine + "\n"
		"#part intro weight=0 next=a,b\n"
		"#track lead chip=synth voice=square-lead group=g\nO4 L4 C D E F\n"
		"#track bass chip=synth voice=saw-bass group=g\nO3 L2 C G\n"
		"#part a weight=2 next=a,b,outro\n"
		"#track lead\nO5 L4 G A B >C\n"
		"#track bass\nO3 L2 G C\n"
		"#part b weight=1 next=a,outro\n"
		"#track lead\nO5 L4 E D C D\n"
		"#part outro weight=0\n"
		"#track lead\nO4 L1 C\n"
		"#track bass\nO2 L1 C\n";
}

/// @brief previous の次に next を選んでよいか (partsScript の next の規則)
bool allowed(int previous, int next)
{
	switch (previous)
	{
	case 0: return next == 1 || next == 2;
	case 1: return next == 1 || next == 2 || next == 3;
	case 2: return next == 1 || next == 3;
	default: return false;
	}
}

ModernSong songOf(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	for (const std::string& error : parsed.errors) UNSCOPED_INFO(error);
	REQUIRE(parsed.errors.empty());
	return std::move(parsed.song);
}

int columnOf(const std::string& text, const std::string& marker, std::size_t offset = 0)
{
	const std::size_t at = text.find(marker);
	REQUIRE(at != std::string::npos);
	const std::size_t lineStart = text.rfind(static_cast<char>(10), at);
	return static_cast<int>(at - (lineStart == std::string::npos ? 0 : lineStart + 1) + offset + 1);
}

struct ErrorCase
{
	std::string text;
	int line;
	int column;
	std::string message;
};

} // namespace

TEST_CASE("The same seed gives the same part order, and the rules are kept", "[variant][modern]")
{
	for (std::uint32_t seed = 1; seed <= 200; ++seed)
	{
		ModernSong song = songOf(partsScript("#variant seed=1 count=8 first=intro last=outro"));
		song.setVariantSeed(seed);
		const std::vector<int> order = song.variantOrder();
		REQUIRE(order.size() == 8);
		CHECK(order.front() == 0);
		CHECK(order.back() == 3);
		for (std::size_t i = 1; i < order.size(); ++i)
		{
			INFO("seed " << seed << " position " << i);
			CHECK(allowed(order[i - 1], order[i]));
			CHECK(order[i] != 0);                    // first は先頭にしか現れない (weight=0 で next にも無い)
			if (i + 1 < order.size())
			{
				CHECK(order[i] != 3);                // last は最後にしか現れない
			}
		}
		CHECK(song.variantOrder() == order);
	}
	// 種が違えば並びも違う (200 個の種が、全部同じにはならない)
	std::vector<std::vector<int>> seen;
	for (std::uint32_t seed = 1; seed <= 50; ++seed)
	{
		ModernSong song = songOf(partsScript("#variant seed=1 count=12 first=intro last=outro"));
		song.setVariantSeed(seed);
		const std::vector<int> order = song.variantOrder();
		if (std::find(seen.begin(), seen.end(), order) == seen.end()) seen.push_back(order);
	}
	CHECK(seen.size() > 10);
}

TEST_CASE("repeat=off never repeats a part while another is allowed", "[variant][modern]")
{
	for (std::uint32_t seed = 1; seed <= 100; ++seed)
	{
		ModernSong song = songOf(partsScript("#variant seed=1 count=10 first=intro last=outro repeat=off"));
		song.setVariantSeed(seed);
		const std::vector<int> order = song.variantOrder();
		for (std::size_t i = 1; i < order.size(); ++i)
		{
			INFO("seed " << seed << " position " << i);
			CHECK(order[i] != order[i - 1]);
		}
	}
}

TEST_CASE("weight sets how often a part is chosen", "[variant][modern]")
{
	const std::string text = header() + "#variant seed=5 count=4000\n"
		"#part x weight=3\n#track t chip=synth group=g\nO4 L4 R\n"
		"#part y weight=1\n#track t\nO4 L4 R\n";
	const ModernSong song = songOf(text);
	const std::vector<int> order = song.variantOrder();
	REQUIRE(order.size() == 4000);
	const auto x = std::count(order.begin(), order.end(), 0);
	CHECK(std::abs(static_cast<double>(x) / 4000.0 - 0.75) < 0.04);
}

TEST_CASE("A last part the previous part cannot lead to is reported when the order is chosen", "[variant][modern]")
{
	const std::string text = header() + "#variant seed=1 count=3 first=a last=c\n"
		"#part a next=b\n#track t chip=synth group=g\nO4 L4 C\n"
		"#part b next=a\n#track t\nO4 L4 D\n"
		"#part c\n#track t\nO4 L4 E\n";
	const ModernSong song = songOf(text);
	CHECK_THROWS_AS(song.variantOrder(), std::invalid_argument);
	CHECK_THROWS_AS(song.render(), std::invalid_argument);
}

TEST_CASE("Parts joined by #variant sound exactly like the same music written as one song", "[variant][modern]")
{
	// a と b をつなぐ。b には bass が無いので、bass は部品の長さまで休む
	const auto variant = miscRender(partsScript("#variant seed=1 count=2 first=a last=b"));
	const std::string plain = header() +
		"#track lead chip=synth voice=square-lead group=g\nO5 L4 G A B >C O5 L4 E D C D\n"
		"#track bass chip=synth voice=saw-bass group=g\nO3 L2 G C R1\n";
	const auto manual = miscRender(plain);
	CHECK(sameBits(variant.mix.samples, manual.mix.samples));
	CHECK(peakOfStereo(variant.mix) > 0.0);
}

TEST_CASE("The game can pass the seed; it equals writing the seed in the song", "[variant][modern]")
{
	const std::string body = "#variant count=6 first=intro last=outro";
	ModernSong passed = songOf(partsScript(body + " seed=99"));
	ModernSong written = songOf(partsScript(body + " seed=3"));
	written.setVariantSeed(99);
	CHECK(passed.variantOrder() == written.variantOrder());
	CHECK(sameBits(passed.render().mix.samples, written.render().mix.samples));
}

TEST_CASE("A variant song streams the same bits as the batch render and is deterministic", "[variant][modern][stream]")
{
	const std::string text = partsScript("#variant seed=11 count=7 first=intro last=outro");
	const auto first = miscRender(text);
	const auto second = miscRender(text);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	requireStreamMatches(text);
}

TEST_CASE("#variant errors name the line and column", "[variant][modern][lint]")
{
	std::vector<ErrorCase> cases;
	{
		const std::string t = "#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 1, 1, "#variant"});
	}
	{
		const std::string t = "#variant seed=1\n#track t chip=synth\nC\n#part a\n#track u chip=synth\nC\n";
		cases.push_back({t, 2, 1, "#part の中"});
	}
	{
		const std::string t = "#variant seed=1\n#part a next=zzz\n#track t chip=synth\nC\n";
		cases.push_back({t, 2, columnOf(t, "zzz"), "zzz"});
	}
	{
		const std::string t = "#variant seed=1\n#part a\n#track t chip=synth voice=pad\nC\n#part b\n#track t chip=synth voice=saw-bass\nC\n";
		cases.push_back({t, 6, 1, "最初の宣言"});
	}
	{
		const std::string t = "#variant seed=1 first=nope\n#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 1, columnOf(t, "nope"), "nope"});
	}
	{
		const std::string t = "#variant seed=1 last=nope\n#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 1, columnOf(t, "nope"), "last"});
	}
	{
		const std::string t = "#variant seed=1\n#part a\n#track t chip=synth\nC\n#track t\nD\n";
		cases.push_back({t, 5, 1, "2 回"});
	}
	{
		const std::string t = "#variant seed=1\n#part a weight=-1\n#track t chip=synth\nC\n";
		cases.push_back({t, 2, columnOf(t, "-1"), "weight"});
	}
	{
		const std::string t = "#variant seed=1\n#variant seed=2\n#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 2, 1, "1 行目"});
	}
	{
		const std::string t = "#variant seed=1\n#part\n#track t chip=synth\nC\n";
		cases.push_back({t, 2, 1, "名前"});
	}
	{
		const std::string t = "#variant seed=1\n#part a\n#track t chip=synth\nC\n#part a\n#track t\nD\n";
		cases.push_back({t, 5, 1, "2 行目"});
	}
	{
		const std::string t = "#variant count=0\n#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 1, columnOf(t, "0\n"), "1〜100000"});
	}
	{
		const std::string t = "#variant seed=1\n#part a\nC D E\n";
		cases.push_back({t, 3, 1, "#part の中"});
	}
	{
		const std::string t = "#variant seed=1 repeat=maybe\n#part a\n#track t chip=synth\nC\n";
		cases.push_back({t, 1, columnOf(t, "maybe"), "on か off"});
	}
	for (const ErrorCase& c : cases)
	{
		CAPTURE(c.text);
		const auto problems = SongText::parse(c.text).problems;
		REQUIRE(problems.size() >= 1);
		const SongProblem& p = problems.front();
		INFO(p.text());
		CHECK(p.line == c.line);
		CHECK(p.column == c.column);
		CHECK(p.message.find(c.message) != std::string::npos);
	}
}

TEST_CASE("VariantStream never ends, keeps the rules across segments and gives the same bits for any chunking", "[variant][modern][stream]")
{
	const ModernSong song = songOf(partsScript("#variant seed=1 count=8 first=intro"));
	// 2 部品 = 4 秒。区間の長さ (残響の尾を除く) は、フレーム数で 176400
	{
		ModernSong two = song;
		two.setVariantOrder({1, 2});
		CHECK(two.variantBodyFrames() == 176400);
	}

	const std::size_t total = static_cast<std::size_t>(MISC_RATE) * 20;
	const auto drainFor = [&](const ChunkPlan& plan, VariantStream& stream)
	{
		std::vector<float> all;
		std::vector<float> chunk;
		for (std::size_t call = 0; all.size() < total * 2; ++call)
		{
			const std::size_t want = std::min(plan(call), total - all.size() / 2);
			chunk.assign(want * 2, 0.0f);
			REQUIRE(stream.read(chunk.data(), want) == want);
			all.insert(all.end(), chunk.begin(), chunk.end());
		}
		return all;
	};
	VariantStream a(song, 7, 2);
	VariantStream b(song, 7, 2);
	const std::vector<float> first = drainFor(fixedChunk(777), a);
	const std::vector<float> second = drainFor(randomChunks(3, 5000), b);
	CHECK(sameBits(first, second));

	// 20 秒のあいだ、どの 100 ミリ秒も無音にならない (継ぎ目で途切れない)
	const std::size_t window = MISC_RATE / 10;
	for (std::size_t at = 0; at + window <= total; at += window)
	{
		CHECK(rmsDbOf(first, at * 2, window * 2) > -60.0);
	}

	// 5 区間ぶん流れたあとの部品の並び。区間の継ぎ目でも next の規則を守る
	const std::vector<int>& started = a.startedParts();
	REQUIRE(started.size() >= 10);
	CHECK(started.front() == 0);
	for (std::size_t i = 1; i < started.size(); ++i)
	{
		INFO("started part " << i);
		CHECK(allowed(started[i - 1], started[i]));
	}
	// 違う種からは違う並び
	VariantStream c(song, 8, 2);
	static_cast<void>(drainFor(fixedChunk(4096), c));
	CHECK_FALSE(c.startedParts() == started);
	CHECK(a.position() == total);
}

TEST_CASE("VariantStream refuses a song without #variant", "[variant][modern]")
{
	const ModernSong plain = songOf(header() + "#track t chip=synth group=g\nO4 L4 C\n");
	CHECK_THROWS_AS(VariantStream(plain, 1, 2), std::invalid_argument);
	const ModernSong song = songOf(partsScript("#variant seed=1 count=4"));
	CHECK_THROWS_AS(VariantStream(song, 1, 0), std::invalid_argument);
}
