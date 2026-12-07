#pragma once

/// @file RenderDocLoad.hpp
/// @brief renderdoc.dll を読み込み、RenderDocApi を埋める。D3D のデバイスを作るより前に呼ばないと、RenderDoc はデバイスを捕まえられない
/// @details RenderDoc の画面から起動されていれば、すでに入っている dll を使う。そうでなければ dllPath (空なら
///          %ProgramFiles%\RenderDoc\renderdoc.dll) を読む。dll は RenderDoc を入れた人の物で、エンジンは配らない。

#include <string>

#include <mitiru/debug/RenderDocCapture.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <renderdoc/renderdoc_app.h>
#endif

namespace mitiru::debug
{

#ifdef _WIN32

namespace detail
{

[[nodiscard]] inline HMODULE loadRenderDocModule(const std::string& dllPath, std::string& error)
{
	if (HMODULE already = GetModuleHandleW(L"renderdoc.dll"); already != nullptr) { return already; }
	std::wstring path;
	if (!dllPath.empty())
	{
		const int n = MultiByteToWideChar(CP_UTF8, 0, dllPath.c_str(), -1, nullptr, 0);
		path.resize(n > 0 ? static_cast<std::size_t>(n - 1) : 0u);
		if (n > 0) { MultiByteToWideChar(CP_UTF8, 0, dllPath.c_str(), -1, path.data(), n); }
	}
	else
	{
		wchar_t programFiles[MAX_PATH] = {};
		const DWORD n = GetEnvironmentVariableW(L"ProgramFiles", programFiles, MAX_PATH);
		if (n == 0 || n >= MAX_PATH)
		{
			error = "ProgramFiles の場所が分からないので RenderDoc を探せません。--renderdoc-dll で renderdoc.dll を指定してください";
			return nullptr;
		}
		path = std::wstring(programFiles) + L"\\RenderDoc\\renderdoc.dll";
	}
	HMODULE module = LoadLibraryW(path.c_str());
	if (module == nullptr)
	{
		error = "renderdoc.dll を読めません。RenderDoc を入れるか、--renderdoc-dll で renderdoc.dll の場所を指定してください";
	}
	return module;
}

}  // namespace detail

/// @brief 失敗したら false で、error に利用者向けの理由を入れる
[[nodiscard]] inline bool loadRenderDoc(const std::string& dllPath, RenderDocApi& out, std::string& error)
{
	HMODULE module = detail::loadRenderDocModule(dllPath, error);
	if (module == nullptr) { return false; }
	void* const entry = reinterpret_cast<void*>(GetProcAddress(module, "RENDERDOC_GetAPI"));
	const auto getApi = reinterpret_cast<pRENDERDOC_GetAPI>(entry);
	RENDERDOC_API_1_6_0* api = nullptr;
	if (getApi == nullptr || getApi(eRENDERDOC_API_Version_1_6_0, reinterpret_cast<void**>(&api)) != 1 || api == nullptr)
	{
		error = "読み込んだ renderdoc.dll が API 1.6.0 に応えません。新しい RenderDoc に入れ替えてください";
		return false;
	}
	out.startFrameCapture = api->StartFrameCapture;
	out.endFrameCapture = api->EndFrameCapture;
	out.setCaptureFilePathTemplate = api->SetCaptureFilePathTemplate;
	out.getNumCaptures = api->GetNumCaptures;
	out.getCapture = api->GetCapture;
	out.maskOverlayBits = api->MaskOverlayBits;
	return true;
}

#else

[[nodiscard]] inline bool loadRenderDoc(const std::string&, RenderDocApi&, std::string& error)
{
	error = "--renderdoc-capture は Windows だけで使えます";
	return false;
}

#endif

}  // namespace mitiru::debug
