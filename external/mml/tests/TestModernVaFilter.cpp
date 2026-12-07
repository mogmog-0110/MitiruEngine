/// @file TestModernVaFilter.cpp
/// @brief synth の非線形フィルター (Xftype=ladder、diode)、入力の歪み (Xfdrive)、アクセント (Xaccent ほか) の検査
/// @details 明るさは、1 サンプルの差分の RMS と元の RMS の比で測る。高い音が多いほど大きい。

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr double RATE = 44100.0;

std::vector<float> render(const std::string& mml)
{
	const std::string text = "#tempo 120\n#limiter off\n#dither off\n#tail 0.2\n#track t chip=synth group=g\n" + mml + "\n";
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.errors.empty());
	return monoOf(parsed.song.render().mix);
}

double rms(const std::vector<float>& x, std::size_t from, std::size_t to)
{
	double s = 0.0;
	to = std::min(to, x.size());
	for (std::size_t i = from; i < to; ++i)
	{
		s += static_cast<double>(x[i]) * static_cast<double>(x[i]);
	}
	return std::sqrt(s / static_cast<double>(std::max<std::size_t>(1, to - from)));
}

/// @brief 1 サンプルの差分の RMS と元の RMS の比。高い音が多いほど大きい
double brightness(const std::vector<float>& x, std::size_t from, std::size_t to)
{
	std::vector<float> d;
	to = std::min(to, x.size());
	for (std::size_t i = from + 1; i < to; ++i)
	{
		d.push_back(x[i] - x[i - 1]);
	}
	return rms(d, 0, d.size()) / std::max(rms(x, from, to), 1e-9);
}

std::size_t at(double sec)
{
	return static_cast<std::size_t>(sec * RATE);
}

const char* const SAW = "Xwave=saw Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xfenv=0 Xfkey=0 Xatk=2 Xdec=0 Xsus=100 Xrel=10 ";

} // namespace

TEST_CASE("ladder: カットオフを下げると高い音が減り、どの値でも有限", "[modern][vafilter]")
{
	const auto open = render(std::string(SAW) + "Xftype=ladder Xres=30 Xcutoff=8000 O3 L2 C");
	const auto shut = render(std::string(SAW) + "Xftype=ladder Xres=30 Xcutoff=400 O3 L2 C");
	REQUIRE(brightness(shut, at(0.1), at(0.9)) < 0.5 * brightness(open, at(0.1), at(0.9)));
	const auto loud = render(std::string(SAW) + "Xftype=ladder Xres=100 Xfdrive=24 Xcutoff=20>20000/1 O2 L1 C");
	for (float s : loud)
	{
		REQUIRE(std::isfinite(s));
		REQUIRE(std::abs(s) < 4.0f);
	}
}

TEST_CASE("diode: レゾナンス 100 で端から端まで動かしても有限で、低いカットオフでは暗い", "[modern][vafilter]")
{
	const auto sweep = render(std::string(SAW) + "Xftype=diode Xres=100 Xcutoff=20>20000/1 O2 L1 C");
	for (float s : sweep)
	{
		REQUIRE(std::isfinite(s));
		REQUIRE(std::abs(s) < 4.0f);
	}
	const auto open = render(std::string(SAW) + "Xftype=diode Xres=40 Xcutoff=6000 O2 L2 C");
	const auto shut = render(std::string(SAW) + "Xftype=diode Xres=40 Xcutoff=300 O2 L2 C");
	REQUIRE(brightness(shut, at(0.1), at(0.9)) < 0.5 * brightness(open, at(0.1), at(0.9)));
}

TEST_CASE("Xfdrive: 入力を強くすると倍音が増える (ladder)", "[modern][vafilter]")
{
	const std::string base = "Xwave=sine Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xfenv=0 Xfkey=0 Xatk=2 Xdec=0 Xsus=100 Xrel=10 Xftype=ladder Xres=10 Xcutoff=12000 ";
	const auto clean = render(base + "Xfdrive=0 O3 L2 A");
	const auto driven = render(base + "Xfdrive=24 O3 L2 A");
	REQUIRE(brightness(driven, at(0.1), at(0.9)) > 1.3 * brightness(clean, at(0.1), at(0.9)));
}

TEST_CASE("アクセント: 続けて打つほど明るく、アクセントの無い音より明るい (diode)", "[modern][vafilter]")
{
	const std::string base = std::string(SAW) + "Xftype=diode Xres=70 Xcutoff=350 Xfenv=24 Xfatk=1 Xfdec=1000 Xfsus=0 Xdec=0 Xsus=100 ";
	const std::string notes = "O2 L16 C C C C C C C C";
	const auto plain = render(base + "Xaccent=0 V15 " + notes);
	const auto accented = render(base + "Xaccent=12 Xaccdec=200 Xaccamt=24 Xacctau=60 V15 " + notes);
	const double step = 60.0 / 120.0 / 4.0;
	// アクセントは減衰が短いため、音全体では普通の音より暗くなりうる。掃き上げが最大になる音の頭の 15 ms で比べる。
	const double firstPlain = brightness(plain, at(0.002), at(0.017));
	const double firstAcc = brightness(accented, at(0.002), at(0.017));
	const double lastAcc = brightness(accented, at(7 * step + 0.002), at(7 * step + 0.017));
	REQUIRE(lastAcc > firstAcc);
	REQUIRE(lastAcc > firstPlain);
}

TEST_CASE("Xaccent: しきい値より弱い音はアクセントにならない (書かない曲と同じ)", "[modern][vafilter]")
{
	const std::string base = std::string(SAW) + "Xftype=diode Xres=70 Xcutoff=350 Xfenv=24 Xfatk=1 Xfdec=1000 Xfsus=0 ";
	const auto without = render(base + "V8 O2 L8 C C C C");
	const auto weak = render(base + "Xaccent=12 Xaccamt=24 V8 O2 L8 C C C C");
	REQUIRE(without == weak);
}

TEST_CASE("アクセント: 長く空けると、積み上がったコンデンサが放電して最初の音と同じ明るさに戻る (diode)", "[modern][vafilter]")
{
	const std::string base = std::string(SAW) + "Xftype=diode Xres=70 Xcutoff=350 Xfenv=24 Xfatk=1 Xfdec=1000 Xfsus=0 "
		"Xaccent=12 Xaccdec=200 Xaccamt=24 Xacctau=60 V15 ";
	const auto x = render(base + "O2 L16 C C C C C C C C R1 C");
	const double step = 60.0 / 120.0 / 4.0;
	const double first = brightness(x, at(0.002), at(0.017));
	const double built = brightness(x, at(7 * step + 0.002), at(7 * step + 0.017));
	const double after = brightness(x, at(24 * step + 0.002), at(24 * step + 0.017));
	REQUIRE(built > first);
	REQUIRE(std::abs(after - first) < 0.25 * (built - first));
}
