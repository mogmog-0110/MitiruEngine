#pragma once

/// @file SfxTables.hpp
/// @brief 効果音の描き出しで使う定数表の宣言。空間の反射、物の固有振動、仕上げの音量
/// @details 反射の表と固有振動の比は lumina-sfx（MIT、engine/sculpt.ts、engine/dsp.ts）の値。

#include <array>
#include <cstddef>
#include <span>

#include <mitiru/audio/synth/SfxRecipe.hpp>

namespace mitiru::audio::synth
{

struct SfxTap
{
	float delaySec;
	float gain;   ///< 負は位相の反転した反射
};

struct SfxSpaceSpec
{
	std::array<SfxTap, 4> taps;
	std::size_t tapCount;
	float tailSec;
};

[[nodiscard]] inline const SfxSpaceSpec& sfxSpaceSpec(SfxSpace s) noexcept
{
	static constexpr SfxSpaceSpec kDry{{}, 0, 0.0f};
	static constexpr SfxSpaceSpec kSmallRoom{{{{0.009f, 0.31f}, {0.017f, -0.22f}, {0.028f, 0.16f}, {0.043f, 0.08f}}}, 4, 0.16f};
	static constexpr SfxSpaceSpec kHallway{{{{0.021f, 0.36f}, {0.044f, 0.27f}, {0.069f, -0.21f}, {0.094f, 0.13f}}}, 4, 0.34f};
	static constexpr SfxSpaceSpec kOutdoor{{{{0.063f, 0.18f}, {0.149f, -0.11f}, {0.226f, 0.07f}}}, 3, 0.35f};
	static constexpr SfxSpaceSpec kOutdoorOpen{{{{0.041f, 0.12f}, {0.116f, -0.055f}}}, 2, 0.22f};
	static constexpr SfxSpaceSpec kCavern{{{{0.059f, 0.36f}, {0.109f, -0.3f}, {0.187f, 0.24f}, {0.269f, 0.19f}}}, 4, 0.95f};
	static constexpr SfxSpaceSpec kCanyonEcho{{{{0.153f, 0.43f}, {0.287f, -0.31f}, {0.419f, 0.22f}}}, 3, 1.18f};
	static constexpr SfxSpaceSpec kUnderwater{{{{0.016f, 0.21f}, {0.052f, 0.24f}, {0.097f, -0.12f}}}, 3, 0.43f};
	switch (s)
	{
	case SfxSpace::SmallRoom:   return kSmallRoom;
	case SfxSpace::Hallway:     return kHallway;
	case SfxSpace::Outdoor:     return kOutdoor;
	case SfxSpace::OutdoorOpen: return kOutdoorOpen;
	case SfxSpace::Cavern:      return kCavern;
	case SfxSpace::CanyonEcho:  return kCanyonEcho;
	case SfxSpace::Underwater:  return kUnderwater;
	case SfxSpace::Dry:         break;
	}
	return kDry;
}

/// @brief 基音に対する比、大きさ、減衰速度の比
struct SfxMode
{
	float ratio;
	float gain;
	float decayRatio;
};

[[nodiscard]] inline std::span<const SfxMode> sfxModes(SfxMaterial m) noexcept
{
	static constexpr std::array<SfxMode, 6> kMetal{{{1.0f, 1.0f, 1.0f}, {1.49f, 0.45f, 0.87f}, {2.14f, 0.34f, 0.70f},
	                                               {2.93f, 0.23f, 0.57f}, {4.25f, 0.20f, 0.37f}, {5.73f, 0.14f, 0.24f}}};
	static constexpr std::array<SfxMode, 5> kWood{{{1.0f, 1.0f, 1.0f}, {1.71f, 0.43f, 0.62f}, {2.88f, 0.24f, 0.42f},
	                                              {4.13f, 0.09f, 0.23f}, {6.16f, 0.05f, 0.18f}}};
	static constexpr std::array<SfxMode, 4> kFlesh{{{1.0f, 1.0f, 1.0f}, {1.41f, 0.18f, 0.61f}, {2.22f, 0.09f, 0.45f},
	                                               {3.91f, 0.05f, 0.31f}}};
	switch (m)
	{
	case SfxMaterial::Metal: return kMetal;
	case SfxMaterial::Flesh: return kFlesh;
	case SfxMaterial::Wood:  break;
	}
	return kWood;
}

/// @brief 仕上げと検査の決まり。単発はループより 3 dB 大きくし、環境音が前の音を覆わないようにする
struct SfxLevelRules
{
	static constexpr float kShotTargetRmsDb = -18.0f;
	static constexpr float kLoopTargetRmsDb = -21.0f;
	static constexpr float kPeakCeilingDb = -0.5f;
	static constexpr float kKneeDb = -3.0f;
	static constexpr float kMinCeilingDb = -12.0f;
	static constexpr float kRmsToleranceDb = 1.25f;
	static constexpr float kRmsBlockSec = 0.02f;
	static constexpr float kRmsGateDb = -16.0f;   ///< 一番大きい区間からこれ以上小さい区間は数えない (残響の尾で音量が下がって見えないように)
	static constexpr float kOnsetMaxMs = 1.0f;
	static constexpr float kOnsetFraction = 0.035f;
	static constexpr float kAttackRampSec = 0.0002f;
	static constexpr float kEndFadeSec = 0.022f;
	static constexpr float kLoopOverlapSec = 0.075f;
	static constexpr float kSubBelowHz = 120.0f;
	static constexpr float kHighAboveHz = 4000.0f;
	static constexpr float kBuzzMaxSec = 0.34f;
	static constexpr float kBuzzHarmonicShare = 0.86f;
};

} // namespace mitiru::audio::synth
