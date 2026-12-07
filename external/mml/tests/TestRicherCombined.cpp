/// @file TestRicherCombined.cpp
/// @brief 時間の扱い、synth の表現、空間 (名前付きリバーブ)、ローファイ、微分音を 1 曲で全部使い、
///        読み取りと SongLint に誤りが出ないこと、一括の描画とストリームのビット一致、描くたびに同じになることを確かめる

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

/// @param extra 先頭に足す指示の行 (空なら足さない)
std::string richerSong(const std::string& extra)
{
	return "#tempo 104.5\n#loop 2\n#tail 0.5\n#dots 2\n" + extra
		+ "#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69\n"
		"#reverb name=hall2 type=conv preset=hall rt60=0.8 predelay=10 wet=0.25\n"
		"#group drums gain=0\n#group bass gain=-2 hpf=30\n"
		"#group lead gain=-3 send=hall2:30 sat=tape drive=6 os=2 wow=8 flutter=3 bits=12\n"
		"#track kick chip=drums drum=kick group=drums\nO4 L4 [C C C C]2\n"
		"#track hat chip=drums drum=hat group=drums send=hall2:10\nO4 L12 [C C C C C C C C C C C C]2\n"
		"#track bass chip=synth voice=saw-bass group=bass tuning=off\n"
		"Xglide=60 Xretrig=on Xpenv=-100 Xpenvtime=80 O2 L8 C&G C4. R8 L12 C D E G4. A-&C4 R2\n"
		"#track lead chip=synth voice=square-lead group=lead\n"
		"Xvelcutsemi=24 Xvelamp=60 Xlfo2r=40 Xlfo2p=10 Xlfo2sync=8 L12 N69 N72 N74 N72 N70 N68 N69,4. R4 N74,2\n"
		"#track fast chip=synth voice=pluck group=lead tuning=off\nXrate=1.0143 O5 L8 C E G >C< G E C R\n";
}

ModernSongScript::ParseResult parseSong(const std::string& extra)
{
	auto parsed = ModernSongScript::parse(richerSong(extra));
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	return parsed;
}

} // namespace

TEST_CASE("A song that uses time, synth expression, named reverb, lofi and tuning has no lint errors", "[richer][lint][modern]")
{
	const SongValidation lint = MmlValidator::validateSong(richerSong(""));
	for (const auto& d : lint.diagnostics)
	{
		UNSCOPED_INFO(d.line << ":" << d.column << " " << d.message);
		CHECK(d.severity != DiagnosticSeverity::Error);
	}
}

TEST_CASE("A song that uses time, synth expression, named reverb, lofi and tuning streams the same bits as render()", "[richer][stream][modern]")
{
	auto parsed = parseSong("");
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(511), fixedChunk(4096), randomChunks(3, 1200), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), batch.mix.samples));
	}
}

TEST_CASE("A song that uses time, synth expression, named reverb, lofi and tuning renders the same PCM every time", "[richer][modern]")
{
	auto parsed = parseSong("");
	const ModernSong::Result first = parsed.song.render();
	const ModernSong::Result second = parsed.song.render();
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(hashPcm16(first.toPcm16(true)) == hashPcm16(second.toPcm16(true)));
	CHECK(sameBits(first.mix.samples, parseSong("").song.render().mix.samples));
}

TEST_CASE("In the combined song the tuning and the track rate each change the output", "[richer][modern]")
{
	const ModernSong::Result full = parseSong("").song.render();
	std::string untuned = richerSong("");
	untuned.replace(untuned.find("#tuning 0 9/8"), std::string("#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69\n").size(), "");
	auto flat = ModernSongScript::parse(untuned);
	REQUIRE(flat.ok());
	CHECK_FALSE(sameBits(full.mix.samples, flat.song.render().mix.samples));

	std::string normalRate = richerSong("");
	normalRate.replace(normalRate.find("Xrate=1.0143 "), std::string("Xrate=1.0143 ").size(), "");
	auto even = ModernSongScript::parse(normalRate);
	REQUIRE(even.ok());
	CHECK_FALSE(sameBits(full.mix.samples, even.song.render().mix.samples));
}
