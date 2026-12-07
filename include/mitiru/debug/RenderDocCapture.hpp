#pragma once

/// @file RenderDocCapture.hpp
/// @brief 決まったフレームの描画を RenderDoc の .rdc に撮る。リプレイは決定論なので、描画のバグが出るフレームは毎回同じ番号になる
/// @details 番号は host の --capture-every と同じ数え方で、update N の結果を映す 1 回の描画 (と present) を撮る。RenderDoc の
///          関数は RenderDocApi の口を通して呼ぶので、試験では偽物を差し込める。読み込みは RenderDocLoad.hpp。

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mitiru::debug
{

/// @brief RenderDoc の API (1.6.0) のうち使う分。関数の形は renderdoc_app.h と同じ
struct RenderDocApi
{
	void (*startFrameCapture)(void* device, void* window) = nullptr;
	std::uint32_t (*endFrameCapture)(void* device, void* window) = nullptr;
	void (*setCaptureFilePathTemplate)(const char* pathTemplate) = nullptr;
	std::uint32_t (*getNumCaptures)() = nullptr;
	std::uint32_t (*getCapture)(std::uint32_t index, char* fileName, std::uint32_t* pathLength,
	                            std::uint64_t* timestamp) = nullptr;
	void (*maskOverlayBits)(std::uint32_t andBits, std::uint32_t orBits) = nullptr;
};

/// @brief "120" や "60,300,301" を昇順の番号の並びにする。読めなければ error に理由を入れて空を返す
[[nodiscard]] inline std::vector<std::uint64_t> parseRenderDocFrames(std::string_view text, std::string& error)
{
	std::vector<std::uint64_t> frames;
	while (!text.empty())
	{
		const std::size_t comma = text.find(',');
		const std::string_view item = text.substr(0, comma);
		std::uint64_t value = 0;
		const auto [end, ec] = std::from_chars(item.data(), item.data() + item.size(), value);
		if (item.empty() || ec != std::errc{} || end != item.data() + item.size())
		{
			error = "--renderdoc-capture は 0 以上のフレーム番号をカンマで区切って指定してください (例: 120 か 60,300)";
			return {};
		}
		frames.push_back(value);
		text = (comma == std::string_view::npos) ? std::string_view{} : text.substr(comma + 1);
	}
	std::sort(frames.begin(), frames.end());
	frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
	if (frames.empty()) { error = "--renderdoc-capture に撮るフレームの番号がありません"; }
	return frames;
}

class RenderDocCapture
{
public:
	/// @param prefix 書き出す .rdc の名前の頭。"<prefix>_frame<N>.rdc" になる
	RenderDocCapture(const RenderDocApi& api, std::vector<std::uint64_t> frames, std::string prefix)
		: m_api(api), m_pending(std::move(frames)), m_prefix(std::move(prefix))
	{
		// RenderDoc は自分の日付と present の回数で名前を付ける。後で番号の名前へ付け直すので、頭だけ合わせる
		if (m_api.setCaptureFilePathTemplate != nullptr) { m_api.setCaptureFilePathTemplate(m_prefix.c_str()); }
		// ウィンドウのあるときに RenderDoc の文字が描画に描き込まれないようにする
		if (m_api.maskOverlayBits != nullptr) { m_api.maskOverlayBits(0u, 0u); }
	}

	/// @brief 描画の前に呼ぶ。update は、この描画が映す update の番号
	void beforeRender(std::uint64_t update, void* device)
	{
		const auto it = std::find(m_pending.begin(), m_pending.end(), update);
		if (it == m_pending.end() || m_api.startFrameCapture == nullptr) { return; }
		m_pending.erase(it);
		m_api.startFrameCapture(device, nullptr);
		m_open = true;
		m_openFrame = update;
	}

	/// @brief present の後に呼ぶ。撮っていれば閉じて、番号の名前に付け直す
	void afterRender(void* device)
	{
		if (!m_open) { return; }
		m_open = false;
		const bool ok = m_api.endFrameCapture != nullptr && m_api.endFrameCapture(device, nullptr) != 0u;
		const std::string written = ok ? renameNewest(m_openFrame) : std::string{};
		if (written.empty()) { m_failed.push_back(m_openFrame); }
		else { m_written.push_back(written); }
	}

	[[nodiscard]] const std::vector<std::string>& written() const noexcept { return m_written; }
	[[nodiscard]] const std::vector<std::uint64_t>& failed() const noexcept { return m_failed; }
	/// @brief まだ撮っていない番号 (実行がそこまで進まなかった)
	[[nodiscard]] const std::vector<std::uint64_t>& pending() const noexcept { return m_pending; }

private:
	[[nodiscard]] std::string renameNewest(std::uint64_t frame) const
	{
		if (m_api.getNumCaptures == nullptr || m_api.getCapture == nullptr) { return {}; }
		const std::uint32_t count = m_api.getNumCaptures();
		if (count == 0u) { return {}; }
		std::uint32_t length = 0;
		if (m_api.getCapture(count - 1u, nullptr, &length, nullptr) == 0u || length == 0u) { return {}; }
		std::string from(length, '\0');
		if (m_api.getCapture(count - 1u, from.data(), &length, nullptr) == 0u) { return {}; }
		from.resize(from.find('\0') == std::string::npos ? from.size() : from.find('\0'));
		const std::string to = m_prefix + "_frame" + std::to_string(frame) + ".rdc";
		std::error_code ec;
		// RenderDoc の名前も頭も UTF-8
		const auto utf8 = [](const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); };
		std::filesystem::rename(utf8(from), utf8(to), ec);
		return ec ? from : to;
	}

	RenderDocApi m_api;
	std::vector<std::uint64_t> m_pending;
	std::string m_prefix;
	std::vector<std::string> m_written;
	std::vector<std::uint64_t> m_failed;
	bool m_open = false;
	std::uint64_t m_openFrame = 0;
};

}  // namespace mitiru::debug
