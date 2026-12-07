#pragma once
/// @file ReverbIr.hpp
/// @brief 畳み込みリバーブのインパルスレスポンス (IR) の型と、同梱の IR の代わりに使う決定的な合成 IR
/// @details 著作権のある IR は同梱しない。合成 IR は、(1) 帯域ごとに違う速さで指数減衰するノイズの尾 (7 帯域。
///          減衰時間は 125 Hz、1 kHz、8 kHz の 3 点から、周波数の対数で直線に補間する)、(2) 尾の反射の密度が
///          時間の 2 乗で増えて mixMs で満杯になる拡散、(3) 初期反射 (離散のタップ) を足して作る。
///          乱数は ModernRng (シード固定) だけで、同じ設定とサンプルレートなら同じ IR になる。左右は別のシード。
///          spring だけは、ばねの往復を真似た下降チャープの繰り返しを足す。

#include <mitiru_mml/Biquad.hpp>
#include <mitiru_mml/ModernRng.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief IR (1 本か 2 本)。right が空ならモノラル
struct ImpulseResponse
{
	std::vector<float> left;
	std::vector<float> right;
	std::uint32_t sampleRate = 44100;

	[[nodiscard]] bool stereo() const noexcept
	{
		return !right.empty();
	}

	[[nodiscard]] std::size_t frames() const noexcept
	{
		return left.size();
	}
};

enum class IrPreset
{
	Hall,
	Plate,
	Room,
	Spring,
	Box,
};

[[nodiscard]] inline const char* irPresetName(IrPreset preset) noexcept
{
	switch (preset)
	{
	case IrPreset::Hall: return "hall";
	case IrPreset::Plate: return "plate";
	case IrPreset::Room: return "room";
	case IrPreset::Spring: return "spring";
	case IrPreset::Box: return "box";
	}
	return "hall";
}

struct SynthIrSettings
{
	IrPreset preset = IrPreset::Hall;
	float rt60 = 2.2f;          ///< 1 kHz の帯域の残響時間 (秒。-60 dB までの時間)
	float rtLow = 2.8f;         ///< 125 Hz の帯域
	float rtHigh = 1.2f;        ///< 8 kHz の帯域
	float mixMs = 90.0f;        ///< 尾の反射の密度が満杯になる時間 (ミリ秒)。0 なら最初から満杯
	float earlyDb = -6.0f;      ///< 初期反射のエネルギーの、尾のエネルギーに対する比 (dB)
	int earlyCount = 18;        ///< 初期反射のタップの数。0 で無し
	float earlyStartMs = 6.0f;
	float earlyEndMs = 90.0f;
	float lengthSeconds = 0.0f; ///< 0 なら、いちばん長い残響時間の 1.2 倍 (上限 MAX_SECONDS)
	std::uint32_t seed = 1;

	static constexpr float MAX_SECONDS = 12.0f;

	/// @brief 型ごとの初期値
	[[nodiscard]] static SynthIrSettings forPreset(IrPreset preset) noexcept
	{
		SynthIrSettings s;
		s.preset = preset;
		switch (preset)
		{
		case IrPreset::Hall:
			break;
		case IrPreset::Plate:
			s.rt60 = 1.6f;
			s.rtLow = 1.8f;
			s.rtHigh = 1.5f;
			s.mixMs = 6.0f;
			s.earlyCount = 0;
			break;
		case IrPreset::Room:
			s.rt60 = 0.7f;
			s.rtLow = 0.8f;
			s.rtHigh = 0.45f;
			s.mixMs = 30.0f;
			s.earlyDb = -3.0f;
			s.earlyCount = 12;
			s.earlyStartMs = 2.5f;
			s.earlyEndMs = 35.0f;
			break;
		case IrPreset::Spring:
			s.rt60 = 2.0f;
			s.rtLow = 2.2f;
			s.rtHigh = 0.8f;
			s.mixMs = 40.0f;
			s.earlyCount = 0;
			break;
		case IrPreset::Box:
			s.rt60 = 0.25f;
			s.rtLow = 0.3f;
			s.rtHigh = 0.15f;
			s.mixMs = 10.0f;
			s.earlyDb = 0.0f;
			s.earlyCount = 10;
			s.earlyStartMs = 1.0f;
			s.earlyEndMs = 12.0f;
			break;
		}
		return s;
	}

	/// @brief 実際の長さ (秒)
	[[nodiscard]] float resolvedLength() const noexcept
	{
		const float longest = std::max({rt60, rtLow, rtHigh});
		const float seconds = lengthSeconds > 0.0f ? lengthSeconds : longest * 1.2f;
		return std::clamp(seconds, 0.02f, MAX_SECONDS);
	}
};

class ReverbIr
{
public:
	static constexpr std::size_t BANDS = 7;

	/// @brief 合成する。右は、左と別のシードで作った 2 本目 (stereo が false なら空)
	[[nodiscard]] static ImpulseResponse synthesize(const SynthIrSettings& settings, std::uint32_t sampleRate, bool stereo = true)
	{
		ImpulseResponse ir;
		ir.sampleRate = sampleRate;
		ir.left = channel(settings, sampleRate, 0);
		if (stereo)
		{
			ir.right = channel(settings, sampleRate, 1);
		}
		return ir;
	}

	/// @brief 帯域ごとの残響時間 (秒)。帯域の中心は 125、250、500、1k、2k、4k、8k Hz
	[[nodiscard]] static std::array<float, BANDS> bandReverbTimes(const SynthIrSettings& s) noexcept
	{
		std::array<float, BANDS> rt{};
		for (std::size_t b = 0; b < BANDS; ++b)
		{
			const float octave = static_cast<float>(b) - 3.0f; // 1 kHz からのオクターブ数
			rt[b] = octave <= 0.0f ? s.rt60 + (s.rtLow - s.rt60) * (-octave / 3.0f)
			                       : s.rt60 + (s.rtHigh - s.rt60) * (octave / 3.0f);
			rt[b] = std::max(rt[b], 0.01f);
		}
		return rt;
	}

private:
	static float gaussian(ModernRng& rng) noexcept
	{
		// 一様乱数 3 つの和 (分散 1)。超関数を使わないので、どのビルドでも同じ値になる
		return rng.nextSigned() + rng.nextSigned() + rng.nextSigned();
	}

	static std::vector<float> channel(const SynthIrSettings& s, std::uint32_t sampleRate, std::uint32_t index)
	{
		const std::size_t frames = std::max<std::size_t>(16, static_cast<std::size_t>(s.resolvedLength() * static_cast<float>(sampleRate)));
		std::vector<float> out = diffuseTail(s, sampleRate, frames, index);
		const double tailEnergy = energy(out);
		if (s.preset == IrPreset::Spring)
		{
			const double scale = 0.15;
			for (float& v : out)
			{
				v = static_cast<float>(v * scale);
			}
			addSpring(s, sampleRate, index, out);
		}
		else if (s.earlyCount > 0)
		{
			std::vector<float> early = earlyReflections(s, sampleRate, frames, index);
			const double earlyEnergy = energy(early);
			if (earlyEnergy > 0.0)
			{
				const double scale = std::sqrt(tailEnergy * std::pow(10.0, static_cast<double>(s.earlyDb) / 10.0) / earlyEnergy);
				for (std::size_t i = 0; i < frames; ++i)
				{
					out[i] += static_cast<float>(early[i] * scale);
				}
			}
		}
		// 最後の 10% を、切れ目の音が出ないように 0 へ落とす
		const std::size_t fade = frames / 10;
		for (std::size_t i = 0; i < fade; ++i)
		{
			const double t = static_cast<double>(i) / static_cast<double>(fade);
			out[frames - 1 - i] = static_cast<float>(out[frames - 1 - i] * 0.5 * (1.0 - std::cos(3.14159265358979323846 * t)));
		}
		return out;
	}

	static double energy(const std::vector<float>& v) noexcept
	{
		double sum = 0.0;
		for (const float x : v)
		{
			sum += static_cast<double>(x) * x;
		}
		return sum;
	}

	static std::vector<float> diffuseTail(const SynthIrSettings& s, std::uint32_t sampleRate, std::size_t frames, std::uint32_t index)
	{
		ModernRng rng(mixSeed(s.seed, index, 0x1D5u));
		const double rate = static_cast<double>(sampleRate);
		const double mixSeconds = static_cast<double>(s.mixMs) * 0.001;
		std::vector<float> noise(frames);
		for (std::size_t i = 0; i < frames; ++i)
		{
			const double t = static_cast<double>(i) / rate;
			double density = 1.0;
			if (mixSeconds > 0.0)
			{
				const double u = t / mixSeconds;
				density = std::clamp(u * u, 0.01, 1.0);
			}
			if (density < 1.0)
			{
				// 密度が低い間は、まばらな反射だけを残し、期待するエネルギーが変わらないように振幅を上げる
				const bool keep = rng.nextUnit() < density;
				noise[i] = keep ? static_cast<float>(gaussian(rng) / std::sqrt(density)) : 0.0f;
			}
			else
			{
				noise[i] = gaussian(rng);
			}
		}

		return decayByBands(noise, s, sampleRate);
	}

	/// @brief 信号を 7 つの帯域に分け、帯域ごとの残響時間 (bandReverbTimes) で指数減衰させて足し直す。
	///        分けるのは低域通過の出力の差なので、減衰させなければ全部足すと元の信号に戻る
	static std::vector<float> decayByBands(const std::vector<float>& noise, const SynthIrSettings& s, std::uint32_t sampleRate)
	{
		const std::size_t frames = noise.size();
		const double rate = static_cast<double>(sampleRate);
		constexpr std::array<float, BANDS - 1> CUTOFFS{177.0f, 354.0f, 707.0f, 1414.0f, 2828.0f, 5657.0f};
		std::array<std::vector<float>, BANDS> bands;
		std::vector<float> previous(frames, 0.0f);
		for (std::size_t b = 0; b + 1 < BANDS; ++b)
		{
			Biquad lp;
			lp.set(BiquadType::LowPass, static_cast<float>(sampleRate), CUTOFFS[b], 0.70710678f);
			std::vector<float> low(frames);
			for (std::size_t i = 0; i < frames; ++i)
			{
				low[i] = lp.process(noise[i]);
			}
			bands[b].resize(frames);
			for (std::size_t i = 0; i < frames; ++i)
			{
				bands[b][i] = low[i] - previous[i];
			}
			previous = std::move(low);
		}
		bands[BANDS - 1].resize(frames);
		for (std::size_t i = 0; i < frames; ++i)
		{
			bands[BANDS - 1][i] = noise[i] - previous[i];
		}

		const std::array<float, BANDS> rt = bandReverbTimes(s);
		std::vector<float> out(frames, 0.0f);
		for (std::size_t b = 0; b < BANDS; ++b)
		{
			// -60 dB (振幅 1/1000) に rt 秒で届く
			const double perSample = std::exp(-std::log(1000.0) / (static_cast<double>(rt[b]) * rate));
			double envelope = 1.0;
			for (std::size_t i = 0; i < frames; ++i)
			{
				out[i] += static_cast<float>(bands[b][i] * envelope);
				envelope *= perSample;
			}
		}
		return out;
	}

	static std::vector<float> earlyReflections(const SynthIrSettings& s, std::uint32_t sampleRate, std::size_t frames, std::uint32_t index)
	{
		ModernRng rng(mixSeed(s.seed, index, 0xEA21u));
		const double rate = static_cast<double>(sampleRate);
		std::vector<float> early(frames, 0.0f);
		const double start = static_cast<double>(s.earlyStartMs) * 0.001;
		const double end = std::max(static_cast<double>(s.earlyEndMs) * 0.001, start + 0.001);
		const double perSample = std::exp(-std::log(1000.0) / (static_cast<double>(s.rt60) * rate));
		const bool box = s.preset == IrPreset::Box;
		const double period = 0.0037 + 0.0002 * static_cast<double>(index);
		for (int i = 0; i < s.earlyCount; ++i)
		{
			double t;
			if (box)
			{
				// 箱の壁の往復を真似て、同じ間隔で並べる。くし形の色付けになる
				t = start + period * (static_cast<double>(i + 1) + 0.06 * (static_cast<double>(rng.nextUnit()) - 0.5));
			}
			else
			{
				// 後ろほど密にする
				const double u = (static_cast<double>(i) + static_cast<double>(rng.nextUnit())) / static_cast<double>(s.earlyCount);
				t = start + (end - start) * std::pow(u, 1.3);
			}
			const auto position = static_cast<std::size_t>(t * rate);
			if (position + 2 >= frames)
			{
				continue;
			}
			const double distance = 1.0 + 8.0 * (t - start) / (end - start);
			const double sign = rng.nextSigned() < 0.0f ? -1.0 : 1.0;
			const double amplitude = sign * std::pow(perSample, static_cast<double>(position)) / distance;
			early[position] += static_cast<float>(0.25 * amplitude);
			early[position + 1] += static_cast<float>(0.5 * amplitude);
			early[position + 2] += static_cast<float>(0.25 * amplitude);
		}
		return early;
	}

	/// @brief ばねの往復: 一定の間隔で、高い音ほど先に着く下降チャープが繰り返す。
	///        繰り返しの減衰は、拡散の尾と同じ帯域ごとの残響時間 (rtlow、rt60、rthigh) で決まる
	static void addSpring(const SynthIrSettings& s, std::uint32_t sampleRate, std::uint32_t index, std::vector<float>& out)
	{
		const double rate = static_cast<double>(sampleRate);
		const double pi = 3.14159265358979323846;
		const double period = 0.038 + 0.003 * static_cast<double>(index);
		const double fHigh = 3500.0;
		const double fLow = 250.0;
		std::vector<float> pulses(out.size(), 0.0f);
		pulses[0] = 0.3f;
		for (int m = 1;; ++m)
		{
			const double t0 = period * static_cast<double>(m);
			const auto start = static_cast<std::size_t>(t0 * rate);
			if (start >= pulses.size())
			{
				break;
			}
			const double duration = 0.012;
			const auto count = static_cast<std::size_t>(duration * rate);
			for (std::size_t i = 0; i < count && start + i < out.size(); ++i)
			{
				const double tau = static_cast<double>(i) / rate;
				const double phase = 2.0 * pi * (fHigh * tau - (fHigh - fLow) * tau * tau / (2.0 * duration));
				const double window = 0.5 * (1.0 - std::cos(2.0 * pi * static_cast<double>(i) / static_cast<double>(count)));
				pulses[start + i] += static_cast<float>(window * std::sin(phase));
			}
		}
		const std::vector<float> decayed = decayByBands(pulses, s, sampleRate);
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			out[i] += decayed[i];
		}
	}
};

} // namespace mitiru_mml
