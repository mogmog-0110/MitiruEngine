/// @file TestReverbSynthIr.cpp
/// @brief 合成 IR の検査: 決定性、左右の違い、残響時間 (シュレーダー積分の T30)、エネルギーの正規化、Freeverb 系との減衰曲線の比較

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ReverbMetrics.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <cstddef>
#include <iostream>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr double RATE = 44100.0;

double energyOf(const std::vector<float>& v)
{
	double sum = 0.0;
	for (const float x : v)
	{
		sum += static_cast<double>(x) * x;
	}
	return sum;
}

/// @brief Freeverb 系の左のインパルス応答
std::vector<float> freeverbIr(ReverbType type, std::size_t frames)
{
	StereoReverb::Stream stream(StereoReverbSettings::preset(type), 44100);
	std::vector<float> left(frames);
	float right = 0.0f;
	for (std::size_t i = 0; i < frames; ++i)
	{
		stream.process(i == 0 ? 1.0f : 0.0f, left[i], right);
	}
	return left;
}

} // namespace

TEST_CASE("A synthetic IR is the same every time and differs with the seed, the rate and the channel", "[reverb][ir]")
{
	for (const IrPreset preset : {IrPreset::Hall, IrPreset::Plate, IrPreset::Room, IrPreset::Spring, IrPreset::Box})
	{
		const SynthIrSettings settings = SynthIrSettings::forPreset(preset);
		const ImpulseResponse a = ReverbIr::synthesize(settings, 44100);
		const ImpulseResponse b = ReverbIr::synthesize(settings, 44100);
		INFO(irPresetName(preset));
		CHECK(a.left == b.left);
		CHECK(a.right == b.right);
		CHECK(a.stereo());
		CHECK(a.left != a.right);
		SynthIrSettings other = settings;
		other.seed = 2;
		CHECK(ReverbIr::synthesize(other, 44100).left != a.left);
		CHECK(ReverbIr::synthesize(settings, 48000).left.size() > a.left.size());
		CHECK_FALSE(ReverbIr::synthesize(settings, 44100, false).stereo());
		CHECK(ReverbIr::synthesize(settings, 44100, false).left == a.left);
	}
}

TEST_CASE("A flat-decay synthetic IR reaches the specified reverberation time in every band", "[reverb][ir][rt60]")
{
	for (const double seconds : {0.4, 1.0, 2.5})
	{
		SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Hall);
		settings.rt60 = settings.rtLow = settings.rtHigh = static_cast<float>(seconds);
		settings.earlyCount = 0;
		const ImpulseResponse ir = ReverbIr::synthesize(settings, 44100);
		const double broadband = reverbTime30(ir.left, RATE);
		INFO("specified " << seconds << " s, broadband " << broadband << " s");
		std::cout << "rt60 flat specified " << seconds << " s, broadband " << broadband << " s, bands 250/1k/4k Hz " << reverbTime30(octaveBand(ir.left, RATE, 250.0), RATE) << "/"
			<< reverbTime30(octaveBand(ir.left, RATE, 1000.0), RATE) << "/" << reverbTime30(octaveBand(ir.left, RATE, 4000.0), RATE) << " s" << std::endl;
		CHECK(std::fabs(broadband - seconds) / seconds < 0.06);
		for (const double hz : {250.0, 1000.0, 4000.0})
		{
			const double measured = reverbTime30(octaveBand(ir.left, RATE, hz), RATE);
			INFO("band " << hz << " Hz: " << measured << " s");
			CHECK(std::fabs(measured - seconds) / seconds < 0.10);
		}
	}
}

TEST_CASE("A synthetic IR follows the specified decay of the 1 kHz band and tilts toward the low and high decay times", "[reverb][ir][rt60]")
{
	for (const IrPreset preset : {IrPreset::Hall, IrPreset::Plate, IrPreset::Room, IrPreset::Box})
	{
		const SynthIrSettings settings = SynthIrSettings::forPreset(preset);
		const ImpulseResponse ir = ReverbIr::synthesize(settings, 44100);
		const double mid = reverbTime30(octaveBand(ir.left, RATE, 1000.0), RATE);
		const double low = reverbTime30(octaveBand(ir.left, RATE, 125.0), RATE);
		const double high = reverbTime30(octaveBand(ir.left, RATE, 8000.0), RATE);
		INFO(irPresetName(preset) << ": 125 Hz " << low << " s, 1 kHz " << mid << " s, 8 kHz " << high << " s");
		std::cout << "rt60 " << irPresetName(preset) << " specified 125 Hz/1 kHz/8 kHz " << settings.rtLow << "/" << settings.rt60 << "/" << settings.rtHigh
			<< " s, measured (T30) " << low << "/" << mid << "/" << high << " s, broadband " << reverbTime30(ir.left, RATE) << " s" << std::endl;
		CHECK(std::fabs(mid - settings.rt60) / settings.rt60 < 0.10);
		CHECK(std::fabs(low - settings.rtLow) / settings.rtLow < 0.15);
		CHECK(std::fabs(high - settings.rtHigh) / settings.rtHigh < 0.15);
		const double broadband = reverbTime30(ir.left, RATE);
		CHECK(broadband <= std::max({settings.rt60, settings.rtLow, settings.rtHigh}) * 1.05);
		CHECK(broadband >= std::min({settings.rt60, settings.rtLow, settings.rtHigh}) * 0.95);
	}
}

TEST_CASE("The spring preset decays as specified in the bands where the spring has energy", "[reverb][ir][rt60]")
{
	// ばねのチャープは 3.5 kHz から 250 Hz へ下降するので、500 Hz 以下にはエネルギーが少なく、減衰が指定より遅く測れる。
	// 帯域の測定は、biquad の裾から別の帯域が入らないように、スペクトルを切る方法を使う
	SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Spring);
	const ImpulseResponse ir = ReverbIr::synthesize(settings, 44100);
	const double broadband = reverbTime30(ir.left, RATE);
	std::cout << "rt60 spring specified " << settings.rt60 << " s (125 Hz/8 kHz " << settings.rtLow << "/" << settings.rtHigh << "), broadband " << broadband << " s" << std::endl;
	CHECK(std::fabs(broadband - settings.rt60) / settings.rt60 < 0.20);

	settings.rtLow = settings.rt60 = settings.rtHigh = 2.0f;
	const ImpulseResponse flat = ReverbIr::synthesize(settings, 44100, false);
	std::cout << "rt60 spring flat 2.0 s, spectrum-cut bands 125/250/500/1k/2k/4k Hz:";
	for (const double hz : {125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0})
	{
		const double measured = reverbTime30(octaveBandFft(flat.left, RATE, hz), RATE);
		std::cout << ' ' << measured;
		if (hz >= 1000.0)
		{
			CHECK(std::fabs(measured - 2.0) / 2.0 < 0.10);
		}
	}
	std::cout << " s" << std::endl;
}

TEST_CASE("The reverberation time can be set at any sample rate", "[reverb][ir][rt60]")
{
	SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Hall);
	settings.rt60 = settings.rtLow = settings.rtHigh = 1.2f;
	settings.earlyCount = 0;
	for (const std::uint32_t rate : {22050u, 44100u, 48000u, 96000u})
	{
		const ImpulseResponse ir = ReverbIr::synthesize(settings, rate, false);
		const double measured = reverbTime30(ir.left, static_cast<double>(rate));
		INFO(rate << " Hz: " << measured << " s");
		CHECK(std::fabs(measured - 1.2) / 1.2 < 0.06);
		CHECK(std::fabs(static_cast<double>(ir.frames()) / static_cast<double>(rate) - 1.2 * 1.2) < 2.0 / static_cast<double>(rate));
	}
}

TEST_CASE("The IR length follows the longest decay and is capped", "[reverb][ir]")
{
	SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Room);
	CHECK(std::fabs(settings.resolvedLength() - 0.96f) < 1.0e-5f);
	settings.rt60 = 100.0f;
	CHECK(settings.resolvedLength() == SynthIrSettings::MAX_SECONDS);
	settings.lengthSeconds = 0.5f;
	CHECK(settings.resolvedLength() == 0.5f);
}

TEST_CASE("The IR starts with sparse reflections and its tail is denser", "[reverb][ir]")
{
	SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Hall);
	settings.earlyCount = 0;
	const ImpulseResponse ir = ReverbIr::synthesize(settings, 44100, false);
	// 反射がまばらな間は、値の分布が裾の重い形 (尖度が大きい) になる。満杯の密度のノイズは 3 に近い
	const auto kurtosis = [&](std::size_t from, std::size_t count)
	{
		double mean = 0.0;
		for (std::size_t i = from; i < from + count; ++i) mean += ir.left[i];
		mean /= static_cast<double>(count);
		double m2 = 0.0;
		double m4 = 0.0;
		for (std::size_t i = from; i < from + count; ++i)
		{
			const double d = ir.left[i] - mean;
			m2 += d * d;
			m4 += d * d * d * d;
		}
		m2 /= static_cast<double>(count);
		m4 /= static_cast<double>(count);
		return m4 / (m2 * m2);
	};
	const double early = kurtosis(0, 441);
	const double late = kurtosis(44100, 4410);
	INFO("kurtosis in the first 10 ms: " << early << ", in 1.0 s to 1.1 s: " << late);
	CHECK(early > 8.0);
	CHECK(late < 4.5);
	CHECK(late > 2.0);
}

TEST_CASE("Early reflections are added at the specified level and none are added with early=off", "[reverb][ir]")
{
	SynthIrSettings with = SynthIrSettings::forPreset(IrPreset::Room);
	SynthIrSettings without = with;
	without.earlyCount = 0;
	const ImpulseResponse a = ReverbIr::synthesize(with, 44100, false);
	const ImpulseResponse b = ReverbIr::synthesize(without, 44100, false);
	REQUIRE(a.left.size() == b.left.size());
	std::vector<float> difference(a.left.size());
	for (std::size_t i = 0; i < difference.size(); ++i)
	{
		difference[i] = a.left[i] - b.left[i];
	}
	const double ratioDb = 10.0 * std::log10(energyOf(difference) / energyOf(b.left));
	INFO("early reflection energy over tail energy " << ratioDb << " dB (specified " << with.earlyDb << ")");
	// 最後の 10% の切れ目のウィンドウが両方に同じ形で掛かるので、比はほぼ指定のとおり
	CHECK(std::fabs(ratioDb - static_cast<double>(with.earlyDb)) < 0.3);
	// 初期反射は 2.5 ms から 35 ms の間だけ
	CHECK(difference[static_cast<std::size_t>(0.0024 * RATE)] == 0.0f);
	CHECK(difference[static_cast<std::size_t>(0.040 * RATE)] == 0.0f);
}

TEST_CASE("The box preset puts its reflections at an even spacing", "[reverb][ir]")
{
	SynthIrSettings with = SynthIrSettings::forPreset(IrPreset::Box);
	SynthIrSettings without = with;
	without.earlyCount = 0;
	const ImpulseResponse a = ReverbIr::synthesize(with, 44100, false);
	const ImpulseResponse b = ReverbIr::synthesize(without, 44100, false);
	std::vector<std::size_t> taps;
	for (std::size_t i = 1; i < 2000; ++i)
	{
		if (a.left[i] != b.left[i] && a.left[i - 1] == b.left[i - 1])
		{
			taps.push_back(i);
		}
	}
	REQUIRE(taps.size() >= 8);
	// 間隔は 3.7 ms の前後 3% の範囲で、半分以上の間隔が 3.3 ms から 4.1 ms
	std::size_t even = 0;
	for (std::size_t i = 1; i < taps.size(); ++i)
	{
		const double gapMs = static_cast<double>(taps[i] - taps[i - 1]) / RATE * 1000.0;
		if (gapMs > 3.3 && gapMs < 4.1) ++even;
	}
	CHECK(even * 2 >= taps.size() - 1);
}

TEST_CASE("prepareIr scales the energy to 1 and leaves the shape alone", "[reverb][ir]")
{
	NamedReverbSettings settings;
	settings.engine = ReverbEngine::Convolution;
	settings.synth = SynthIrSettings::forPreset(IrPreset::Plate);
	const ImpulseResponse unit = prepareIr(settings, 44100);
	CHECK(std::fabs((energyOf(unit.left) + energyOf(unit.right)) / 2.0 - 1.0) < 1.0e-5);
	settings.normalize = false;
	const ImpulseResponse raw = prepareIr(settings, 44100);
	CHECK(energyOf(raw.left) != energyOf(unit.left));
	std::size_t at = 0;
	for (std::size_t i = 0; i < raw.left.size(); ++i)
	{
		if (std::fabs(raw.left[i]) > std::fabs(raw.left[at])) at = i;
	}
	const double scale = static_cast<double>(unit.left[at]) / static_cast<double>(raw.left[at]);
	for (std::size_t i = 0; i < 2000; ++i)
	{
		REQUIRE(std::fabs(static_cast<double>(unit.left[i]) - static_cast<double>(raw.left[i]) * scale) < 1.0e-5 * (1.0 + std::fabs(static_cast<double>(unit.left[i]))));
	}
}

TEST_CASE("Energy decay curves of the convolution presets and the Freeverb types", "[reverb][ir][freeverb]")
{
	struct Pair
	{
		ReverbType freeverb;
		IrPreset preset;
	};
	for (const Pair pair : {Pair{ReverbType::Room, IrPreset::Room}, Pair{ReverbType::Hall, IrPreset::Hall}, Pair{ReverbType::Plate, IrPreset::Plate}})
	{
		const std::vector<float> fv = freeverbIr(pair.freeverb, 44100 * 8);
		const double fvT30 = reverbTime30(fv, RATE);
		REQUIRE(fvT30 > 0.0);

		// 全体の T30 が Freeverb と同じになるように、rt60 だけを動かした合成 IR と比べる (低域と高域の比は保つ)
		SynthIrSettings settings = SynthIrSettings::forPreset(pair.preset);
		double scale = fvT30 / reverbTime30(ReverbIr::synthesize(settings, 44100, false).left, RATE);
		for (int round = 0; round < 2; ++round)
		{
			settings.rt60 = static_cast<float>(SynthIrSettings::forPreset(pair.preset).rt60 * scale);
			settings.rtLow = static_cast<float>(SynthIrSettings::forPreset(pair.preset).rtLow * scale);
			settings.rtHigh = static_cast<float>(SynthIrSettings::forPreset(pair.preset).rtHigh * scale);
			scale *= fvT30 / reverbTime30(ReverbIr::synthesize(settings, 44100, false).left, RATE);
		}
		const std::vector<float> conv = ReverbIr::synthesize(settings, 44100, false).left;
		const double convT30 = reverbTime30(conv, RATE);

		const std::vector<double> edcFv = energyDecayCurveDb(fv);
		const std::vector<double> edcConv = energyDecayCurveDb(conv);
		double worst = 0.0;
		std::size_t counted = 0;
		for (std::size_t i = 0; i < std::min(edcFv.size(), edcConv.size()); ++i)
		{
			if (edcFv[i] > -5.0 || edcFv[i] < -40.0)
			{
				continue;
			}
			worst = std::max(worst, std::fabs(edcFv[i] - edcConv[i]));
			++counted;
		}
		std::cout << "edc " << irPresetName(pair.preset) << ": freeverb T30 " << fvT30 << " s, conv T30 " << convT30 << " s (rt60 setting " << settings.rt60
			<< "), worst EDC difference between -5 and -40 dB of the freeverb curve: " << worst << " dB\n"
			<< "  at 0.1 0.25 0.5 1.0 s: freeverb";
		for (const double t : {0.1, 0.25, 0.5, 1.0})
		{
			std::cout << ' ' << edcFv[static_cast<std::size_t>(t * RATE)];
		}
		std::cout << "  conv";
		for (const double t : {0.1, 0.25, 0.5, 1.0})
		{
			std::cout << ' ' << edcConv[static_cast<std::size_t>(t * RATE)];
		}
		std::cout << std::endl;
		REQUIRE(counted > 1000);
		CHECK(std::fabs(convT30 - fvT30) / fvT30 < 0.05);
		CHECK(worst < 8.0);
		for (std::size_t i = 1; i < edcConv.size(); ++i)
		{
			REQUIRE(edcConv[i] <= edcConv[i - 1] + 1.0e-9);
			REQUIRE(edcFv[i] <= edcFv[i - 1] + 1.0e-9);
		}
	}
}

TEST_CASE("Convolution reverb and Freeverb return a similar amount of energy at their default wet", "[reverb][ir][freeverb]")
{
	// 既定の wet = 0.3 で、IR のエネルギーを 1 にそろえた畳み込みは、Freeverb の hall の既定 (wet 0.28) と同じ桁の大きさで戻る
	NamedReverbSettings conv;
	conv.engine = ReverbEngine::Convolution;
	conv.synth = SynthIrSettings::forPreset(IrPreset::Hall);
	NamedReverbStream stream(conv, 44100);
	double convEnergy = 0.0;
	for (std::size_t i = 0; i < 44100 * 5; ++i)
	{
		float l = 0.0f;
		float r = 0.0f;
		stream.process(i == 0 ? 1.0f : 0.0f, l, r);
		convEnergy += static_cast<double>(l) * l;
	}
	const double fvEnergy = energyOf(freeverbIr(ReverbType::Hall, 44100 * 8));
	const double ratioDb = 10.0 * std::log10(convEnergy / fvEnergy);
	std::cout << "return energy for a unit impulse: conv " << convEnergy << ", freeverb hall " << fvEnergy << " (" << ratioDb << " dB)" << std::endl;
	CHECK(std::fabs(ratioDb) < 2.0);
}
