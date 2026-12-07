// mitiru_shape: 箱・球・円柱を足し引きした形の宣言 (JSON) から、閉じたメッシュの GLB を作るコンソールの道具。
// 使い方と宣言の書き方は docs/SHAPE_TOOL.md。終了コードは 0 書けた、2 引数か宣言が読めない、3 メッシュにできないか書けない

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <mitiru/geom/ShapeSpec.hpp>
#include <mitiru/render/GlbWriter.hpp>

#include "ShapeBuild.hpp"

namespace
{

std::filesystem::path utf8Path(const std::string& s)
{
	return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

int fail(int code, const std::string& message)
{
	std::fprintf(stderr, "mitiru_shape: %s\n", message.c_str());
	return code;
}

} // namespace

int main(int argc, char* argv[])
{
	std::string input;
	std::string output;
	for (int i = 1; i < argc; ++i)
	{
		const std::string a = argv[i];
		if ((a == "-o" || a == "--out") && i + 1 < argc) { output = argv[++i]; }
		else if (a == "-h" || a == "--help") { std::puts("mitiru_shape shape.json [-o shape.glb]  (docs/SHAPE_TOOL.md)"); return 0; }
		else if (input.empty()) { input = a; }
		else { return fail(2, a + " という引数はありません"); }
	}
	if (input.empty()) { return fail(2, "形の宣言 (JSON) を渡してください: mitiru_shape shape.json [-o shape.glb]"); }
	const std::filesystem::path in = utf8Path(input);
	const std::filesystem::path out = output.empty() ? std::filesystem::path(in).replace_extension(".glb") : utf8Path(output);

	std::ifstream file(in, std::ios::binary);
	if (!file) { return fail(2, input + " を開けません"); }
	const nlohmann::json j = nlohmann::json::parse(file, nullptr, false);
	if (j.is_discarded()) { return fail(2, input + " は JSON として読めません"); }
	std::string error;
	const auto spec = mitiru::geom::parseShapeSpec(j, error);
	if (!spec) { return fail(2, input + ": " + error); }

	const auto result = mitiru::shape::buildShape(*spec, in.stem().string(), error);
	if (!result) { return fail(3, input + ": " + error); }
	mitiru::render::GlbDocument doc;
	doc.scene = result->scene;
	const std::vector<std::uint8_t> glb = mitiru::render::writeGlb(doc);
	std::ofstream dst(out, std::ios::binary | std::ios::trunc);
	dst.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
	if (!dst) { return fail(3, "書けません: " + out.string()); }
	std::printf("{\"glb\":\"%s\",\"triangles\":%zu,\"volume\":%.6f,\"genus\":%d}\n", out.generic_string().c_str(),
	            result->stats.triangles, result->stats.volume, result->stats.genus);
	return 0;
}
