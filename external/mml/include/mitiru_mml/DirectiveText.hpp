#pragma once
/// @file DirectiveText.hpp
/// @brief `#fmvoice`、`#tuning`、`#variant` の行を読む共通の道具: 語と列、key=value、数と on/off、範囲つきの整数
/// @details どの問題も、行と列つきの SongProblem にする。列は、語が始まる位置 (1 から。行頭の空白を数える)。

#include <mitiru_mml/ChipCatalog.hpp>
#include <mitiru_mml/SongDefinitions.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief 指示の行の語 1 つと、その列
struct DirectiveWord
{
	std::string text;
	int column = 0; ///< 1 から。行頭の空白を数える
};

namespace song_directives
{

[[nodiscard]] inline std::vector<DirectiveWord> splitWords(const std::string& text, int indent)
{
	std::vector<DirectiveWord> words;
	std::size_t i = 0;
	while (i < text.size())
	{
		while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
		{
			++i;
		}
		const std::size_t start = i;
		while (i < text.size() && text[i] != ' ' && text[i] != '\t')
		{
			++i;
		}
		if (i > start)
		{
			words.push_back({text.substr(start, i - start), indent + static_cast<int>(start) + 1});
		}
	}
	return words;
}

[[nodiscard]] inline std::optional<int> parseInt(const std::string& text)
{
	if (text.empty() || text.size() > 9)
	{
		return std::nullopt;
	}
	std::size_t i = 0;
	bool negative = false;
	if (text[0] == '-' || text[0] == '+')
	{
		negative = (text[0] == '-');
		i = 1;
	}
	if (i >= text.size())
	{
		return std::nullopt;
	}
	int value = 0;
	for (; i < text.size(); ++i)
	{
		if (text[i] < '0' || text[i] > '9')
		{
			return std::nullopt;
		}
		value = value * 10 + (text[i] - '0');
	}
	return negative ? -value : value;
}

[[nodiscard]] inline std::optional<double> parseDouble(const std::string& text)
{
	if (text.empty())
	{
		return std::nullopt;
	}
	char* end = nullptr;
	const double v = std::strtod(text.c_str(), &end);
	if (end == text.c_str() || *end != '\0' || !std::isfinite(v))
	{
		return std::nullopt;
	}
	return v;
}

[[nodiscard]] inline std::optional<bool> parseOnOff(const std::string& text)
{
	const std::string v = chip_catalog::lower(text);
	if (v == "on" || v == "1" || v == "true")
	{
		return true;
	}
	if (v == "off" || v == "0" || v == "false")
	{
		return false;
	}
	return std::nullopt;
}

/// @brief key=value の語。= が無ければ key が空
struct KeyValue
{
	std::string key;
	std::string value;
	int column = 0;
	int valueColumn = 0;
};

[[nodiscard]] inline KeyValue splitKeyValue(const DirectiveWord& word)
{
	KeyValue kv;
	kv.column = word.column;
	const std::size_t eq = word.text.find('=');
	if (eq == std::string::npos)
	{
		kv.value = word.text;
		kv.valueColumn = word.column;
		return kv;
	}
	kv.key = chip_catalog::lower(word.text.substr(0, eq));
	kv.value = word.text.substr(eq + 1);
	kv.valueColumn = word.column + static_cast<int>(eq) + 1;
	return kv;
}

/// @brief 整数の項目を、範囲を確かめて読む。読めたら true
inline bool readRanged(const KeyValue& kv, int lo, int hi, int& target, std::vector<SongProblem>& problems, int line)
{
	const std::optional<int> number = parseInt(kv.value);
	if (!number)
	{
		problems.push_back({line, kv.valueColumn, "'" + kv.key + "' の値 '" + kv.value + "' は整数で書きます"});
		return false;
	}
	if (*number < lo || *number > hi)
	{
		problems.push_back({line, kv.valueColumn, "'" + kv.key + "' は " + std::to_string(lo) + "〜" + std::to_string(hi)
			+ " で書きます (" + std::to_string(*number) + " は範囲の外です)"});
		return false;
	}
	target = *number;
	return true;
}

} // namespace song_directives

} // namespace mitiru_mml
