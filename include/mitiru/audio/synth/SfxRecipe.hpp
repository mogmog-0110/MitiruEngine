#pragma once

/// @file SfxRecipe.hpp
/// @brief 効果音レシピの宣言（docs/SFX_RECIPES.md）。音の層を重ね、SfxRender.hpp が同じ seed から同じ PCM を作る
/// @details 録音の層（clip、grains の clip）は名前だけを持つ。PCM は呼ぶ側が SfxClipSet で渡し、描き出しではファイルを読まない。

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <mitiru/audio/mix/BusEq.hpp>

namespace mitiru::audio::synth
{

inline constexpr int kSfxRecipeVersion = 1;
inline constexpr std::uint32_t kSfxDefaultSampleRate = 48000;   // MiniaudioEngine::kMixSampleRate と同じにして、鳴らす時の変換を無くす

struct SfxError
{
	std::string message;
};

[[noreturn]] inline void sfxFail(std::string message) { throw SfxError{std::move(message)}; }

/// @brief [秒, 値] の折れ線。点が 1 つなら定数。範囲の外は端の値を保つ
struct SfxCurve
{
	std::vector<std::array<float, 2>> points;

	[[nodiscard]] static SfxCurve constant(float v) { return SfxCurve{{{0.0f, v}}}; }
	[[nodiscard]] bool isConstant() const noexcept { return points.size() <= 1; }

	[[nodiscard]] float at(float t) const noexcept
	{
		if (points.empty()) { return 0.0f; }
		if (t <= points.front()[0]) { return points.front()[1]; }
		if (t >= points.back()[0]) { return points.back()[1]; }
		const auto it = std::upper_bound(points.begin(), points.end(), t,
		                                 [](float v, const std::array<float, 2>& p) { return v < p[0]; });
		const auto& b = *it;
		const auto& a = *(it - 1);
		return a[1] + (t - a[0]) / (b[0] - a[0]) * (b[1] - a[1]);
	}
};

enum class SfxLayerKind : std::uint8_t { Noise, Tone, Modal, Clip, Grains };
enum class SfxNoiseColor : std::uint8_t { White, Pink, Brown };
enum class SfxWave : std::uint8_t { Sine, Triangle, Square, Saw };
enum class SfxMaterial : std::uint8_t { Metal, Wood, Flesh };
enum class SfxGrainSource : std::uint8_t { Noise, Clip };
enum class SfxSpace : std::uint8_t { Dry, SmallRoom, Hallway, Outdoor, OutdoorOpen, Cavern, CanyonEcho, Underwater };

/// @brief 折れ線か、立ち上がりと指数の減衰か。どちらも無ければ 1 のまま
struct SfxEnvelope
{
	std::optional<SfxCurve> curve;
	float attackSec = 0.0f;
	float decaySec = 0.0f;   ///< 0 なら減らない
};

struct SfxFilter
{
	mix::EqBand band;   ///< hz は使わず、下の hz の折れ線で動かす
	SfxCurve hz = SfxCurve::constant(1000.0f);
};

/// @brief seed ごとに揺らす幅。変種を何本作っても同じ音にならないようにする
struct SfxJitter
{
	float atSec = 0.0f;
	float gainDb = 0.0f;
	float pitchSemitones = 0.0f;
};

struct SfxLayer
{
	SfxLayerKind kind = SfxLayerKind::Noise;
	float atSec = 0.0f;
	float durationSec = -1.0f;   ///< 負ならレシピの終わりまで
	float gainDb = 0.0f;
	float pan = 0.0f;            ///< -1 左、1 右。channels が 2 のときだけ
	SfxEnvelope envelope;
	std::vector<SfxFilter> filters;
	SfxJitter jitter;

	SfxNoiseColor color = SfxNoiseColor::White;
	SfxWave wave = SfxWave::Sine;
	SfxCurve hz = SfxCurve::constant(440.0f);
	SfxMaterial material = SfxMaterial::Wood;
	float modalDecaySec = 0.1f;

	std::string clip;
	float clipStartSec = 0.0f;
	float pitchSemitones = 0.0f;
	bool clipLoop = false;

	SfxGrainSource grainSource = SfxGrainSource::Noise;
	int grainCount = 0;
	std::array<float, 2> grainSec{0.005f, 0.02f};
	std::array<float, 2> grainGainDb{0.0f, 0.0f};
	std::array<float, 2> grainPitchSemitones{0.0f, 0.0f};
};

/// @brief 全体に掛ける 8 つのつまみ。既定値では音を変えない
struct SfxMacros
{
	float punch = 0.0f;
	float size = 0.5f;
	float distance = 0.0f;
	SfxSpace space = SfxSpace::Dry;
	float wetness = 0.5f;
	float grit = 0.0f;
	float speed = 1.0f;
	float pitchSemitones = 0.0f;
};

/// @brief 描き出した音の帯域比率。範囲を外れると mitiru_sfx が失敗する
struct SfxExpect
{
	std::optional<float> subMin, subMax, highMin, highMax;
	bool allowTonal = false;   ///< 長く続く倍音の束 (ブザーのような音) を許す。UI の電子音など
};

/// @brief 録音の出どころ。CC0 か public domain だけを受け付ける
struct SfxCredit
{
	std::string clip, title, author, url, license;
};

struct SfxRecipe
{
	int version = kSfxRecipeVersion;
	std::string name;
	float durationSec = 1.0f;
	std::uint32_t sampleRate = kSfxDefaultSampleRate;
	std::uint32_t channels = 1;
	bool loop = false;
	std::optional<float> targetRmsDb;
	std::optional<float> ceilingDb;
	std::uint32_t seed = 1;
	SfxMacros macros;
	SfxExpect expect;
	std::vector<SfxCredit> credits;
	std::vector<SfxLayer> layers;
};

struct SfxClip
{
	std::uint32_t sampleRate = kSfxDefaultSampleRate;
	std::vector<float> mono;
};

using SfxClipSet = std::map<std::string, SfxClip, std::less<>>;

} // namespace mitiru::audio::synth
