#pragma once
/// @file Wavetable.hpp
/// @brief ウェーブテーブル (単サイクルの波形を並べた表) と、式から作る組み込みの 6 種
/// @details 1 つの表は複数のフレーム (波形) からなり、位置 0〜1 でフレームの間を補間して読む。
///          帯域制限のため、フレームごとに高調波の上限を半分ずつ減らした版 (レベル) を持ち、
///          読む側が基音の高さに合わせて選ぶ。波形は高調波の係数から逆 FFT で作るので、
///          外部のデータも乱数も使わない (digital のシードは固定)。フレームはピークを 1 にそろえる。

#include <mitiru_mml/ModernDsp.hpp>
#include <mitiru_mml/ModernRng.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace mitiru_mml
{

namespace wavetable_detail
{

using Complex = std::complex<double>;
/// @brief 高調波の係数。x(θ) = Re Σ c[h] e^{ihθ}。添字が高調波の番号 (0 は使わない)
using Spectrum = std::vector<Complex>;

/// @brief 基数 2 の FFT。inverse が true のとき e^{+i...}、係数の正規化はしない
inline void fft(std::vector<Complex>& a, bool inverse)
{
	const std::size_t n = a.size();
	for (std::size_t i = 1, j = 0; i < n; ++i)
	{
		std::size_t bit = n >> 1;
		for (; (j & bit) != 0; bit >>= 1)
		{
			j ^= bit;
		}
		j ^= bit;
		if (i < j)
		{
			std::swap(a[i], a[j]);
		}
	}
	for (std::size_t len = 2; len <= n; len <<= 1)
	{
		const double angle = (inverse ? 2.0 : -2.0) * modern_dsp::PI / static_cast<double>(len);
		const Complex step(std::cos(angle), std::sin(angle));
		for (std::size_t i = 0; i < n; i += len)
		{
			Complex w(1.0, 0.0);
			for (std::size_t k = 0; k < len / 2; ++k)
			{
				const Complex u = a[i + k];
				const Complex v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
				w *= step;
			}
		}
	}
}

} // namespace wavetable_detail

/// @brief ウェーブテーブル 1 つ (フレーム × レベルの波形)
class WavetableBank
{
public:
	static constexpr int SIZE = 2048;          ///< 1 サイクルのサンプル数
	static constexpr int LEVELS = 10;          ///< レベル L は高調波を (SIZE/2) >> L 本まで残す
	static constexpr int MAX_HARMONICS = SIZE / 2 - 1;

	[[nodiscard]] int frames() const noexcept
	{
		return m_frames;
	}

	[[nodiscard]] bool valid() const noexcept
	{
		return m_frames > 0;
	}

	/// @brief 基音のとき、ナイキスト以下に収まる高調波の本数から、使うレベルを選ぶ
	[[nodiscard]] static int levelFor(double harmonicsBelowNyquist) noexcept
	{
		int level = 0;
		while (level < LEVELS - 1 && static_cast<double>((SIZE / 2) >> level) > harmonicsBelowNyquist)
		{
			++level;
		}
		return level;
	}

	/// @brief フレーム 1 枚ぶんの波形。空の表は無音の波形を返す (範囲外の番号は端に丸める)
	[[nodiscard]] const float* table(int frame, int level) const noexcept
	{
		if (m_frames <= 0)
		{
			static const std::array<float, SIZE> SILENCE{};
			return SILENCE.data();
		}
		const int f = std::clamp(frame, 0, m_frames - 1);
		const int l = std::clamp(level, 0, LEVELS - 1);
		return m_data.data() + (static_cast<std::size_t>(f) * LEVELS + static_cast<std::size_t>(l)) * SIZE;
	}

	/// @brief 位相 (0〜1 未満) の値を、前後 4 点の 3 次補間で読む
	[[nodiscard]] static float read(const float* t, double phase) noexcept
	{
		const double x = phase * static_cast<double>(SIZE);
		const int i = static_cast<int>(x);
		const float f = static_cast<float>(x - static_cast<double>(i));
		constexpr int MASK = SIZE - 1;
		const float y0 = t[(i - 1) & MASK];
		const float y1 = t[i & MASK];
		const float y2 = t[(i + 1) & MASK];
		const float y3 = t[(i + 2) & MASK];
		const float c1 = 0.5f * (y2 - y0);
		const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
		const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
		return ((c3 * f + c2) * f + c1) * f + y1;
	}

	/// @brief 位置 (0〜1) の 2 つのフレームと混ぜる割合
	void locate(float position, int& frame0, int& frame1, float& frac) const noexcept
	{
		const float p = std::clamp(position, 0.0f, 1.0f) * static_cast<float>(std::max(m_frames - 1, 0));
		frame0 = std::max(std::min(static_cast<int>(p), m_frames - 1), 0);
		frame1 = std::min(frame0 + 1, std::max(m_frames - 1, 0));
		frac = p - static_cast<float>(frame0);
	}

	/// @brief 高調波の係数のフレーム列から作る
	[[nodiscard]] static WavetableBank fromSpectra(const std::vector<wavetable_detail::Spectrum>& spectra)
	{
		using namespace wavetable_detail;
		WavetableBank bank;
		bank.m_frames = static_cast<int>(spectra.size());
		bank.m_data.assign(spectra.size() * LEVELS * SIZE, 0.0f);
		std::vector<Complex> work(SIZE);
		for (std::size_t f = 0; f < spectra.size(); ++f)
		{
			float scale = 1.0f;
			for (int level = 0; level < LEVELS; ++level)
			{
				const int limit = std::min((SIZE / 2) >> level, MAX_HARMONICS);
				std::fill(work.begin(), work.end(), Complex(0.0, 0.0));
				const auto& s = spectra[f];
				for (int h = 1; h <= limit && static_cast<std::size_t>(h) < s.size(); ++h)
				{
					work[static_cast<std::size_t>(h)] = s[static_cast<std::size_t>(h)] * 0.5;
					work[static_cast<std::size_t>(SIZE - h)] = std::conj(s[static_cast<std::size_t>(h)]) * 0.5;
				}
				fft(work, true);
				float* dst = bank.m_data.data() + (f * LEVELS + static_cast<std::size_t>(level)) * SIZE;
				if (level == 0)
				{
					double peak = 0.0;
					for (const auto& v : work)
					{
						peak = std::max(peak, std::fabs(v.real()));
					}
					// 最も高調波が多いレベルのピークで全レベルをそろえる (レベルを替えても音量が変わらない)
					scale = peak > 1.0e-12 ? static_cast<float>(1.0 / peak) : 1.0f;
				}
				for (int n = 0; n < SIZE; ++n)
				{
					dst[n] = static_cast<float>(work[static_cast<std::size_t>(n)].real()) * scale;
				}
			}
		}
		return bank;
	}

	/// @brief 時間領域のフレーム列 (長さは 2 のべき乗でそろえる) から作る。直流は捨てる
	[[nodiscard]] static WavetableBank fromFrames(const std::vector<std::vector<float>>& frames)
	{
		using namespace wavetable_detail;
		std::vector<Spectrum> spectra;
		for (const auto& frame : frames)
		{
			const std::size_t n = frame.size();
			if (n < 8 || (n & (n - 1)) != 0)
			{
				return {};
			}
			std::vector<Complex> a(n);
			for (std::size_t i = 0; i < n; ++i)
			{
				a[i] = Complex(static_cast<double>(frame[i]), 0.0);
			}
			fft(a, false);
			Spectrum s(std::min<std::size_t>(n / 2, MAX_HARMONICS + 1), Complex(0.0, 0.0));
			for (std::size_t h = 1; h < s.size(); ++h)
			{
				s[h] = a[h] * (2.0 / static_cast<double>(n));
			}
			spectra.push_back(std::move(s));
		}
		return fromSpectra(spectra);
	}

private:
	int m_frames = 0;
	std::vector<float> m_data;
};

/// @brief 組み込みの表の数
inline constexpr int WAVETABLE_COUNT = 6;

namespace wavetable_detail
{

inline constexpr int BUILTIN_FRAMES = 24;

[[nodiscard]] inline Spectrum emptySpectrum()
{
	return Spectrum(static_cast<std::size_t>(WavetableBank::MAX_HARMONICS) + 1, Complex(0.0, 0.0));
}

/// @brief sin(hθ) の係数 b (正弦の位相)
[[nodiscard]] inline Complex sineTerm(double b) noexcept
{
	return Complex(0.0, -b);
}

/// @brief アンカーの間を直線で混ぜる (t は 0〜1)
[[nodiscard]] inline Spectrum blend(const std::vector<Spectrum>& anchors, double t)
{
	const double p = std::clamp(t, 0.0, 1.0) * static_cast<double>(anchors.size() - 1);
	const auto i = std::min(static_cast<std::size_t>(p), anchors.size() - 2);
	const double frac = p - static_cast<double>(i);
	Spectrum out = emptySpectrum();
	for (std::size_t h = 1; h < out.size(); ++h)
	{
		out[h] = anchors[i][h] * (1.0 - frac) + anchors[i + 1][h] * frac;
	}
	return out;
}

[[nodiscard]] inline std::vector<Spectrum> basicAnchors()
{
	const double pi = modern_dsp::PI;
	Spectrum sine = emptySpectrum();
	Spectrum triangle = emptySpectrum();
	Spectrum square = emptySpectrum();
	Spectrum saw = emptySpectrum();
	sine[1] = sineTerm(1.0);
	for (std::size_t h = 1; h < sine.size(); ++h)
	{
		const double hd = static_cast<double>(h);
		saw[h] = sineTerm((2.0 / pi) * ((h % 2 == 1) ? 1.0 : -1.0) / hd);
		if (h % 2 == 1)
		{
			square[h] = sineTerm((4.0 / pi) / hd);
			triangle[h] = sineTerm((8.0 / (pi * pi)) * (((h - 1) / 2) % 2 == 0 ? 1.0 : -1.0) / (hd * hd));
		}
	}
	return {sine, triangle, square, saw};
}

/// @brief 母音 (あ え い お う) のフォルマントを、基音 110 Hz の高調波の番号に置いた表
[[nodiscard]] inline std::vector<Spectrum> vowelAnchors()
{
	struct Vowel
	{
		double f1;
		double f2;
		double f3;
	};
	constexpr std::array<Vowel, 5> VOWELS = {{{730.0, 1090.0, 2440.0}, {530.0, 1840.0, 2480.0},
		{270.0, 2290.0, 3010.0}, {570.0, 840.0, 2410.0}, {300.0, 870.0, 2240.0}}};
	constexpr double F0 = 110.0;
	std::vector<Spectrum> out;
	for (const Vowel& v : VOWELS)
	{
		Spectrum s = emptySpectrum();
		for (std::size_t h = 1; h <= 160; ++h)
		{
			const double hz = static_cast<double>(h) * F0;
			const auto bump = [hz](double centre, double width, double gain)
			{
				const double x = (hz - centre) / width;
				return gain * std::exp(-0.5 * x * x);
			};
			const double shape = 0.04 + bump(v.f1, 90.0, 1.0) + bump(v.f2, 110.0, 0.6) + bump(v.f3, 150.0, 0.35);
			const double hd = static_cast<double>(h);
			// 位相を 2 次でずらして、ピークの低い (音の大きい) 波形にする
			s[h] = std::polar(shape / hd, modern_dsp::PI * hd * hd / 64.0);
		}
		out.push_back(std::move(s));
	}
	return out;
}

/// @brief パルス幅 50% から 5% まで
[[nodiscard]] inline Spectrum pwmSpectrum(double t)
{
	const double pi = modern_dsp::PI;
	const double duty = 0.5 - 0.45 * t;
	Spectrum s = emptySpectrum();
	for (std::size_t h = 1; h < s.size(); ++h)
	{
		const double hd = static_cast<double>(h);
		s[h] = std::polar((4.0 / (pi * hd)) * std::sin(pi * hd * duty), -pi * hd * duty);
	}
	return s;
}

/// @brief オルガンのドローバーのような、低い高調波 16 本の混ぜ方 4 種
[[nodiscard]] inline std::vector<Spectrum> organAnchors()
{
	constexpr std::array<std::array<double, 16>, 4> WEIGHTS = {{
		{1.0, 0.35, 0.12, 0.05, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
		{1.0, 0.9, 0.8, 0.7, 0.5, 0.5, 0.3, 0.4, 0.2, 0.25, 0.1, 0.2, 0, 0, 0, 0.15},
		{1.0, 0, 0.8, 0, 0.7, 0, 0.6, 0, 0.5, 0, 0.4, 0, 0.3, 0, 0.2, 0},
		{0.4, 0.3, 0.3, 0.6, 0.5, 0.7, 0.6, 0.8, 0.6, 0.9, 0.6, 0.8, 0.5, 0.6, 0.4, 0.5},
	}};
	std::vector<Spectrum> out;
	for (const auto& w : WEIGHTS)
	{
		Spectrum s = emptySpectrum();
		for (std::size_t h = 0; h < w.size(); ++h)
		{
			s[h + 1] = sineTerm(w[h]);
		}
		out.push_back(std::move(s));
	}
	return out;
}

/// @brief 固定のシードで作った、倍音の強さと位相がばらばらの 4 つの音色
[[nodiscard]] inline std::vector<Spectrum> digitalAnchors()
{
	std::vector<Spectrum> out;
	for (std::uint32_t k = 0; k < 4; ++k)
	{
		ModernRng rng(mixSeed(0xD1617A1u, k));
		Spectrum s = emptySpectrum();
		for (std::size_t h = 1; h <= 96; ++h)
		{
			const double u = static_cast<double>(rng.nextUnit());
			const double phase = 2.0 * modern_dsp::PI * static_cast<double>(rng.nextUnit());
			s[h] = std::polar(std::pow(u, 1.5) / std::pow(static_cast<double>(h), 0.8), phase);
		}
		out.push_back(std::move(s));
	}
	return out;
}

/// @brief 正弦波を折り返した波形 sin(d (sinθ + 0.3 t sin2θ))。d が大きいほど倍音が増える
[[nodiscard]] inline Spectrum foldSpectrum(double t)
{
	constexpr int OVERSAMPLE = 8192;
	const double d = 0.3 + 7.7 * t;
	std::vector<Complex> a(OVERSAMPLE);
	for (int n = 0; n < OVERSAMPLE; ++n)
	{
		const double theta = 2.0 * modern_dsp::PI * static_cast<double>(n) / static_cast<double>(OVERSAMPLE);
		a[static_cast<std::size_t>(n)] = Complex(std::sin(d * (std::sin(theta) + 0.3 * t * std::sin(2.0 * theta))), 0.0);
	}
	fft(a, false);
	Spectrum s = emptySpectrum();
	for (std::size_t h = 1; h < s.size(); ++h)
	{
		s[h] = a[h] * (2.0 / static_cast<double>(OVERSAMPLE));
	}
	return s;
}

[[nodiscard]] inline WavetableBank buildBuiltin(int id)
{
	std::vector<Spectrum> frames;
	const auto frameT = [](int f) { return static_cast<double>(f) / static_cast<double>(BUILTIN_FRAMES - 1); };
	switch (id)
	{
	case 0:
	{
		const auto anchors = basicAnchors();
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(blend(anchors, frameT(f)));
		break;
	}
	case 1:
	{
		const auto anchors = vowelAnchors();
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(blend(anchors, frameT(f)));
		break;
	}
	case 2:
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(pwmSpectrum(frameT(f)));
		break;
	case 3:
	{
		const auto anchors = organAnchors();
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(blend(anchors, frameT(f)));
		break;
	}
	case 4:
	{
		const auto anchors = digitalAnchors();
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(blend(anchors, frameT(f)));
		break;
	}
	case 5:
	default:
		for (int f = 0; f < BUILTIN_FRAMES; ++f) frames.push_back(foldSpectrum(frameT(f)));
		break;
	}
	return WavetableBank::fromSpectra(frames);
}

} // namespace wavetable_detail

/// @brief 組み込みの表の名前 (MML の Xtable の並びと同じ)
[[nodiscard]] inline std::string_view wavetableName(int id) noexcept
{
	constexpr std::array<std::string_view, WAVETABLE_COUNT> NAMES = {"basic", "vowel", "pwm", "organ", "digital", "fold"};
	return (id >= 0 && id < WAVETABLE_COUNT) ? NAMES[static_cast<std::size_t>(id)] : std::string_view{};
}

/// @brief 名前から組み込みの表の番号を探す (無ければ -1)
[[nodiscard]] inline int wavetableIndex(std::string_view name) noexcept
{
	for (int i = 0; i < WAVETABLE_COUNT; ++i)
	{
		if (name == wavetableName(i))
		{
			return i;
		}
	}
	return -1;
}

/// @brief 組み込みの表。初めて使うときに作り、あとは共有する (スレッドから同時に呼んでよい)
[[nodiscard]] inline const WavetableBank& builtinWavetable(int id)
{
	static std::array<std::once_flag, WAVETABLE_COUNT> flags;
	static std::array<WavetableBank, WAVETABLE_COUNT> banks;
	const auto i = static_cast<std::size_t>(std::clamp(id, 0, WAVETABLE_COUNT - 1));
	std::call_once(flags[i], [i]() { banks[i] = wavetable_detail::buildBuiltin(static_cast<int>(i)); });
	return banks[i];
}

} // namespace mitiru_mml
