/// @file SynthExprBench.cpp
/// @brief synth の表現 (グライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先) が足す CPU 時間を、1 声あたりで測る道具 (Release でビルドして使う)
/// @details 使い方: mml_synth_bench [秒数] [声の数]。同じ音色の声を鳴らし続け、機能ごとの処理時間を、何も使わない場合と比べる。
///          SYNTH_BENCH_BASELINE を定義すると、新しい機能を参照せず、基準の設定だけを測る (追加前のヘッダーに対して組み、追加後の基準と比べるため)。

#include <mitiru_mml/SynthDevice.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace mitiru_mml;

namespace
{

struct Setting
{
	int id;
	int value;
};

struct Config
{
	const char* name;
	std::vector<Setting> settings;
	bool legato;   ///< 0.25 秒ごとにレガートの音程変更を送る
};

/// @brief 1 つの設定で、voices 声を seconds 秒ぶん描く時間 (秒)。3 回測って最小を返す
double measure(const Config& config, int voices, double seconds)
{
	double best = 1.0e9;
	for (int trial = 0; trial < 3; ++trial)
	{
		SynthDevice device(44100);
		SynthPatch patch;
		patch.wave1 = SynthPatch::Wave::Saw;
		patch.wave2 = SynthPatch::Wave::Saw;
		patch.mix2 = 0.5f;
		patch.unison = 3;
		patch.cutoffHz = 3000.0f;
		patch.ampSustain = 1.0f;
		patch.filterEnvSemitones = 12.0f;
		patch.lfoPitchCents = 8.0f;
		for (int ch = 0; ch < SynthDevice::CHANNELS; ++ch)
		{
			device.setPatch(ch, patch);
			for (const Setting& s : config.settings)
			{
				device.write(static_cast<std::uint32_t>(ch), static_cast<std::uint32_t>(s.id), static_cast<std::uint32_t>(s.value));
			}
		}
		const int perChannel = std::max(1, voices / SynthDevice::CHANNELS);
		const int channels = std::min(SynthDevice::CHANNELS, voices);
		for (int ch = 0; ch < channels; ++ch)
		{
			for (int v = 0; v < perChannel; ++v)
			{
				device.write(static_cast<std::uint32_t>(ch), SynthDevice::REG_NOTE_ON,
					static_cast<std::uint32_t>(48 + v * 4) | (static_cast<std::uint32_t>(10 + v % 5) << 8));
			}
		}
		const auto frames = static_cast<std::uint32_t>(seconds * 44100.0);
		std::vector<float> block(512 * 2);
		std::uint32_t done = 0;
		std::uint32_t nextLegato = 11025;
		int step = 0;
		const auto start = std::chrono::steady_clock::now();
		while (done < frames)
		{
#ifndef SYNTH_BENCH_BASELINE
			if (config.legato && done >= nextLegato)
			{
				for (int ch = 0; ch < channels; ++ch)
				{
					device.write(static_cast<std::uint32_t>(ch), SynthDevice::REG_LEGATO, static_cast<std::uint32_t>(52 + (step % 7) * 3));
				}
				nextLegato += 11025;
				++step;
			}
#endif
			device.generate(block.data(), 512);
			done += 512;
		}
		const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
		best = std::min(best, elapsed.count());
	}
	return best;
}

} // namespace

int main(int argc, char** argv)
{
	const double seconds = (argc > 1) ? std::atof(argv[1]) : 4.0;
	const int voices = (argc > 2) ? std::atoi(argv[2]) : 32;
	using namespace modern_param;
	const std::vector<Config> configs = {
		{"baseline (no new feature)", {}, false},
#ifndef SYNTH_BENCH_BASELINE
		{"glide only (Xglide=120, legato every 0.25 s)", {{GLIDE, 120}}, true},
		{"pitch envelope active (Xpenv=1200 Xpenvtime=4000)", {{PENV, 1200}, {PENVTIME, 4000}}, false},
		{"pitch envelope configured but finished (Xpenv=1200 Xpenvtime=20)", {{PENV, 1200}, {PENVTIME, 20}}, false},
		{"lfo2 pitch", {{LFO2P, 20}, {LFO2R, 55}}, false},
		{"lfo2 all five destinations", {{LFO2P, 20}, {LFO2F, 6}, {LFO2A, 30}, {LFO2PAN, 50}, {LFO2WT, 20}, {LFO2R, 55}, {LFO2SMOOTH, 10}}, false},
		{"velocity to cutoff and amp", {{VELCUTSEMI, 24}, {VELAMP, 100}}, false},
		{"everything", {{GLIDE, 120}, {PENV, 600}, {PENVTIME, 4000}, {LFO2P, 20}, {LFO2F, 6}, {LFO2A, 30}, {LFO2PAN, 50}, {LFO2WT, 20},
			{LFO2R, 55}, {VELCUTSEMI, 24}, {VELAMP, 100}}, true},
#endif
	};
	std::printf("%d voices, %.1f s of audio at 44100 Hz, best of 3\n", voices, seconds);
	const double base = measure(configs[0], voices, seconds);
	for (const Config& c : configs)
	{
		const double t = (&c == &configs[0]) ? base : measure(c, voices, seconds);
		const double voiceSeconds = static_cast<double>(voices) * seconds;
		std::printf("%-70s %8.2f ms  %7.2f us per voice-second  %+6.1f%%\n", c.name, t * 1000.0, t * 1.0e6 / voiceSeconds,
			(t / base - 1.0) * 100.0);
	}
	return 0;
}
