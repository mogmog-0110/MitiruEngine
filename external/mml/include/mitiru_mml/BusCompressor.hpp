#pragma once
/// @file BusCompressor.hpp
/// @brief マスターの前に置く、軽いステレオのバスコンプレッサー
/// @details 検出は左右の大きい方の 2 乗を 10 ミリ秒で均した RMS (正弦波の振幅と同じ値になるよう 3 dB 足す)。
///          静的な曲線は、しきい値のまわり kneeDb の幅をソフトニーで丸める。下げ量は、増えるときは attack、
///          戻るときは release の時定数 (63% に届く時間) で追う。release が 0 以下なら、曲の最初のテンポの
///          releaseBeats 拍分 (既定は半拍) にして、拍に合わせて戻す。左右に同じゲインを掛ける。
///          1 サンプルずつ状態を進めるので、一括でもストリーミングでも塊の切り方によらず同じ値になる。

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mitiru_mml
{

struct BusCompressorSettings
{
	float thresholdDb = -18.0f;
	float ratio = 2.0f;
	float kneeDb = 6.0f;
	float attackMs = 30.0f;
	float releaseMs = 0.0f;     ///< 0 以下なら、releaseBeats をテンポから ms に直す
	float releaseBeats = 0.5f;
	float makeupDb = 0.0f;
};

class BusCompressor
{
public:
	/// @param tempo 曲の最初のテンポ (BPM)。release のテンポ合わせにだけ使う
	BusCompressor(const BusCompressorSettings& settings, std::uint32_t sampleRate, int tempo)
		: m_threshold(static_cast<double>(settings.thresholdDb))
		, m_slope(1.0 / static_cast<double>(std::max(settings.ratio, 1.0f)) - 1.0)
		, m_knee(std::max(0.0, static_cast<double>(settings.kneeDb)))
		, m_makeup(std::pow(10.0, static_cast<double>(settings.makeupDb) / 20.0))
	{
		const double rate = static_cast<double>(sampleRate);
		const double releaseMs = settings.releaseMs > 0.0f
			? static_cast<double>(settings.releaseMs)
			: static_cast<double>(settings.releaseBeats) * 60000.0 / static_cast<double>(std::max(tempo, 1));
		m_attack = std::exp(-1.0 / (std::max(static_cast<double>(settings.attackMs), 0.01) * 0.001 * rate));
		m_release = std::exp(-1.0 / (std::max(releaseMs, 0.01) * 0.001 * rate));
		m_detector = std::exp(-1.0 / (DETECTOR_MS * 0.001 * rate));
	}

	void process(float& left, float& right)
	{
		const double l = static_cast<double>(left);
		const double r = static_cast<double>(right);
		const double power = std::max(l * l, r * r);
		m_meanSquare = m_detector * m_meanSquare + (1.0 - m_detector) * power;
		const double levelDb = m_meanSquare > 1.0e-18 ? 10.0 * std::log10(m_meanSquare) + SINE_PEAK_DB : -180.0;
		const double want = reductionDb(levelDb);
		const double c = (want > m_reduction) ? m_attack : m_release;
		m_reduction = c * m_reduction + (1.0 - c) * want;
		m_worst = std::max(m_worst, m_reduction);
		const auto gain = static_cast<float>(std::pow(10.0, -m_reduction / 20.0) * m_makeup);
		left *= gain;
		right *= gain;
	}

	/// @brief 検出が同じ入力に対して求める、静的な下げ量 (dB、0 以上)。時定数の前の値
	[[nodiscard]] double reductionDb(double levelDb) const noexcept
	{
		const double over = levelDb - m_threshold;
		if (2.0 * over < -m_knee)
		{
			return 0.0;
		}
		if (2.0 * std::fabs(over) <= m_knee)
		{
			const double t = over + m_knee * 0.5;
			return -m_slope * t * t / (2.0 * m_knee);
		}
		return -m_slope * over;
	}

	/// @brief いま掛けている下げ量 (dB、0 以上)
	[[nodiscard]] double currentReductionDb() const noexcept
	{
		return m_reduction;
	}

	/// @brief ここまでの最大の下げ量 (dB、0 以上)
	[[nodiscard]] double maxReductionDb() const noexcept
	{
		return m_worst;
	}

private:
	static constexpr double DETECTOR_MS = 10.0;
	static constexpr double SINE_PEAK_DB = 3.010299956639812;

	double m_threshold;
	double m_slope;
	double m_knee;
	double m_makeup;
	double m_attack = 0.0;
	double m_release = 0.0;
	double m_detector = 0.0;
	double m_meanSquare = 0.0;
	double m_reduction = 0.0;
	double m_worst = 0.0;
};

} // namespace mitiru_mml
