// mitiru_sfx の実装。効果音のレシピ（JSON）から WAV を作り、同じ実行で数値を検査する。詳細は docs/SFX_RECIPES.md。
// 引数は mitiru_sfx <recipe.json> -o <out.wav> [--seed N] [--variants N] [--clips <dir>] [--id-root <dir>] [--dac BITS:RATE]。
// 終了コードは 0 が成功、2 が引数かレシピの誤り、3 が録音の読み込みか書き出しの失敗、4 が書き出し後の検査失敗。

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <mitiru/audio/synth/SfxCheck.hpp>
#include <mitiru/audio/synth/SfxDac.hpp>
#include <mitiru/audio/synth/SfxRecipeJson.hpp>
#include <mitiru/audio/synth/SfxRender.hpp>
#include <mitiru/audio/synth/SfxWav.hpp>

#include "SfxClipLoad.hpp"

namespace
{

namespace fs = std::filesystem;
namespace synth = mitiru::audio::synth;
using Json = nlohmann::json;

constexpr int kExitUsage = 2;
constexpr int kExitIo = 3;
constexpr int kExitCheck = 4;
constexpr int kMaxVariants = 64;

struct Args
{
	fs::path recipe;
	fs::path out;
	std::optional<std::uint32_t> seed;
	int variants = 0;
	fs::path clips;
	std::optional<fs::path> idRoot;
	std::optional<std::string> dac;
};

/// 数の引数を厳しく読む。atoi は "abc" も 0 として通し、別の意味 (seed 0、変種なし) で黙って動くため
bool parseUint(const char* s, std::uint64_t max, std::uint64_t& out)
{
	if (s == nullptr || *s < '0' || *s > '9') { return false; }
	char* end = nullptr;
	errno = 0;
	const unsigned long long v = std::strtoull(s, &end, 10);
	if (errno != 0 || *end != '\0' || v > max) { return false; }
	out = v;
	return true;
}

int usage(const std::string& why)
{
	std::fprintf(stderr, "%s\n使い方: mitiru_sfx <recipe.json> -o <out.wav> [--seed N] [--variants N] [--clips <dir>] [--id-root <dir>] [--dac BITS:RATE]\n",
	             why.c_str());
	return kExitUsage;
}

std::optional<Args> parseArgs(int argc, char** argv, std::string& why)
{
	Args a;
	for (int i = 1; i < argc; ++i)
	{
		const std::string s = argv[i];
		const bool hasValue = i + 1 < argc;
		if ((s == "-o" || s == "--out") && hasValue) { a.out = argv[++i]; }
		else if ((s == "--seed" || s == "--variants") && hasValue)
		{
			std::uint64_t v = 0;
			const std::uint64_t max = s == "--seed" ? 0xFFFFFFFFull : static_cast<std::uint64_t>(kMaxVariants);
			if (!parseUint(argv[++i], max, v)) { why = s + " は 0 から " + std::to_string(max) + " の整数"; return std::nullopt; }
			if (s == "--seed") { a.seed = static_cast<std::uint32_t>(v); } else { a.variants = static_cast<int>(v); }
		}
		else if (s == "--clips" && hasValue) { a.clips = argv[++i]; }
		else if (s == "--id-root" && hasValue) { a.idRoot = fs::path(argv[++i]); }
		else if (s == "--dac" && hasValue) { a.dac = argv[++i]; }
		else if (!s.empty() && s[0] != '-' && a.recipe.empty()) { a.recipe = s; }
		else { why = "引数 " + s + " が分からない"; return std::nullopt; }
	}
	if (a.recipe.empty() || a.out.empty()) { why = "レシピと -o が要る"; return std::nullopt; }
	if (a.variants < 0 || a.variants > kMaxVariants) { why = "--variants は 1 から " + std::to_string(kMaxVariants); return std::nullopt; }
	if (a.clips.empty()) { a.clips = a.recipe.parent_path(); }
	return a;
}

Json checkJson(const synth::SfxCheckResult& c)
{
	Json j{{"pass", c.pass()},
	       {"peak", {{"pass", c.peakPass}, {"dbfs", c.peakDbfs}, {"maxDbfs", c.ceilingDbfs}}},
	       {"loudness", {{"pass", c.loudnessPass}, {"activeRmsDbfs", c.activeRmsDbfs}, {"targetDbfs", c.targetRmsDbfs},
	                     {"toleranceDb", synth::SfxLevelRules::kRmsToleranceDb}}},
	       {"spectrum", {{"pass", c.spectrumPass}, {"subBelow120HzShare", c.subShare}, {"highAbove4kHzShare", c.highShare}}}};
	if (c.loop)
	{
		j["loopBoundary"] = {{"pass", c.loop->pass}, {"step", c.loop->step}, {"stepLimit", c.loop->stepLimit},
		                     {"curvature", c.loop->curvature}, {"curvatureLimit", c.loop->curvatureLimit}};
	}
	else { j["onset"] = {{"pass", c.onsetPass}, {"ms", c.onsetMs ? Json(*c.onsetMs) : Json(nullptr)}}; }
	if (c.buzz.checked)
	{
		j["stationaryBuzz"] = {{"pass", c.buzz.pass}, {"sec", c.buzz.stationarySec}, {"atSec", c.buzz.atSec},
		                       {"peakHz", c.buzz.peakHz}, {"harmonicShare", c.buzz.harmonicShare}};
	}
	return j;
}

fs::path variantPath(const fs::path& out, int index)
{
	char suffix[8];
	std::snprintf(suffix, sizeof(suffix), "_%02d", index + 1);
	return out.parent_path() / (out.stem().string() + suffix + out.extension().string());
}

std::string soundId(const fs::path& wav, const fs::path& root)
{
	fs::path rel = fs::relative(wav, root);
	rel.replace_extension();
	return rel.generic_string();
}

bool writeFile(const fs::path& path, const std::vector<std::uint8_t>& bytes, std::string& error)
{
	if (path.has_parent_path()) { fs::create_directories(path.parent_path()); }
	std::ofstream f(path, std::ios::binary);
	f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	if (!f) { error = path.string() + " に書けない"; return false; }
	return true;
}

Json creditsJson(const synth::SfxRecipe& r)
{
	Json a = Json::array();
	for (const synth::SfxCredit& c : r.credits)
	{
		a.push_back({{"clip", c.clip}, {"title", c.title}, {"author", c.author}, {"url", c.url}, {"license", c.license}});
	}
	return a;
}

int renderAll(const Args& a, const synth::SfxRecipe& r, const synth::SfxClipSet& clips, const std::optional<synth::SfxDacFormat>& dac)
{
	const int count = std::max(1, a.variants);
	const std::uint32_t base = a.seed.value_or(r.seed);
	Json files = Json::array();
	Json ids = Json::array();
	bool allPass = true;
	for (int v = 0; v < count; ++v)
	{
		const fs::path wav = a.variants > 0 ? variantPath(a.out, v) : a.out;
		const std::uint32_t seed = base + static_cast<std::uint32_t>(v);
		const synth::SfxRendered full = synth::sfxRender(r, clips, seed);
		const synth::SfxRendered out = dac ? synth::sfxToDac(full, *dac, r.loop, synth::sfxCeilingDb(r)) : full;
		std::string error;
		if (!writeFile(wav, synth::encodeSfxWav16(out), error)) { std::fprintf(stderr, "mitiru_sfx: %s\n", error.c_str()); return kExitIo; }
		const synth::SfxCheckResult check = dac ? synth::sfxCheckDac(r, out, *dac) : synth::sfxCheck(r, out);
		allPass = allPass && check.pass();
		files.push_back({{"wav", wav.generic_string()}, {"seed", seed}, {"frames", out.frames()},
		                 {"durationSec", static_cast<double>(out.frames()) / out.sampleRate}, {"check", checkJson(check)}});
		if (dac) { files.back()["dacHeldRate"] = synth::sfxDacHeldRate(out.frames(), out.sampleRate, *dac, r.loop); }
		ids.push_back(soundId(fs::absolute(wav), fs::absolute(a.idRoot.value_or(a.out.parent_path()))));
	}
	Json report{{"recipe", r.name}, {"sampleRate", r.sampleRate}, {"channels", r.channels}, {"files", files},
	            {"credits", creditsJson(r)}, {"pass", allPass}};
	if (dac) { report["dac"] = {{"bits", dac->bits}, {"rate", dac->rate}}; }
	if (a.variants > 0) { report["sounds"] = {{"variants", ids}}; }
	std::printf("%s\n", report.dump(2).c_str());
	return allPass ? 0 : kExitCheck;
}

} // namespace

int main(int argc, char** argv)
{
	std::string why;
	const std::optional<Args> args = parseArgs(argc, argv, why);
	if (!args) { return usage(why); }
	std::ifstream f(args->recipe, std::ios::binary);
	if (!f) { return usage(args->recipe.string() + " を開けない"); }
	const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	try
	{
		const synth::SfxRecipe recipe = synth::parseSfxRecipe(text);
		std::optional<synth::SfxDacFormat> dac;
		if (args->dac)
		{
			synth::SfxDacFormat f;
			if (!synth::parseSfxDacFormat(*args->dac, recipe.sampleRate, f, why)) { return usage(why); }
			dac = f;
		}
		synth::SfxClipSet clips;
		std::string error;
		if (!mitiru::sfxtool::loadClips(recipe, args->clips, clips, error)) { std::fprintf(stderr, "mitiru_sfx: %s\n", error.c_str()); return kExitIo; }
		return renderAll(*args, recipe, clips, dac);
	}
	catch (const synth::SfxError& e)
	{
		std::fprintf(stderr, "mitiru_sfx: %s: %s\n", args->recipe.string().c_str(), e.message.c_str());
		return kExitUsage;
	}
}
