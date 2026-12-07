/// @file SamplerBench.cpp
/// @brief サンプラーの曲を描く時間を測る道具 (Release でビルドして使う)。ヘッダーを差し替えた別のビルドと比べるため、
///        使う API は ModernSongScript::parse と render だけにしている
/// @details 使い方: mml_sampler_bench [繰り返し回数 (既定 7)] [SF2 のパス]
///          SF2 のパスが無ければ、SyntheticSf2.hpp の小さな SF2 で鳴らす。Param に未対応の古いヘッダーでは、
///          "new features" の曲の新しい X は警告されて捨てられる (時間の比べ方としては、同じ曲の長さで見る)。

#include "SyntheticSf2.hpp"

#include <mitiru_mml/ModernSongScript.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace mitiru_mml;

namespace
{

/// @brief 8 小節を 6 回繰り返して約 30 秒。和音、ベース、ドラムのキットを、mods=on を 1 本含めて同時に鳴らす
std::string baseSong()
{
	std::string pad = "O4 L2 ";
	std::string bass = "O2 L8 ";
	std::string kit = "O2 L8 ";
	std::string arp = "O5 L16 ";
	for (int i = 0; i < 24; ++i)
	{
		pad += "'CEG' 'FAC' ";
		bass += "C C G C A- C G E- ";
		kit += "C F+ D F+ C C D F+ ";
		arp += "C E G >C< G E ";
	}
	return "#tempo 120\n#limiter on\n#tail 1.0\n"
		"#track pad chip=sampler voice=0 group=a\n" + pad + "\n"
		"#track bass chip=sampler voice=33 group=a\n" + bass + "\n"
		"#track kit chip=sampler drum=kit group=b\n" + kit + "\n"
		"#track arp chip=sampler voice=0 mods=on group=b\n" + arp + "\n";
}

/// @brief baseSong に、新しい X (ペダル、アタック、カットオフ、ベロシティ → カットオフ) を足した曲
std::string newFeatureSong()
{
	std::string text = baseSong();
	const std::string marker = "#track pad chip=sampler voice=0 group=a\n";
	text.replace(text.find(marker) + marker.size(), 0, "Xpedal=on Xatk=40 Xcutoff=6000 Xvelcut=2400 ");
	return text;
}

double timeRender(const std::string& text, const std::shared_ptr<const Sf2File>& sf, int runs, double& seconds)
{
	std::vector<double> times;
	for (int run = 0; run < runs + 1; ++run)
	{
		auto parsed = ModernSongScript::parse(text, sf);
		if (!parsed.ok())
		{
			std::printf("parse failed: %s\n", parsed.errors[0].c_str());
			return 0.0;
		}
		const auto t0 = std::chrono::steady_clock::now();
		const auto result = parsed.song.render();
		const auto t1 = std::chrono::steady_clock::now();
		seconds = static_cast<double>(result.mix.frames()) / static_cast<double>(parsed.song.options().sampleRate);
		if (run > 0)
		{
			times.push_back(std::chrono::duration<double>(t1 - t0).count());
		}
	}
	std::sort(times.begin(), times.end());
	std::printf("  min %.3f s, median %.3f s (%d runs)\n", times.front(), times[times.size() / 2], runs);
	return times.front();
}

} // namespace

int main(int argc, char** argv)
{
	const int runs = argc > 1 ? std::atoi(argv[1]) : 7;
	auto sf = std::make_shared<Sf2File>();
	if (argc > 2)
	{
		if (!sf->loadFile(argv[2]))
		{
			std::printf("load failed: %s\n", sf->error().c_str());
			return 1;
		}
	}
	else
	{
		const auto bytes = mitiru_mml_test::buildSyntheticSf2();
		if (!sf->loadFromMemory(bytes.data(), bytes.size()))
		{
			return 1;
		}
	}
	double seconds = 0.0;
	std::printf("base song (no new feature)\n");
	const double base = timeRender(baseSong(), sf, runs, seconds);
	std::printf("  song %.1f s, real-time factor %.1fx\n", seconds, seconds / base);
	std::printf("new features (Xpedal, Xatk, Xcutoff, Xvelcut on the pad)\n");
	const double rich = timeRender(newFeatureSong(), sf, runs, seconds);
	std::printf("  song %.1f s, real-time factor %.1fx\n", seconds, seconds / rich);
	return 0;
}
