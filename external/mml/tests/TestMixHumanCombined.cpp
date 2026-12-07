/// @file TestMixHumanCombined.cpp
/// @brief ミックス段 (#reverb、#group drive=、send=) と、人間らしい演奏 (#humanize、double=、Xvary) を 1 曲で全部使い、
///        一括の描画とストリームのビットが一致することと、描くたびに同じになることを確かめる

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cstddef>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

/// @param humanize 先頭の #humanize の行 (空なら揺らさない)
std::string combinedSong(const std::string& humanize)
{
	return "#tempo 128\n#loop 2\n#tail 0.5\n" + humanize
		+ "#reverb type=hall predelay=20 hpf=150 wet=0.3\n"
		"#delay beats=0.75 feedback=0.35 pingpong=on\n"
		"#group bass gain=-1 drive=6 hpf=30\n#group lead gain=-3 width=1.3\n#group drums gain=0\n"
		"#duck target=bass by=kick depth=-8 attack=3 release=140\n"
		"#track kick chip=drums drum=kick group=drums humanize=time:3,vel:8\nO4 L4 [CCCC]2\n"
		"#track hat chip=drums drum=hat group=drums send=reverb:20\nO4 L8 [Xvary=25 C C C C]4\n"
		"#track bass chip=synth voice=saw-bass group=bass send=delay:15 double=12,7,-8,50,150\nO2 L8 [C C >C< C]2 [A- A- >A-< A-]2\n"
		"#track lead chip=synth voice=square-lead group=lead send=reverb:40,delay:20 double=18,-9,-7,-70\nO5 L8 E G A B >C4 <B A G E4 R4\n"
		"#track arp chip=opm voice=lead pan=left group=lead\nO5 L16 C E G >C< G E C R4\n";
}

ModernSongScript::ParseResult parseSong(const std::string& humanize)
{
	auto parsed = ModernSongScript::parse(combinedSong(humanize));
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	return parsed;
}

const StereoBuffer& stemOf(const ModernSong::Result& result, const std::string& name)
{
	for (const auto& stem : result.stems)
	{
		if (stem.name == name)
		{
			return stem.audio;
		}
	}
	FAIL("no stem named " << name);
	return result.mix;
}

} // namespace

TEST_CASE("A song with humanize, hall reverb, group drive, double= and send= streams the same bits as render()", "[mix][human][stream][modern]")
{
	auto parsed = parseSong("#humanize time=6 vel=10 seed=7\n");
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(511), fixedChunk(4096), randomChunks(3, 1200), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), batch.mix.samples));
	}
}

TEST_CASE("A song with humanize, hall reverb, group drive, double= and send= renders the same PCM every time", "[mix][human][modern]")
{
	auto parsed = parseSong("#humanize time=6 vel=10 seed=7\n");
	const ModernSong::Result first = parsed.song.render();
	const ModernSong::Result second = parsed.song.render();
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(hashPcm16(first.toPcm16(true)) == hashPcm16(second.toPcm16(true)));

	auto reparsed = parseSong("#humanize time=6 vel=10 seed=7\n");
	CHECK(sameBits(first.mix.samples, reparsed.song.render().mix.samples));
}

TEST_CASE("In the combined song every feature changes the output on its own", "[mix][human][modern]")
{
	auto humanized = parseSong("#humanize time=6 vel=10 seed=7\n");
	auto plain = parseSong("");
	const ModernSong::Result a = humanized.song.render();
	const ModernSong::Result b = plain.song.render();

	// 揺れは、送りのバスに入る単独の描きにも同じ時刻の差として届く (戻りのステムも変わる)
	CHECK_FALSE(sameBits(a.mix.samples, b.mix.samples));
	CHECK_FALSE(sameBits(stemOf(a, "send_reverb").samples, stemOf(b, "send_reverb").samples));
	CHECK_FALSE(sameBits(stemOf(a, "send_delay").samples, stemOf(b, "send_delay").samples));

	// 別の seed では別の揺れになる
	auto otherSeed = parseSong("#humanize time=6 vel=10 seed=8\n");
	CHECK_FALSE(sameBits(a.mix.samples, otherSeed.song.render().mix.samples));
}
