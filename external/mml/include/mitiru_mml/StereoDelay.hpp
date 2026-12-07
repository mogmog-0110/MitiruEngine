#pragma once
/// @file StereoDelay.hpp
/// @brief 送りバス用のステレオのディレイ (ピンポンを選べる)
/// @details ピンポンのときは入力が左の線に入り、左の反復が右の線へ、右の反復が左の線へ交互に戻る。
///          ピンポンでないときは左右が同じ音になる。帰還の経路に高域のダンピング、入力に低域カット (hpf) を持つ。
///          戻り値は反復の成分だけ。Delay::Stream と同じ wet の掛け方。

#include <mitiru_mml/Biquad.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

struct StereoDelaySettings
{
	float timeMs = 250.0f;
	float beats = 0.0f;        ///< 0 より大きいと、timeMs の代わりに曲の最初のテンポの四分音符の何個分かで決める
	float feedback = 0.35f;    ///< 0〜0.95
	float damp = 0.25f;        ///< 0〜1。帰還のたびに高域が落ちる量
	float hpfHz = 0.0f;        ///< 入力の低域カット。0 で切る
	float wet = 0.3f;
	bool pingPong = false;

	/// @brief beats を tempo (BPM) で ms に直した設定
	[[nodiscard]] StereoDelaySettings resolved(int tempo) const noexcept
	{
		StereoDelaySettings s = *this;
		if (beats > 0.0f && tempo > 0)
		{
			s.timeMs = beats * 60000.0f / static_cast<float>(tempo);
			s.beats = 0.0f;
		}
		return s;
	}
};

class StereoDelay
{
public:
	class Stream
	{
	public:
		Stream(const StereoDelaySettings& settings, std::uint32_t sampleRate)
			: m_pingPong(settings.pingPong)
			, m_feedback(std::clamp(settings.feedback, 0.0f, 0.95f))
			, m_wet(std::clamp(settings.wet, 0.0f, 1.0f))
			, m_damp(std::clamp(settings.damp, 0.0f, 1.0f))
		{
			const auto length = std::max<std::size_t>(1,
				static_cast<std::size_t>(std::max(0.0f, settings.timeMs) * 0.001f * static_cast<float>(sampleRate)));
			m_line[0].assign(length, 0.0f);
			if (m_pingPong)
			{
				m_line[1].assign(length, 0.0f);
			}
			if (settings.hpfHz > 0.0f)
			{
				m_hpf.set(BiquadType::HighPass, static_cast<float>(sampleRate), settings.hpfHz, 0.70710678f);
				m_useHpf = true;
			}
		}

		void process(float x, float& left, float& right)
		{
			if (m_useHpf)
			{
				x = m_hpf.process(x);
			}
			const float echoL = m_line[0][m_idx];
			if (m_pingPong)
			{
				const float echoR = m_line[1][m_idx];
				m_line[0][m_idx] = x + damped(1, echoR) * m_feedback;
				m_line[1][m_idx] = damped(0, echoL) * m_feedback;
				left = echoL * m_wet;
				right = echoR * m_wet;
			}
			else
			{
				m_line[0][m_idx] = x + damped(0, echoL) * m_feedback;
				left = echoL * m_wet;
				right = left;
			}
			if (++m_idx >= m_line[0].size())
			{
				m_idx = 0;
			}
		}

	private:
		float damped(std::size_t side, float echo)
		{
			if (m_damp <= 0.0f)
			{
				return echo;
			}
			m_store[side] = echo * (1.0f - m_damp) + m_store[side] * m_damp;
			return m_store[side];
		}

		std::vector<float> m_line[2];
		float m_store[2] = {0.0f, 0.0f};
		std::size_t m_idx = 0;
		Biquad m_hpf;
		bool m_useHpf = false;
		bool m_pingPong;
		float m_feedback;
		float m_wet;
		float m_damp;
	};
};

} // namespace mitiru_mml
