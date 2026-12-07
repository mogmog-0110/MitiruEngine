/// @file SamplerMeasure.cpp
/// @brief 本物の SF2 で、サンプラーの読み込み時間とメモリ、ベロシティごとの 2 kHz 以上のエネルギーの割合を測る道具 (Release でビルドして使う)
/// @details 使い方: mml_sampler_measure <sf2 のパス> [プログラム番号 (既定 0)]
///          1. ロード時間と、読み込み前後の作業セット (メモリ)
///          2. 鍵とベロシティごとに、合うゾーンの数、ベロシティ域、モジュレーターの数 (SF2 のデータの側の事情)
///          3. SamplerDevice を直接鳴らして (float、ディザなし)、弱い音から強い音までの 2 kHz 以上の割合
///          4. 曲のテキスト (V のレベルと mods=on。ending_report と同じ方法) を、ディザあり、なし、float で測った割合

#include "SamplerRigTools.hpp"

#include <mitiru_mml/ModernSongScript.hpp>

#include <chrono>
#include <complex>
#include <cstdlib>
#include <utility>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

double workingSetMiB()
{
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS counters{};
	if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) != 0)
	{
		return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
	}
#endif
	return 0.0;
}

double peakWorkingSetMiB()
{
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS counters{};
	if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) != 0)
	{
		return static_cast<double>(counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
	}
#endif
	return 0.0;
}

void fft(std::vector<std::complex<double>>& a)
{
	const std::size_t n = a.size();
	for (std::size_t i = 1, j = 0; i < n; ++i)
	{
		std::size_t bit = n >> 1;
		for (; (j & bit) != 0; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) std::swap(a[i], a[j]);
	}
	for (std::size_t len = 2; len <= n; len <<= 1)
	{
		const double angle = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
		const std::complex<double> wlen(std::cos(angle), std::sin(angle));
		for (std::size_t i = 0; i < n; i += len)
		{
			std::complex<double> w(1.0, 0.0);
			for (std::size_t k = 0; k < len / 2; ++k)
			{
				const auto u = a[i + k];
				const auto v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
				w *= wlen;
			}
		}
	}
}

/// @brief ハンウィンドウの FFT で、hz 以上のエネルギーが全体に占める割合 (dB)。x が短ければ 0 で埋める
double shareAboveDb(const std::vector<float>& x, std::size_t from, std::size_t length, double hz, double rate)
{
	std::vector<std::complex<double>> a(length);
	for (std::size_t i = 0; i < length; ++i)
	{
		const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(length));
		a[i] = (from + i < x.size()) ? static_cast<double>(x[from + i]) * w : 0.0;
	}
	fft(a);
	double total = 0.0;
	double high = 0.0;
	for (std::size_t k = 1; k < length / 2; ++k)
	{
		const double p = std::norm(a[k]);
		total += p;
		if (static_cast<double>(k) * rate / static_cast<double>(length) >= hz)
		{
			high += p;
		}
	}
	return toDb(high / std::max(total, 1.0e-30));
}

constexpr std::size_t WINDOW = 32768;

double deviceShare(const std::shared_ptr<const Sf2File>& sf, int program, int key, int velocity, bool mods, int velcut, bool modEnv = false)
{
	SamplerRig rig(sf);
	rig.write(SamplerDevice::REG_PROGRAM, static_cast<std::uint32_t>(program));
	rig.write(SamplerDevice::REG_MODS, mods ? 1u : 0u);
	rig.write(SamplerDevice::REG_VELCUT, static_cast<std::uint32_t>(velcut));
	rig.write(SamplerDevice::REG_MODENV, modEnv ? 1u : 0u);
	rig.noteOn(key, velocity);
	rig.runUntil(1.2);
	return shareAboveDb(rig.mono, 4410, WINDOW, 2000.0, SamplerRig::RATE);
}

enum class Output { Float, Pcm16Dither, Pcm16Plain };

double songShare(const std::shared_ptr<const Sf2File>& sf, int program, int level, Output output)
{
	const std::string text = "#tempo 120\n#limiter off\n#dither " + std::string(output == Output::Pcm16Dither ? "on" : "off") + "\n#tail 1.5\n"
		"#track t chip=sampler voice=" + std::to_string(program) + " mods=on group=g\nO4 V" + std::to_string(level) + " C1\n";
	auto parsed = ModernSongScript::parse(text, sf);
	if (!parsed.ok())
	{
		std::cout << "parse failed: " << parsed.errors[0] << std::endl;
		return 0.0;
	}
	const auto result = parsed.song.render();
	std::vector<float> mono;
	if (output == Output::Float)
	{
		for (std::size_t i = 0; i + 1 < result.mix.samples.size(); i += 2)
		{
			mono.push_back(result.mix.samples[i] + result.mix.samples[i + 1]);
		}
	}
	else
	{
		const auto pcm = result.toPcm16(output == Output::Pcm16Dither);
		for (std::size_t i = 0; i + 1 < pcm.size(); i += 2)
		{
			mono.push_back((static_cast<float>(pcm[i]) + static_cast<float>(pcm[i + 1])) / 32768.0f);
		}
	}
	return shareAboveDb(mono, 4410, WINDOW, 2000.0, SamplerRig::RATE);
}

void describeZones(const Sf2File& sf, int program, int key)
{
	const int index = sf.findPreset(0, program);
	if (index < 0)
	{
		std::cout << "  preset not found\n";
		return;
	}
	const MultiSampleInstrument inst = sf.buildInstrument(index, 44100);
	for (const auto& z : inst.zones())
	{
		if (key < z.keyLo || key > z.keyHi)
		{
			continue;
		}
		int custom = 0;
		for (const auto& m : z.modulators)
		{
			const bool isDefault = (m.destOper == sf2_mod::GEN_INITIAL_ATTENUATION && m.srcOper == 0x0502)
				|| (m.destOper == sf2_mod::GEN_FINE_TUNE && m.srcOper == 0x020E) || (m.destOper == sf2_mod::GEN_VIB_LFO_TO_PITCH && m.srcOper == 0x0081);
			custom += isDefault ? 0 : 1;
		}
		std::printf("  zone keys %3d-%3d vel %3d-%3d  samples %7zu  filterFc %5d cents  Q %3d cB  modulators beyond the 3 defaults %d  gain %.3f\n",
			z.keyLo, z.keyHi, z.velLo, z.velHi, z.voice.samples().size(), z.filterFcCents, z.filterQCb, custom, static_cast<double>(z.samplerGain >= 0.0f ? z.samplerGain : z.gain));
	}
}

} // namespace

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::cout << "usage: mml_sampler_measure <sf2 path> [program]\n";
		return 2;
	}
	const std::string path = argv[1];
	const int program = argc > 2 ? std::atoi(argv[2]) : 0;

	const double before = workingSetMiB();
	const auto t0 = std::chrono::steady_clock::now();
	auto sf = std::make_shared<Sf2File>();
	if (!sf->loadFile(path))
	{
		std::cout << "load failed: " << sf->error() << std::endl;
		return 1;
	}
	const auto t1 = std::chrono::steady_clock::now();
	std::printf("load: %.3f s, working set %.1f MiB -> %.1f MiB (peak %.1f MiB), presets %d, 24bit %s, vorbis samples %d, PCM %.1f MiB\n",
		std::chrono::duration<double>(t1 - t0).count(), before, workingSetMiB(), peakWorkingSetMiB(), sf->presetCount(),
		sf->has24bit() ? "yes" : "no", sf->decodedVorbisCount(), static_cast<double>(sf->sampleBytes()) / (1024.0 * 1024.0));
	{
		const auto b0 = std::chrono::steady_clock::now();
		SamplerRig rig(sf);
		rig.write(SamplerDevice::REG_PROGRAM, static_cast<std::uint32_t>(program));
		rig.noteOn(60, 100);
		rig.runUntil(0.1);
		std::printf("first note of program %d (builds the instrument): %.3f s\n", program, std::chrono::duration<double>(std::chrono::steady_clock::now() - b0).count());
	}

	const int keys[] = {48, 60, 72};
	const int velocities[] = {8, 24, 48, 80, 127};
	for (const int key : keys)
	{
		std::printf("program %d, key %d\n", program, key);
		describeZones(*sf, program, key);
	}

	std::printf("\nenergy above 2 kHz as a share of all energy (dB), SamplerDevice rendered directly (float, no dither), window %.2f s from 0.1 s\n",
		static_cast<double>(WINDOW) / 44100.0);
	std::printf("%-26s", "case \\ velocity");
	for (const int v : velocities) std::printf("%9d", v);
	std::printf("\n");
	struct Mode { const char* name; bool mods; int velcut; bool modEnv; };
	const Mode modes[] = {{"plain", false, 0, false}, {"mods=on", true, 0, false}, {"plain + velcut 2400", false, 2400, false},
		{"mods=on + velcut 2400", true, 2400, false}, {"plain + velcut 4800", false, 4800, false}, {"mods=on + modenv", true, 0, true}, {"mods=on + modenv + velcut 2400", true, 2400, true}};
	for (const int key : keys)
	{
		for (const Mode& m : modes)
		{
			std::printf("key %2d %-31s", key, m.name);
			for (const int v : velocities) std::printf("%9.1f", deviceShare(sf, program, key, v, m.mods, m.velcut, m.modEnv));
			std::printf("\n");
		}
	}

	std::printf("\nsong text (O4 V<level> C1, mods=on, limiter off), as in the ending report: share above 2 kHz (dB)\n");
	std::printf("%-26s%9s%9s%9s%9s\n", "output \\ V level", "4", "8", "12", "15");
	const std::pair<const char*, Output> outputs[] = {{"float mix", Output::Float}, {"16 bit, no dither", Output::Pcm16Plain}, {"16 bit, dither", Output::Pcm16Dither}};
	for (const auto& [name, output] : outputs)
	{
		std::printf("%-26s", name);
		for (const int level : {4, 8, 12, 15}) std::printf("%9.1f", songShare(sf, program, level, output));
		std::printf("\n");
	}
	std::printf("peak working set at the end: %.1f MiB\n", peakWorkingSetMiB());
	return 0;
}
