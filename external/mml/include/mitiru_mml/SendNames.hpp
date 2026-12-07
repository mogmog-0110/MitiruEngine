#pragma once
/// @file SendNames.hpp
/// @brief send= の送り先の名前 (reverb、delay、chorus と、#reverb name= で付けた名前) の決まり
/// @details SongText が名前の照合に使うので、重い部品 (畳み込みなど) を引かない小さなヘッダーにした。

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace mitiru_mml::send_names
{

[[nodiscard]] inline std::string lowered(std::string s)
{
	for (char& c : s)
	{
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

[[nodiscard]] inline bool isBuiltInEffect(const std::string& name) noexcept
{
	return name == "reverb" || name == "delay" || name == "chorus";
}

/// @brief 名前の形。英小文字で始まり、英小文字、数字、_ が続く。32 文字まで
[[nodiscard]] inline bool isValidName(const std::string& name) noexcept
{
	if (name.empty() || name.size() > 32 || !(name[0] >= 'a' && name[0] <= 'z'))
	{
		return false;
	}
	return std::all_of(name.begin(), name.end(), [](char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
		});
}

/// @brief `#reverb` の語から name= の値 (小文字) を取る。#reverb でないか、name= が無ければ空
[[nodiscard]] inline std::string reverbNameOf(const std::vector<std::string>& words)
{
	if (words.empty() || lowered(words[0]) != "#reverb")
	{
		return {};
	}
	for (std::size_t i = 1; i < words.size(); ++i)
	{
		const std::size_t eq = words[i].find('=');
		if (eq != std::string::npos && lowered(words[i].substr(0, eq)) == "name")
		{
			return lowered(words[i].substr(eq + 1));
		}
	}
	return {};
}

} // namespace mitiru_mml::send_names
