/// @file TestMiscNesDc.cpp
/// @brief NES の直流 (dcblock=) の検査
/// @details 何も鳴らさない間の NES の APU が出す直流と、曲頭の段差。dcblock=<Hz> を書くと、直流を除く高域通過が最初のサンプルを 0 に合わせて掛かること。
///          書かない曲は従来と変わらないこと (ChipHashes.hpp と modern_hashes.txt の既存の行が確かめる)、音が鳴るときの音量が変わらないこと、
///          ストリームとのビット一致。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::string nesSong(const std::string& attributes, const std::string& mml)
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.5\n#track n chip=nes ch=pulse1 group=g " + attributes + "\n" + mml + "\n";
}

double peakAbs(const std::vector<float>& x, std::size_t from, std::size_t count)
{
	double p = 0.0;
	for (std::size_t i = from; i < from + count && i < x.size(); ++i)
	{
		p = std::max(p, std::fabs(static_cast<double>(x[i])));
	}
	return p;
}

} // namespace

TEST_CASE("dcblock= removes the DC of a silent NES from the first sample", "[nes][modern]")
{
	const std::string silence = "R1 R1";
	const std::vector<float> plain = monoOf(miscRender(nesSong("", silence)).mix);
	const std::vector<float> blocked = monoOf(miscRender(nesSong("dcblock=4", silence)).mix);

	const auto head = static_cast<std::size_t>(0.05 * MISC_RATE);
	const double plainHead = peakAbs(plain, 0, head);
	const double blockedHead = peakAbs(blocked, 0, head);
	const double blockedAll = peakAbs(blocked, 0, blocked.size());
	INFO("silent NES, first 50 ms peak: default " << plainHead << ", dcblock=4 " << blockedHead << "; dcblock=4 whole render " << blockedAll);
	WARN("silent NES, first 50 ms peak: default " << plainHead << ", dcblock=4 " << blockedHead << "; dcblock=4 whole render " << blockedAll);
	CHECK(blockedHead < 1.0e-3);
	CHECK(blockedAll < 1.0e-3);
}

TEST_CASE("dcblock= does not change how loud a note is", "[nes][modern]")
{
	const std::string note = "R1 O4 L2 V13 A R1";
	const std::vector<float> plain = monoOf(miscRender(nesSong("", note)).mix);
	const std::vector<float> blocked = monoOf(miscRender(nesSong("dcblock=4", note)).mix);
	const auto start = static_cast<std::size_t>(2.2 * MISC_RATE);
	const auto count = static_cast<std::size_t>(0.6 * MISC_RATE);
	// 直流を除いた高域通過 (4 Hz) は、440 Hz の矩形波の音量をほとんど変えない
	const double dPlain = rmsDbOf(plain, start, count);
	const double dBlocked = rmsDbOf(blocked, start, count);
	INFO("rms: default " << dPlain << " dB, dcblock=4 " << dBlocked << " dB");
	CHECK(dPlain > -40.0);
	CHECK(std::abs(dPlain - dBlocked) < 3.0);                                     // 直流の分だけ RMS が変わる (直流を除くと小さくなる)
	CHECK(std::abs(peakHzAt(blocked, 2.2, 0.6) - peakHzAt(plain, 2.2, 0.6)) < 2.0);
}

TEST_CASE("dcblock= is accepted only on NES tracks and in a sensible range", "[nes][modern][lint]")
{
	{
		const std::string t = "#track t chip=synth dcblock=4\nC\n";
		const auto problems = SongText::parse(t).problems;
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].line == 1);
		CHECK(problems[0].message.find("chip=nes") != std::string::npos);
	}
	{
		const std::string t = "#track t chip=nes dcblock=900\nC\n";
		const auto problems = SongText::parse(t).problems;
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == static_cast<int>(t.find("dcblock=") + 1));
	}
	CHECK(SongText::parse("#track t chip=nes dcblock=4\nC\n").problems.empty());
}

TEST_CASE("A song with dcblock= is deterministic and streams the same bits", "[nes][modern][stream]")
{
	const std::string text = "#tempo 132\n#limiter off\n#dither off\n#tail 0.5\n#group g hpf=60\n"
		"#track a chip=nes ch=pulse1 voice=duty25 vol=13 group=g dcblock=4\nR2 O5 L8 E G A >C< B A G E\n"
		"#track b chip=nes ch=triangle group=g dcblock=4\nR2 O2 L4 A A F F\n"
		"#track c chip=nes ch=noise voice=short vol=6 group=g dcblock=4\nR2 L8 [C R C C]4\n";
	const auto first = miscRender(text);
	const auto second = miscRender(text);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	requireStreamMatches(text);
}
