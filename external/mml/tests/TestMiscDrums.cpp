/// @file TestMiscDrums.cpp
/// @brief drums の Xvel (ベロシティを音色にも効かせる) と、ハイハットとシンバルの帯域 (Xhpcut、Xlpcut) の検査
/// @details Xvel を書かない曲と、Xvel=on でも最大の V15 の音は従来と 1 ビットも変わらないこと、弱い音でスナッピーとクリックが減ること、
///          ハイハットとシンバルの既定のエネルギーが 8 kHz 以上に偏る (原因は固定の高域通過と、Xtone の動く幅の狭さ) ことと、
///          Xhpcut と Xlpcut でその重心を下げられること、ストリームとのビット一致。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::string drumSong(const std::string& drum, const std::string& mml)
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 1.0\n#track d chip=drums drum=" + drum + " group=g\n" + mml + "\n";
}

std::vector<float> render(const std::string& drum, const std::string& mml)
{
	return monoOf(miscRender(drumSong(drum, mml)).mix);
}

/// @brief パワー (振幅の 2 乗) で重みを付けた周波数の重心 (Hz)
double powerCentroidHz(const Spectrum& s)
{
	double weighted = 0.0;
	double total = 0.0;
	for (std::size_t k = 1; k < s.mag.size(); ++k)
	{
		const double p = s.mag[k] * s.mag[k];
		weighted += p * static_cast<double>(k);
		total += p;
	}
	return total > 0.0 ? weighted / total * s.binHz : 0.0;
}

/// @brief 発音の頭から count サンプルのスペクトル
Spectrum head(const std::vector<float>& mono, std::size_t count)
{
	return spectrumOf(mono, 0, count, MISC_RATE);
}

} // namespace

TEST_CASE("Xvel off, and Xvel on at the maximum V, leave the drums bit-identical", "[drums][modern]")
{
	for (const char* drum : {"kick", "snare", "hat", "openhat", "tom", "clap", "rim", "cymbal"})
	{
		INFO("drum " << drum);
		const auto plain = miscRender(drumSong(drum, "O4 L4 V15 C R C C"));
		const auto off = miscRender(drumSong(drum, "O4 Xvel=off L4 V15 C R C C"));
		const auto on = miscRender(drumSong(drum, "O4 Xvel=on L4 V15 C R C C"));
		CHECK(sameBits(plain.mix.samples, off.mix.samples));
		CHECK(sameBits(plain.mix.samples, on.mix.samples));
	}
}

TEST_CASE("Xvel on makes a soft snare less snappy and a soft kick less clicky", "[drums][modern]")
{
	// 同じ音量 (V6) で、Xvel の有無だけを比べる。スナッピー (ノイズ) が減ると 3 kHz 以上の割合が下がる
	{
		const auto off = render("snare", "O4 L4 V6 C");
		const auto on = render("snare", "O4 Xvel=on L4 V6 C");
		const double hfOff = bandRatio(head(off, 4096), 3000.0, 22050.0);
		const double hfOn = bandRatio(head(on, 4096), 3000.0, 22050.0);
		INFO("snare 3 kHz+ share: off " << hfOff << ", on " << hfOn);
		WARN("snare V6 3 kHz+ share: off " << hfOff << ", on " << hfOn);
		CHECK(hfOn < hfOff * 0.85);
		CHECK(rmsDbOf(on, 0, 4096) > rmsDbOf(off, 0, 4096) - 8.0);     // 消えるのは一部で、音は鳴る
	}
	// キックのクリックは発音の最初の 2 ミリ秒のノイズ。頭の 128 サンプルの 3 kHz 以上の割合で測る
	{
		const auto off = render("kick", "O4 L4 V6 C");
		const auto on = render("kick", "O4 Xvel=on L4 V6 C");
		const double hfOff = bandRatio(head(off, 128), 3000.0, 22050.0);
		const double hfOn = bandRatio(head(on, 128), 3000.0, 22050.0);
		INFO("kick head 3 kHz+ share: off " << hfOff << ", on " << hfOn);
		WARN("kick V6 head 3 kHz+ share: off " << hfOff << ", on " << hfOn);
		CHECK(hfOn < hfOff * 0.8);
	}
	// ベロシティが強いほど、スナッピーが多い
	{
		const auto soft = render("snare", "O4 Xvel=on L4 V5 C");
		const auto loud = render("snare", "O4 Xvel=on L4 V15 C");
		CHECK(bandRatio(head(soft, 4096), 3000.0, 22050.0) < bandRatio(head(loud, 4096), 3000.0, 22050.0));
	}
}

TEST_CASE("The default hats and cymbal put most of their energy above 8 kHz, and Xtone does not move it", "[drums][modern]")
{
	for (const char* drum : {"hat", "openhat", "cymbal"})
	{
		INFO("drum " << drum);
		for (const int tone : {0, 25, 60})
		{
			const auto x = render(drum, "O4 Xtone=" + std::to_string(tone) + " L4 V15 C");
			const Spectrum s = head(x, 8192);
			INFO("Xtone " << tone << ": above 8 kHz " << bandRatio(s, 8000.0, 22050.0) << ", centroid " << powerCentroidHz(s));
			WARN(drum << " Xtone " << tone << ": above 8 kHz " << bandRatio(s, 8000.0, 22050.0) << ", power centroid " << powerCentroidHz(s) << " Hz");
			CHECK(bandRatio(s, 8000.0, 22050.0) > 0.5);
		}
	}
}

TEST_CASE("Xhpcut and Xlpcut bring the hat and cymbal energy down into a band", "[drums][modern]")
{
	for (const char* drum : {"hat", "openhat", "cymbal"})
	{
		INFO("drum " << drum);
		const auto plain = render(drum, "O4 L4 V15 C");
		const auto band = render(drum, "O4 Xhpcut=2500 Xlpcut=4000 L4 V15 C");
		const Spectrum sp = head(plain, 8192);
		const Spectrum sb = head(band, 8192);
		INFO("plain centroid " << powerCentroidHz(sp) << ", banded centroid " << powerCentroidHz(sb) << ", banded above 8 kHz " << bandRatio(sb, 8000.0, 22050.0));
		WARN(drum << " plain centroid " << powerCentroidHz(sp) << " Hz, banded (Xhpcut=2500 Xlpcut=4000) centroid " << powerCentroidHz(sb)
			<< " Hz, banded above 8 kHz " << bandRatio(sb, 8000.0, 22050.0) << ", banded 2.5-8 kHz " << bandRatio(sb, 2500.0, 8000.0));
		CHECK(powerCentroidHz(sb) < 6000.0);
		CHECK(powerCentroidHz(sb) < powerCentroidHz(sp) * 0.7);
		CHECK(bandRatio(sb, 8000.0, 22050.0) < 0.25);
		CHECK(bandRatio(sb, 2500.0, 8000.0) > 0.45);
		CHECK(rmsDbOf(band, 0, 8192) > -60.0);                      // 帯域を決めても、音は鳴る
	}
	// Xlpcut は、ハイハットとシンバル以外のドラムにも掛けられる (スネアの上の方を丸める)
	const auto snare = render("snare", "O4 L4 V15 C");
	const auto dull = render("snare", "O4 Xlpcut=2500 L4 V15 C");
	CHECK(bandRatio(head(dull, 4096), 4000.0, 22050.0) < bandRatio(head(snare, 4096), 4000.0, 22050.0) * 0.5);
}

TEST_CASE("Drums with Xvel, Xhpcut and Xlpcut are deterministic and stream the same bits", "[drums][modern][stream]")
{
	const std::string text = "#tempo 124\n#limiter off\n#dither off\n#tail 0.8\n"
		"#track k chip=drums drum=kick group=g\nO4 Xvel=on L8 V15 C V9 C V6 C R V15 C V4 C\n"
		"#track s chip=drums drum=snare group=g\nO4 Xvel=on Xvary=30 L8 R V15 C R V7 C R V15 C R V5 C\n"
		"#track h chip=drums drum=hat group=g\nO4 Xhpcut=3000 Xlpcut=5000 Xvary=40 L16 [C C C C C C C C]4\n"
		"#track c chip=drums drum=cymbal group=g\nO4 Xlpcut=7000 L1 C\n"
		"#track m chip=drums drum=kit group=g\nO2 Xvel=on L8 V15 C F+ V8 D F+ V15 C C V6 D F+\n";
	const auto first = miscRender(text);
	const auto second = miscRender(text);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(peakOfStereo(first.mix) > 0.0);
	requireStreamMatches(text);
}

TEST_CASE("The kit channel (GM mapping) honors Xvel too", "[drums][modern]")
{
	const auto off = render("kit", "O2 L4 V6 D");
	const auto on = render("kit", "O2 Xvel=on L4 V6 D");
	CHECK(bandRatio(head(on, 4096), 3000.0, 22050.0) < bandRatio(head(off, 4096), 3000.0, 22050.0) * 0.85);
}
