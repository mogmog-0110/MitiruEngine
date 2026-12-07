#pragma once
/// @file LofiFx.hpp
/// @brief ビットクラッシャー (量子化とゼロ次ホールドのサンプルレート低下) と、テープの揺れ (ワウ・フラッター) の遅延線
/// @details どちらも 1 フレームずつ状態を進め、乱数は ModernRng のシード固定だけを使うので、一括でもストリーミングでも、
///          塊の切り方によらず同じ値になる。

#include <mitiru_mml/GroupLofi.hpp>
#include <mitiru_mml/ModernRng.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief 量子化とサンプルレート低下。サンプルレート低下は補間も帯域制限もしないゼロ次ホールドで、折り返しをそのまま残す
/// @details 量子化は PCM と同じ片側が 1 段多い形 (整数の -S から S-1、S は 2^(bits-1))。無音は 0 のままで、段数は 2^bits になる。
///          bits=1 は -1 と 0 の 2 値で、直流がずれる。サンプルレートは整数の Hz に丸め、位相は整数で数えるので、44100 に割り切れない値でも周期が狂わない。
class BitCrusher
{
public:
	/// @param seed ディザの乱数のシード (グループの番号から作る)
	BitCrusher(const GroupLofi& lofi, std::uint32_t sampleRate, std::uint32_t seed)
		: m_rate(sampleRate)
		, m_dither(lofi.crushDither)
		, m_rngLeft(mixSeed(seed, 0xB17C, 0))
		, m_rngRight(mixSeed(seed, 0xB17C, 1))
	{
		if (lofi.bits)
		{
			m_scale = std::exp2(static_cast<double>(*lofi.bits) - 1.0);
			m_low = -std::floor(m_scale);
			m_high = std::floor(m_scale) - 1.0;
			m_quantize = true;
		}
		if (lofi.srate && static_cast<std::uint64_t>(std::llround(static_cast<double>(*lofi.srate))) < sampleRate)
		{
			m_holdHz = static_cast<std::uint64_t>(std::llround(static_cast<double>(*lofi.srate)));
			// 最初のサンプルで必ず新しい値を取る
			m_phase = static_cast<std::uint64_t>(sampleRate) - m_holdHz;
		}
	}

	void process(float& left, float& right)
	{
		if (m_holdHz != 0)
		{
			m_phase += m_holdHz;
			if (m_phase >= m_rate)
			{
				m_phase -= m_rate;
				m_heldLeft = quantize(left, m_rngLeft);
				m_heldRight = quantize(right, m_rngRight);
			}
			left = m_heldLeft;
			right = m_heldRight;
			return;
		}
		left = quantize(left, m_rngLeft);
		right = quantize(right, m_rngRight);
	}

private:
	[[nodiscard]] float quantize(float x, ModernRng& rng)
	{
		if (!m_quantize)
		{
			return x;
		}
		double v = std::clamp(static_cast<double>(x), -1.0, 1.0) * m_scale;
		if (m_dither)
		{
			v += static_cast<double>(rng.nextUnit()) + static_cast<double>(rng.nextUnit()) - 1.0;
		}
		const double q = std::clamp(std::floor(v + 0.5), m_low, m_high);
		return static_cast<float>(q / m_scale);
	}

	std::uint64_t m_rate;
	bool m_dither;
	ModernRng m_rngLeft;
	ModernRng m_rngRight;
	bool m_quantize = false;
	double m_scale = 1.0;
	double m_low = 0.0;
	double m_high = 0.0;
	std::uint64_t m_holdHz = 0;
	std::uint64_t m_phase = 0;
	float m_heldLeft = 0.0f;
	float m_heldRight = 0.0f;
};

/// @brief テープの揺れ。左右同じ遅れの変化を、4 点の 3 次補間で読む遅延線で作る
/// @details ピッチの揺れは遅れの時間微分なので、遅れを d(t) = base + A sin(2 pi f t) にすると、ピッチは最大 2^(cents/1200) 倍になる。
///          A = (2^(cents/1200) - 1) fs / (2 pi f) サンプル。遅れは負にできないので base を振幅の合計に取り、
///          その分だけ曲の頭から出力が遅れる (latencyFrames)。ランダム成分は、乱数の点を cos で補間した滑らかな遅れで、ピッチの揺れの RMS が cents になる。
class WowFlutter
{
public:
	WowFlutter(const GroupLofi& lofi, std::uint32_t sampleRate, std::uint32_t seed)
		: m_rate(static_cast<double>(sampleRate))
		, m_rng(mixSeed(seed, 0x7A9E, 0))
	{
		m_wowDepth = depthSamples(lofi.wowCents, lofi.wowHz);
		m_flutterDepth = depthSamples(lofi.flutterCents, lofi.flutterHz);
		m_wowStep = TWO_PI * static_cast<double>(lofi.wowHz) / m_rate;
		m_flutterStep = TWO_PI * static_cast<double>(lofi.flutterHz) / m_rate;
		m_segment = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(m_rate / static_cast<double>(lofi.wanderHz))));
		const double ratio = std::exp2(static_cast<double>(lofi.wanderCents) / 1200.0) - 1.0;
		// 隣り合う乱数の差を cos で補間したときの傾きの RMS は pi / (2 sqrt(3)) / 区間の長さ
		m_wanderDepth = ratio * static_cast<double>(m_segment) / 0.9068996821171089;
		m_latency = static_cast<std::size_t>(std::ceil(m_wowDepth + m_flutterDepth + m_wanderDepth)) + 3;
		std::size_t size = 16;
		while (size < 2 * m_latency + 8)
		{
			size *= 2;
		}
		m_mask = size - 1;
		m_left.assign(size, 0.0f);
		m_right.assign(size, 0.0f);
		m_next = m_rng.nextSigned();
	}

	/// @brief 揺れの中心の遅れ (フレーム)。曲の頭から、グループの音がこれだけ遅れる
	[[nodiscard]] std::size_t latencyFrames() const noexcept
	{
		return m_latency;
	}

	void process(float& left, float& right)
	{
		m_left[m_n & m_mask] = left;
		m_right[m_n & m_mask] = right;

		const double delay = static_cast<double>(m_latency) + m_wowDepth * std::sin(m_wowStep * static_cast<double>(m_n))
			+ m_flutterDepth * std::sin(m_flutterStep * static_cast<double>(m_n)) + wander();
		const double position = static_cast<double>(m_n) - delay;
		const double floored = std::floor(position);
		const double frac = position - floored;
		const std::size_t at = static_cast<std::size_t>(static_cast<std::int64_t>(floored));
		left = interpolate(m_left, at, frac);
		right = interpolate(m_right, at, frac);
		++m_n;
	}

private:
	static constexpr double TWO_PI = 6.283185307179586;

	[[nodiscard]] double depthSamples(float cents, float hz) const
	{
		if (cents <= 0.0f)
		{
			return 0.0;
		}
		return (std::exp2(static_cast<double>(cents) / 1200.0) - 1.0) * m_rate / (TWO_PI * static_cast<double>(hz));
	}

	/// @brief 区間ごとに次の乱数へ cos で滑らかに移る遅れ。最初の乱数は 0 で、曲の頭の遅れが中心に一致する
	[[nodiscard]] double wander()
	{
		if (m_wanderDepth <= 0.0)
		{
			return 0.0;
		}
		if (m_segmentPos >= m_segment)
		{
			m_segmentPos = 0;
			m_prev = m_next;
			m_next = m_rng.nextSigned();
		}
		const double s = static_cast<double>(m_segmentPos) / static_cast<double>(m_segment);
		++m_segmentPos;
		const double blend = 0.5 * (1.0 - std::cos(3.14159265358979323846 * s));
		return m_wanderDepth * (static_cast<double>(m_prev) + (static_cast<double>(m_next) - static_cast<double>(m_prev)) * blend);
	}

	[[nodiscard]] float interpolate(const std::vector<float>& buffer, std::size_t at, double frac) const
	{
		const double y0 = buffer[(at - 1) & m_mask];
		const double y1 = buffer[at & m_mask];
		const double y2 = buffer[(at + 1) & m_mask];
		const double y3 = buffer[(at + 2) & m_mask];
		const double c1 = 0.5 * (y2 - y0);
		const double c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
		const double c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
		return static_cast<float>(((c3 * frac + c2) * frac + c1) * frac + y1);
	}

	double m_rate;
	ModernRng m_rng;
	double m_wowDepth = 0.0;
	double m_flutterDepth = 0.0;
	double m_wanderDepth = 0.0;
	double m_wowStep = 0.0;
	double m_flutterStep = 0.0;
	std::size_t m_segment = 1;
	std::size_t m_segmentPos = 0;
	float m_prev = 0.0f;
	float m_next = 0.0f;
	std::size_t m_latency = 3;
	std::size_t m_mask = 0;
	std::vector<float> m_left;
	std::vector<float> m_right;
	std::uint64_t m_n = 0;
};

} // namespace mitiru_mml
