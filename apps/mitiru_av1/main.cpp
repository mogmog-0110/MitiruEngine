// mitiru_av1: --capture-dir の PNG 連番から AV1 の WebM (映像だけ) を作る。ゲームも host も動かさない後処理 (docs/VIDEO_EXPORT.md)。
// 引数は mitiru_av1 --frames <dir> --out <out.webm> [--fps 60] [--crf 35] [--preset 10]。
// 終了コードは 0 書き出し成功、2 引数の誤り、3 書き出し失敗。

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include <stb_image.h>

#include <mitiru/video/CaptureAviExport.hpp>

#include "Av1WebmWriter.hpp"

namespace
{

constexpr int kExitUsage = 2;
constexpr int kExitFailed = 3;

int usage(const std::string& why)
{
	std::fprintf(stderr, "%s\n使い方: mitiru_av1 --frames <dir> --out <out.webm> [--fps 60] [--crf 35] [--preset 10]\n", why.c_str());
	return kExitUsage;
}

int failed(const std::string& why)
{
	std::fprintf(stderr, "mitiru_av1: %s\n", why.c_str());
	return kExitFailed;
}

struct Image
{
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels{ nullptr, &stbi_image_free };
	int width = 0;
	int height = 0;
};

Image loadPng(const std::filesystem::path& path)
{
	Image img;
	int channels = 0;
	const std::string p = path.string();
	img.pixels.reset(stbi_load(p.c_str(), &img.width, &img.height, &channels, 4));
	return img;
}

} // namespace

int main(int argc, char** argv)
{
	std::string frames;
	std::string out;
	mitiru::av1::Av1WebmOptions opt;
	for (int i = 1; i < argc; ++i)
	{
		const std::string a = argv[i];
		const bool hasValue = i + 1 < argc;
		if (a == "--frames" && hasValue) { frames = argv[++i]; }
		else if (a == "--out" && hasValue) { out = argv[++i]; }
		else if (a == "--fps" && hasValue) { opt.fps = static_cast<std::uint32_t>(std::atoi(argv[++i])); }
		else if (a == "--crf" && hasValue) { opt.crf = static_cast<std::uint32_t>(std::atoi(argv[++i])); }
		else if (a == "--preset" && hasValue) { opt.preset = std::atoi(argv[++i]); }
		else { return usage("引数 " + a + " が分かりません"); }
	}
	if (frames.empty() || out.empty()) { return usage("--frames と --out が要ります"); }

	const Image first = loadPng(mitiru::video::detail::framePath(frames, 0));
	if (!first.pixels) { return failed(frames + " に frame_000000.png がありません"); }
	opt.width = static_cast<std::uint32_t>(first.width);
	opt.height = static_cast<std::uint32_t>(first.height);
	mitiru::av1::Av1WebmWriter writer;
	std::string error;
	if (!writer.open(out, opt, error)) { return failed(error); }
	for (std::uint64_t n = 0;; ++n)
	{
		const auto path = mitiru::video::detail::framePath(frames, n);
		if (!std::filesystem::exists(path)) { break; }
		const Image img = (n == 0) ? Image{} : loadPng(path);
		const stbi_uc* rgba = (n == 0) ? first.pixels.get() : img.pixels.get();
		if (rgba == nullptr || (n > 0 && (img.width != first.width || img.height != first.height)))
		{
			return failed(path.string() + " が読めないか、1 枚目と大きさが違います");
		}
		if (!writer.addFrame(rgba, error)) { return failed(error); }
	}
	if (!writer.finish(error)) { return failed(error); }
	std::printf("{\"webm\":\"%s\",\"frames\":%llu,\"width\":%u,\"height\":%u}\n", out.c_str(),
	            static_cast<unsigned long long>(writer.framesWritten()), opt.width, opt.height);
	return 0;
}
