#pragma once
/// @file StereoReverb.hpp
/// @brief 送りバス用のステレオのリバーブ (Freeverb 系を左右に 1 本ずつ)
/// @details 右は左よりコムとオールパスを少し長くして、入力が同じモノラルでも左右の残響を別の波形にする。
///          型 (room、hall、plate) はコムとオールパスの長さの組と、room、damp、predelay の初期値で決まる。
///          入力の低域カット (hpf) はプリディレイの前に掛ける。Reverb::Stream と同じく、戻り値は wet の成分だけ。

#include <mitiru_mml/Biquad.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

enum class ReverbType
{
	Room,
	Hall,
	Plate,
};

struct StereoReverbSettings
{
	ReverbType type = ReverbType::Room;
	float room = 0.55f;        ///< 0〜0.98。大きいほど残響が長い
	float damp = 0.5f;         ///< 0〜1。大きいほど高域が早く消える
	float predelayMs = 0.0f;
	float hpfHz = 120.0f;      ///< 送る信号の低域カット。0 で切る
	float wet = 0.28f;
	float width = 1.0f;        ///< 0 でモノラル、1 で左右が完全に別

	/// @brief 型ごとの初期値
	[[nodiscard]] static StereoReverbSettings preset(ReverbType type) noexcept
	{
		StereoReverbSettings s;
		s.type = type;
		switch (type)
		{
		case ReverbType::Room:
			s.room = 0.55f;
			s.damp = 0.5f;
			s.predelayMs = 0.0f;
			break;
		case ReverbType::Hall:
			s.room = 0.72f;
			s.damp = 0.35f;
			s.predelayMs = 25.0f;
			break;
		case ReverbType::Plate:
			s.room = 0.65f;
			s.damp = 0.2f;
			s.predelayMs = 0.0f;
			break;
		}
		return s;
	}
};

class StereoReverb
{
public:
	class Stream
	{
	public:
		Stream(const StereoReverbSettings& settings, std::uint32_t sampleRate)
			: m_wet(std::clamp(settings.wet, 0.0f, 1.0f))
		{
			const Lengths& table = lengthsOf(settings.type);
			const float scale = static_cast<float>(sampleRate) / 44100.0f;
			for (int i = 0; i < COMBS; ++i)
			{
				m_comb[0][static_cast<std::size_t>(i)].assign(scaled(table.comb[static_cast<std::size_t>(i)], scale), 0.0f);
				m_comb[1][static_cast<std::size_t>(i)].assign(scaled(table.comb[static_cast<std::size_t>(i)] + table.spread, scale), 0.0f);
			}
			for (int i = 0; i < ALLPASSES; ++i)
			{
				m_allp[0][static_cast<std::size_t>(i)].assign(scaled(table.allpass[static_cast<std::size_t>(i)], scale), 0.0f);
				m_allp[1][static_cast<std::size_t>(i)].assign(scaled(table.allpass[static_cast<std::size_t>(i)] + table.spread, scale), 0.0f);
			}
			m_feedback = std::clamp(settings.room, 0.0f, 0.98f) * 0.28f + 0.7f;
			m_damp1 = std::clamp(settings.damp, 0.0f, 1.0f);
			m_damp2 = 1.0f - m_damp1;
			const float width = std::clamp(settings.width, 0.0f, 1.0f);
			m_direct = 0.5f + 0.5f * width;
			m_cross = 0.5f - 0.5f * width;
			if (settings.hpfHz > 0.0f)
			{
				m_hpf.set(BiquadType::HighPass, static_cast<float>(sampleRate), settings.hpfHz, 0.70710678f);
				m_useHpf = true;
			}
			const auto delay = static_cast<std::size_t>(std::lround(std::max(0.0f, settings.predelayMs) * 0.001f * static_cast<float>(sampleRate)));
			if (delay > 0)
			{
				m_predelay.assign(delay, 0.0f);
			}
		}

		void process(float x, float& left, float& right)
		{
			if (m_useHpf)
			{
				x = m_hpf.process(x);
			}
			if (!m_predelay.empty())
			{
				const float delayed = m_predelay[m_pre];
				m_predelay[m_pre] = x;
				if (++m_pre >= m_predelay.size())
				{
					m_pre = 0;
				}
				x = delayed;
			}
			const float input = x * INPUT_GAIN;
			const float l = side(0, input);
			const float r = side(1, input);
			left = (l * m_direct + r * m_cross) * m_wet * 3.0f;
			right = (r * m_direct + l * m_cross) * m_wet * 3.0f;
		}

	private:
		static constexpr int COMBS = 8;
		static constexpr int ALLPASSES = 4;
		static constexpr float INPUT_GAIN = 0.015f;

		float side(std::size_t ch, float input)
		{
			float sum = 0.0f;
			for (std::size_t c = 0; c < static_cast<std::size_t>(COMBS); ++c)
			{
				std::vector<float>& buf = m_comb[ch][c];
				const float y = buf[m_ci[ch][c]];
				m_store[ch][c] = y * m_damp2 + m_store[ch][c] * m_damp1;
				buf[m_ci[ch][c]] = input + m_store[ch][c] * m_feedback;
				if (++m_ci[ch][c] >= buf.size())
				{
					m_ci[ch][c] = 0;
				}
				sum += y;
			}
			float s = sum;
			for (std::size_t a = 0; a < static_cast<std::size_t>(ALLPASSES); ++a)
			{
				std::vector<float>& buf = m_allp[ch][a];
				const float held = buf[m_ai[ch][a]];
				const float y = -s + held;
				buf[m_ai[ch][a]] = s + held * 0.5f;
				if (++m_ai[ch][a] >= buf.size())
				{
					m_ai[ch][a] = 0;
				}
				s = y;
			}
			return s;
		}

		std::array<std::array<std::vector<float>, COMBS>, 2> m_comb;
		std::array<std::array<float, COMBS>, 2> m_store{};
		std::array<std::array<std::size_t, COMBS>, 2> m_ci{};
		std::array<std::array<std::vector<float>, ALLPASSES>, 2> m_allp;
		std::array<std::array<std::size_t, ALLPASSES>, 2> m_ai{};
		Biquad m_hpf;
		bool m_useHpf = false;
		std::vector<float> m_predelay;
		std::size_t m_pre = 0;
		float m_feedback = 0.0f;
		float m_damp1 = 0.0f;
		float m_damp2 = 0.0f;
		float m_direct = 1.0f;
		float m_cross = 0.0f;
		float m_wet = 0.0f;
	};

private:
	/// @brief 44.1 kHz でのサンプル数。右はすべて spread だけ長い
	struct Lengths
	{
		std::array<int, 8> comb;
		std::array<int, 4> allpass;
		int spread;
	};

	[[nodiscard]] static const Lengths& lengthsOf(ReverbType type) noexcept
	{
		static constexpr Lengths ROOM{{601, 653, 709, 761, 823, 877, 929, 983}, {347, 263, 191, 127}, 17};
		static constexpr Lengths HALL{{1429, 1523, 1619, 1721, 1823, 1913, 2003, 2087}, {691, 547, 421, 311}, 29};
		static constexpr Lengths PLATE{{877, 941, 1009, 1069, 1129, 1181, 1237, 1291}, {563, 463, 353, 257}, 23};
		switch (type)
		{
		case ReverbType::Hall: return HALL;
		case ReverbType::Plate: return PLATE;
		case ReverbType::Room: break;
		}
		return ROOM;
	}

	[[nodiscard]] static std::size_t scaled(int base, float scale) noexcept
	{
		const auto v = static_cast<std::size_t>(static_cast<float>(base) * scale);
		return v < 1 ? 1 : v;
	}
};

} // namespace mitiru_mml
