#pragma once
/// @file ReverbMetrics.hpp
/// @brief リバーブの試験と測定の道具: 時間領域の直接の畳み込み (double)、シュレーダー積分、残響時間 (T30 を 60 dB に伸ばした値)、帯域ごとの IR

#include <mitiru_mml/Biquad.hpp>
#include <mitiru_mml/RealFft.hpp>
#include <mitiru_mml/ReverbIr.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace mitiru_mml_test
{

/// @brief 直接の畳み込み (double)。y[n] = sum h[k] x[n-k]。長さは x と同じ
[[nodiscard]] inline std::vector<double> directConvolve(const std::vector<float>& h, const std::vector<float>& x)
{
	std::vector<double> y(x.size(), 0.0);
	for (std::size_t n = 0; n < x.size(); ++n)
	{
		double acc = 0.0;
		const std::size_t last = std::min(h.size() - 1, n);
		for (std::size_t k = 0; k <= last; ++k)
		{
			acc += static_cast<double>(h[k]) * static_cast<double>(x[n - k]);
		}
		y[n] = acc;
	}
	return y;
}

/// @brief 1 点の出力 (double)
[[nodiscard]] inline double directPoint(const std::vector<float>& h, const std::vector<float>& x, std::size_t n)
{
	double acc = 0.0;
	const std::size_t last = std::min(h.size() - 1, n);
	for (std::size_t k = 0; k <= last; ++k)
	{
		acc += static_cast<double>(h[k]) * static_cast<double>(x[n - k]);
	}
	return acc;
}

/// @brief シュレーダーの後ろ向き積分 (dB。先頭が 0 dB)
[[nodiscard]] inline std::vector<double> energyDecayCurveDb(const std::vector<float>& h)
{
	std::vector<double> edc(h.size(), 0.0);
	double sum = 0.0;
	for (std::size_t i = h.size(); i-- > 0;)
	{
		sum += static_cast<double>(h[i]) * h[i];
		edc[i] = sum;
	}
	const double total = edc.empty() ? 1.0 : edc[0];
	for (double& e : edc)
	{
		e = 10.0 * std::log10(std::max(e / total, 1.0e-30));
	}
	return edc;
}

/// @brief EDC の -5 dB から -35 dB の直線を引き、-60 dB に届く時間 (秒) を返す。引けなければ 0
[[nodiscard]] inline double reverbTime30(const std::vector<float>& h, double rate)
{
	const std::vector<double> edc = energyDecayCurveDb(h);
	std::size_t from = 0;
	std::size_t to = 0;
	for (std::size_t i = 0; i < edc.size(); ++i)
	{
		if (from == 0 && edc[i] <= -5.0) from = i;
		if (to == 0 && edc[i] <= -35.0) { to = i; break; }
	}
	if (from == 0 || to <= from + 4)
	{
		return 0.0;
	}
	double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
	const double n = static_cast<double>(to - from + 1);
	for (std::size_t i = from; i <= to; ++i)
	{
		const double x = static_cast<double>(i) / rate;
		sx += x;
		sy += edc[i];
		sxx += x * x;
		sxy += x * edc[i];
	}
	const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
	return slope < 0.0 ? -60.0 / slope : 0.0;
}

/// @brief 中心 hz、1 オクターブ幅 (Q = 1.414) の帯域だけを通した IR
[[nodiscard]] inline std::vector<float> octaveBand(const std::vector<float>& h, double rate, double hz)
{
	mitiru_mml::Biquad bp;
	bp.set(mitiru_mml::BiquadType::BandPass, static_cast<float>(rate), static_cast<float>(hz), 1.41421356f);
	std::vector<float> out(h.size());
	for (std::size_t i = 0; i < h.size(); ++i)
	{
		out[i] = bp.process(h[i]);
	}
	return out;
}

/// @brief 中心 hz の 1 オクターブ (hz / sqrt(2) から hz * sqrt(2)) の外のスペクトルを 0 にした IR。2 次の biquad より急で、
///        別の帯域の強い成分が裾から入って、遅い減衰に見えるのを防ぐ
[[nodiscard]] inline std::vector<float> octaveBandFft(const std::vector<float>& h, double rate, double hz)
{
	std::size_t n = 8;
	while (n < h.size())
	{
		n *= 2;
	}
	mitiru_mml::RealFft fft(n);
	std::vector<float> padded(n, 0.0f);
	std::copy(h.begin(), h.end(), padded.begin());
	std::vector<float> spectrum(fft.bins() * 2);
	fft.forward(padded.data(), spectrum.data());
	const double low = hz / std::sqrt(2.0);
	const double high = hz * std::sqrt(2.0);
	for (std::size_t k = 0; k < fft.bins(); ++k)
	{
		const double f = static_cast<double>(k) * rate / static_cast<double>(n);
		if (f < low || f > high)
		{
			spectrum[k * 2] = 0.0f;
			spectrum[k * 2 + 1] = 0.0f;
		}
	}
	std::vector<float> out(n);
	fft.inverse(spectrum.data(), out.data());
	out.resize(h.size());
	return out;
}

} // namespace mitiru_mml_test
