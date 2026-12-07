#pragma once

/// @file SfxCheck.hpp
/// @brief 生成した効果音を数値で確かめる。天井、音量、鳴り始め、ループの継ぎ目、帯域の割合、長く続く倍音の束
/// @details 式と閾値は lumina-sfx（MIT、qa/metrics.mjs、qa/buzz.mjs）に倣った。倍音の束は、合成音が「機械の唸り」に聞こえる主な原因なので、既定で調べる。UI の電子音などは expect.allowTonal で外す。

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <optional>
#include <vector>

#include <mitiru/audio/synth/SfxDsp.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>
#include <mitiru/audio/synth/SfxRender.hpp>
#include <mitiru/audio/synth/SfxTables.hpp>

namespace mitiru::audio::synth
{

struct SfxLoopCheck
{
	bool pass = true;
	float step = 0.0f, stepLimit = 0.0f, curvature = 0.0f, curvatureLimit = 0.0f;
};

struct SfxBuzzCheck
{
	bool checked = false;
	bool pass = true;
	float stationarySec = 0.0f;
	float atSec = 0.0f, peakHz = 0.0f, harmonicShare = 0.0f;
};

struct SfxCheckResult
{
	float peakDbfs = 0.0f;
	float ceilingDbfs = SfxLevelRules::kPeakCeilingDb;
	bool peakPass = true;
	float activeRmsDbfs = 0.0f;
	float targetRmsDbfs = 0.0f;
	bool loudnessPass = true;
	std::optional<float> onsetMs;
	bool onsetPass = true;
	std::optional<SfxLoopCheck> loop;
	float subShare = 0.0f;
	float highShare = 0.0f;
	bool spectrumPass = true;
	SfxBuzzCheck buzz;

	[[nodiscard]] bool pass() const noexcept
	{
		return peakPass && loudnessPass && onsetPass && (!loop || loop->pass) && spectrumPass && buzz.pass;
	}
};

namespace detail
{

inline constexpr std::size_t kSfxFftSize = 2048;

inline void sfxFft(std::vector<std::complex<double>>& a)
{
	const std::size_t n = a.size();
	for (std::size_t i = 1, j = 0; i < n; ++i)
	{
		std::size_t bit = n >> 1;
		for (; j & bit; bit >>= 1) { j ^= bit; }
		j ^= bit;
		if (i < j) { std::swap(a[i], a[j]); }
	}
	for (std::size_t len = 2; len <= n; len <<= 1)
	{
		const double ang = -2.0 * std::numbers::pi / static_cast<double>(len);
		for (std::size_t i = 0; i < n; i += len)
		{
			for (std::size_t k = 0; k < len / 2; ++k)
			{
				const std::complex<double> w = std::polar(1.0, ang * static_cast<double>(k));
				const auto u = a[i + k];
				const auto v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
			}
		}
	}
}

/// @brief 等間隔に並ぶ倍音の山が、高さも大きさも変わらず続く長さを数える。自然の音では高さか大きさが揺れる。
class SfxBuzzProbe
{
public:
	explicit SfxBuzzProbe(float rate) noexcept : m_rate(rate) {}

	void frame(const std::vector<double>& power, long offset)
	{
		std::size_t peak = 1;
		double total = 0.0;
		for (std::size_t k = 1; k < power.size(); ++k) { total += power[k]; if (power[k] > power[peak]) { peak = k; } }
		if (total < 0.05 || peak < 3 || peak > power.size() / 3) { m_last.reset(); return; }
		const double l = std::log(power[peak - 1] + 1e-20), mid = std::log(power[peak] + 1e-20), r = std::log(power[peak + 1] + 1e-20);
		const double den = l - 2.0 * mid + r;
		const double bin = static_cast<double>(peak) + 0.5 * (l - r) / (den != 0.0 ? den : 1.0);
		const double share = harmonicShare(power, bin, total);
		if (share < SfxLevelRules::kBuzzHarmonicShare) { m_last.reset(); return; }
		track(bin, share, 10.0 * std::log10(total), offset);
	}

	[[nodiscard]] SfxBuzzCheck result() const noexcept
	{
		SfxBuzzCheck b = m_worst;
		b.checked = true;
		b.stationarySec = m_longest;
		b.pass = m_longest < SfxLevelRules::kBuzzMaxSec;
		return b;
	}

private:
	[[nodiscard]] static double harmonicShare(const std::vector<double>& power, double bin, double total)
	{
		double best = 0.0;
		for (int divisor = 1; divisor <= 4; ++divisor)
		{
			const double f = bin / divisor;
			if (f < 3.5) { continue; }
			double comb = 0.0;
			int partials = 0;
			for (int h = 1; h <= 14; ++h)
			{
				const auto k = static_cast<std::size_t>(std::lround(h * f));
				if (k + 1 >= power.size()) { break; }
				const double local = power[k - 1] + power[k] + power[k + 1];
				comb += local;
				if (local > total * 0.009) { ++partials; }
			}
			if (partials >= 3) { best = std::max(best, comb / total); }
		}
		return best;
	}

	void track(double bin, double share, double db, long offset)
	{
		constexpr double kBinDrift = 0.10;
		constexpr double kLevelDriftDb = 3.0;
		if (!m_last || std::abs(bin - *m_last) > kBinDrift || std::max(m_high, db) - std::min(m_low, db) > kLevelDriftDb)
		{
			m_start = offset;
			m_low = m_high = db;
			m_last = bin;
		}
		m_low = std::min(m_low, db);
		m_high = std::max(m_high, db);
		const float span = static_cast<float>(static_cast<double>(offset - m_start + static_cast<long>(kSfxFftSize)) / m_rate);
		if (span > m_longest)
		{
			m_longest = span;
			m_worst.atSec = static_cast<float>(std::max(0L, m_start) / m_rate);
			m_worst.peakHz = static_cast<float>(bin * m_rate / static_cast<double>(kSfxFftSize));
			m_worst.harmonicShare = static_cast<float>(share);
		}
	}

	float m_rate;
	std::optional<double> m_last;
	long m_start = 0;
	double m_low = 0.0, m_high = 0.0;
	float m_longest = 0.0f;
	SfxBuzzCheck m_worst;
};

struct SfxSpectrum
{
	float sub = 0.0f, high = 0.0f;
	SfxBuzzCheck buzz;
};

[[nodiscard]] inline SfxSpectrum sfxSpectrum(const std::vector<float>& x, float rate, bool probeBuzz)
{
	constexpr std::size_t kHop = kSfxFftSize / 2;
	SfxBuzzProbe probe(rate);
	std::vector<std::complex<double>> buf(kSfxFftSize);
	std::vector<double> power(kHop, 0.0);
	double total = 0.0, sub = 0.0, high = 0.0;
	for (long start = -static_cast<long>(kHop); start < static_cast<long>(x.size()); start += static_cast<long>(kHop))
	{
		for (std::size_t i = 0; i < kSfxFftSize; ++i)
		{
			const long at = start + static_cast<long>(i);
			const double v = (at >= 0 && at < static_cast<long>(x.size())) ? x[static_cast<std::size_t>(at)] : 0.0;
			const double hann = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / kSfxFftSize);
			buf[i] = {v * hann, 0.0};
		}
		sfxFft(buf);
		for (std::size_t bin = 1; bin < kHop; ++bin)
		{
			const double hz = static_cast<double>(bin) * rate / kSfxFftSize;
			const double e = std::norm(buf[bin]);
			power[bin] = e;
			total += e;
			if (hz < SfxLevelRules::kSubBelowHz) { sub += e; }
			if (hz > SfxLevelRules::kHighAboveHz) { high += e; }
		}
		if (probeBuzz) { probe.frame(power, start); }
	}
	SfxSpectrum s;
	s.sub = total > 0.0 ? static_cast<float>(sub / total) : 0.0f;
	s.high = total > 0.0 ? static_cast<float>(high / total) : 0.0f;
	if (probeBuzz) { s.buzz = probe.result(); }
	return s;
}

/// @brief 継ぎ目の段差と曲がり方が、先頭と末尾の 12 ms にある通常の変化（99 パーセンタイル）に収まるかを調べる。
[[nodiscard]] inline SfxLoopCheck sfxCheckLoop(const std::vector<float>& s, float rate)
{
	const std::size_t n = s.size();
	const std::size_t len = std::min(static_cast<std::size_t>(std::lround(rate * 0.012f)), n / 4);
	std::vector<float> steps, curves;
	for (std::size_t offset : {std::size_t{0}, n - len})
	{
		for (std::size_t i = offset + 2; i < offset + len; ++i)
		{
			steps.push_back(std::abs(s[i] - s[i - 1]));
			curves.push_back(std::abs(s[i] - 2.0f * s[i - 1] + s[i - 2]));
		}
	}
	auto upper = [](std::vector<float> v) {
		std::sort(v.begin(), v.end());
		return v.empty() ? 0.0f : v[static_cast<std::size_t>(static_cast<double>(v.size()) * 0.99)];
	};
	const float wrap = s[0] - s[n - 1];
	const float firstDelta = s[1] - s[0];
	const float lastDelta = s[n - 1] - s[n - 2];
	SfxLoopCheck c;
	c.stepLimit = std::max(sfxDbToGain(-55.0f), upper(steps) * 1.5f);
	c.curvatureLimit = std::max(sfxDbToGain(-52.0f), upper(curves) * 1.75f);
	c.step = std::abs(wrap);
	c.curvature = std::max(std::abs(wrap - lastDelta), std::abs(firstDelta - wrap));
	c.pass = c.step <= c.stepLimit && c.curvature <= c.curvatureLimit;
	return c;
}

[[nodiscard]] inline bool sfxShareOk(float v, const std::optional<float>& lo, const std::optional<float>& hi) noexcept
{
	return (!lo || v >= *lo) && (!hi || v <= *hi);
}

} // namespace detail

[[nodiscard]] inline SfxCheckResult sfxCheck(const SfxRecipe& r, const SfxRendered& out)
{
	const float rate = static_cast<float>(out.sampleRate);
	std::vector<float> mono(out.frames(), 0.0f);
	float peak = 0.0f;
	for (const auto& c : out.channels)
	{
		for (std::size_t i = 0; i < c.size(); ++i) { mono[i] += c[i] / static_cast<float>(out.channels.size()); peak = std::max(peak, std::abs(c[i])); }
	}
	SfxCheckResult res;
	res.peakDbfs = sfxGainToDb(peak);
	res.ceilingDbfs = sfxCeilingDb(r);
	res.peakPass = res.peakDbfs <= res.ceilingDbfs;
	res.activeRmsDbfs = sfxGainToDb(sfxActiveRms(out.channels, rate));
	res.targetRmsDbfs = sfxTargetRmsDb(r);
	res.loudnessPass = std::abs(res.activeRmsDbfs - res.targetRmsDbfs) <= SfxLevelRules::kRmsToleranceDb;
	if (r.loop) { res.loop = detail::sfxCheckLoop(mono, rate); }
	else
	{
		const float threshold = std::max(peak * 0.02f, sfxDbToGain(-60.0f));
		std::size_t i = 0;
		while (i < mono.size() && std::abs(mono[i]) < threshold) { ++i; }
		if (i < mono.size()) { res.onsetMs = static_cast<float>(i) / rate * 1000.0f; }
		res.onsetPass = res.onsetMs && *res.onsetMs < SfxLevelRules::kOnsetMaxMs;
	}
	const detail::SfxSpectrum s = detail::sfxSpectrum(mono, rate, !r.expect.allowTonal);
	res.subShare = s.sub;
	res.highShare = s.high;
	res.spectrumPass = detail::sfxShareOk(s.sub, r.expect.subMin, r.expect.subMax) && detail::sfxShareOk(s.high, r.expect.highMin, r.expect.highMax);
	res.buzz = s.buzz;
	return res;
}

} // namespace mitiru::audio::synth
