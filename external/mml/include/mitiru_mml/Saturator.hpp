#pragma once
/// @file Saturator.hpp
/// @brief tanh 型のソフトクリップ。4 倍にオーバーサンプリングして、折り返しのエイリアスを抑える
/// @details y = tanh(g * x) / g。g は drive (dB) から決まり、小さな音の音量は変わらず、大きな音だけが丸まって倍音が増える。
///          アップとダウンのサンプリングは、2 本のオールパスの並列でできた半帯域の IIR フィルター (楕円型に近い等リップル) を 2 段重ねる。
///          IIR なので、FIR のように全体を遅らせず、位相がずれるだけ。ほかのグループとの時間ずれは起きない。
///          1 サンプルずつ状態を進めるので、一括でもストリーミングでも塊の切り方によらず同じ値になる。

#include <cmath>
#include <cstddef>
#include <vector>

namespace mitiru_mml
{

/// @brief 1 次のオールパス (a + z^-1) / (1 + a z^-1) の列
class AllpassChain
{
public:
	AllpassChain() = default;

	AllpassChain(const double* coefficients, std::size_t count)
		: m_coef(coefficients, coefficients + count), m_x1(count, 0.0), m_y1(count, 0.0)
	{
	}

	[[nodiscard]] double process(double x) noexcept
	{
		for (std::size_t i = 0; i < m_coef.size(); ++i)
		{
			const double y = m_coef[i] * (x - m_y1[i]) + m_x1[i];
			m_x1[i] = x;
			m_y1[i] = y;
			x = y;
		}
		return x;
	}

private:
	std::vector<double> m_coef;
	std::vector<double> m_x1;
	std::vector<double> m_y1;
};

/// @brief 半帯域の IIR フィルターによる 2 倍のアップサンプラーとダウンサンプラー
/// @details H(z) = (A0(z^2) + z^-1 A1(z^2)) / 2。直流のゲインは 1。
class HalfbandIir
{
public:
	/// @brief 通過域 0.227 fs まで平坦で、0.273 fs から先を 52 dB 以上下げる (fs は高い側のレート)
	[[nodiscard]] static HalfbandIir steep()
	{
		static constexpr double A0[] = {0.12565843058400525, 0.6750159634680851};
		static constexpr double A1[] = {0.40218112904894165, 0.8959354815047484};
		return HalfbandIir(A0, 2, A1, 2);
	}

	/// @brief 0.35 fs から先を 53 dB 下げる。2 段目の、通過域が狭くてよい側
	[[nodiscard]] static HalfbandIir gentle()
	{
		static constexpr double A0[] = {0.15760555356162909};
		static constexpr double A1[] = {0.6148404330399466};
		return HalfbandIir(A0, 1, A1, 1);
	}

	/// @brief 1 サンプルを 2 サンプルにする (e が先、o があと)
	void up(double x, double& e, double& o) noexcept
	{
		e = m_upEven.process(x);
		o = m_upOdd.process(x);
	}

	/// @brief 時間順の 2 サンプル (first、second) を 1 サンプルにする
	[[nodiscard]] double down(double first, double second) noexcept
	{
		const double y = 0.5 * (m_downEven.process(first) + m_pendingOdd);
		m_pendingOdd = m_downOdd.process(second);
		return y;
	}

private:
	HalfbandIir(const double* a0, std::size_t n0, const double* a1, std::size_t n1)
		: m_upEven(a0, n0), m_upOdd(a1, n1), m_downEven(a0, n0), m_downOdd(a1, n1)
	{
	}

	AllpassChain m_upEven;
	AllpassChain m_upOdd;
	AllpassChain m_downEven;
	AllpassChain m_downOdd;
	double m_pendingOdd = 0.0;
};

/// @brief モノラル 1 チャンネルのサチュレーター (4 倍のオーバーサンプリング)
class Saturator
{
public:
	/// @param driveDb 0 dB で g = 1。大きいほど深く丸まる
	explicit Saturator(float driveDb)
		: m_gain(std::pow(10.0, static_cast<double>(driveDb) / 20.0))
		, m_stage1(HalfbandIir::steep())
		, m_stage2(HalfbandIir::gentle())
	{
	}

	[[nodiscard]] float process(float x)
	{
		double a = 0.0;
		double b = 0.0;
		m_stage1.up(static_cast<double>(x), a, b);
		const double ya = stage2(a);
		const double yb = stage2(b);
		return static_cast<float>(m_stage1.down(ya, yb));
	}

	/// @brief オーバーサンプリングなしの同じ曲線。エイリアスの比較に使う
	[[nodiscard]] float shapeOnly(float x) const
	{
		return static_cast<float>(shape(static_cast<double>(x)));
	}

private:
	[[nodiscard]] double shape(double x) const
	{
		return std::tanh(m_gain * x) / m_gain;
	}

	[[nodiscard]] double stage2(double x)
	{
		double a = 0.0;
		double b = 0.0;
		m_stage2.up(x, a, b);
		return m_stage2.down(shape(a), shape(b));
	}

	double m_gain;
	HalfbandIir m_stage1;
	HalfbandIir m_stage2;
};

} // namespace mitiru_mml
