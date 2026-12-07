/// @file TestModernChips2.cpp
/// @brief Game Boy、SCC、SID を曲のテキストから選ぶ読み取りと、ModernSong での鳴り方、examples/ の曲の検査

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ChipHashes.hpp"
#include "ChipSongs.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <fstream>
#include <iostream>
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

std::string readExample(const std::string& name)
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
	std::ostringstream out;
	out << in.rdbuf();
	return out.str();
}

bool contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

bool anyContains(const std::vector<std::string>& lines, const std::string& part)
{
	for (const auto& line : lines)
	{
		if (contains(line, part))
		{
			return true;
		}
	}
	return false;
}

} // namespace

TEST_CASE("Song text selects Game Boy, SCC and SID with their names", "[mml][chips2][grammar]")
{
	const auto parsed = SongText::parse(
		"#track a chip=gb ch=wave voice=sine\nO3 C\n"
		"#track b chip=dmg ch=pulse2 voice=duty75\nO4 C\n"
		"#track c chip=scc voice=reed\nO4 C\n"
		"#track d chip=k051649 voice=9 ch=4\nO4 C\n"
		"#track e chip=sid voice=brass\nO4 C\n"
		"#track f chip=8580 voice=pluck\nO4 C\n"
		"#track g chip=6581\nO4 C\n"
		"#track h chip=gameboy ch=noise voice=short\nO4 C\n");
	REQUIRE(parsed.errors.empty());
	REQUIRE(parsed.tracks.size() == 8);
	CHECK(parsed.tracks[0].kind == ChipKind::GameBoy);
	CHECK(parsed.tracks[0].channel == GbApuDriver::WAVE);
	CHECK(parsed.tracks[0].voice == 4);
	CHECK(parsed.tracks[1].kind == ChipKind::GameBoy);
	CHECK(parsed.tracks[1].channel == GbApuDriver::PULSE_2);
	CHECK(parsed.tracks[1].voice == 3);
	CHECK(parsed.tracks[2].kind == ChipKind::Scc);
	CHECK(parsed.tracks[2].voice == 9);
	CHECK(parsed.tracks[3].kind == ChipKind::Scc);
	CHECK(parsed.tracks[3].channel == 4);
	CHECK(parsed.tracks[4].kind == ChipKind::Sid);
	CHECK(parsed.tracks[4].voice == 9);
	CHECK(parsed.tracks[5].kind == ChipKind::Sid8580);
	CHECK(parsed.tracks[5].voice == 8);
	CHECK(parsed.tracks[6].kind == ChipKind::Sid);
	CHECK(parsed.tracks[7].channel == GbApuDriver::NOISE);
	CHECK(parsed.tracks[7].voice == 1);
}

TEST_CASE("Song text rejects voices and chips the new chips do not have", "[mml][chips2][grammar]")
{
	const auto badVoice = SongText::parse("#track a chip=scc voice=10\nC\n#track b chip=sid voice=nosuch\nC\n#track c chip=gb voice=6\nC\n");
	CHECK(badVoice.errors.size() == 3);
	// Game Boy は音色の番号の意味がチャンネルで違うので、ch= があれば範囲を確かめる
	const auto gbVoices = SongText::parse(
		"#track a chip=gb ch=pulse1 voice=sine\nC\n"
		"#track b chip=gb ch=noise voice=duty75\nC\n"
		"#track c chip=gb ch=wave voice=organ\nC\n"
		"#track d chip=gb ch=pulse2 voice=duty75\nC\n"
		"#track e chip=gb ch=noise voice=short\nC\n");
	CHECK(gbVoices.errors.size() == 2);
	const auto badChip = SongText::parse("#track a chip=sid6581x\nC\n");
	REQUIRE(badChip.errors.size() == 1);
	CHECK(contains(badChip.errors[0], "gb、scc、sid、sid8580"));
}

TEST_CASE("ChipSong plays the new chips on separate chips and reports running out of channels", "[mml][chips2][grammar]")
{
	const auto ok = ChipSong::build("#track chip=gb ch=pulse1\nO4 C\n#track chip=gb ch=pulse2\nO4 E\n#track chip=scc\nO4 G\n#track chip=sid\nO4 C\n#track chip=sid8580\nO4 E\n");
	REQUIRE(ok.ok());
	REQUIRE(ok.sequencer->chipCount() == 4); // gb、scc、sid、sid8580 は別のチップ
	const auto tooMany = ChipSong::build("#track chip=sid\nC\n#track chip=sid\nC\n#track chip=sid\nC\n#track chip=sid\nC\n");
	CHECK_FALSE(tooMany.ok());
}

TEST_CASE("Lint reports notes outside the range of the new chips", "[mml][chips2][lint]")
{
	const auto warningsOf = [](const std::string& text)
	{
		return MmlValidator::validateSong(text).texts(DiagnosticSeverity::Warning);
	};
	// Game Boy の矩形波は分周比が 2048 までで、64 Hz (C2 の少し下) より低い音は出ない
	CHECK(anyContains(warningsOf("#track a chip=gb ch=pulse1\nO1 C\n"), "音域"));
	CHECK(warningsOf("#track a chip=gb ch=pulse1\nO4 C\n#track b chip=gb ch=wave\nO1 C\n").empty());
	// SCC の音域は 12 bit の周期の上限 (27 Hz 付近) から、周期が 10 になる高さまで
	const auto sccRange = SongLint::noteRange(SongText::parse("#track a chip=scc\nC\n").tracks[0]);
	REQUIRE(sccRange.has_value());
	CHECK(sccRange->low >= 20);  // 12 bit の周期の上限 (27 Hz 付近)
	CHECK(sccRange->high >= 100); // 周期が 10 を割るまで
	CHECK(warningsOf("#track a chip=scc\nO1 C O5 C\n").empty());
	// SID は 16 bit の周波数レジスタで広く、noise の音色は音程を見ない
	CHECK(warningsOf("#track a chip=sid voice=pulse\nO2 C O6 C\n#track b chip=sid voice=noise\nO1 C\n").empty());
}

TEST_CASE("ModernSong keeps the existing chip numbers and mixes the new chips with OPNA SSG", "[mml][chips2]")
{
	CHECK(static_cast<int>(ModernSong::ChipKind::Nes) == 10);
	CHECK(static_cast<int>(ModernSong::ChipKind::GameBoy) == 11);
	CHECK(static_cast<int>(ModernSong::ChipKind::Sid8580) == 14);
	CHECK(ModernSong::CHIP_KIND_COUNT == 15);

	// OPNA の SSG のチャンネルの取り合いの区分が、新しいチップの番号と重ならない
	auto parsed = ModernSongScript::parse(
		"#tail 0.2\n#track a chip=opna-ssg\nO4 C D E\n#track b chip=sid8580\nO4 C D E\n#track c chip=sid\nO4 E F G\n"
		"#track d chip=scc ch=4\nO4 C\n#track e chip=gb ch=wave\nO3 C\n");
	REQUIRE(parsed.ok());
	const auto result = parsed.song.render();
	CHECK(peakOfStereo(result.mix) > 0.01);
}

TEST_CASE("Example songs for the new chips parse, lint clean, render the same twice and stream the same bits", "[mml][chips2][examples]")
{
	struct Example
	{
		const char* name;
		const char* hashName; ///< ChipSong で鳴らす曲の記録 (ModernSongScript だけの曲は nullptr)
	};
	const Example examples[] = {
		{"chips_gameboy", "example_gb"},
		{"chips_scc", "example_scc"},
		{"chips_sid", "example_sid"},
		{"chips_modern_mix", nullptr},
	};
	for (const auto& example : examples)
	{
		INFO(example.name);
		const std::string text = readExample(example.name);
		REQUIRE_FALSE(text.empty());

		const SongValidation lint = MmlValidator::validateSong(text);
		for (const auto& d : lint.diagnostics)
		{
			FAIL_CHECK(d.text());
		}

		auto parsed = ModernSongScript::parse(text);
		REQUIRE(parsed.ok());
		const auto first = parsed.song.render();
		const auto second = parsed.song.render();
		CHECK(hashPcm16(first.toPcm16(true)) == hashPcm16(second.toPcm16(true)));
		CHECK(peakOfStereo(first.mix) > 0.01);
		CHECK(peakOfStereo(first.mix) <= 0.9999);

		for (const auto& plan : {fixedChunk(511), fixedChunk(4096), fixedChunk(WHOLE_SONG), randomChunks(31, 3000)})
		{
			ModernSongStream stream(parsed.song);
			CHECK(sameBits(drain(stream, plan), first.mix.samples));
		}

		if (example.hashName != nullptr)
		{
			const auto chipSong = ChipSong::build(text);
			REQUIRE(chipSong.ok());
			const RenderedHash h = hashRender(*chipSong.sequencer);
			const ChipHashEntry* expected = findChipHash(example.hashName);
			REQUIRE(expected != nullptr);
			INFO("frames " << h.frames << " sha256 " << h.sha256);
			CHECK(h.frames == expected->frames);
			CHECK(h.sha256 == expected->sha256);
		}
	}
}

TEST_CASE("Print example hashes for the new chips", "[.emit]")
{
	const std::pair<const char*, const char*> examples[] = {
		{"chips_gameboy", "example_gb"}, {"chips_scc", "example_scc"}, {"chips_sid", "example_sid"}};
	for (const auto& [name, hashName] : examples)
	{
		const auto chipSong = ChipSong::build(readExample(name));
		const RenderedHash h = hashRender(*chipSong.sequencer);
		std::cout << "EMIT {\"" << hashName << "\", " << h.frames << "u, \"" << h.sha256 << "\"},\n";
	}
}
