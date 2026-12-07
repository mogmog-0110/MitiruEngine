#pragma once

/// @file SfxMacros.hpp
/// @brief レシピ全体に掛ける 8 つのつまみ (速さ、高さ、大きさの感じ、アタック、歪み、距離、空間、湿り)
/// @details 形を整える式と空間の反射は lumina-sfx (MIT、engine/sculpt.ts) に倣った。速さと高さを別々に変えるところだけ、元の WSOLA ではなくエンジンが持つ Signalsmith Stretch (MIT) を使う。

#include <cmath>
#include <cstddef>
#include <vector>

#include <mitiru/audio/detail/SignalsmithInclude.hpp>
#include <mitiru/audio/synth/SfxDsp.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>
#include <mitiru/audio/synth/SfxTables.hpp>

namespace mitiru::audio::synth
{

using SfxPlanar = std::vector<std::vector<float>>;

[[nodiscard]] inline bool sfxMacrosNeutral(const SfxMacros& m) noexcept
{
	const SfxMacros d;
	return m.punch == d.punch && m.size == d.size && m.distance == d.distance && m.space == d.space
	    && m.grit == d.grit && m.speed == d.speed && m.pitchSemitones == d.pitchSemitones;
}

[[nodiscard]] inline bool sfxSpaceActive(const SfxMacros& m) noexcept
{
	return m.wetness > 0.0f && (m.space != SfxSpace::Dry || m.distance > 0.0f);
}

[[nodiscard]] inline float sfxTailSec(const SfxMacros& m) noexcept
{
	constexpr float kDistanceTailSec = 0.24f;
	return sfxSpaceActive(m) ? sfxSpaceSpec(m.space).tailSec + kDistanceTailSec * m.distance : 0.0f;
}

/// @brief 速さと高さが同じ比なら読み直し、違うときだけ位相ボコーダを通す
[[nodiscard]] inline SfxPlanar sfxSpeedPitch(const SfxPlanar& in, const SfxMacros& m, float rate)
{
	constexpr long kStretchSeed = 0x5A17;   // 位相ボコーダの乱数を固定して、同じ入力から同じ出力にする
	const float pitch = sfxSemitonesToRatio(m.pitchSemitones);
	if (pitch == 1.0f && m.speed == 1.0f) { return in; }
	if (std::abs(pitch - m.speed) < 1e-6f)
	{
		SfxPlanar out;
		for (const auto& c : in) { out.push_back(sfxResample(c, pitch, rate)); }
		return out;
	}
	const int inFrames = static_cast<int>(in[0].size());
	const int outFrames = static_cast<int>(std::lround(in[0].size() / m.speed));
	SfxPlanar out(in.size(), std::vector<float>(static_cast<std::size_t>(outFrames), 0.0f));
	signalsmith::stretch::SignalsmithStretch<float> stretch(kStretchSeed);
	stretch.presetDefault(static_cast<int>(in.size()), rate);
	stretch.setTransposeFactor(pitch);
	if (!stretch.exact(in, inFrames, out, outFrames)) { sfxFail("speed と pitchSemitones を別々に変えるには、音が短すぎる"); }
	return out;
}

/// @brief 低域の量 (size)、アタックの強調 (punch)、歪み (grit)、水の中のこもり、距離による高域の減り
inline void sfxShape(std::vector<float>& x, const SfxMacros& m, float rate)
{
	constexpr float kBassHz = 200.0f;
	constexpr float kSizeGain = 1.8f;
	constexpr float kUnderwaterHz = 1100.0f;
	constexpr float kAirTopHz = 18000.0f;
	constexpr float kAirPerDistance = 0.053f;   // 距離 1 で高域の上限が約 950 Hz まで下がる
	constexpr float kDistanceGain = 0.34f;
	const float fast = 1.0f - std::exp(-1.0f / (rate * 0.0013f));
	const float slow = 1.0f - std::exp(-1.0f / (rate * 0.028f));
	SfxBiquad bass = sfxLowPass(kBassHz, rate);
	SfxBiquad air = sfxLowPass(std::min(rate * 0.45f, kAirTopHz * std::pow(kAirPerDistance, m.distance)), rate);
	SfxBiquad water = sfxLowPass(kUnderwaterHz, rate);
	float attack = 0.0f, body = 0.0f;
	for (float& v : x)
	{
		if (m.size != 0.5f) { v += (m.size - 0.5f) * kSizeGain * bass.step(v); }
		if (m.punch > 0.0f)
		{
			attack += fast * (std::abs(v) - attack);
			body += slow * (std::abs(v) - body);
			v *= 1.0f + m.punch * std::max(0.0f, attack - body) / (attack + 0.005f) * 2.0f;
		}
		if (m.grit > 0.0f) { v = (1.0f - m.grit) * v + m.grit * std::tanh(v * (1.0f + 5.0f * m.grit)); }
		if (m.space == SfxSpace::Underwater) { v += m.wetness * (water.step(v) - v); }
		if (m.distance > 0.0f) { v = air.step(v) * (1.0f - kDistanceGain * m.distance); }
	}
}

/// @brief 反射ごとに独立した帰還つきの遅延。帰還は残響の長さで -48 dB まで減るように決める
inline void sfxSpaceApply(std::vector<float>& x, const SfxMacros& m, float rate)
{
	if (!sfxSpaceActive(m)) { return; }
	constexpr float kDampHz = 3500.0f;
	constexpr float kTailFloor = 0.004f;
	const SfxSpaceSpec& spec = sfxSpaceSpec(m.space);
	std::vector<SfxTap> taps(spec.taps.begin(), spec.taps.begin() + static_cast<std::ptrdiff_t>(spec.tapCount));
	if (m.distance > 0.0f) { taps.push_back({0.042f + 0.11f * m.distance, 0.38f * m.distance}); }
	const float decay = std::max(0.05f, sfxTailSec(m));
	std::vector<float> wet = x;
	for (const SfxTap& tap : taps)
	{
		const auto delay = static_cast<std::size_t>(std::max(1.0f, std::round(tap.delaySec * rate)));
		const float feedback = std::pow(kTailFloor, tap.delaySec / decay);
		SfxBiquad damp = sfxLowPass(kDampHz / (1.0f + m.distance), rate);
		std::vector<float> memory(delay, 0.0f);
		for (std::size_t i = 0; i < x.size(); ++i)
		{
			const std::size_t j = i % delay;
			const float echo = damp.step(memory[j]);
			memory[j] = x[i] + feedback * echo;
			wet[i] += 2.0f * m.wetness * tap.gain * echo;
		}
	}
	x = std::move(wet);
}

[[nodiscard]] inline SfxPlanar sfxApplyMacros(const SfxPlanar& in, const SfxMacros& m, float rate)
{
	SfxPlanar out = sfxSpeedPitch(in, m, rate);
	for (auto& c : out)
	{
		sfxShape(c, m, rate);
		sfxSpaceApply(c, m, rate);
	}
	return out;
}

} // namespace mitiru::audio::synth
