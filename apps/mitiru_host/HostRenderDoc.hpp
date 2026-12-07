#pragma once

/// @file HostRenderDoc.hpp
/// @brief mitiru_host の --renderdoc-capture。renderdoc.dll は D3D のデバイスより先に読む必要があるので、引数を解いた直後に呼ぶ

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

#include <mitiru/debug/ConsoleOut.hpp>
#include <mitiru/debug/RenderDocCapture.hpp>
#include <mitiru/debug/RenderDocLoad.hpp>

namespace mitiru::host
{

struct RenderDocArgs
{
	std::string frames;       ///< --renderdoc-capture 60,300
	std::string dll;          ///< --renderdoc-dll (空なら RenderDoc を入れた場所)
	std::string out;          ///< --renderdoc-out (名前の頭)
	std::string captureDir;   ///< --capture-dir があれば、その下の renderdoc/ に置く
	std::string gameName;     ///< 既定の名前の頭に使う (DLL の名前)
};

/// @brief 読み込めなければ利用者向けの文を出して 2 を返す。頼まれていなければ何もせず 0
[[nodiscard]] inline int startRenderDoc(const RenderDocArgs& a, std::optional<debug::RenderDocCapture>& out)
{
	if (a.frames.empty()) { return 0; }
	std::string error;
	auto frames = debug::parseRenderDocFrames(a.frames, error);
	debug::RenderDocApi api;
	if (error.empty()) { (void)debug::loadRenderDoc(a.dll, api, error); }
	if (!error.empty())
	{
		console::notice(error);
		return 2;
	}
	const std::filesystem::path folder = a.captureDir.empty() ? std::filesystem::path("renderdoc")
	                                                          : std::filesystem::path(a.captureDir) / "renderdoc";
	const std::filesystem::path prefix = a.out.empty() ? folder / a.gameName : std::filesystem::path(a.out);
	std::error_code ec;
	if (prefix.has_parent_path()) { std::filesystem::create_directories(prefix.parent_path(), ec); }
	const auto utf8 = prefix.u8string();
	out.emplace(api, std::move(frames), std::string(utf8.begin(), utf8.end()));
	return 0;
}

/// @brief 実行の後に、撮れた物と撮れなかった番号を知らせる。撮れなかった番号があれば 1
[[nodiscard]] inline int reportRenderDoc(const std::optional<debug::RenderDocCapture>& capture)
{
	if (!capture) { return 0; }
	for (const auto& path : capture->written()) { console::noticef("RenderDoc で撮りました: %s", path.c_str()); }
	std::string missing;
	for (const auto n : capture->failed()) { missing += (missing.empty() ? "" : ", ") + std::to_string(n); }
	for (const auto n : capture->pending()) { missing += (missing.empty() ? "" : ", ") + std::to_string(n); }
	if (missing.empty()) { return 0; }
	console::noticef("RenderDoc で撮れなかったフレーム: %s (実行がそこまで進まなかったか、RenderDoc が書けなかった)", missing.c_str());
	return 1;
}

}  // namespace mitiru::host
