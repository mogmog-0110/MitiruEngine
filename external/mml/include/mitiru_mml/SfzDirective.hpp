#pragma once
/// @file SfzDirective.hpp
/// @brief `#sfz` の指示の行の読み取り (ModernSongScript と SongLint が同じ読み方を使う)
/// @details 書き方: `#sfz [name=<名前>] path=<SFZ ファイルのパス>`。path= は最後に書き、行の終わりまでがパス
///          (空白を含んでよい。前後の " は外す)。name を省くと、ファイル名の拡張子を除いた部分が名前になる。
///          曲のトラックは `#track ... chip=sampler sfz=<名前>` で選ぶ。

#include <mitiru_mml/SongDefinitions.hpp>

#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief `#sfz` の行を読んだ結果
struct SfzDirective
{
	std::string name;
	std::string path;
	int nameColumn = 0;                  ///< 名前の列 (書かれていなければ行頭の列)
	int pathColumn = 0;
	std::vector<SongProblem> problems;   ///< 読めなかった所 (行と列つき)
};

namespace sfz_directive
{

[[nodiscard]] inline bool isName(const std::string& s)
{
	if (s.empty() || (std::isalpha(static_cast<unsigned char>(s[0])) == 0 && s[0] != '_'))
	{
		return false;
	}
	for (const char c : s)
	{
		if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_' && c != '-')
		{
			return false;
		}
	}
	return true;
}

/// @brief ファイル名の拡張子を除いた部分を、名前に使える文字だけにしたもの
[[nodiscard]] inline std::string stemOf(const std::string& path)
{
	std::size_t begin = path.find_last_of("/\\");
	begin = (begin == std::string::npos) ? 0 : begin + 1;
	std::size_t end = path.find_last_of('.');
	if (end == std::string::npos || end < begin)
	{
		end = path.size();
	}
	std::string stem = path.substr(begin, end - begin);
	for (char& c : stem)
	{
		if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_' && c != '-')
		{
			c = '_';
		}
	}
	if (!stem.empty() && std::isdigit(static_cast<unsigned char>(stem[0])) != 0)
	{
		stem.insert(stem.begin(), '_');
	}
	return stem;
}

} // namespace sfz_directive

/// @param line 前後の空白を除いた行 ("#sfz ..." で始まる)
/// @param indent 行頭の空白の数 (列を数え直すのに使う)
[[nodiscard]] inline SfzDirective parseSfzDirective(const std::string& line, int lineNo, int indent)
{
	SfzDirective out;
	const int base = indent + 1;
	out.nameColumn = base;
	out.pathColumn = base;
	const auto problem = [&](std::size_t at, const std::string& message)
	{
		out.problems.push_back({lineNo, indent + static_cast<int>(at) + 1, message});
	};

	std::size_t pathKey = std::string::npos;
	for (std::size_t p = line.find("path="); p != std::string::npos; p = line.find("path=", p + 1))
	{
		if (p >= 1 && (line[p - 1] == ' ' || line[p - 1] == '\t'))
		{
			pathKey = p;
			break;
		}
	}
	if (pathKey == std::string::npos)
	{
		problem(0, "#sfz には path=<SFZ ファイルのパス> が要ります (例: #sfz name=timpani path=samples/Timpani.sfz)");
		return out;
	}

	// path= より前の語は name= だけ
	std::size_t cursor = 4;
	while (cursor < pathKey)
	{
		while (cursor < pathKey && (line[cursor] == ' ' || line[cursor] == '\t')) ++cursor;
		if (cursor >= pathKey) break;
		std::size_t wordEnd = cursor;
		while (wordEnd < pathKey && line[wordEnd] != ' ' && line[wordEnd] != '\t') ++wordEnd;
		const std::string word = line.substr(cursor, wordEnd - cursor);
		if (word.rfind("name=", 0) == 0)
		{
			out.name = word.substr(5);
			out.nameColumn = indent + static_cast<int>(cursor) + 1;
			if (!sfz_directive::isName(out.name))
			{
				problem(cursor, "#sfz の名前 '" + out.name + "' は、英字か _ で始まり、英数字と _ と - が続く形で書きます");
				out.name.clear();
			}
		}
		else
		{
			problem(cursor, "#sfz の項目 '" + word + "' は使えません (name= と path= だけ。path= は最後に書き、行の終わりまでがパスです)");
		}
		cursor = wordEnd;
	}

	std::size_t valueBegin = pathKey + 5;
	while (valueBegin < line.size() && (line[valueBegin] == ' ' || line[valueBegin] == '\t')) ++valueBegin;
	std::size_t valueEnd = line.size();
	while (valueEnd > valueBegin && (line[valueEnd - 1] == ' ' || line[valueEnd - 1] == '\t')) --valueEnd;
	out.pathColumn = indent + static_cast<int>(valueBegin) + 1;
	out.path = line.substr(valueBegin, valueEnd - valueBegin);
	if (out.path.size() >= 2 && out.path.front() == '"' && out.path.back() == '"')
	{
		out.path = out.path.substr(1, out.path.size() - 2);
	}
	if (out.path.empty())
	{
		problem(valueBegin, "#sfz の path= のあとにパスが要ります");
		return out;
	}
	if (out.name.empty() && out.problems.empty())
	{
		out.name = sfz_directive::stemOf(out.path);
		if (!sfz_directive::isName(out.name))
		{
			problem(pathKey, "#sfz の名前をファイル名から決められません。name=<名前> を書いてください");
		}
	}
	return out;
}

} // namespace mitiru_mml
