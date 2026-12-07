/// @file TestMiscExamples.cpp
/// @brief 微分音、FM 音色、変奏、ドラム、NES の直流の例の曲と、音源ごとの出力 PCM のハッシュ (tests/modern_hashes.txt に追記した行)
/// @details 例の曲 (examples/*.mml) は、lint でエラーが出ず、ストリームが一括とビットまで同じで、記録のハッシュと同じ PCM になる。
///          記録の行が無いときは、見つからなかった行を標準出力に書く (TestModernHash.cpp と同じ。それを modern_hashes.txt の末尾に貼る)。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"
#include "ModernHashes.hpp"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifndef MITIRU_MML_EXAMPLES_DIR
#define MITIRU_MML_EXAMPLES_DIR "."
#endif
#ifndef MITIRU_MML_TEST_DIR
#define MITIRU_MML_TEST_DIR "."
#endif

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::string readExample(const std::string& name)
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream buffer;
	buffer << in.rdbuf();
	return buffer.str();
}

/// @brief MML_MODERN.md の、見出し heading の下にある最初のコードブロックの中身
std::string docExample(const std::string& heading)
{
	std::ifstream in(std::string(MITIRU_MML_TEST_DIR) + "/../MML_MODERN.md", std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string doc = buffer.str();
	const std::size_t head = doc.find(heading);
	REQUIRE(head != std::string::npos);
	const std::size_t open = doc.find("```\n", head);
	REQUIRE(open != std::string::npos);
	const std::size_t close = doc.find("```", open + 4);
	REQUIRE(close != std::string::npos);
	return doc.substr(open + 4, close - open - 4);
}

struct SourceCase
{
	std::string name;
	std::string text;
};

std::string one(const std::string& extra, const std::string& track, const std::string& mml)
{
	return "#tempo 120\n#limiter off\n#tail 0.5\n" + extra + "#track t " + track + " group=g\n" + mml + "\n";
}

} // namespace

TEST_CASE("The new example songs lint clean, stream the same bits and render the recorded PCM", "[misc][modern][examples][hash]")
{
	for (const char* name : {"microtonal_scale", "fm_custom_voices", "variant_parts", "drums_velocity_tone", "nes_dcblock"})
	{
		INFO("example " << name);
		const std::string text = readExample(name);
		const SongValidation lint = MmlValidator::validateSong(text);
		for (const auto& d : lint.diagnostics)
		{
			UNSCOPED_INFO(d.text());
		}
		CHECK_FALSE(lint.hasErrors());

		auto parsed = ModernSongScript::parse(text);
		for (const std::string& error : parsed.errors) UNSCOPED_INFO(error);
		REQUIRE(parsed.ok());
		const auto first = parsed.song.render();
		const auto second = parsed.song.render();
		CHECK(sameBits(first.mix.samples, second.mix.samples));
		CHECK(peakOfStereo(first.mix) > 0.0);
		CHECK(peakOfStereo(first.mix) <= 0.9999);
		for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(5, 3000)})
		{
			ModernSongStream stream(parsed.song);
			CHECK(sameBits(drain(stream, plan), first.mix.samples));
		}
		const auto pcm = first.toPcm16(true);
		const std::string hash = hashPcm16(pcm);
		std::cout << "example " << name << " " << pcm.size() / 2 << " " << hash << std::endl;
		const ModernHashEntry* expected = findModernHash(name);
		if (expected == nullptr)
		{
			FAIL_CHECK("no recorded hash for " << name);
			continue;
		}
		CHECK(expected->frames == pcm.size() / 2);
		CHECK(expected->sha256 == hash);
	}
}

TEST_CASE("The new sound sources render the recorded PCM", "[misc][modern][hash]")
{
	const std::string sine = "#fmvoice name=v chip=opm algo=4 fb=3 op1=tl:22,ar:31,d1r:10,mul:3 op2=tl:0,ar:31,d1r:6,rr:6,mul:1 op3=tl:127 op4=tl:127\n";
	const std::vector<SourceCase> cases = {
		{"tuning_synth_19edo", one("#tuning edo=19\n", "chip=synth voice=square-lead", "O4 L4 N60 N64 N67 N70 'CEG'")},
		{"tuning_synth_ji7", one("#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69\n", "chip=synth voice=pad", "L4 N69 N72 N74 N72 N70 N68 N69")},
		{"tuning_opm_19edo", one("#tuning edo=19\n" + sine, "chip=opm voice=v", "L4 N57 N62 N69 N74")},
		{"fmvoice_opm", one(sine, "chip=opm voice=v", "L8 V15 @v O4 A >C E< A V8 A >C E< A")},
		{"fmvoice_opna", one("#fmvoice name=v chip=opna algo=4 fb=4 pms=2 ams=1 lfo=4 vel=5 velmod=1 op1=tl:20,ar:31,d1r:9,mul:2,dt1:1 op2=tl:0,ar:31,d1r:5,rr:6 op3=tl:30,ar:28,mul:3 op4=tl:2,ar:31,d1r:7,rr:6,dt1:5\n",
			"chip=opna voice=v", "L8 V15 O3 A >C E< A V9 A >C E< A")},
		{"fmvoice_opl3", one("#fmvoice name=v chip=opl3 algo=0 fb=4 pan=right deepvib=on op1=tl:22,ar:15,d1r:9,mul:3,vib:on op2=tl:0,ar:15,d1r:6,rr:5,wave:1\n",
			"chip=opl3 voice=v", "L8 V15 O4 A >C E< A V9 A >C E< A")},
		{"drum_snare_vel", one("", "chip=drums drum=snare", "O4 Xvel=on L8 V15 C V9 C V5 C V15 C")},
		{"drum_kick_vel", one("", "chip=drums drum=kick", "O4 Xvel=on L8 V15 C V8 C V4 C V15 C")},
		{"drum_hat_band", one("", "chip=drums drum=hat", "O4 Xhpcut=2500 Xlpcut=4000 L8 C C C C C C C C")},
		{"nes_dcblock", one("", "chip=nes ch=pulse1 dcblock=4", "R4 O4 L8 A >C E C< A R")},
	};
	for (const SourceCase& c : cases)
	{
		INFO("source " << c.name);
		auto parsed = ModernSongScript::parse(c.text);
		for (const std::string& error : parsed.errors) UNSCOPED_INFO(error);
		REQUIRE(parsed.ok());
		const auto first = parsed.song.render();
		const auto second = parsed.song.render();
		const std::string hash = hashPcm16(first.toPcm16(false));
		CHECK(hash == hashPcm16(second.toPcm16(false)));
		std::cout << "source " << c.name << " " << first.mix.frames() << " " << hash << std::endl;
		const ModernHashEntry* expected = findSourceHash(c.name);
		if (expected == nullptr)
		{
			FAIL_CHECK("no recorded hash for " << c.name);
			continue;
		}
		CHECK(expected->frames == first.mix.frames());
		CHECK(expected->sha256 == hash);
		CHECK(peakOfStereo(first.mix) > 0.0);
	}
}

TEST_CASE("The #fmvoice example in MML_MODERN.md (written over two lines) reads and plays like the one-line form", "[misc][modern][examples][fmvoice]")
{
	const std::string example = docExample("## FM 音色を書く");
	REQUIRE(example.find("#fmvoice") != std::string::npos);
	const SongValidation lint = MmlValidator::validateSong(example);
	for (const auto& d : lint.diagnostics)
	{
		UNSCOPED_INFO(d.text());
	}
	CHECK_FALSE(lint.hasErrors());

	// 字下げした 2 行目を、1 つの空白でつないだ 1 行の形と、同じビットで描ける
	const std::size_t newline = example.find('\n');
	const std::size_t second = example.find_first_not_of(" \t", newline + 1);
	REQUIRE(newline != std::string::npos);
	REQUIRE(second > newline + 1);
	REQUIRE(example.compare(second, 4, "op1=") == 0);
	const std::string oneLine = example.substr(0, newline) + " " + example.substr(second);
	auto split = ModernSongScript::parse(example);
	auto joined = ModernSongScript::parse(oneLine);
	for (const std::string& error : split.errors) UNSCOPED_INFO(error);
	REQUIRE(split.ok());
	REQUIRE(joined.ok());
	CHECK(sameBits(split.song.render().mix.samples, joined.song.render().mix.samples));
}

TEST_CASE("A #fmvoice continuation line reports problems at its own line and column", "[misc][modern][fmvoice][lint]")
{
	const std::string text = "#fmvoice name=a chip=opm algo=4\n"
		"    op1=tl:0 op2=tl:200\n"
		"\top3=tl:0 op4=tl:300\n"
		"#track t chip=opm\nO4 A\n";
	const SongValidation lint = MmlValidator::validateSong(text);
	std::vector<SongDiagnostic> errors;
	for (const auto& d : lint.diagnostics)
	{
		if (d.severity == DiagnosticSeverity::Error)
		{
			errors.push_back(d);
		}
	}
	for (const auto& e : errors)
	{
		UNSCOPED_INFO(e.text());
	}
	REQUIRE(errors.size() == 2);
	CHECK(errors[0].line == 2);
	CHECK(errors[0].column == 21);
	CHECK(errors[1].line == 3);
	CHECK(errors[1].column == 18);
}

TEST_CASE("An indented MML line after #fmvoice is not taken for a continuation", "[misc][modern][fmvoice]")
{
	const std::string voice = "#fmvoice name=a chip=opm op1=tl:0 op2=tl:127 op3=tl:127 op4=tl:127\n";
	const std::string text = "#tempo 120\n#limiter off\n#track t chip=opm voice=a group=g\n" + voice + "  Xmods=on O4 L4 A\n  O4 A\n";
	const SongTextResult read = SongText::parse(text);
	REQUIRE(read.tracks.size() == 1);
	CHECK(read.tracks[0].mml.find("O4 L4 A") != std::string::npos);
	CHECK(read.tracks[0].mml.find("Xmods=on") != std::string::npos);
}
