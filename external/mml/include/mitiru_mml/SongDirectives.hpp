#pragma once
/// @file SongDirectives.hpp
/// @brief 曲のテキストの `#fmvoice`、`#tuning`、`#variant` の行の読み取りの入口 (SongText が呼ぶ)
/// @details `#fmvoice` は FmVoiceDirective.hpp、`#tuning` は TuningDirective.hpp、共通の道具は DirectiveText.hpp。ここには `#variant` を置く。

#include <mitiru_mml/DirectiveText.hpp>
#include <mitiru_mml/FmVoiceDirective.hpp>
#include <mitiru_mml/TuningDirective.hpp>
#include <mitiru_mml/Variant.hpp>

#include <optional>
#include <string>
#include <vector>

namespace mitiru_mml
{

namespace song_directives
{

/// @brief `#variant seed=N count=N first=名前 last=名前 repeat=on|off` を読む
inline void parseVariant(const std::vector<DirectiveWord>& words, int line, VariantSpec& variant, std::vector<SongProblem>& problems)
{
	if (variant.line != 0)
	{
		problems.push_back({line, words.empty() ? 1 : words[0].column, "#variant は " + std::to_string(variant.line) + " 行目にもあります (曲に 1 つだけ書きます)"});
		return;
	}
	variant.defined = true;
	variant.line = line;
	for (std::size_t i = 1; i < words.size(); ++i)
	{
		const KeyValue kv = splitKeyValue(words[i]);
		if (kv.key == "seed")
		{
			int seed = 1;
			if (readRanged(kv, 0, 2000000000, seed, problems, line))
			{
				variant.seed = static_cast<std::uint32_t>(seed);
			}
		}
		else if (kv.key == "count")
		{
			readRanged(kv, 1, 100000, variant.count, problems, line);
		}
		else if (kv.key == "first")
		{
			variant.first = kv.value;
			variant.firstColumn = kv.valueColumn;
		}
		else if (kv.key == "last")
		{
			variant.last = kv.value;
			variant.lastColumn = kv.valueColumn;
		}
		else if (kv.key == "repeat")
		{
			const std::optional<bool> flag = parseOnOff(kv.value);
			if (!flag)
			{
				problems.push_back({line, kv.valueColumn, "repeat は on か off です (同じ部品を続けてよいか)"});
			}
			else
			{
				variant.allowRepeat = *flag;
			}
		}
		else
		{
			problems.push_back({line, kv.column, "#variant の知らない項目 '" + (kv.key.empty() ? kv.value : kv.key) + "' です (seed count first last repeat)"});
		}
	}
}

} // namespace song_directives

} // namespace mitiru_mml
