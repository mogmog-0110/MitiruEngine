#pragma once
/// @file VaFilters.hpp
/// @brief synth の非線形フィルター 2 種 (`Xftype=ladder`、`Xftype=diode`) と、2 倍のオーバーサンプラー
/// @details 帰還経路と入力段の飽和により、倍音と、入力が強いほどレゾナンスが弱まる挙動を作る。非線形段の折り返しを抑えるため 2 倍のレートで処理し、半帯域 IIR で元のレートに戻す。係数は Saturator.hpp の HalfbandIir の steep と同じ。音の開始時にメモリを確保しないよう、固定長の配列で持つ。
///
/// DiodeFilter の係数と段の更新には、Open303 (Robin Schmidt、MIT) の rosic::TeeBeeFilter にある TB_303 型を使う。式の出典は KVR スレッドの mystran と kunn。著作権表示は THIRD_PARTY_NOTICES。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mitiru_mml::va_filters
{

inline constexpr double PI = 3.14159265358979323846;

/// @brief 1 次オールパス `(a + z^-1) / (1 + a z^-1)` を N 段つなぐ。HalfbandIir の分岐と同じ式
template <std::size_t N>
class FixedAllpass
{
public:
	constexpr explicit FixedAllpass(const std::array<double, N>& coef) noexcept : m_coef(coef) {}

	[[nodiscard]] double process(double x) noexcept
	{
		for (std::size_t i = 0; i < N; ++i)
		{
			const double y = m_coef[i] * (x - m_y1[i]) + m_x1[i];
			m_x1[i] = x;
			m_y1[i] = y;
			x = y;
		}
		return x;
	}

private:
	std::array<double, N> m_coef;
	std::array<double, N> m_x1{};
	std::array<double, N> m_y1{};
};

/// @brief 2 倍のアップサンプリングとダウンサンプリング。通過域は 0.227 fs まで平坦で、0.273 fs 以上を 52 dB 以上下げる。fs は高い側のレート
class Halfband2x
{
public:
	void up(double x, double& first, double& second) noexcept
	{
		first = m_upEven.process(x);
		second = m_upOdd.process(x);
	}

	[[nodiscard]] double down(double first, double second) noexcept
	{
		const double y = 0.5 * (m_downEven.process(first) + m_pendingOdd);
		m_pendingOdd = m_downOdd.process(second);
		return y;
	}

private:
	static constexpr std::array<double, 2> A0{0.12565843058400525, 0.6750159634680851};
	static constexpr std::array<double, 2> A1{0.40218112904894165, 0.8959354815047484};
	FixedAllpass<2> m_upEven{A0};
	FixedAllpass<2> m_upOdd{A1};
	FixedAllpass<2> m_downEven{A0};
	FixedAllpass<2> m_downOdd{A1};
	double m_pendingOdd = 0.0;
};

/// @brief ZDF (TPT) の 4 極 Moog 型ラダー (-24 dB/oct)。帰還を加えた入力を tanh で飽和させる
/// @details 1 段は `v = (x - s) G`、`y = v + s`、`s = y + v` (`G = g / (1 + g)`、`g = tan(π fc / fs)`)。4 段では `y4 = G^4 u + S` となり、S は状態だけで決まる。線形解 `y4 = (G^4 x + S) / (1 + k G^4)` で帰還を見積もり、`u = tanh(x - k y4)` とする。Zavalishin の本の 6 章にある、反復しない近似解法を使う。レゾナンスによる低域の減少は、出力に `(1 + k/4)` を掛けて補う。
class LadderFilter
{
public:
	/// @param resonance 0〜1。1 で自己発振の直前 (`k = 3.9`)
	void setup(double cutoffHz, float resonance, double rate) noexcept
	{
		const double fc = std::clamp(cutoffHz, 10.0, rate * 0.45);
		const double g = std::tan(PI * fc / rate);
		m_G = g / (1.0 + g);
		m_k = 3.9 * static_cast<double>(std::clamp(resonance, 0.0f, 1.0f));
	}

	[[nodiscard]] double process(double x) noexcept
	{
		const double G = m_G;
		const double G2 = G * G;
		const double G4 = G2 * G2;
		const double S = (1.0 - G) * (G2 * G * m_s[0] + G2 * m_s[1] + G * m_s[2] + m_s[3]);
		const double y4lin = (G4 * x + S) / (1.0 + m_k * G4);
		double u = std::tanh(x - m_k * y4lin);
		for (auto& s : m_s)
		{
			const double v = (u - s) * G;
			const double y = v + s;
			s = y + v;
			u = y;
		}
		return u * (1.0 + 0.25 * m_k);
	}

	void reset() noexcept { m_s = {}; }

private:
	double m_G = 0.0;
	double m_k = 0.0;
	std::array<double, 4> m_s{};
};

/// @brief TB-303 型のダイオードラダー (-18 dB/oct 寄り)。帰還経路の 150 Hz 1 次ハイパスにより、カットオフが低いほどレゾナンスが弱まる。入力は tanh で飽和させる。元の TB_303 型には各段の飽和がなく、歪みは入力と後段で作る
class DiodeFilter
{
public:
	/// @param cutoffHz 200 Hz 未満は 200 Hz に制限する。元の実装と同じ下限
	/// @param resonance 0〜1。`(1 - e^{-3r}) / (1 - e^{-3})` で変換してから使う
	void setup(double cutoffHz, float resonance, double rate) noexcept
	{
		const double fc = std::clamp(cutoffHz, 200.0, std::min(20000.0, rate * 0.45));
		const double r = (1.0 - std::exp(-3.0 * static_cast<double>(std::clamp(resonance, 0.0f, 1.0f)))) / (1.0 - std::exp(-3.0));
		const double wc = 2.0 * PI * fc / rate;
		const double fx = wc * 0.70710678118654752 / (2.0 * PI);
		m_b0 = (0.00045522346 + 6.1922189 * fx) / (1.0 + 12.358354 * fx + 4.4156345 * (fx * fx));
		double k = fx * (fx * (fx * (fx * (fx * (fx + 7198.6997) - 5837.7917) - 476.47308) + 614.95611) + 213.87126) + 16.998792;
		double g = k * (1.0 / 17.0);
		g = (g - 1.0) * r + 1.0;
		m_g = g * (1.0 + r);
		m_k = k * r;
		if (rate != m_hpRate)
		{
			m_hpRate = rate;
			const double x = std::exp(-2.0 * PI * FEEDBACK_HIGHPASS_HZ / rate);
			m_hpB0 = 0.5 * (1.0 + x);
			m_hpA1 = x;
		}
	}

	[[nodiscard]] double process(double in) noexcept
	{
		const double fb = m_k * m_y[3];
		const double hp = m_hpB0 * (fb - m_hpX1) + m_hpA1 * m_hpY1;
		m_hpX1 = fb;
		m_hpY1 = hp;
		const double y0 = std::tanh(in) - hp;
		m_y[0] += 2.0 * m_b0 * (y0 - m_y[0] + m_y[1]);
		m_y[1] += m_b0 * (m_y[0] - 2.0 * m_y[1] + m_y[2]);
		m_y[2] += m_b0 * (m_y[1] - 2.0 * m_y[2] + m_y[3]);
		m_y[3] += m_b0 * (m_y[2] - 2.0 * m_y[3]);
		return 2.0 * m_g * m_y[3];
	}

	void reset() noexcept
	{
		m_y = {};
		m_hpX1 = 0.0;
		m_hpY1 = 0.0;
	}

	static constexpr double FEEDBACK_HIGHPASS_HZ = 150.0;

private:
	double m_b0 = 0.0;
	double m_k = 0.0;
	double m_g = 1.0;
	std::array<double, 4> m_y{};
	double m_hpRate = 0.0;
	double m_hpB0 = 0.0;
	double m_hpA1 = 0.0;
	double m_hpX1 = 0.0;
	double m_hpY1 = 0.0;
};

/// @brief 1 チャンネル分の非線形フィルター。2 倍のレートで処理し、入力に利得 drive を掛け、出力でその利得を戻す
class OversampledVaFilter
{
public:
	enum class Kind : std::uint8_t
	{
		Ladder,
		Diode,
	};

	void setup(Kind kind, double cutoffHz, float resonance, double rate, float driveGain) noexcept
	{
		m_kind = kind;
		m_drive = std::max(static_cast<double>(driveGain), 1e-3);
		if (kind == Kind::Ladder)
		{
			m_ladder.setup(cutoffHz, resonance, rate * 2.0);
		}
		else
		{
			m_diode.setup(cutoffHz, resonance, rate * 2.0);
		}
	}

	[[nodiscard]] float process(float x) noexcept
	{
		double a = 0.0;
		double b = 0.0;
		m_os.up(static_cast<double>(x) * m_drive, a, b);
		const double ya = step(a);
		const double yb = step(b);
		return static_cast<float>(m_os.down(ya, yb) / m_drive);
	}

	void reset() noexcept
	{
		m_ladder.reset();
		m_diode.reset();
		m_os = Halfband2x{};
	}

private:
	[[nodiscard]] double step(double x) noexcept
	{
		return m_kind == Kind::Ladder ? m_ladder.process(x) : m_diode.process(x);
	}

	Kind m_kind = Kind::Ladder;
	double m_drive = 1.0;
	LadderFilter m_ladder;
	DiodeFilter m_diode;
	Halfband2x m_os;
};

} // namespace mitiru_mml::va_filters
