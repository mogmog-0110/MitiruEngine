/// @file ReverbBench.cpp
/// @brief 畳み込みリバーブの CPU 時間を測る道具 (Release でビルドして使う)。1 秒ぶんの音を処理する時間と、塊ごとの最悪の時間を出す

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <random>
#include <vector>

using namespace mitiru_mml;

namespace
{

using Clock = std::chrono::steady_clock;

struct Timing
{
	double secondMs = 0.0;      ///< 1 秒ぶんの音を処理する時間 (最小の回)
	double worstBlockMs = 0.0;  ///< 塊 1 つの最悪の時間。5 回それぞれの最悪の中央値 (ほかのプロセスに取られた 1 回だけの外れ値を除く)
	double meanBlockMs = 0.0;
};

/// @brief process(x, l, r) を持つものに、44100 フレーム (1 秒) を block フレームずつ流して測る。5 回のうちの最小
template <class Make>
Timing measure(Make make, std::size_t block, int seconds = 3)
{
	std::mt19937 gen(1);
	std::uniform_real_distribution<float> dist(-0.3f, 0.3f);
	std::vector<float> input(static_cast<std::size_t>(44100 * seconds));
	for (float& v : input)
	{
		v = dist(gen);
	}
	Timing best;
	best.secondMs = 1.0e9;
	std::vector<double> worsts;
	for (int run = 0; run < 7; ++run)
	{
		auto engine = make();
		float l = 0.0f;
		float r = 0.0f;
		double total = 0.0;
		double worst = 0.0;
		std::size_t blocks = 0;
		// 最初の 1 秒は IR の尾が埋まる前なので、2 秒目以降だけを数える
		for (std::size_t at = 0; at + block <= input.size(); at += block)
		{
			const auto t0 = Clock::now();
			for (std::size_t i = 0; i < block; ++i)
			{
				engine->process(input[at + i], l, r);
			}
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
			if (at >= 44100)
			{
				total += ms;
				worst = std::max(worst, ms);
				++blocks;
			}
		}
		const double perSecond = total / static_cast<double>(seconds - 1);
		if (perSecond < best.secondMs)
		{
			best.secondMs = perSecond;
			best.meanBlockMs = total / static_cast<double>(blocks);
		}
		worsts.push_back(worst);
	}
	std::sort(worsts.begin(), worsts.end());
	best.worstBlockMs = worsts[worsts.size() / 2];
	return best;
}

std::unique_ptr<PartitionedConvolver> makeConvolver(double seconds, std::size_t head, bool stereo)
{
	const auto length = static_cast<std::size_t>(seconds * 44100.0);
	SynthIrSettings s = SynthIrSettings::forPreset(IrPreset::Hall);
	s.rt60 = s.rtLow = s.rtHigh = static_cast<float>(seconds / 1.2);
	s.lengthSeconds = static_cast<float>(seconds);
	const ImpulseResponse ir = ReverbIr::synthesize(s, 44100, stereo);
	(void)length;
	return std::make_unique<PartitionedConvolver>(ir.left, ir.right, PartitionedConvolver::Config{head, 4096});
}

} // namespace

int main()
{
	std::printf("CPU time to process 1 s of audio (44.1 kHz, mono in, min of 7 runs; worst = median of the 7 per-run worst calls); block = frames per call, worst = slowest single call\n\n");
	std::printf("PartitionedConvolver, stereo IR\n");
	std::printf("%-8s %-6s %-7s %-10s %-10s %-10s %-10s\n", "IR [s]", "head", "stages", "ms / 1 s", "% of 1 core", "mean 512", "worst 512");
	for (const double seconds : {2.0, 4.0})
	{
		for (const std::size_t head : {32u, 64u, 128u, 256u})
		{
			const Timing t = measure([&] { return makeConvolver(seconds, head, true); }, 512);
			const auto probe = makeConvolver(seconds, head, true);
			std::printf("%-8.1f %-6zu %-7zu %-10.2f %-10.2f %-10.3f %-10.3f\n", seconds, head, probe->stageCount(), t.secondMs, t.secondMs / 10.0, t.meanBlockMs, t.worstBlockMs);
		}
	}
	std::printf("\nPartitionedConvolver (head 64), stereo IR, by block size (frames per call)\n");
	std::printf("%-8s %-8s %-10s %-10s %-10s\n", "IR [s]", "block", "ms / 1 s", "mean", "worst");
	for (const double seconds : {2.0, 4.0})
	{
		for (const std::size_t block : {64u, 128u, 256u, 512u, 1024u, 2048u})
		{
			const Timing t = measure([&] { return makeConvolver(seconds, 64, true); }, block);
			std::printf("%-8.1f %-8zu %-10.2f %-10.4f %-10.3f\n", seconds, block, t.secondMs, t.meanBlockMs, t.worstBlockMs);
		}
	}

	std::printf("\nWhole return (NamedReverbStream: filters, predelay, convolution, ducking), 512 frames per call\n");
	std::printf("%-34s %-10s %-10s %-10s\n", "setting", "ms / 1 s", "mean 512", "worst 512");
	struct Setting
	{
		const char* label;
		NamedReverbSettings settings;
	};
	std::vector<Setting> settings;
	{
		NamedReverbSettings s;
		s.engine = ReverbEngine::Convolution;
		s.synth = SynthIrSettings::forPreset(IrPreset::Hall);
		s.synth.rt60 = s.synth.rtLow = s.synth.rtHigh = 1.7f;
		s.synth.lengthSeconds = 2.0f;
		settings.push_back({"conv 2 s IR, no extras", s});
		s.hpfHz = 160.0f;
		s.lpfHz = 9000.0f;
		s.predelayMs = 20.0f;
		s.duckDb = -6.0f;
		settings.push_back({"conv 2 s IR, hpf+lpf+predelay+duck", s});
		s.synth.rt60 = s.synth.rtLow = s.synth.rtHigh = 3.4f;
		s.synth.lengthSeconds = 4.0f;
		settings.push_back({"conv 4 s IR, hpf+lpf+predelay+duck", s});
		NamedReverbSettings a;
		a.engine = ReverbEngine::Algorithmic;
		a.type = ReverbType::Hall;
		a.wet = 0.28f;
		a.hpfHz = 120.0f;
		a.predelayMs = 25.0f;
		settings.push_back({"Freeverb hall (existing algorithm)", a});
	}
	for (const Setting& s : settings)
	{
		const Timing t = measure([&] { return std::make_unique<NamedReverbStream>(s.settings, 44100); }, 512);
		std::printf("%-34s %-10.2f %-10.3f %-10.3f\n", s.label, t.secondMs, t.meanBlockMs, t.worstBlockMs);
	}
	{
		const Timing legacy = measure([&] { return std::make_unique<StereoReverb::Stream>(StereoReverbSettings::preset(ReverbType::Hall), 44100); }, 512);
		std::printf("%-34s %-10.2f %-10.3f %-10.3f\n", "StereoReverb::Stream hall (legacy)", legacy.secondMs, legacy.meanBlockMs, legacy.worstBlockMs);
	}
	std::printf("\nsetup time (IR synthesis + partition FFTs), ms\n");
	for (const double seconds : {2.0, 4.0})
	{
		const auto t0 = Clock::now();
		const auto conv = makeConvolver(seconds, 64, true);
		std::printf("IR %.1f s stereo: %.1f ms\n", seconds, std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
	}
	return 0;
}
