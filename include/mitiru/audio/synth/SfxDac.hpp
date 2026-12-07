#pragma once

/// @file SfxDac.hpp
/// @brief 描き出した音を、YM2612 の DAC のような低ビット、低サンプルレートの音にする。
/// @details 新しいサンプルレートのナイキスト周波数の 9 割で帯域を絞り、そのサンプルレートの格子で値を保持して、
/// ビット数に応じた段階へ丸める。
/// 出力のサンプルレートは元の 48 kHz のままにする。11 kHz の WAV にすると、再生側の補間で保持による高域の鏡像が消え、
/// 古い機械のざらつきではなく、こもった音になる。

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <mitiru/audio/synth/SfxCheck.hpp>
#include <mitiru/audio/synth/SfxDsp.hpp>
#include <mitiru/audio/synth/SfxRender.hpp>

namespace mitiru::audio::synth
{

struct SfxDacFormat
{
	int bits = 8;
	std::uint32_t rate = 11025;
};

inline constexpr int kSfxDacMinBits = 2;
inline constexpr int kSfxDacMaxBits = 16;
inline constexpr std::uint32_t kSfxDacMinRate = 1000;

/// 「8:11025」形式を読む。読めない場合や範囲外の場合は、理由を why に入れて false を返す
[[nodiscard]] inline bool parseSfxDacFormat(const std::string& s, std::uint32_t sourceRate, SfxDacFormat& out,
	std::string& why)
{
	const auto colon = s.find(':');
	auto digits = [](const std::string& t) {
		return !t.empty() && t.size() <= 6 && std::all_of(t.begin(), t.end(), [](char c) { return c >= '0' && c <= '9'; });
	};
	const std::string b = colon == std::string::npos ? std::string() : s.substr(0, colon);
	const std::string r = colon == std::string::npos ? std::string() : s.substr(colon + 1);
	if (!digits(b) || !digits(r)) { why = "--dac は bit 数:rate (例 8:11025)"; return false; }
	const int bits = std::stoi(b);
	const auto rate = static_cast<std::uint32_t>(std::stoul(r));
	if (bits < kSfxDacMinBits || bits > kSfxDacMaxBits) { why = "--dac の bit 数は 2 から 16"; return false; }
	if (rate < kSfxDacMinRate || rate >= sourceRate)
	{
		why = "--dac の rate は " + std::to_string(kSfxDacMinRate) + " 以上、レシピの rate (" + std::to_string(sourceRate) +
		      ") 未満";
		return false;
	}
	out = SfxDacFormat{bits, rate};
	return true;
}

namespace detail
{

/// ループは 3 周を並べて帯域を絞り、中央の 1 周を取る。1 周だけでは先頭が前の周の続きを参照できず、継ぎ目に段差ができる
[[nodiscard]] inline std::vector<float> sfxDacBandLimit(const std::vector<float>& x, double cutoffHz, double rate,
	bool loop)
{
	if (!loop) { std::vector<float> y = x; sfxBandLimit(y, cutoffHz, rate); return y; }
	std::vector<float> three;
	three.reserve(x.size() * 3);
	for (int k = 0; k < 3; ++k) { three.insert(three.end(), x.begin(), x.end()); }
	sfxBandLimit(three, cutoffHz, rate);
	const auto n = static_cast<std::ptrdiff_t>(x.size());
	return {three.begin() + n, three.begin() + 2 * n};
}

/// 通常の丸めでは、上限のすぐ下の値が 1 段上がって上限を超える。上限を超える値だけ 0 に近い側へ丸める
[[nodiscard]] inline float sfxDacQuantize(float v, float levels, float ceiling) noexcept
{
	float q = std::round(v * levels) / levels;
	if (std::abs(q) > ceiling) { q = std::trunc(v * levels) / levels; }
	return std::clamp(q, -1.0f, (levels - 1.0f) / levels);
}

struct SfxDacGrid
{
	std::uint64_t cells, span;   // span frame に格子が cells 個
};

[[nodiscard]] inline SfxDacGrid sfxDacGrid(std::uint64_t frames, std::uint32_t sourceRate, const SfxDacFormat& f,
	bool loop) noexcept
{
	if (!loop) { return {f.rate, sourceRate}; }
	return {std::max<std::uint64_t>(1, (frames * f.rate + sourceRate / 2) / sourceRate), frames};
}

/// 格子は整数だけで決める。浮動小数で決めると処理系ごとに保持の境界が 1 フレームずれ、同じバイト列にならない。
/// ループでは 1 周に格子が整数個入るようにサンプルレートをわずかにずらす。最後の不完全な段が継ぎ目に残ると、そこだけ段差が長くなる
[[nodiscard]] inline SfxPlanar sfxDacHold(const SfxPlanar& x, std::uint32_t sourceRate, const SfxDacFormat& f,
	bool loop, float ceilingDb)
{
	const float ceiling = sfxDbToGain(ceilingDb);
	const float levels = std::ldexp(1.0f, f.bits - 1);
	const auto n = static_cast<std::uint64_t>(x.empty() ? 0 : x[0].size());
	const auto [cells, span] = sfxDacGrid(n, sourceRate, f, loop);
	SfxPlanar out;
	for (const auto& c : x)
	{
		std::vector<float> y(c.size());
		for (std::uint64_t i = 0; i < n; ++i)
		{
			const std::uint64_t cell = i * cells / span;
			const std::uint64_t src = std::min<std::uint64_t>(n - 1, cell * span / cells);
			y[i] = sfxDacQuantize(c[src], levels, ceiling);
		}
		out.push_back(std::move(y));
	}
	return out;
}

} // namespace detail

/// 実際に値を保持したサンプルレート。ループでは格子を 1 周に整数個入るように合わせるため、指定値とわずかに異なる
[[nodiscard]] inline double sfxDacHeldRate(std::size_t frames, std::uint32_t sourceRate, const SfxDacFormat& f,
	bool loop) noexcept
{
	if (frames == 0) { return f.rate; }
	const auto [cells, span] = detail::sfxDacGrid(frames, sourceRate, f, loop);
	return static_cast<double>(cells) * sourceRate / static_cast<double>(span);
}

/// サンプルレート、チャンネル数、長さを保ったまま、DAC の音にする。ループの継ぎ目は閉じたままにする
[[nodiscard]] inline SfxRendered sfxToDac(const SfxRendered& in, const SfxDacFormat& f, bool loop,
	float ceilingDb = SfxLevelRules::kPeakCeilingDb)
{
	const auto rate = static_cast<float>(in.sampleRate);
	SfxPlanar limited;
	for (const auto& c : in.channels)
	{
		limited.push_back(detail::sfxDacBandLimit(c, f.rate * kSfxAliasCutoff, rate, loop));
	}
	// 帯域を絞ると音量が下がり、Gibbs 現象でピークが上限を超える。描き出しと同じ仕上げで元の音量と上限に戻す。
	// 丸めると静かな区間に段階状の雑音が加わり、音量を測る区間が増えるため、丸めた後に測って目標を掛け直す
	const float wantDb = sfxGainToDb(sfxActiveRms(in.channels, rate));
	float aimDb = wantDb;
	SfxRendered out{in.sampleRate, {}};
	for (int pass = 0; pass < 3; ++pass)
	{
		SfxPlanar mastered = limited;
		detail::sfxMaster(mastered, rate, aimDb, ceilingDb);
		out.channels = detail::sfxDacHold(mastered, in.sampleRate, f, loop, ceilingDb);
		const float errDb = wantDb - sfxGainToDb(sfxActiveRms(out.channels, rate));
		if (std::abs(errDb) < 0.1f) { break; }
		aimDb += errDb;
	}
	return out;
}

/// sfxCheck と同じ検査だが、ループの継ぎ目は格子の 1 段ごとに測る。フレームごとに測ると段差の 8 割が 0 になり、
/// 「通常の変化」の上位 1% が大きな段の変わり目に偏るため、通常の段の変わり目でも継ぎ目の上限を超える
[[nodiscard]] inline SfxCheckResult sfxCheckDac(const SfxRecipe& r, const SfxRendered& out, const SfxDacFormat& f)
{
	SfxCheckResult res = sfxCheck(r, out);
	if (!r.loop || out.frames() == 0) { return res; }
	const auto n = static_cast<std::uint64_t>(out.frames());
	const auto [cells, span] = detail::sfxDacGrid(n, out.sampleRate, f, true);
	std::vector<float> held(cells, 0.0f);
	for (std::uint64_t k = 0; k < cells; ++k)
	{
		const std::uint64_t first = std::min(n - 1, (k * span + cells - 1) / cells);
		for (const auto& c : out.channels) { held[k] += c[first] / static_cast<float>(out.channels.size()); }
	}
	const float heldRate = static_cast<float>(cells) * static_cast<float>(out.sampleRate) / static_cast<float>(n);
	res.loop = detail::sfxCheckLoop(held, heldRate);
	return res;
}

} // namespace mitiru::audio::synth
