#pragma once
/// @file ShapedSaturator.hpp
/// @brief 型 (tanh、tape、tube、hard、fold) とオーバーサンプリング倍率 (1、2、4) を選べるサチュレーター
/// @details 小さな信号の利得は 1 (y = f(g x) / g)。tape と tube は上下非対称で直流が出るので、出力で直流を除く。
///          従来の drive= (Saturator) とは別のクラスにして、型を書かない曲の出力を変えない。
///          tanh を 4 倍で通す指定は Saturator と同じ値になるので、GroupFx は Saturator を使う。
///
/// 型の性質 (高調波の割合は tests/TestLofiFx.cpp で測る)
///   tanh  奇数次だけ。丸みが滑らか
///   hard  奇数次だけ。±1 で切るので、倍音が多く折り返しも多い
///   tube  偶数次 (2 次) が主。tanh(u + 0.5) の傾きの揃え直し
///   tape  偶数次と奇数次の両方。軽い非対称の tanh に、直前の出力を戻す項を足して、行きと帰りで曲線がずれる (ヒステリシス風)
///   fold  奇数次。±1 を超えた分が折り返す (三角波のフォールド)

#include <mitiru_mml/GroupLofi.hpp>
#include <mitiru_mml/Saturator.hpp>

#include <cmath>
#include <cstddef>

namespace mitiru_mml
{

class ShapedSaturator
{
public:
	/// @param oversample 1 (なし)、2、4。2 は急峻な半帯域フィルター 1 段、4 は Saturator と同じ 2 段
	ShapedSaturator(SaturationType type, float driveDb, int oversample, double sampleRate)
		: m_type(type)
		, m_gain(std::pow(10.0, static_cast<double>(driveDb) / 20.0))
		, m_oversample(oversample)
		, m_stage1(HalfbandIir::steep())
		, m_stage2(HalfbandIir::gentle())
		, m_dcCoefficient(1.0 - 6.283185307179586 * 10.0 / sampleRate)
	{
	}

	[[nodiscard]] float process(float x)
	{
		double y = 0.0;
		if (m_oversample <= 1)
		{
			y = shape(static_cast<double>(x));
		}
		else
		{
			double a = 0.0;
			double b = 0.0;
			m_stage1.up(static_cast<double>(x), a, b);
			if (m_oversample == 2)
			{
				const double sa = shape(a);
				const double sb = shape(b);
				y = m_stage1.down(sa, sb);
			}
			else
			{
				const double ya = stage2(a);
				const double yb = stage2(b);
				y = m_stage1.down(ya, yb);
			}
		}
		return static_cast<float>(removeDc(y));
	}

	/// @brief オーバーサンプリングも直流除去も無しの曲線。型の形を測るのに使う
	[[nodiscard]] double curve(double x)
	{
		return shape(x);
	}

private:
	static constexpr double TUBE_BIAS = 0.5;
	static constexpr double TAPE_BIAS = 0.15;
	static constexpr double TAPE_MEMORY = 0.12;

	[[nodiscard]] static double biasedTanh(double u, double bias)
	{
		const double t = std::tanh(bias);
		return (std::tanh(u + bias) - t) / (1.0 - t * t);
	}

	/// @brief 利得 g を掛け、曲線を通し、g で割る (オーバーサンプリングした側で呼ぶ)
	[[nodiscard]] double shape(double x)
	{
		const double u = m_gain * x;
		double f = 0.0;
		switch (m_type)
		{
		case SaturationType::Tanh:
			f = std::tanh(u);
			break;
		case SaturationType::Hard:
			f = u > 1.0 ? 1.0 : (u < -1.0 ? -1.0 : u);
			break;
		case SaturationType::Fold:
			f = (2.0 / 3.14159265358979323846) * std::asin(std::sin(0.5 * 3.14159265358979323846 * u));
			break;
		case SaturationType::Tube:
			f = biasedTanh(u, TUBE_BIAS);
			break;
		case SaturationType::Tape:
		{
			// 記憶に戻す値は掛け直す前の出力。小信号の利得が 1 になるよう、あとで (1 + 記憶) を掛ける
			const double raw = biasedTanh(u - TAPE_MEMORY * m_tapeMemory, TAPE_BIAS);
			m_tapeMemory = raw;
			f = raw * (1.0 + TAPE_MEMORY);
			break;
		}
		}
		return f / m_gain;
	}

	[[nodiscard]] double stage2(double x)
	{
		double a = 0.0;
		double b = 0.0;
		m_stage2.up(x, a, b);
		const double sa = shape(a);
		const double sb = shape(b);
		return m_stage2.down(sa, sb);
	}

	[[nodiscard]] double removeDc(double x)
	{
		const double y = x - m_dcX1 + m_dcCoefficient * m_dcY1;
		m_dcX1 = x;
		m_dcY1 = std::fabs(y) < 1.0e-18 ? 0.0 : y;
		return m_dcY1;
	}

	SaturationType m_type;
	double m_gain;
	int m_oversample;
	HalfbandIir m_stage1;
	HalfbandIir m_stage2;
	double m_dcCoefficient;
	double m_dcX1 = 0.0;
	double m_dcY1 = 0.0;
	double m_tapeMemory = 0.0;
};

} // namespace mitiru_mml
