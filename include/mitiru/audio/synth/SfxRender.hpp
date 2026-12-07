#pragma once

/// @file SfxRender.hpp
/// @brief レシピと seed から PCM を作る。層を重ね、つまみを適用し、先頭をそろえて、決めた音量に仕上げる
/// @details 仕上げの式（区間ごとの RMS、柔らかい天井、先頭の de-click）は lumina-sfx（MIT、engine/render.ts）に倣った。
/// ループは閉じた 1 周を 3 つ並べてからつまみを適用し、中央を取る。残響の尾が次の周の先頭へ回り込み、継ぎ目で切れない。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include <mitiru/audio/synth/SfxDsp.hpp>
#include <mitiru/audio/synth/SfxLayers.hpp>
#include <mitiru/audio/synth/SfxMacros.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>
#include <mitiru/audio/synth/SfxTables.hpp>

namespace mitiru::audio::synth
{

struct SfxRendered
{
	std::uint32_t sampleRate = kSfxDefaultSampleRate;
	SfxPlanar channels;

	[[nodiscard]] std::size_t frames() const noexcept { return channels.empty() ? 0 : channels[0].size(); }
};

/// @brief 鳴らす側が頭の余裕を決めている (ゲームの天井が -1 dBFS など) ときは、レシピの ceilingDb がそれに合わせる
[[nodiscard]] inline float sfxCeilingDb(const SfxRecipe& r) noexcept
{
	return r.ceilingDb.value_or(SfxLevelRules::kPeakCeilingDb);
}

[[nodiscard]] inline float sfxTargetRmsDb(const SfxRecipe& r) noexcept
{
	return r.targetRmsDb.value_or(r.loop ? SfxLevelRules::kLoopTargetRmsDb : SfxLevelRules::kShotTargetRmsDb);
}

/// @brief 一番大きい区間から kRmsGateDb 以上小さい区間を除いた RMS。全チャンネルをまとめて測る
[[nodiscard]] inline float sfxActiveRms(const SfxPlanar& ch, float rate)
{
	const std::size_t n = ch.empty() ? 0 : ch[0].size();
	const auto block = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate * SfxLevelRules::kRmsBlockSec)));
	std::vector<double> power;
	double strongest = 0.0;
	for (std::size_t start = 0; start < n; start += block)
	{
		const std::size_t end = std::min(n, start + block);
		double sum = 0.0;
		for (const auto& c : ch) { for (std::size_t i = start; i < end; ++i) { sum += static_cast<double>(c[i]) * c[i]; } }
		power.push_back(sum / static_cast<double>((end - start) * ch.size()));
		strongest = std::max(strongest, power.back());
	}
	const double gate = std::max(1e-18, strongest * std::pow(10.0, SfxLevelRules::kRmsGateDb / 10.0));
	double sum = 0.0;
	std::size_t count = 0;
	for (double p : power) { if (p >= gate) { sum += p; ++count; } }
	return count == 0 ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

namespace detail
{

[[nodiscard]] inline SfxPlanar sfxMixLayers(const SfxRecipe& r, const SfxClipSet& clips, std::uint32_t seed, std::size_t frames)
{
	SfxClipSet atRate;
	for (const auto& [name, clip] : clips) { atRate.emplace(name, sfxClipAtRate(clip, r.sampleRate)); }
	const SfxLayerContext ctx{static_cast<float>(r.sampleRate), frames, &atRate};
	SfxPlanar out(r.channels, std::vector<float>(frames, 0.0f));
	for (std::size_t li = 0; li < r.layers.size(); ++li)
	{
		const SfxLayerSignal s = sfxRenderLayer(r.layers[li], ctx, sfxMixSeed(seed, static_cast<std::uint32_t>(li)));
		const float angle = (s.pan + 1.0f) * 0.25f * static_cast<float>(std::numbers::pi);
		const float gains[2] = {r.channels == 1 ? 1.0f : std::cos(angle), std::sin(angle)};
		for (std::size_t c = 0; c < r.channels; ++c)
		{
			for (std::size_t i = 0; i < s.samples.size(); ++i) { out[c][s.offset + i] += s.samples[i] * s.gain * gains[c]; }
		}
	}
	return out;
}

/// @brief 実際の鳴り始めを 0.2 ms の de-click の終わりへ寄せる。先頭を 0 に詰めてから fade すると、1 つしかない接触音が消える
inline void sfxAlignShot(SfxPlanar& ch, float rate)
{
	const std::size_t n = ch[0].size();
	float peak = 0.0f;
	for (const auto& c : ch) { for (float v : c) { peak = std::max(peak, std::abs(v)); } }
	std::size_t onset = 0;
	auto loud = [&](std::size_t i) { for (const auto& c : ch) { if (std::abs(c[i]) >= peak * SfxLevelRules::kOnsetFraction) { return true; } } return false; };
	while (onset < n && !loud(onset)) { ++onset; }
	const auto ramp = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate * SfxLevelRules::kAttackRampSec)));
	const std::size_t shift = onset > ramp ? onset - ramp : 0;
	const auto fade = std::min(static_cast<std::size_t>(std::lround(rate * SfxLevelRules::kEndFadeSec)), n / 2);
	for (auto& c : ch)
	{
		std::rotate(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(shift), c.end());
		std::fill(c.end() - static_cast<std::ptrdiff_t>(shift), c.end(), 0.0f);
		for (std::size_t i = 0; i < ramp && i < n; ++i) { c[i] *= static_cast<float>(i) / static_cast<float>(ramp); }
		for (std::size_t i = 0; i < fade; ++i)
		{
			c[n - 1 - i] *= static_cast<float>((1.0 - std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fade))) * 0.5);
		}
	}
}

/// @brief 目標の RMS に合わせ、天井の 2.5 dB 下より上を tanh で天井へ丸める。丸めると RMS が下がるので 5 回まで掛け直す
inline void sfxMaster(SfxPlanar& ch, float rate, float targetDb, float ceilingDb)
{
	const float target = sfxDbToGain(targetDb);
	const float pre = sfxActiveRms(ch, rate);
	if (pre <= 0.0f) { return; }
	const float ceiling = sfxDbToGain(ceilingDb - 0.08f);
	const float knee = sfxDbToGain(ceilingDb + SfxLevelRules::kKneeDb - SfxLevelRules::kPeakCeilingDb);
	const SfxPlanar src = ch;
	float gain = target / pre;
	for (int pass = 0; pass < 5; ++pass)
	{
		for (std::size_t c = 0; c < ch.size(); ++c)
		{
			for (std::size_t i = 0; i < ch[c].size(); ++i)
			{
				const float s = src[c][i] * gain;
				const float a = std::abs(s);
				ch[c][i] = a <= knee ? s : std::copysign(knee + (ceiling - knee) * std::tanh((a - knee) / (ceiling - knee)), s);
			}
		}
		const float rms = sfxActiveRms(ch, rate);
		if (std::abs(rms / target - 1.0f) < 0.006f) { break; }
		gain *= std::clamp(target / std::max(rms, 1e-9f), 0.7f, 1.5f);
	}
}

[[nodiscard]] inline SfxPlanar sfxLoopWithMacros(const SfxPlanar& cycle, const SfxMacros& m, float rate)
{
	constexpr std::size_t kTiles = 3;
	const std::size_t n = cycle[0].size();
	SfxPlanar tiled(cycle.size(), std::vector<float>(n * kTiles));
	for (std::size_t c = 0; c < cycle.size(); ++c)
	{
		for (std::size_t t = 0; t < kTiles; ++t) { std::copy(cycle[c].begin(), cycle[c].end(), tiled[c].begin() + static_cast<std::ptrdiff_t>(t * n)); }
	}
	const SfxPlanar shaped = sfxApplyMacros(tiled, m, rate);
	const std::size_t len = shaped[0].size() / kTiles;
	SfxPlanar out;
	for (const auto& c : shaped)
	{
		out.emplace_back(c.begin() + static_cast<std::ptrdiff_t>(len), c.begin() + static_cast<std::ptrdiff_t>(2 * len));
	}
	return out;
}

} // namespace detail

/// @brief 同じレシピ、録音、seed からは、同じ処理系で毎回同じ値になる
[[nodiscard]] inline SfxRendered sfxRender(const SfxRecipe& r, const SfxClipSet& clips, std::uint32_t seed)
{
	const float rate = static_cast<float>(r.sampleRate);
	const auto frames = static_cast<std::size_t>(std::lround(r.durationSec * rate));
	SfxRendered out{r.sampleRate, {}};
	if (r.loop)
	{
		const std::size_t overlap = std::min(static_cast<std::size_t>(std::lround(rate * SfxLevelRules::kLoopOverlapSec)), frames / 4);
		SfxPlanar raw = detail::sfxMixLayers(r, clips, seed, frames + overlap);
		for (auto& c : raw) { c = sfxCloseLoop(c, frames, overlap); }
		out.channels = sfxMacrosNeutral(r.macros) && !sfxSpaceActive(r.macros) ? std::move(raw) : detail::sfxLoopWithMacros(raw, r.macros, rate);
	}
	else
	{
		SfxPlanar raw = detail::sfxMixLayers(r, clips, seed, frames);
		const auto tail = static_cast<std::size_t>(std::lround(sfxTailSec(r.macros) * r.macros.speed * rate));
		for (auto& c : raw) { c.resize(frames + tail, 0.0f); }
		out.channels = sfxApplyMacros(raw, r.macros, rate);
		detail::sfxAlignShot(out.channels, rate);
	}
	for (const auto& c : out.channels)
	{
		for (float v : c) { if (!std::isfinite(v)) { sfxFail(r.name + ": 描き出しの途中で値が有限でなくなった (filter の発散など)"); } }
	}
	detail::sfxMaster(out.channels, rate, sfxTargetRmsDb(r), sfxCeilingDb(r));
	return out;
}

} // namespace mitiru::audio::synth
