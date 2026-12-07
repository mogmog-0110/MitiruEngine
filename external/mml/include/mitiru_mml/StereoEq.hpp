#pragma once
/// @file StereoEq.hpp
/// @brief float ステレオの 3 バンド EQ (ローシェルフ、ピーキング、ハイシェルフ)
/// @details Biquad.hpp の RBJ の係数を左右 1 本ずつ使う。ゲインが 0 dB のバンドは通さない。
///          1 サンプルずつ状態を進めるので、一括でもストリーミングでも塊の切り方によらず同じ値になる。

#include <mitiru_mml/Biquad.hpp>

#include <cstdint>

namespace mitiru_mml
{

struct EqSettings
{
	float lowDb = 0.0f;
	float midDb = 0.0f;
	float highDb = 0.0f;
	float lowHz = 120.0f;
	float midHz = 1000.0f;
	float midQ = 0.8f;
	float highHz = 6000.0f;
};

class StereoEq
{
public:
	StereoEq(const EqSettings& settings, std::uint32_t sampleRate)
	{
		const auto rate = static_cast<float>(sampleRate);
		m_low.setup(BiquadType::LowShelf, rate, settings.lowHz, SHELF_Q, settings.lowDb);
		m_mid.setup(BiquadType::Peaking, rate, settings.midHz, settings.midQ, settings.midDb);
		m_high.setup(BiquadType::HighShelf, rate, settings.highHz, SHELF_Q, settings.highDb);
	}

	void process(float& left, float& right)
	{
		m_low.process(left, right);
		m_mid.process(left, right);
		m_high.process(left, right);
	}

private:
	static constexpr float SHELF_Q = 0.70710678f;

	struct Band
	{
		bool on = false;
		Biquad left;
		Biquad right;

		void setup(BiquadType type, float rate, float freq, float q, float gainDb)
		{
			on = gainDb != 0.0f;
			left.set(type, rate, freq, q, gainDb);
			right.set(type, rate, freq, q, gainDb);
		}

		void process(float& l, float& r)
		{
			if (on)
			{
				l = left.process(l);
				r = right.process(r);
			}
		}
	};

	Band m_low;
	Band m_mid;
	Band m_high;
};

} // namespace mitiru_mml
