#pragma once

/// @file SfxLayers.hpp
/// @brief レシピの 1 層をモノラル PCM にする（雑音、発振、固有振動、録音、グレイン）
/// @details 順序は元の音 → 包絡 → filter。共鳴の強い帯域が包絡の後も自然に鳴り残るよう、filter は最後にかける。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

#include <mitiru/audio/synth/SfxDsp.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>
#include <mitiru/audio/synth/SfxTables.hpp>

namespace mitiru::audio::synth
{

struct SfxLayerContext
{
	float rate = static_cast<float>(kSfxDefaultSampleRate);
	std::size_t totalFrames = 0;   ///< レシピ全体 (ループなら継ぎ目の続きも含む)
	const SfxClipSet* clips = nullptr;
};

struct SfxLayerSignal
{
	std::size_t offset = 0;
	std::vector<float> samples;
	float gain = 1.0f;
	float pan = 0.0f;
};

namespace detail
{

[[nodiscard]] inline const SfxClip& sfxFindClip(const SfxLayerContext& ctx, const std::string& name)
{
	if (ctx.clips != nullptr)
	{
		if (const auto it = ctx.clips->find(name); it != ctx.clips->end() && !it->second.mono.empty()) { return it->second; }
	}
	sfxFail("録音 '" + name + "' が読み込まれていない");
}

inline void sfxRenderNoise(std::vector<float>& out, SfxNoiseColor color, SfxRng& rng)
{
	SfxNoise noise(color);
	for (float& v : out) { v = noise.next(rng); }
}

inline void sfxRenderTone(std::vector<float>& out, const SfxLayer& l, float pitch, float rate)
{
	double phase = 0.0;
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		const double hz = std::clamp(static_cast<double>(l.hz.at(static_cast<float>(i) / rate) * pitch), 0.0, rate * 0.45);
		const double dt = hz / rate;
		out[i] = sfxOscillator(l.wave, phase, dt);
		phase += dt;
		phase -= std::floor(phase);
	}
}

inline void sfxRenderModal(std::vector<float>& out, const SfxLayer& l, float pitch, float rate, SfxRng& rng)
{
	constexpr float kStrikeSec = 0.0012f;   // 打った瞬間の立ち上がり。0 にすると頭で弾ける
	constexpr float kDetune = 0.008f;        // 毎回同じ倍音の並びにならないよう、各モードを少しずらす
	const float base = l.hz.at(0.0f) * pitch;
	for (const SfxMode& m : sfxModes(l.material))
	{
		const float hz = base * m.ratio * (1.0f + rng.range(-kDetune, kDetune));
		if (hz > rate * 0.46f) { continue; }
		const SfxEnvelope env{std::nullopt, kStrikeSec, l.modalDecaySec * m.decayRatio};
		const double w = 2.0 * std::numbers::pi * hz / rate;
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			out[i] += m.gain * static_cast<float>(std::sin(w * static_cast<double>(i))) * sfxEnvelopeAt(env, static_cast<float>(i) / rate);
		}
	}
}

inline void sfxRenderClip(std::vector<float>& out, const SfxLayer& l, float pitch, const SfxLayerContext& ctx)
{
	const SfxClip& clip = sfxFindClip(ctx, l.clip);
	const double step = static_cast<double>(clip.sampleRate) / ctx.rate * pitch;
	const double start = static_cast<double>(l.clipStartSec) * clip.sampleRate;
	std::vector<float> limited;
	if (step > 1.0)
	{
		limited = clip.mono;
		sfxBandLimit(limited, clip.sampleRate * kSfxAliasCutoff / step, clip.sampleRate);
	}
	const std::vector<float>& src = (step > 1.0) ? limited : clip.mono;
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		out[i] = sfxSampleAt(src, start + static_cast<double>(i) * step, l.clipLoop);
	}
}

/// @brief 短いグレインの時刻をばらして配置する。雨音、泡、ぬめりの細かい音に使う。
inline void sfxRenderGrains(std::vector<float>& out, const SfxLayer& l, float pitch, const SfxLayerContext& ctx, SfxRng& rng)
{
	const SfxClip* clip = (l.grainSource == SfxGrainSource::Clip) ? &sfxFindClip(ctx, l.clip) : nullptr;
	const double rateStep = clip ? static_cast<double>(clip->sampleRate) / ctx.rate : 1.0;
	// グレインごとに高さが違うので、一番速く読むグレインに合わせて 1 度だけ帯域を絞る (遅いグレインは少し余分に暗くなる)
	const double fastest = sfxSemitonesToRatio(l.grainPitchSemitones[1]) * pitch * rateStep;
	std::vector<float> limited;
	if (clip && fastest > 1.0)
	{
		limited = clip->mono;
		sfxBandLimit(limited, clip->sampleRate * kSfxAliasCutoff / fastest, clip->sampleRate);
	}
	const std::vector<float>* src = clip ? (fastest > 1.0 ? &limited : &clip->mono) : nullptr;
	SfxNoise noise(l.color);
	for (int g = 0; g < l.grainCount; ++g)
	{
		const auto len = static_cast<std::size_t>(std::max(2.0f, rng.range(l.grainSec[0], l.grainSec[1]) * ctx.rate));
		if (len > out.size()) { continue; }
		const auto at = static_cast<std::size_t>(rng.next() * static_cast<double>(out.size() - len));
		const float gain = sfxDbToGain(rng.range(l.grainGainDb[0], l.grainGainDb[1]));
		const double grainPitch = sfxSemitonesToRatio(rng.range(l.grainPitchSemitones[0], l.grainPitchSemitones[1]));
		const double step = grainPitch * pitch * rateStep;
		const double span = static_cast<double>(len) * step;
		const double from = clip ? rng.next() * std::max(0.0, static_cast<double>(clip->mono.size()) - span) : 0.0;
		for (std::size_t i = 0; i < len; ++i)
		{
			const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(len - 1));
			const float v = src ? sfxSampleAt(*src, from + static_cast<double>(i) * step, false) : noise.next(rng);
			out[at + i] += gain * static_cast<float>(w) * v;
		}
	}
}

} // namespace detail

[[nodiscard]] inline SfxLayerSignal sfxRenderLayer(const SfxLayer& l, const SfxLayerContext& ctx, std::uint32_t layerSeed)
{
	SfxRng rng(layerSeed);
	const float atJitter = l.jitter.atSec > 0.0f ? rng.range(-l.jitter.atSec, l.jitter.atSec) : 0.0f;
	const float gainJitter = l.jitter.gainDb > 0.0f ? rng.range(-l.jitter.gainDb, l.jitter.gainDb) : 0.0f;
	const float pitchJitter = l.jitter.pitchSemitones > 0.0f ? rng.range(-l.jitter.pitchSemitones, l.jitter.pitchSemitones) : 0.0f;

	SfxLayerSignal s;
	s.offset = static_cast<std::size_t>(std::max(0.0f, l.atSec + atJitter) * ctx.rate);
	if (s.offset >= ctx.totalFrames) { return s; }
	const std::size_t room = ctx.totalFrames - s.offset;
	const std::size_t frames = (l.durationSec < 0.0f) ? room : std::min(room, static_cast<std::size_t>(l.durationSec * ctx.rate));
	s.samples.assign(frames, 0.0f);
	s.gain = sfxDbToGain(l.gainDb + gainJitter);
	s.pan = l.pan;
	const float pitch = sfxSemitonesToRatio(l.pitchSemitones + pitchJitter);

	switch (l.kind)
	{
	case SfxLayerKind::Noise:  detail::sfxRenderNoise(s.samples, l.color, rng); break;
	case SfxLayerKind::Tone:   detail::sfxRenderTone(s.samples, l, pitch, ctx.rate); break;
	case SfxLayerKind::Modal:  detail::sfxRenderModal(s.samples, l, pitch, ctx.rate, rng); break;
	case SfxLayerKind::Clip:   detail::sfxRenderClip(s.samples, l, pitch, ctx); break;
	case SfxLayerKind::Grains: detail::sfxRenderGrains(s.samples, l, pitch, ctx, rng); break;
	}
	for (std::size_t i = 0; i < frames; ++i) { s.samples[i] *= sfxEnvelopeAt(l.envelope, static_cast<float>(i) / ctx.rate); }
	for (const SfxFilter& f : l.filters) { sfxApplyFilter(s.samples, f, ctx.rate); }
	return s;
}

} // namespace mitiru::audio::synth
