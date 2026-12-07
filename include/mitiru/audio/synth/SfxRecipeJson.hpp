#pragma once

/// @file SfxRecipeJson.hpp
/// @brief 効果音レシピの JSON（docs/SFX_RECIPES.md）を SfxRecipe に変換する宣言
/// @details 知らないフィールド、その層の種類で使わないフィールド、範囲外の値は、場所（layers[2].filters[0].hz など）を添えてエラーにする。
/// 綴りを間違えたフィールドが既定値のまま再生されると、どこが反映されていないのか音からは分からないため。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <mitiru/audio/mix/BusEq.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>
#include <mitiru/data/JsonDiagnostics.hpp>

namespace mitiru::audio::synth
{

namespace detail
{

using SfxJson = nlohmann::json;

inline void sfxRejectUnknown(const SfxJson& j, std::initializer_list<std::string_view> known, const std::string& where)
{
	if (std::string e = data::unknownKeyError(j, known, where); !e.empty()) { sfxFail(std::move(e)); }
}

[[nodiscard]] inline float sfxNumber(const SfxJson& j, const char* key, float fallback, float lo, float hi, const std::string& where)
{
	if (!j.contains(key)) { return fallback; }
	const SfxJson& v = j.at(key);
	if (!v.is_number()) { sfxFail(where + "." + key + ": 数で書く"); }
	const float f = v.get<float>();
	if (!std::isfinite(f) || f < lo || f > hi)
	{
		sfxFail(where + "." + key + ": " + std::to_string(lo) + " から " + std::to_string(hi) + " の間で書く");
	}
	return f;
}

[[nodiscard]] inline std::array<float, 2> sfxRange(const SfxJson& j, const char* key, std::array<float, 2> fallback, float lo, float hi,
                                                   const std::string& where)
{
	if (!j.contains(key)) { return fallback; }
	const SfxJson& v = j.at(key);
	if (v.is_number()) { const float f = sfxNumber(j, key, 0.0f, lo, hi, where); return {f, f}; }
	if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) { sfxFail(where + "." + key + ": 数か [小さい方, 大きい方]"); }
	const std::array<float, 2> r{v[0].get<float>(), v[1].get<float>()};
	if (r[0] > r[1] || r[0] < lo || r[1] > hi) { sfxFail(where + "." + key + ": [小さい方, 大きい方] を " + std::to_string(lo) + " から " + std::to_string(hi) + " の間で"); }
	return r;
}

/// @brief 数値なら定数、[[秒, 値], ...] なら時刻が増える折れ線
[[nodiscard]] inline SfxCurve sfxCurve(const SfxJson& v, float lo, float hi, const std::string& where)
{
	if (v.is_number())
	{
		const float f = v.get<float>();
		if (f < lo || f > hi) { sfxFail(where + ": " + std::to_string(lo) + " から " + std::to_string(hi) + " の間で書く"); }
		return SfxCurve::constant(f);
	}
	if (!v.is_array() || v.empty()) { sfxFail(where + ": 数か [[秒, 値], ...] で書く"); }
	SfxCurve c;
	for (std::size_t i = 0; i < v.size(); ++i)
	{
		const SfxJson& p = v[i];
		const std::string at = where + "[" + std::to_string(i) + "]";
		if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number()) { sfxFail(at + ": [秒, 値] で書く"); }
		const float t = p[0].get<float>(), y = p[1].get<float>();
		if (t < 0.0f || (!c.points.empty() && t <= c.points.back()[0])) { sfxFail(at + ": 秒は 0 以上で、前の点より後"); }
		if (y < lo || y > hi) { sfxFail(at + ": 値は " + std::to_string(lo) + " から " + std::to_string(hi) + " の間"); }
		c.points.push_back({t, y});
	}
	return c;
}

template <class E, std::size_t N>
[[nodiscard]] E sfxEnum(const SfxJson& j, const char* key, E fallback, const std::pair<const char*, E> (&names)[N], const std::string& where)
{
	if (!j.contains(key)) { return fallback; }
	const std::string s = j.at(key).is_string() ? j.at(key).get<std::string>() : std::string();
	std::string all;
	for (const auto& [name, value] : names)
	{
		if (s == name) { return value; }
		all += (all.empty() ? "" : ", ") + std::string(name);
	}
	sfxFail(where + "." + key + ": " + all + " のどれか");
}

inline constexpr std::pair<const char*, SfxLayerKind> kSfxKinds[] = {
	{"noise", SfxLayerKind::Noise}, {"tone", SfxLayerKind::Tone}, {"modal", SfxLayerKind::Modal},
	{"clip", SfxLayerKind::Clip}, {"grains", SfxLayerKind::Grains}};
inline constexpr std::pair<const char*, SfxNoiseColor> kSfxColors[] = {
	{"white", SfxNoiseColor::White}, {"pink", SfxNoiseColor::Pink}, {"brown", SfxNoiseColor::Brown}};
inline constexpr std::pair<const char*, SfxWave> kSfxWaves[] = {
	{"sine", SfxWave::Sine}, {"triangle", SfxWave::Triangle}, {"square", SfxWave::Square}, {"saw", SfxWave::Saw}};
inline constexpr std::pair<const char*, SfxMaterial> kSfxMaterials[] = {
	{"metal", SfxMaterial::Metal}, {"wood", SfxMaterial::Wood}, {"flesh", SfxMaterial::Flesh}};
inline constexpr std::pair<const char*, SfxGrainSource> kSfxGrainSources[] = {
	{"noise", SfxGrainSource::Noise}, {"clip", SfxGrainSource::Clip}};
inline constexpr std::pair<const char*, SfxSpace> kSfxSpaces[] = {
	{"dry", SfxSpace::Dry}, {"small_room", SfxSpace::SmallRoom}, {"hallway", SfxSpace::Hallway}, {"outdoor", SfxSpace::Outdoor},
	{"outdoor_open", SfxSpace::OutdoorOpen}, {"cavern", SfxSpace::Cavern}, {"canyon_echo", SfxSpace::CanyonEcho},
	{"underwater", SfxSpace::Underwater}};

inline constexpr float kSfxMaxHz = 20000.0f;
inline constexpr float kSfxMaxSec = 120.0f;

[[nodiscard]] inline SfxEnvelope sfxEnvelope(const SfxJson& v, const std::string& where)
{
	SfxEnvelope e;
	if (v.is_array()) { e.curve = sfxCurve(v, 0.0f, 4.0f, where); return e; }
	if (!v.is_object()) { sfxFail(where + ": [[秒, 大きさ], ...] か {\"attackSec\", \"decaySec\"} で書く"); }
	sfxRejectUnknown(v, {"attackSec", "decaySec"}, where);
	e.attackSec = sfxNumber(v, "attackSec", 0.0f, 0.0f, kSfxMaxSec, where);
	e.decaySec = sfxNumber(v, "decaySec", 0.0f, 0.0f, kSfxMaxSec, where);
	return e;
}

[[nodiscard]] inline SfxFilter sfxFilter(const SfxJson& v, const std::string& where)
{
	sfxRejectUnknown(v, {"type", "hz", "q", "gainDb"}, where);
	SfxFilter f;
	const std::string type = v.value("type", std::string());
	if (!mix::eqTypeFromName(type, f.band.type) || f.band.type == mix::EqBandType::Off)
	{
		sfxFail(where + ".type: lowPass, highPass, bandPass, peaking, lowShelf, highShelf, notch のどれか");
	}
	if (!v.contains("hz")) { sfxFail(where + ".hz: 周波数が要る"); }
	f.hz = sfxCurve(v.at("hz"), mix::kEqMinHz, kSfxMaxHz, where + ".hz");
	f.band.q = sfxNumber(v, "q", 0.70710678f, mix::kEqMinQ, mix::kEqMaxQ, where);
	if (v.contains("gainDb") && !mix::eqBandUsesGain(f.band.type)) { sfxFail(where + ".gainDb: peaking と lowShelf と highShelf だけが使う"); }
	f.band.gainDb = sfxNumber(v, "gainDb", 0.0f, -mix::kEqMaxGainDb, mix::kEqMaxGainDb, where);
	return f;
}

/// @brief 種類ごとに使えるフィールド。共通のフィールドに加える
[[nodiscard]] inline std::span<const std::string_view> sfxKindKeys(SfxLayerKind k)
{
	static constexpr std::string_view kNoise[] = {"color"};
	static constexpr std::string_view kTone[] = {"wave", "hz", "pitchSemitones"};
	static constexpr std::string_view kModal[] = {"material", "hz", "decaySec", "pitchSemitones"};
	static constexpr std::string_view kClip[] = {"clip", "startSec", "loopClip", "pitchSemitones"};
	static constexpr std::string_view kGrains[] = {"source", "clip", "color", "count", "grainSec", "grainGainDb", "grainPitchSemitones",
	                                               "pitchSemitones"};
	switch (k)
	{
	case SfxLayerKind::Noise:  return kNoise;
	case SfxLayerKind::Tone:   return kTone;
	case SfxLayerKind::Modal:  return kModal;
	case SfxLayerKind::Clip:   return kClip;
	case SfxLayerKind::Grains: return kGrains;
	}
	return {};
}

/// @brief ほかの種類のフィールドは「この層では使わない」、どの種類にもないフィールドは近い名前を添えてエラーにする
inline void sfxRejectLayerKeys(const SfxJson& v, SfxLayerKind kind, const std::string& where)
{
	static constexpr std::string_view kCommon[] = {"kind", "atSec", "durationSec", "gainDb", "pan", "envelope", "filters", "jitter"};
	std::vector<std::string_view> allowed(std::begin(kCommon), std::end(kCommon));
	for (std::string_view k : sfxKindKeys(kind)) { allowed.push_back(k); }
	for (const auto& [key, value] : v.items())
	{
		(void)value;
		if (std::find(allowed.begin(), allowed.end(), key) != allowed.end()) { continue; }
		for (const auto& [name, other] : kSfxKinds)
		{
			const auto keys = sfxKindKeys(other);
			if (std::find(keys.begin(), keys.end(), key) != keys.end())
			{
				sfxFail(where + ": '" + key + "' は " + v.at("kind").get<std::string>() + " の層では使わない (" + name + " のフィールド)");
			}
		}
		std::string msg = where + ": 知らないフィールド '" + key + "'";
		std::string_view nearest;
		std::size_t best = 3;
		for (std::string_view k : allowed)
		{
			const std::size_t d = data::detail::editDistanceIgnoreCase(key, k);
			if (d < best) { best = d; nearest = k; }
		}
		if (!nearest.empty()) { msg += " ('" + std::string(nearest) + "' のつもりなら直す)"; }
		sfxFail(std::move(msg));
	}
}

inline void sfxLayerKindFields(const SfxJson& v, SfxLayer& l, const std::string& where)
{
	l.color = sfxEnum(v, "color", SfxNoiseColor::White, kSfxColors, where);
	l.wave = sfxEnum(v, "wave", SfxWave::Sine, kSfxWaves, where);
	l.material = sfxEnum(v, "material", SfxMaterial::Wood, kSfxMaterials, where);
	l.grainSource = sfxEnum(v, "source", SfxGrainSource::Noise, kSfxGrainSources, where);
	if (v.contains("hz")) { l.hz = sfxCurve(v.at("hz"), 1.0f, kSfxMaxHz, where + ".hz"); }
	if (l.kind == SfxLayerKind::Modal && !l.hz.isConstant()) { sfxFail(where + ".hz: modal の層の hz は 1 つの数"); }
	l.modalDecaySec = sfxNumber(v, "decaySec", 0.1f, 0.001f, kSfxMaxSec, where);
	l.pitchSemitones = sfxNumber(v, "pitchSemitones", 0.0f, -48.0f, 48.0f, where);
	l.clip = v.value("clip", std::string());
	l.clipStartSec = sfxNumber(v, "startSec", 0.0f, 0.0f, kSfxMaxSec * 10.0f, where);
	l.clipLoop = v.value("loopClip", false);
	const bool needsClip = l.kind == SfxLayerKind::Clip || (l.kind == SfxLayerKind::Grains && l.grainSource == SfxGrainSource::Clip);
	if (needsClip && l.clip.empty()) { sfxFail(where + ".clip: 録音の名前が要る (credits の clip と同じ名前)"); }
	if (!needsClip && v.contains("clip")) { sfxFail(where + ".clip: source が clip の時だけ書く"); }
	l.grainCount = static_cast<int>(sfxNumber(v, "count", l.kind == SfxLayerKind::Grains ? 16.0f : 0.0f, 1.0f, 10000.0f, where));
	l.grainSec = sfxRange(v, "grainSec", l.grainSec, 0.0005f, 2.0f, where);
	l.grainGainDb = sfxRange(v, "grainGainDb", l.grainGainDb, -60.0f, 12.0f, where);
	l.grainPitchSemitones = sfxRange(v, "grainPitchSemitones", l.grainPitchSemitones, -24.0f, 24.0f, where);
}

[[nodiscard]] inline SfxLayer sfxLayer(const SfxJson& v, std::uint32_t channels, const std::string& where)
{
	if (!v.is_object() || !v.contains("kind")) { sfxFail(where + ": kind (noise, tone, modal, clip, grains) が要る"); }
	SfxLayer l;
	l.kind = sfxEnum(v, "kind", SfxLayerKind::Noise, kSfxKinds, where);
	sfxRejectLayerKeys(v, l.kind, where);
	l.atSec = sfxNumber(v, "atSec", 0.0f, 0.0f, kSfxMaxSec, where);
	l.durationSec = sfxNumber(v, "durationSec", -1.0f, 0.001f, kSfxMaxSec, where);
	l.gainDb = sfxNumber(v, "gainDb", 0.0f, -80.0f, 24.0f, where);
	l.pan = sfxNumber(v, "pan", 0.0f, -1.0f, 1.0f, where);
	if (l.pan != 0.0f && channels != 2) { sfxFail(where + ".pan: channels が 2 のレシピだけが使う (モノラルの音は鳴らす側が位置で振る)"); }
	if (v.contains("envelope")) { l.envelope = sfxEnvelope(v.at("envelope"), where + ".envelope"); }
	if (v.contains("filters"))
	{
		const SfxJson& fs = v.at("filters");
		if (!fs.is_array()) { sfxFail(where + ".filters: 配列で書く"); }
		for (std::size_t i = 0; i < fs.size(); ++i) { l.filters.push_back(sfxFilter(fs[i], where + ".filters[" + std::to_string(i) + "]")); }
	}
	if (v.contains("jitter"))
	{
		const SfxJson& jj = v.at("jitter");
		const std::string jw = where + ".jitter";
		sfxRejectUnknown(jj, {"atSec", "gainDb", "pitchSemitones"}, jw);
		l.jitter = {sfxNumber(jj, "atSec", 0.0f, 0.0f, 1.0f, jw), sfxNumber(jj, "gainDb", 0.0f, 0.0f, 24.0f, jw),
		            sfxNumber(jj, "pitchSemitones", 0.0f, 0.0f, 12.0f, jw)};
	}
	sfxLayerKindFields(v, l, where);
	return l;
}

[[nodiscard]] inline SfxMacros sfxMacros(const SfxJson& v, const std::string& where)
{
	sfxRejectUnknown(v, {"punch", "size", "distance", "space", "wetness", "grit", "speed", "pitchSemitones"}, where);
	SfxMacros m;
	m.punch = sfxNumber(v, "punch", m.punch, 0.0f, 1.0f, where);
	m.size = sfxNumber(v, "size", m.size, 0.0f, 1.0f, where);
	m.distance = sfxNumber(v, "distance", m.distance, 0.0f, 1.0f, where);
	m.space = sfxEnum(v, "space", m.space, kSfxSpaces, where);
	m.wetness = sfxNumber(v, "wetness", m.wetness, 0.0f, 1.0f, where);
	m.grit = sfxNumber(v, "grit", m.grit, 0.0f, 1.0f, where);
	m.speed = sfxNumber(v, "speed", m.speed, 0.25f, 4.0f, where);
	m.pitchSemitones = sfxNumber(v, "pitchSemitones", m.pitchSemitones, -24.0f, 24.0f, where);
	return m;
}

[[nodiscard]] inline SfxExpect sfxExpect(const SfxJson& v, const std::string& where)
{
	sfxRejectUnknown(v, {"subMin", "subMax", "highMin", "highMax", "allowTonal"}, where);
	SfxExpect e;
	auto opt = [&](const char* key) -> std::optional<float> {
		if (!v.contains(key)) { return std::nullopt; }
		return sfxNumber(v, key, 0.0f, 0.0f, 1.0f, where);
	};
	e.subMin = opt("subMin");
	e.subMax = opt("subMax");
	e.highMin = opt("highMin");
	e.highMax = opt("highMax");
	e.allowTonal = v.value("allowTonal", false);
	if (e.subMin && e.subMax && *e.subMin > *e.subMax) { sfxFail(where + ": subMin は subMax 以下"); }
	if (e.highMin && e.highMax && *e.highMin > *e.highMax) { sfxFail(where + ": highMin は highMax 以下"); }
	return e;
}

[[nodiscard]] inline SfxCredit sfxCredit(const SfxJson& v, const std::string& where)
{
	sfxRejectUnknown(v, {"clip", "title", "author", "url", "license"}, where);
	SfxCredit c{v.value("clip", std::string()), v.value("title", std::string()), v.value("author", std::string()),
	            v.value("url", std::string()), v.value("license", std::string())};
	if (c.clip.empty() || c.author.empty() || c.url.empty()) { sfxFail(where + ": clip、author、url が要る"); }
	if (c.license != "CC0-1.0" && c.license != "Public Domain")
	{
		sfxFail(where + ".license: CC0-1.0 か Public Domain だけを使う (帰属表示や継承の条件がある録音は、配った音に義務が残る)");
	}
	return c;
}

inline void sfxRecipeHeader(const SfxJson& j, SfxRecipe& r)
{
	sfxRejectUnknown(j, {"version", "name", "durationSec", "sampleRate", "channels", "loop", "targetRmsDb", "ceilingDb",
	                     "seed", "macros", "expect", "credits", "layers"}, "recipe");
	if (j.value("version", 0) != kSfxRecipeVersion) { sfxFail("recipe.version: " + std::to_string(kSfxRecipeVersion) + " を書く"); }
	r.name = j.value("name", std::string());
	if (r.name.empty()) { sfxFail("recipe.name: 名前が要る"); }
	r.durationSec = sfxNumber(j, "durationSec", 0.0f, 0.01f, kSfxMaxSec, "recipe");
	if (!j.contains("durationSec")) { sfxFail("recipe.durationSec: 長さ (秒) が要る"); }
	r.sampleRate = static_cast<std::uint32_t>(sfxNumber(j, "sampleRate", static_cast<float>(kSfxDefaultSampleRate), 8000.0f, 192000.0f, "recipe"));
	r.channels = static_cast<std::uint32_t>(sfxNumber(j, "channels", 1.0f, 1.0f, 2.0f, "recipe"));
	r.loop = j.value("loop", false);
	if (j.contains("targetRmsDb")) { r.targetRmsDb = sfxNumber(j, "targetRmsDb", 0.0f, -60.0f, -3.0f, "recipe"); }
	if (j.contains("ceilingDb"))
	{
		r.ceilingDb = sfxNumber(j, "ceilingDb", 0.0f, SfxLevelRules::kMinCeilingDb, SfxLevelRules::kPeakCeilingDb, "recipe");
	}
	if (j.contains("seed"))
	{
		const SfxJson& s = j.at("seed");
		if (!s.is_number_unsigned() || s.get<std::uint64_t>() > 0xFFFFFFFFull) { sfxFail("recipe.seed: 0 から 4294967295 の整数で書く"); }
		r.seed = static_cast<std::uint32_t>(s.get<std::uint64_t>());
	}
}

} // namespace detail

namespace detail
{

[[nodiscard]] inline SfxRecipe sfxRecipeBody(const SfxJson& j)
{
	if (!j.is_object()) { sfxFail("recipe: 1 つの object で書く"); }
	SfxRecipe r;
	detail::sfxRecipeHeader(j, r);
	if (j.contains("macros")) { r.macros = detail::sfxMacros(j.at("macros"), "recipe.macros"); }
	if (j.contains("expect")) { r.expect = detail::sfxExpect(j.at("expect"), "recipe.expect"); }
	const detail::SfxJson credits = j.value("credits", detail::SfxJson::array());
	if (!credits.is_array()) { sfxFail("recipe.credits: 配列で書く"); }
	for (std::size_t i = 0; i < credits.size(); ++i)
	{
		const std::string where = "recipe.credits[" + std::to_string(i) + "]";
		if (!credits[i].is_object()) { sfxFail(where + ": object で書く"); }
		r.credits.push_back(detail::sfxCredit(credits[i], where));
	}
	const detail::SfxJson layers = j.value("layers", detail::SfxJson::array());
	if (!layers.is_array() || layers.empty()) { sfxFail("recipe.layers: 層を 1 つ以上書く"); }
	for (std::size_t i = 0; i < layers.size(); ++i)
	{
		const std::string where = "recipe.layers[" + std::to_string(i) + "]";
		r.layers.push_back(detail::sfxLayer(layers[i], r.channels, where));
		const SfxLayer& l = r.layers.back();
		const bool credited = std::any_of(r.credits.begin(), r.credits.end(), [&](const SfxCredit& c) { return c.clip == l.clip; });
		if (!l.clip.empty() && !credited) { sfxFail(where + ".clip: '" + l.clip + "' の出どころを credits に書く"); }
	}
	return r;
}

} // namespace detail

/// @brief 失敗時は SfxError を投げ、message に場所と直し方を入れる。フィールドの型の違い (文字列の所に数など) も SfxError にする
[[nodiscard]] inline SfxRecipe parseSfxRecipe(std::string_view text)
{
	detail::SfxJson j;
	try { j = detail::SfxJson::parse(text); }
	catch (const detail::SfxJson::exception& e) { sfxFail(std::string("JSON として読めない: ") + e.what()); }
	try { return detail::sfxRecipeBody(j); }
	catch (const detail::SfxJson::exception& e) { sfxFail(std::string("フィールドの型が違う: ") + e.what()); }
}

} // namespace mitiru::audio::synth
