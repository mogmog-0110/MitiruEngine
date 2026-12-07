#pragma once

/// @file SfxDsp.hpp
/// @brief 効果音生成の部品。乱数、雑音、biquad、発振器、補間、ループの継ぎ目
/// @details 乱数は std の分布を使わない。結果が標準ライブラリの実装によって変わり、同じ seed から同じ byte を生成できないため。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include <mitiru/audio/mix/BusEq.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>

namespace mitiru::audio::synth
{

/// @brief mulberry32。32 bit 整数だけで計算し、どの処理系でも同じ並びになる
class SfxRng
{
public:
	explicit SfxRng(std::uint32_t seed) noexcept : m_state(seed) {}

	[[nodiscard]] double next() noexcept
	{
		m_state += 0x6D2B79F5u;
		std::uint32_t h = (m_state ^ (m_state >> 15)) * (m_state | 1u);
		h ^= h + (h ^ (h >> 7)) * (h | 61u);
		return static_cast<double>(h ^ (h >> 14)) / 4294967296.0;
	}

	[[nodiscard]] float range(float lo, float hi) noexcept { return lo + (hi - lo) * static_cast<float>(next()); }
	[[nodiscard]] float signedUnit() noexcept { return static_cast<float>(next() * 2.0 - 1.0); }

private:
	std::uint32_t m_state;
};

/// @brief 層ごとに seed を分ける。層の番号から作るので、後ろに層を足しても前の層の乱数列は変わらない (間に挟むと後ろの層が変わる)
[[nodiscard]] inline std::uint32_t sfxMixSeed(std::uint32_t seed, std::uint32_t salt) noexcept
{
	std::uint32_t h = seed ^ (salt * 0x9E3779B9u + 0x7F4A7C15u);
	h ^= h >> 16;
	h *= 0x85EBCA6Bu;
	h ^= h >> 13;
	h *= 0xC2B2AE35u;
	h ^= h >> 16;
	return h;
}

[[nodiscard]] inline float sfxDbToGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
[[nodiscard]] inline float sfxGainToDb(float g) noexcept { return 20.0f * std::log10(std::max(g, 1e-9f)); }
[[nodiscard]] inline float sfxSemitonesToRatio(float s) noexcept { return std::pow(2.0f, s / 12.0f); }

/// @brief 白色雑音、桃色雑音（Paul Kellet の近似）、茶色雑音（漏れのある積分）
class SfxNoise
{
public:
	explicit SfxNoise(SfxNoiseColor c) noexcept : m_color(c) {}

	[[nodiscard]] float next(SfxRng& rng) noexcept
	{
		const float white = rng.signedUnit();
		if (m_color == SfxNoiseColor::White) { return white; }
		if (m_color == SfxNoiseColor::Brown)
		{
			m_brown = 0.987f * m_brown + 0.087f * white;
			return m_brown;
		}
		m_b[0] = 0.99886f * m_b[0] + white * 0.0555179f;
		m_b[1] = 0.99332f * m_b[1] + white * 0.0750759f;
		m_b[2] = 0.96900f * m_b[2] + white * 0.1538520f;
		m_b[3] = 0.86650f * m_b[3] + white * 0.3104856f;
		m_b[4] = 0.55000f * m_b[4] + white * 0.5329522f;
		m_b[5] = -0.7616f * m_b[5] - white * 0.0168980f;
		const float pink = (m_b[0] + m_b[1] + m_b[2] + m_b[3] + m_b[4] + m_b[5] + m_b[6] + white * 0.5362f) * 0.14f;
		m_b[6] = white * 0.115926f;
		return pink;
	}

private:
	SfxNoiseColor m_color;
	float m_b[7] = {};
	float m_brown = 0.0f;
};

struct SfxBiquad
{
	mix::BiquadCoeffs k;
	double z1 = 0.0;
	double z2 = 0.0;

	[[nodiscard]] float step(float x) noexcept
	{
		const double y = k.b0 * x + z1;
		z1 = k.b1 * x - k.a1 * y + z2;
		z2 = k.b2 * x - k.a2 * y;
		return static_cast<float>(y);
	}
};

[[nodiscard]] inline SfxBiquad sfxLowPass(float hz, float rate) noexcept
{
	return SfxBiquad{mix::eqBiquad(mix::EqBand{mix::EqBandType::LowPass, hz, 0.0f, 0.71f}, rate)};
}

/// @brief 折れ線の周波数に沿って動くフィルター。係数は、負荷を抑えつつ聞き分けられない細かさになる kUpdateFrames ごとに作り直す
inline void sfxApplyFilter(std::vector<float>& x, const SfxFilter& f, float rate)
{
	constexpr std::size_t kUpdateFrames = 32;
	SfxBiquad bq;
	mix::EqBand band = f.band;
	for (std::size_t i = 0; i < x.size(); ++i)
	{
		if (i == 0 || (!f.hz.isConstant() && i % kUpdateFrames == 0))
		{
			band.hz = f.hz.at(static_cast<float>(i) / rate);
			bq.k = mix::eqBiquad(band, rate);
		}
		x[i] = bq.step(x[i]);
	}
}

[[nodiscard]] inline float sfxEnvelopeAt(const SfxEnvelope& e, float t) noexcept
{
	if (e.curve) { return e.curve->at(t); }
	const float rise = e.attackSec > 0.0f ? std::clamp(t / e.attackSec, 0.0f, 1.0f) : 1.0f;
	if (e.decaySec <= 0.0f) { return rise; }
	return rise * std::exp(-std::max(0.0f, t - e.attackSec) / e.decaySec);
}

/// @brief 不連続部分を polyBLEP で滑らかにし、高音の折り返し雑音を抑える
[[nodiscard]] inline float sfxPolyBlep(double phase, double dt) noexcept
{
	if (phase < dt) { const double t = phase / dt; return static_cast<float>(t + t - t * t - 1.0); }
	if (phase > 1.0 - dt) { const double t = (phase - 1.0) / dt; return static_cast<float>(t * t + t + t + 1.0); }
	return 0.0f;
}

[[nodiscard]] inline float sfxOscillator(SfxWave w, double phase, double dt) noexcept
{
	switch (w)
	{
	case SfxWave::Sine:     return static_cast<float>(std::sin(2.0 * std::numbers::pi * phase));
	case SfxWave::Triangle: return static_cast<float>(1.0 - 4.0 * std::abs(phase - 0.5));
	case SfxWave::Saw:      return static_cast<float>(2.0 * phase - 1.0) - sfxPolyBlep(phase, dt);
	case SfxWave::Square:
	{
		const double half = phase + 0.5 - std::floor(phase + 0.5);
		return (phase < 0.5 ? 1.0f : -1.0f) + sfxPolyBlep(phase, dt) - sfxPolyBlep(half, dt);
	}
	}
	return 0.0f;
}

/// @brief 線形補間で読む。範囲外は 0、loop のときは先頭へ戻る
[[nodiscard]] inline float sfxSampleAt(const std::vector<float>& s, double at, bool loop) noexcept
{
	if (s.empty()) { return 0.0f; }
	const double n = static_cast<double>(s.size());
	if (loop) { at = std::fmod(std::fmod(at, n) + n, n); }
	if (at < 0.0 || at >= n) { return 0.0f; }
	const auto i = static_cast<std::size_t>(at);
	const float a = s[i];
	const float b = (i + 1 < s.size()) ? s[i + 1] : (loop ? s[0] : 0.0f);
	return a + static_cast<float>(at - static_cast<double>(i)) * (b - a);
}

/// @brief step 倍の速さで読み直す。step > 1 のときは短く高くなる。読み飛ばしによる折り返し雑音を先に low-pass で抑える
/// @brief 速く読む・低い rate へ移す前に、新しいナイキストより上を落とす (8 次の Butterworth、4 段の biquad)。
/// 2 次 1 段 (12 dB/oct) では、ナイキストの少し上の成分が低い周波数へ折り返して、合成の安っぽい音になる
inline void sfxBandLimit(std::vector<float>& x, double cutoffHz, double rate)
{
	static constexpr float kButterworthQ[] = {0.5098f, 0.6013f, 0.9000f, 2.5629f};
	for (float q : kButterworthQ)
	{
		SfxBiquad lp{mix::eqBiquad(mix::EqBand{mix::EqBandType::LowPass, static_cast<float>(cutoffHz), 0.0f, q}, rate)};
		for (float& v : x) { v = lp.step(v); }
	}
}

inline constexpr double kSfxAliasCutoff = 0.45;   // rate に対する通過域の上端 (ナイキストの 9 割)

[[nodiscard]] inline std::vector<float> sfxResample(const std::vector<float>& in, double step, float rate)
{
	if (step <= 0.0) { sfxFail("読み直しの速さは正の数"); }
	std::vector<float> src = in;
	if (step > 1.0) { sfxBandLimit(src, rate * kSfxAliasCutoff / step, rate); }
	const auto frames = static_cast<std::size_t>(std::floor(static_cast<double>(in.size()) / step));
	std::vector<float> out(frames);
	for (std::size_t i = 0; i < frames; ++i) { out[i] = sfxSampleAt(src, static_cast<double>(i) * step, false); }
	return out;
}

/// @brief 録音をレシピの rate へ移す。高い rate からは先に帯域を絞り、低い rate からは線形補間の鏡像を後で落とす
[[nodiscard]] inline SfxClip sfxClipAtRate(const SfxClip& clip, std::uint32_t rate)
{
	if (clip.sampleRate == rate || clip.mono.empty()) { return clip; }
	const double step = static_cast<double>(clip.sampleRate) / rate;
	std::vector<float> src = clip.mono;
	if (step > 1.0) { sfxBandLimit(src, rate * kSfxAliasCutoff, clip.sampleRate); }
	SfxClip out{rate, std::vector<float>(static_cast<std::size_t>(std::floor(static_cast<double>(src.size()) / step)))};
	for (std::size_t i = 0; i < out.mono.size(); ++i) { out.mono[i] = sfxSampleAt(src, static_cast<double>(i) * step, false); }
	if (step < 1.0) { sfxBandLimit(out.mono, clip.sampleRate * kSfxAliasCutoff, rate); }
	return out;
}

/// @brief frames より後ろの overlap 分を終端の続きとして先頭へ重ね、継ぎ目で波形が切れないようにする
[[nodiscard]] inline std::vector<float> sfxCloseLoop(const std::vector<float>& in, std::size_t frames, std::size_t overlap)
{
	if (overlap < 2 || overlap > frames || in.size() < frames + overlap) { sfxFail("ループの継ぎ目に要る続きの長さが足りない"); }
	std::vector<float> out(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(frames));
	for (std::size_t i = 0; i < overlap; ++i)
	{
		const double w = (1.0 - std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(overlap - 1))) * 0.5;
		out[i] = static_cast<float>(in[frames + i] * (1.0 - w) + in[i] * w);
	}
	return out;
}

} // namespace mitiru::audio::synth
