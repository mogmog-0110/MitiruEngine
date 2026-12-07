#pragma once

/// @file PaletteFinishLoad.hpp
/// @brief color_looks.json の 1 組の "palette" を読んで、PaletteFinishCb を作る。書き方は docs/COLOR_FINISH.md の palette の節

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <mitiru/asset/AssetPack.hpp>
#include <mitiru/debug/WarnOnce.hpp>
#include <mitiru/render/BlueNoise.hpp>
#include <mitiru/render/PaletteFile.hpp>
#include <mitiru/render/PaletteFinishMath.hpp>

namespace mitiru::render
{

namespace detail
{

[[nodiscard]] inline float finishNumber(const nlohmann::json& j, const char* key, float fallback, float lo, float hi)
{
	if (!j.is_object() || !j.contains(key) || !j[key].is_number()) { return fallback; }
	return std::clamp(j[key].get<float>(), lo, hi);
}

inline void warnPalette(std::string_view source, const std::string& what)
{
	debug::warnOnce("color_looks.palette:" + std::string(source) + ":" + what, std::string(source) + " の palette: " + what);
}

/// "colors" (#rrggbb の並び) か "file" (.hex) から色を読む。読めなければ空
[[nodiscard]] inline std::vector<std::uint32_t> readFinishPaletteColors(const nlohmann::json& j, std::string_view baseDir,
                                                                       std::string_view source)
{
	std::string text;
	if (j.contains("colors") && j["colors"].is_array())
	{
		for (const nlohmann::json& c : j["colors"])
		{
			if (c.is_string()) { text += c.get<std::string>() + "\n"; }
		}
	}
	else if (j.contains("file") && j["file"].is_string())
	{
		const std::string path = baseDir.empty() ? j["file"].get<std::string>() : std::string(baseDir) + "/" + j["file"].get<std::string>();
		const auto bytes = vfs::readGlobal(path, {});
		if (!bytes)
		{
			warnPalette(source, path + " を読めないので使いません");
			return {};
		}
		text.assign(bytes->begin(), bytes->end());
	}
	const PaletteFileResult parsed = parsePaletteFile(text);
	if (!parsed.ok())
	{
		warnPalette(source, "色を読めないので使いません (" + parsed.error + ")");
		return {};
	}
	std::vector<std::uint32_t> out;
	for (std::size_t i = 0; i < parsed.palette.count; ++i) { out.push_back(parsed.palette.colors[i]); }
	return out;
}

/// tone の段の位置。0 で始まり 1 で終わる増える並びで、色と同じ数のときだけ受ける。ほかは等間隔
[[nodiscard]] inline std::vector<float> readFinishPaletteStops(const nlohmann::json& j, std::size_t count, std::string_view source)
{
	std::vector<float> stops(count, 0.0f);
	for (std::size_t i = 0; i < count; ++i) { stops[i] = (count > 1) ? static_cast<float>(i) / static_cast<float>(count - 1) : 0.0f; }
	if (!j.contains("stops")) { return stops; }
	const nlohmann::json& s = j["stops"];
	bool valid = s.is_array() && s.size() == count;
	for (std::size_t i = 0; valid && i < count; ++i)
	{
		valid = s[i].is_number() && (i == 0 || s[i].get<float>() > s[i - 1].get<float>());
	}
	valid = valid && s[0].get<float>() == 0.0f && s[count - 1].get<float>() == 1.0f;
	if (!valid)
	{
		warnPalette(source, "stops は色と同じ数で、0 から 1 へ増える並びにしてください。等間隔にします");
		return stops;
	}
	for (std::size_t i = 0; i < count; ++i) { stops[i] = s[i].get<float>(); }
	return stops;
}

[[nodiscard]] inline PaletteDither readFinishPaletteDither(const nlohmann::json& j, std::string_view source)
{
	const std::string name = (j.contains("dither") && j["dither"].is_string()) ? j["dither"].get<std::string>() : "bayer";
	if (name == "blue-noise") { return PaletteDither::BlueNoise; }
	if (name == "none") { return PaletteDither::None; }
	if (name != "bayer") { warnPalette(source, "dither は bayer / blue-noise / none のどれかです。bayer にします"); }
	return PaletteDither::Bayer;
}

}  // namespace detail

/// @brief 1 組の "palette" を読む。書いていない、または色を読めないときは count 0 (仕上げに入らない) を返す
[[nodiscard]] inline PaletteFinishCb parsePaletteFinish(const nlohmann::json& look, std::string_view baseDir, std::string_view source)
{
	PaletteFinishCb cb;
	if (!look.is_object() || !look.contains("palette") || !look["palette"].is_object()) { return cb; }
	const nlohmann::json& j = look["palette"];
	std::vector<std::uint32_t> colors = detail::readFinishPaletteColors(j, baseDir, source);
	if (colors.size() > static_cast<std::size_t>(kMaxFinishPaletteColors))
	{
		detail::warnPalette(source, "色は 48 色までなので、残りは使いません");
		colors.resize(static_cast<std::size_t>(kMaxFinishPaletteColors));
	}
	const std::string mode = (j.contains("mode") && j["mode"].is_string()) ? j["mode"].get<std::string>() : "nearest";
	const bool tone = mode == "tone";
	if (!tone && mode != "nearest") { detail::warnPalette(source, "mode は nearest か tone です。nearest にします"); }
	if (colors.empty() || (tone && colors.size() < 2))
	{
		if (tone && colors.size() == 1) { detail::warnPalette(source, "tone は 2 色以上が要るので使いません"); }
		return cb;
	}
	const std::vector<float> stops = detail::readFinishPaletteStops(j, colors.size(), source);
	for (std::size_t i = 0; i < colors.size(); ++i)
	{
		const std::uint32_t c = colors[i];
		cb.colors[i][0] = static_cast<float>(c & 0xffu) / 255.0f;
		cb.colors[i][1] = static_cast<float>((c >> 8) & 0xffu) / 255.0f;
		cb.colors[i][2] = static_cast<float>((c >> 16) & 0xffu) / 255.0f;
		cb.colors[i][3] = stops[i];
	}
	cb.count = static_cast<std::uint32_t>(colors.size());
	cb.mode = tone ? PaletteFinishMode::Tone : PaletteFinishMode::Nearest;
	cb.pattern = detail::readFinishPaletteDither(j, source);
	cb.strength = detail::finishNumber(j, "strength", 1.0f, 0.0f, 1.0f);
	cb.cutoff = detail::finishNumber(j, "cutoff", 0.0f, 0.0f, 0.99f);
	cb.cell = static_cast<std::uint32_t>(detail::finishNumber(j, "cell", 1.0f, 1.0f, static_cast<float>(kMaxFinishPaletteCell)));
	if (cb.pattern == PaletteDither::BlueNoise)
	{
		const auto seed = static_cast<std::uint32_t>(detail::finishNumber(j, "seed", 0.0f, 0.0f, 65535.0f));
		const BlueNoisePacked packed = packBlueNoise(makeBlueNoiseTile(seed));
		std::copy(packed.begin(), packed.end(), std::begin(cb.noise));
	}
	return cb;
}

}  // namespace mitiru::render
