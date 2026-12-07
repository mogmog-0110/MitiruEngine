#pragma once
/// @file Sf2Modulators.hpp
/// @brief SF2 のモジュレーター (imod/pmod) の型と、音を鳴らすときの評価
/// @details 対応するのは、ソースが定数 (No Controller)、ベロシティ、鍵、チャンネルプレッシャー、ピッチベンド、
///          ピッチベンド感度、CC で、曲線は直線、凹、凸、スイッチ。変換は直線と絶対値。
///          ほかのモジュレーターへのリンク (ソース 127、宛先の最上位ビット) は読み飛ばす。
///          宛先は、減衰、カットオフ、Q、定位、音程 (coarse と fine)、ビブラート LFO と モジュレーション LFO の深さ、
///          モジュレーションエンベロープの深さ (音程とカットオフ。使うのは modenv が入っているときだけ)。
///          ソースが No Controller のとき値は 1 で、固定の量として足せる。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief SF2 のモジュレーター 1 つ (10 バイトの記録)
struct Sf2Modulator
{
	std::uint16_t srcOper = 0;
	std::uint16_t destOper = 0;
	std::int16_t amount = 0;
	std::uint16_t amtSrcOper = 0;
	std::uint16_t transOper = 0;
};

namespace sf2_mod
{

inline constexpr int GEN_MOD_ENV_TO_PITCH = 7;
inline constexpr int GEN_MOD_ENV_TO_FC = 11;
inline constexpr int GEN_MOD_LFO_TO_PITCH = 5;
inline constexpr int GEN_VIB_LFO_TO_PITCH = 6;
inline constexpr int GEN_FILTER_FC = 8;
inline constexpr int GEN_FILTER_Q = 9;
inline constexpr int GEN_MOD_LFO_TO_FC = 10;
inline constexpr int GEN_MOD_LFO_TO_VOLUME = 13;
inline constexpr int GEN_PAN = 17;
inline constexpr int GEN_INITIAL_ATTENUATION = 48;
inline constexpr int GEN_COARSE_TUNE = 51;
inline constexpr int GEN_FINE_TUNE = 52;

/// @brief 評価に使う、チャンネルとノートの値
struct Inputs
{
	int velocity = 100;           ///< 0〜127
	int key = 60;
	float bend = 8192.0f;         ///< 0〜16383 (8192 が中央)
	float bendSemitones = 2.0f;   ///< ピッチベンド感度 (半音)
	float pressure = 0.0f;        ///< チャンネルプレッシャー 0〜127
	const float* cc = nullptr;    ///< 128 個の CC の値 (0〜127)。nullptr なら全部 0
};

/// @brief 宛先ごとの合計 (音を変える量)
struct Sums
{
	double attenuationCb = 0.0;
	double filterFcCents = 0.0;
	double filterQCb = 0.0;
	double pan = 0.0;             ///< 0.1% 単位 (-500 が左端)
	double pitchCents = 0.0;
	double vibLfoCents = 0.0;
	double modLfoPitchCents = 0.0;
	double modLfoFcCents = 0.0;
	double modLfoVolumeCb = 0.0;
	double modEnvPitchCents = 0.0;   ///< モジュレーションエンベロープの深さ (SamplerDevice の modenv が入っているときだけ使う)
	double modEnvFcCents = 0.0;
};

/// @brief ソースの曲線。凹は音量の減衰に合わせた対数で、0 のとき 0、127 のとき 1
[[nodiscard]] inline double concave(double x7) noexcept
{
	if (x7 <= 0.0) return 0.0;
	if (x7 >= 127.0) return 1.0;
	return std::min(1.0, -(40.0 / 96.0) * std::log10((127.0 - x7) / 127.0));
}

[[nodiscard]] inline double convex(double x7) noexcept
{
	return 1.0 - concave(127.0 - std::clamp(x7, 0.0, 127.0));
}

/// @brief ソースの値 (supported が false なら、このモジュレーターは使わない)
[[nodiscard]] inline double sourceValue(std::uint16_t oper, const Inputs& in, bool& supported) noexcept
{
	const int index = oper & 0x7F;
	const bool isCc = (oper & 0x80) != 0;
	const bool negative = (oper & 0x100) != 0;
	const bool bipolar = (oper & 0x200) != 0;
	const int type = (oper >> 10) & 0x3F;
	double x = 0.0;
	double range = 128.0;
	if (isCc)
	{
		x = (in.cc != nullptr) ? static_cast<double>(in.cc[index]) : 0.0;
	}
	else
	{
		switch (index)
		{
		case 0: return 1.0;
		case 2: x = static_cast<double>(in.velocity); break;
		case 3: x = static_cast<double>(in.key); break;
		case 10: x = 0.0; break;
		case 13: x = static_cast<double>(in.pressure); break;
		case 14: x = static_cast<double>(in.bend); range = 16384.0; break;
		case 16: x = static_cast<double>(in.bendSemitones); break;
		default: supported = false; return 0.0;
		}
	}
	const double u = std::clamp(x / range, 0.0, 1.0);
	const double x7 = u * 128.0;
	const auto curve = [type](double v) { return type == 1 ? concave(v) : convex(v); };
	switch (type)
	{
	case 0:
		if (bipolar)
		{
			const double v = 2.0 * u - 1.0;
			return negative ? -v : v;
		}
		return negative ? 1.0 - u : u;
	case 1:
	case 2:
		if (bipolar)
		{
			const double v = (x7 < 64.0) ? -curve(127.0 - 2.0 * x7) : curve(2.0 * (x7 - 64.0));
			return negative ? -v : v;
		}
		return negative ? curve(127.0 - x7) : curve(x7);
	case 3:
	{
		const bool on = x7 >= 64.0;
		if (bipolar)
		{
			return (on != negative) ? 1.0 : -1.0;
		}
		return (on != negative) ? 1.0 : 0.0;
	}
	default:
		supported = false;
		return 0.0;
	}
}

inline void accumulate(const Sf2Modulator& m, const Inputs& in, Sums& sums) noexcept
{
	if ((m.destOper & 0x8000) != 0 || (m.transOper != 0 && m.transOper != 2))
	{
		return;
	}
	bool ok = true;
	const double primary = sourceValue(m.srcOper, in, ok);
	const double secondary = sourceValue(m.amtSrcOper, in, ok);
	if (!ok)
	{
		return;
	}
	double value = static_cast<double>(m.amount) * primary * secondary;
	if (m.transOper == 2)
	{
		value = std::fabs(value);
	}
	switch (m.destOper)
	{
	case GEN_MOD_ENV_TO_PITCH: sums.modEnvPitchCents += value; break;
	case GEN_MOD_ENV_TO_FC: sums.modEnvFcCents += value; break;
	case GEN_MOD_LFO_TO_PITCH: sums.modLfoPitchCents += value; break;
	case GEN_VIB_LFO_TO_PITCH: sums.vibLfoCents += value; break;
	case GEN_FILTER_FC: sums.filterFcCents += value; break;
	case GEN_FILTER_Q: sums.filterQCb += value; break;
	case GEN_MOD_LFO_TO_FC: sums.modLfoFcCents += value; break;
	case GEN_MOD_LFO_TO_VOLUME: sums.modLfoVolumeCb += value; break;
	case GEN_PAN: sums.pan += value; break;
	case GEN_INITIAL_ATTENUATION: sums.attenuationCb += value; break;
	case GEN_COARSE_TUNE: sums.pitchCents += value * 100.0; break;
	case GEN_FINE_TUNE: sums.pitchCents += value; break;
	default: break;
	}
}

[[nodiscard]] inline Sums evaluate(const std::vector<Sf2Modulator>& mods, const Inputs& in) noexcept
{
	Sums sums;
	for (const Sf2Modulator& m : mods)
	{
		accumulate(m, in, sums);
	}
	return sums;
}

/// @brief SF2 2.01 の既定のモジュレーターのうち、ベロシティ→減衰、ピッチベンド、モジュレーションホイール→ビブラートの 3 つ
/// @details CC7、CC10、CC11 は、チャンネルの音量と定位 (V、P) がすでに受けているので含めない。
[[nodiscard]] inline std::vector<Sf2Modulator> defaultModulators()
{
	return {
		{0x0502, GEN_INITIAL_ATTENUATION, 960, 0x0000, 0},
		{0x020E, GEN_FINE_TUNE, 12700, 0x0010, 0},
		{0x0081, GEN_VIB_LFO_TO_PITCH, 50, 0x0000, 0},
	};
}

[[nodiscard]] inline bool sameIdentity(const Sf2Modulator& a, const Sf2Modulator& b) noexcept
{
	return a.srcOper == b.srcOper && a.destOper == b.destOper && a.amtSrcOper == b.amtSrcOper;
}

/// @brief 同じ識別 (ソース、宛先、量のソース) があれば置き換え、無ければ末尾に足す (インストゥルメント側)
inline void overrideModulator(std::vector<Sf2Modulator>& list, const Sf2Modulator& m)
{
	for (Sf2Modulator& existing : list)
	{
		if (sameIdentity(existing, m))
		{
			existing = m;
			return;
		}
	}
	list.push_back(m);
}

/// @brief 同じ識別があれば量を足し、無ければ末尾に足す (プリセット側)
inline void addModulator(std::vector<Sf2Modulator>& list, const Sf2Modulator& m)
{
	for (Sf2Modulator& existing : list)
	{
		if (sameIdentity(existing, m))
		{
			existing.amount = static_cast<std::int16_t>(std::clamp(static_cast<int>(existing.amount) + static_cast<int>(m.amount), -32768, 32767));
			return;
		}
	}
	list.push_back(m);
}

/// @brief SF2 の LFO は三角波で、位相 0 の 0 から上がる
[[nodiscard]] inline double lfoTriangle(double phase) noexcept
{
	if (phase < 0.25) return 4.0 * phase;
	if (phase < 0.75) return 2.0 - 4.0 * phase;
	return 4.0 * phase - 4.0;
}

/// @brief SF2 の LFO の周波数 (絶対セント。0 が 8.176 Hz)
[[nodiscard]] inline double lfoHz(int absoluteCents) noexcept
{
	return 8.176 * std::exp2(static_cast<double>(absoluteCents) / 1200.0);
}

} // namespace sf2_mod

} // namespace mitiru_mml
