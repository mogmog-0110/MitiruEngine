#pragma once

/// @file PaletteFinishMath.hpp
/// @brief 色の仕上げの最後に、3D の画面を決めた色だけへ置き換える式。DX12 の HLSL と Dawn の WGSL が同じ式を引く
/// @details 置き換えは 2 通り。nearest は、一番近い色と 2 番目に近い色を結んだ線分へ元の色を射影し、その割合とディザの
///          しきい値を比べてどちらかを選ぶ。混ぜるのはこの 2 色だけなので、3 色目の点が紛れ込まない。tone は明るさだけを見て、
///          段の位置 (stops) で隣り合う 2 色を選ぶ。色相は捨てる。ディザの位相は cell (出力の画素で何個ぶんを 1 ドットにするか) の
///          格子に合わせ、画面も cell の中心の画素で読む。式は ink-studio の src/pixel-look.js (MIT、commit 66eafbc) の
///          preparePalette().index と toneIndex に合わせた (明るさの重みと、しきい値 0.5 + (rank - 0.5) * strength)。

#include <algorithm>
#include <cstdint>
#include <limits>
#include <type_traits>

#include <mitiru/render/BlueNoise.hpp>
#include <mitiru/render/ColorFinishMath.hpp>
#include <mitiru/render/lofi/LoFiQuantize.hpp>

namespace mitiru::render
{

inline constexpr int kMaxFinishPaletteColors = 48;
inline constexpr int kMaxFinishPaletteCell = 16;

enum class PaletteFinishMode : std::uint32_t
{
	Off = 0,
	Nearest = 1,
	Tone = 2,
};

enum class PaletteDither : std::uint32_t
{
	None = 0,
	Bayer = 1,
	BlueNoise = 2,
};

/// @brief 色の仕上げの 2 つ目の定数 (2848 byte)。DX12 の CbPalette と Dawn の uniform が同じ並び
struct PaletteFinishCb
{
	std::uint32_t count = 0;
	PaletteFinishMode mode = PaletteFinishMode::Off;
	PaletteDither pattern = PaletteDither::Bayer;
	std::uint32_t cell = 1;
	float strength = 1.0f;   ///< 0..1。0 はディザなしで一番近い色 (tone は近い段)
	float cutoff = 0.0f;     ///< tone だけ。明るさがこれ以下なら 0 番の色
	float pad0 = 0.0f;
	float pad1 = 0.0f;
	float colors[kMaxFinishPaletteColors][4] = {};   ///< sRGB 符号化の 0..1。w は tone の段の位置 0..1
	std::uint32_t noise[kBlueNoiseCells / 2] = {};   ///< packBlueNoise の値。blue-noise のときだけ埋める
};

static_assert(sizeof(PaletteFinishCb) == 2848 && std::is_standard_layout_v<PaletteFinishCb>, "GPU の定数の並びと合わせる");

[[nodiscard]] constexpr bool paletteFinishActive(const PaletteFinishCb& p) noexcept
{
	return p.mode != PaletteFinishMode::Off && p.count >= 1;
}

/// @brief 出力の画素 px を読むときに、代わりに読む画素 (cell の中心)。size は画面の幅か高さ
[[nodiscard]] constexpr std::uint32_t paletteCellSource(std::uint32_t px, std::uint32_t cell, std::uint32_t size) noexcept
{
	const std::uint32_t c = std::max(cell, 1u);
	return std::min((px / c) * c + c / 2u, size - 1u);
}

namespace detail
{

[[nodiscard]] inline Rgb paletteColor(const PaletteFinishCb& p, std::uint32_t i) noexcept
{
	return {p.colors[i][0], p.colors[i][1], p.colors[i][2]};
}

/// 明るさの重みは ink-studio と同じ (R 0.30、G 0.55、B 0.15)。シェーダーと同じ順に足す
[[nodiscard]] inline float paletteDistance(const Rgb& a, const Rgb& b) noexcept
{
	const float dr = a[0] - b[0];
	const float dg = a[1] - b[1];
	const float db = a[2] - b[2];
	return dr * dr * 0.30f + dg * dg * 0.55f + db * db * 0.15f;
}

/// ディザの順位 0..1。cell の格子の座標で引く
[[nodiscard]] inline float paletteDitherRank(const PaletteFinishCb& p, std::uint32_t ax, std::uint32_t ay) noexcept
{
	if (p.pattern == PaletteDither::Bayer)
	{
		return (static_cast<float>(lofi::kBayer4x4[ay & 3u][ax & 3u]) + 0.5f) / 16.0f;
	}
	if (p.pattern == PaletteDither::BlueNoise)
	{
		BlueNoisePacked packed{};
		std::copy(std::begin(p.noise), std::end(p.noise), packed.begin());
		return packedBlueNoiseThreshold(packed, ax, ay);
	}
	return 0.5f;
}

[[nodiscard]] inline float paletteAmount(const PaletteFinishCb& p) noexcept
{
	return (p.pattern == PaletteDither::None) ? 0.0f : p.strength;
}

[[nodiscard]] inline Rgb paletteNearest(const PaletteFinishCb& p, const Rgb& c, float rank) noexcept
{
	std::uint32_t best = 0;
	float bestDistance = std::numeric_limits<float>::max();
	for (std::uint32_t i = 0; i < p.count; ++i)
	{
		const float d = paletteDistance(c, paletteColor(p, i));
		if (d < bestDistance) { bestDistance = d; best = i; }
	}
	const float amount = paletteAmount(p);
	const Rgb b = paletteColor(p, best);
	if (amount <= 0.0f || p.count < 2 || rank >= 0.5f) { return b; }
	std::uint32_t second = best;
	float secondDistance = std::numeric_limits<float>::max();
	for (std::uint32_t i = 0; i < p.count; ++i)
	{
		const float d = paletteDistance(c, paletteColor(p, i));
		if (i != best && d < secondDistance) { secondDistance = d; second = i; }
	}
	const Rgb s = paletteColor(p, second);
	const float wr = 0.30f * (s[0] - b[0]);
	const float wg = 0.55f * (s[1] - b[1]);
	const float wb = 0.15f * (s[2] - b[2]);
	const float projection = wr * (c[0] - b[0]) + wg * (c[1] - b[1]) + wb * (c[2] - b[2]);
	const float length = wr * (s[0] - b[0]) + wg * (s[1] - b[1]) + wb * (s[2] - b[2]);
	const float threshold = 0.5f + (rank - 0.5f) * amount;
	return (projection >= threshold * length) ? s : b;
}

[[nodiscard]] inline Rgb paletteTone(const PaletteFinishCb& p, const Rgb& c, float rank) noexcept
{
	const float luma = c[0] * 0.30f + c[1] * 0.55f + c[2] * 0.15f;
	if (luma <= p.cutoff || p.count < 2) { return paletteColor(p, 0); }
	const float value = (luma - p.cutoff) / (1.0f - p.cutoff);
	std::uint32_t low = 0;
	while (low < p.count - 2u && value > p.colors[low + 1][3]) { ++low; }
	const float share = (value - p.colors[low][3]) / (p.colors[low + 1][3] - p.colors[low][3]);
	const float threshold = 0.5f + (rank - 0.5f) * paletteAmount(p);
	return paletteColor(p, (share >= threshold) ? low + 1 : low);
}

}  // namespace detail

/// @brief 出力の画素 (x, y) の色 c を palette の色へ置き換える。c は cell の中心で読んで、LUT・ビネット・グレインを済ませた色
[[nodiscard]] inline Rgb paletteFinishPixel(const PaletteFinishCb& p, std::uint32_t x, std::uint32_t y, const Rgb& c) noexcept
{
	if (!paletteFinishActive(p)) { return c; }
	const std::uint32_t cell = std::max(p.cell, 1u);
	const float rank = detail::paletteDitherRank(p, x / cell, y / cell);
	return (p.mode == PaletteFinishMode::Tone) ? detail::paletteTone(p, c, rank) : detail::paletteNearest(p, c, rank);
}

}  // namespace mitiru::render
