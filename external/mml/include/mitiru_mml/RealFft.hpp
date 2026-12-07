#pragma once
/// @file RealFft.hpp
/// @brief 実数列の FFT (基数 2、float)。畳み込みリバーブの内部用
/// @details 長さ n の実数列を、長さ n/2 の複素 FFT 1 回とその前後の組み替えで変換する。
///          外部のライブラリは使わない (自前の実装。THIRD_PARTY_NOTICES の 5)。
///          ツイドルは構築時に double で求めて float にするので、同じ n なら Debug でも Release でも同じ表になる。
///          スペクトルは bins() 個の複素数を (re, im) の順に並べた配列。inverse() は 1/n を掛けるので、inverse(forward(x)) は x に戻る。

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace mitiru_mml
{

class RealFft
{
public:
	/// @param n 2 のべき乗で 8 以上
	explicit RealFft(std::size_t n)
		: m_n(n), m_m(n / 2)
	{
		if (n < 8 || (n & (n - 1)) != 0)
		{
			throw std::invalid_argument("RealFft: size must be a power of two of at least 8");
		}
		const double pi = 3.14159265358979323846264338327950288;
		m_rev.resize(m_m);
		std::size_t bits = 0;
		while ((std::size_t{1} << bits) < m_m)
		{
			++bits;
		}
		for (std::size_t i = 0; i < m_m; ++i)
		{
			std::size_t r = 0;
			for (std::size_t b = 0; b < bits; ++b)
			{
				if ((i >> b) & 1u)
				{
					r |= std::size_t{1} << (bits - 1 - b);
				}
			}
			m_rev[i] = static_cast<std::uint32_t>(r);
		}
		// 段ごとに連続させる。半分の長さ half の段は [half-1, 2*half-1) に置く
		m_stage.resize((m_m - 1) * 2);
		for (std::size_t half = 1; half < m_m; half <<= 1)
		{
			for (std::size_t k = 0; k < half; ++k)
			{
				const double a = -pi * static_cast<double>(k) / static_cast<double>(half);
				m_stage[(half - 1 + k) * 2] = static_cast<float>(std::cos(a));
				m_stage[(half - 1 + k) * 2 + 1] = static_cast<float>(std::sin(a));
			}
		}
		m_post.resize((m_m + 1) * 2);
		for (std::size_t k = 0; k <= m_m; ++k)
		{
			const double a = -2.0 * pi * static_cast<double>(k) / static_cast<double>(m_n);
			m_post[k * 2] = static_cast<float>(std::cos(a));
			m_post[k * 2 + 1] = static_cast<float>(std::sin(a));
		}
		m_work.assign(m_m * 2, 0.0f);
	}

	[[nodiscard]] std::size_t size() const noexcept
	{
		return m_n;
	}

	/// @brief スペクトルの複素数の数 (n/2 + 1)
	[[nodiscard]] std::size_t bins() const noexcept
	{
		return m_m + 1;
	}

	/// @param in n 個の実数
	/// @param out bins() * 2 個の float (re, im の順)
	void forward(const float* in, float* out) const
	{
		for (std::size_t i = 0; i < m_m * 2; ++i)
		{
			m_work[i] = in[i];
		}
		complexFft(m_work.data(), false);
		const float* z = m_work.data();
		for (std::size_t k = 0; k <= m_m; ++k)
		{
			const std::size_t a = (k == m_m) ? 0 : k;
			const std::size_t b = (k == 0) ? 0 : m_m - k;
			const float ar = z[a * 2];
			const float ai = z[a * 2 + 1];
			const float br = z[b * 2];
			const float bi = -z[b * 2 + 1];
			const float er = 0.5f * (ar + br);
			const float ei = 0.5f * (ai + bi);
			// (A - conj(B)) / (2i) = -i/2 * (A - conj(B))
			const float dr = 0.5f * (ai - bi);
			const float di = -0.5f * (ar - br);
			const float wr = m_post[k * 2];
			const float wi = m_post[k * 2 + 1];
			out[k * 2] = er + (dr * wr - di * wi);
			out[k * 2 + 1] = ei + (dr * wi + di * wr);
		}
	}

	/// @param spectrum bins() * 2 個の float
	/// @param out n 個の実数
	void inverse(const float* spectrum, float* out) const
	{
		for (std::size_t k = 0; k < m_m; ++k)
		{
			const std::size_t b = m_m - k;
			const float xr = spectrum[k * 2];
			const float xi = spectrum[k * 2 + 1];
			const float cr = spectrum[b * 2];
			const float ci = -spectrum[b * 2 + 1];
			const float er = 0.5f * (xr + cr);
			const float ei = 0.5f * (xi + ci);
			const float dr = 0.5f * (xr - cr);
			const float di = 0.5f * (xi - ci);
			const float wr = m_post[k * 2];
			const float wi = -m_post[k * 2 + 1];
			const float or_ = dr * wr - di * wi;
			const float oi = dr * wi + di * wr;
			// Z = E + i*O
			m_work[k * 2] = er - oi;
			m_work[k * 2 + 1] = ei + or_;
		}
		complexFft(m_work.data(), true);
		const float scale = 1.0f / static_cast<float>(m_m);
		for (std::size_t i = 0; i < m_m * 2; ++i)
		{
			out[i] = m_work[i] * scale;
		}
	}

private:
	void complexFft(float* a, bool inverse) const
	{
		const std::size_t m = m_m;
		for (std::size_t i = 0; i < m; ++i)
		{
			const std::size_t j = m_rev[i];
			if (i < j)
			{
				const float tr = a[i * 2];
				const float ti = a[i * 2 + 1];
				a[i * 2] = a[j * 2];
				a[i * 2 + 1] = a[j * 2 + 1];
				a[j * 2] = tr;
				a[j * 2 + 1] = ti;
			}
		}
		const float sign = inverse ? -1.0f : 1.0f;
		for (std::size_t half = 1; half < m; half <<= 1)
		{
			const float* tw = m_stage.data() + (half - 1) * 2;
			for (std::size_t i = 0; i < m; i += half * 2)
			{
				float* lo = a + i * 2;
				float* hi = lo + half * 2;
				for (std::size_t k = 0; k < half; ++k)
				{
					const float wr = tw[k * 2];
					const float wi = sign * tw[k * 2 + 1];
					const float xr = hi[k * 2];
					const float xi = hi[k * 2 + 1];
					const float vr = xr * wr - xi * wi;
					const float vi = xr * wi + xi * wr;
					const float ur = lo[k * 2];
					const float ui = lo[k * 2 + 1];
					lo[k * 2] = ur + vr;
					lo[k * 2 + 1] = ui + vi;
					hi[k * 2] = ur - vr;
					hi[k * 2 + 1] = ui - vi;
				}
			}
		}
	}

	std::size_t m_n;
	std::size_t m_m;
	std::vector<std::uint32_t> m_rev;
	std::vector<float> m_stage;
	std::vector<float> m_post;
	mutable std::vector<float> m_work;
};

} // namespace mitiru_mml
