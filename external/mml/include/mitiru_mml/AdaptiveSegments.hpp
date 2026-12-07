#pragma once
/// @file AdaptiveSegments.hpp
/// @brief 適応型音楽の区間 (#segment) と遷移の規則 (#transition) の型と、指示の読み取り
/// @details 区間は曲の tick の範囲に付けた名前。ゲームの状態が変わったとき、ストリームは小節や拍の頭で別の区間へ移る。
/// 小節の位置は、曲の拍子の表 (MeterMap。#meter と MML の M) で tick にする。
/// ModernSongScript と SongLint は同じ parseAdaptiveDirective() を使い、語の位置から列を出す。

#include <mitiru_mml/TimeMarks.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mitiru_mml
{

/// @brief 遷移を実行する位置
enum class TransitionAt : std::uint8_t
{
	Immediate,     ///< 実行できる最初の tick
	NextBeat,      ///< 次の拍の頭
	NextBar,       ///< 次の小節の頭
	EndOfSegment,  ///< 今の区間の終わり
};

/// @brief 遷移先のどこから鳴らすか
enum class TransitionEntry : std::uint8_t
{
	SegmentStart,  ///< 遷移先の区間の頭から
	SamePosition,  ///< 今の区間の頭から数えた位置と同じ位置から (遷移先の長さで折り返す)
};

/// @brief つなぎ方。Crossfade は AdaptiveSongPlayer だけが実行する
enum class TransitionMode : std::uint8_t
{
	Cut,
	Crossfade,
};

/// @brief 曲の中の位置。小節 (1 から)、小節:拍 (1 から)、t で始まる tick のどれか
struct SongPosition
{
	bool rawTick = false;
	std::int64_t bar = 1;
	std::int64_t beat = 1;
	std::int64_t tick = 0;

	[[nodiscard]] std::int64_t toTick(const MeterMap& meter) const noexcept
	{
		return rawTick ? tick : meter.tickOfBar(bar - 1) + (beat - 1) * 48;
	}
};

/// @brief 読み取った #segment の 1 行
struct SegmentSpec
{
	std::string name;
	SongPosition start;
	SongPosition end;                     ///< この位置は含まない
	std::vector<std::string> next;        ///< 終わったあとの行き先。空なら自分の頭へ戻る。self と return も書ける
	std::vector<std::string> layers;      ///< 入ったときに鳴らすグループ (層)。空なら層を触らない
	float fadeBeats = 0.0f;               ///< 層の切り替えにかける拍の数
	int line = 0;
};

/// @brief 読み取った #transition の 1 行
struct TransitionSpec
{
	std::string from = "*";               ///< * はどの区間からでも
	std::string to;
	TransitionAt at = TransitionAt::NextBar;
	TransitionEntry entry = TransitionEntry::SegmentStart;
	TransitionMode mode = TransitionMode::Cut;
	float crossfadeBeats = 0.0f;
	int line = 0;
};

/// @brief 読み取りの結果の 1 件。word は指示の語の番号 (0 が指示の名前)
struct AdaptiveMessage
{
	std::size_t word = 0;
	std::string text;
};

/// @brief 区間と遷移の規則を解いたあとの 1 区間
struct ResolvedSegment
{
	static constexpr int SELF = -1;
	static constexpr int RETURN = -2;

	std::string name;
	std::int64_t start = 0;
	std::int64_t end = 0;                 ///< この tick は含まない
	std::vector<int> next;                ///< 区間の番号か SELF か RETURN。先頭が既定の行き先
	std::vector<std::string> layers;
	bool hasLayers = false;
	float fadeBeats = 0.0f;

	[[nodiscard]] std::int64_t length() const noexcept
	{
		return end - start;
	}
};

struct ResolvedRule
{
	int from = -1;                        ///< -1 はどの区間からでも
	int to = 0;
	TransitionAt at = TransitionAt::NextBar;
	TransitionEntry entry = TransitionEntry::SegmentStart;
	TransitionMode mode = TransitionMode::Cut;
	float crossfadeBeats = 0.0f;
};

struct ResolvedAdaptive
{
	std::vector<ResolvedSegment> segments;
	std::vector<ResolvedRule> rules;

	[[nodiscard]] bool empty() const noexcept
	{
		return segments.empty();
	}

	/// @return 区間の番号。無ければ -1
	[[nodiscard]] int find(const std::string& name) const
	{
		for (std::size_t i = 0; i < segments.size(); ++i)
		{
			if (segments[i].name == name)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	/// @brief from から to への規則。from が一致する規則を、どこからでも (*) の規則より先に探す
	[[nodiscard]] const ResolvedRule* findRule(int from, int to) const noexcept
	{
		const ResolvedRule* any = nullptr;
		for (const ResolvedRule& rule : rules)
		{
			if (rule.to != to)
			{
				continue;
			}
			if (rule.from == from)
			{
				return &rule;
			}
			if (rule.from < 0 && any == nullptr)
			{
				any = &rule;
			}
		}
		return any;
	}
};

/// @brief 曲に書かれた区間と遷移の規則 (名前のまま)
struct AdaptiveSpec
{
	std::vector<SegmentSpec> segments;
	std::vector<TransitionSpec> transitions;

	[[nodiscard]] bool empty() const noexcept
	{
		return segments.empty();
	}

	struct Problem
	{
		int line = 0;
		std::string text;
	};

	/// @brief 名前の重複、無い区間への参照、空の範囲を調べる
	/// @param meter 小節の位置を tick にする拍子の表
	[[nodiscard]] std::vector<Problem> check(const MeterMap& meter = MeterMap()) const
	{
		std::vector<Problem> problems;
		const auto known = [&](const std::string& name)
		{
			return std::any_of(segments.begin(), segments.end(), [&](const SegmentSpec& s) { return s.name == name; });
		};
		for (std::size_t i = 0; i < segments.size(); ++i)
		{
			const SegmentSpec& s = segments[i];
			for (std::size_t j = 0; j < i; ++j)
			{
				if (segments[j].name == s.name)
				{
					problems.push_back({s.line, "区間 '" + s.name + "' は " + std::to_string(segments[j].line) + " 行目にもあります"});
				}
			}
			const std::int64_t from = s.start.toTick(meter);
			const std::int64_t to = s.end.toTick(meter);
			if (from < 0 || to <= from)
			{
				problems.push_back({s.line, "区間 '" + s.name + "' の範囲 (tick " + std::to_string(from) + " から " + std::to_string(to)
					+ ") が空か負です。end は start より後ろに書きます"});
			}
			for (const std::string& n : s.next)
			{
				if (n != "self" && n != "return" && !known(n))
				{
					problems.push_back({s.line, "区間 '" + s.name + "' の next の '" + n + "' という区間がありません"});
				}
			}
		}
		for (const TransitionSpec& t : transitions)
		{
			if (t.from != "*" && !known(t.from))
			{
				problems.push_back({t.line, "#transition の from の '" + t.from + "' という区間がありません"});
			}
			if (!known(t.to))
			{
				problems.push_back({t.line, "#transition の to の '" + t.to + "' という区間がありません"});
			}
			if (t.mode == TransitionMode::Crossfade && !(t.crossfadeBeats > 0.0f))
			{
				problems.push_back({t.line, "mode=crossfade には beats= (0 より大きい拍の数) が要ります"});
			}
		}
		return problems;
	}

	/// @brief 名前を番号に直し、位置を tick にする
	/// @throws std::invalid_argument check() が問題を返すとき
	[[nodiscard]] ResolvedAdaptive resolve(const MeterMap& meter = MeterMap()) const
	{
		const std::vector<Problem> problems = check(meter);
		if (!problems.empty())
		{
			std::string message = "適応型音楽の指示に誤りがあります";
			for (const Problem& p : problems)
			{
				message += "\n  " + std::to_string(p.line) + " 行目: " + p.text;
			}
			throw std::invalid_argument(message);
		}
		ResolvedAdaptive out;
		const auto indexOf = [&](const std::string& name)
		{
			for (std::size_t i = 0; i < segments.size(); ++i)
			{
				if (segments[i].name == name)
				{
					return static_cast<int>(i);
				}
			}
			return -1;
		};
		for (const SegmentSpec& s : segments)
		{
			ResolvedSegment r;
			r.name = s.name;
			r.start = s.start.toTick(meter);
			r.end = s.end.toTick(meter);
			for (const std::string& n : s.next)
			{
				r.next.push_back(n == "self" ? ResolvedSegment::SELF : n == "return" ? ResolvedSegment::RETURN : indexOf(n));
			}
			if (r.next.empty())
			{
				r.next.push_back(ResolvedSegment::SELF);
			}
			r.layers = s.layers;
			r.hasLayers = !s.layers.empty();
			r.fadeBeats = s.fadeBeats;
			out.segments.push_back(std::move(r));
		}
		for (const TransitionSpec& t : transitions)
		{
			ResolvedRule r;
			r.from = (t.from == "*") ? -1 : indexOf(t.from);
			r.to = indexOf(t.to);
			r.at = t.at;
			r.entry = t.entry;
			r.mode = t.mode;
			r.crossfadeBeats = t.crossfadeBeats;
			out.rules.push_back(r);
		}
		return out;
	}
};

namespace adaptive_detail
{

[[nodiscard]] inline std::string lowerCopy(std::string s)
{
	for (char& c : s)
	{
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

[[nodiscard]] inline bool toNumber(const std::string& s, double& out)
{
	if (s.empty())
	{
		return false;
	}
	char* end = nullptr;
	errno = 0;
	const double v = std::strtod(s.c_str(), &end);
	if (end != s.c_str() + s.size() || errno != 0 || !(v == v))
	{
		return false;
	}
	out = v;
	return true;
}

[[nodiscard]] inline bool toInteger(const std::string& s, std::int64_t& out)
{
	if (s.empty())
	{
		return false;
	}
	char* end = nullptr;
	errno = 0;
	const long long v = std::strtoll(s.c_str(), &end, 10);
	if (end != s.c_str() + s.size() || errno != 0)
	{
		return false;
	}
	out = v;
	return true;
}

[[nodiscard]] inline std::vector<std::string> splitCommas(const std::string& s)
{
	std::vector<std::string> out;
	std::size_t from = 0;
	while (from <= s.size())
	{
		const std::size_t comma = s.find(',', from);
		const std::size_t to = (comma == std::string::npos) ? s.size() : comma;
		if (to > from)
		{
			out.push_back(s.substr(from, to - from));
		}
		if (comma == std::string::npos)
		{
			break;
		}
		from = comma + 1;
	}
	return out;
}

/// @brief 9、9:3、t1536 の形の位置を読む
[[nodiscard]] inline bool parsePosition(const std::string& text, SongPosition& out)
{
	if (text.empty())
	{
		return false;
	}
	SongPosition p;
	if (text[0] == 't' || text[0] == 'T')
	{
		p.rawTick = true;
		if (!toInteger(text.substr(1), p.tick) || p.tick < 0)
		{
			return false;
		}
		out = p;
		return true;
	}
	const std::size_t colon = text.find(':');
	if (!toInteger(text.substr(0, colon), p.bar) || p.bar < 1)
	{
		return false;
	}
	if (colon != std::string::npos && (!toInteger(text.substr(colon + 1), p.beat) || p.beat < 1))
	{
		return false;
	}
	out = p;
	return true;
}

[[nodiscard]] inline bool validName(const std::string& name)
{
	if (name.empty())
	{
		return false;
	}
	return std::all_of(name.begin(), name.end(), [](char c)
		{
			return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-';
		});
}

} // namespace adaptive_detail

/// @brief #segment と #transition の 1 行を読み、spec に足す
/// @param words 行を空白で分けた語。words[0] は '#' つきの指示の名前
/// @param line 行番号 (spec に残す)
/// @return 読めなかった語と理由。空なら成功。この指示でない行は handled を false にして空を返す
[[nodiscard]] inline std::vector<AdaptiveMessage> parseAdaptiveDirective(const std::vector<std::string>& words, AdaptiveSpec& spec,
	int line, bool* handled = nullptr)
{
	using namespace adaptive_detail;
	std::vector<AdaptiveMessage> messages;
	const std::string name = words.empty() ? std::string() : lowerCopy(words[0]);
	const bool mine = (name == "#segment" || name == "#transition");
	if (handled != nullptr)
	{
		*handled = mine;
	}
	if (!mine)
	{
		return messages;
	}

	const bool isSegment = (name == "#segment");
	SegmentSpec seg;
	TransitionSpec trans;
	seg.line = line;
	trans.line = line;
	bool haveStart = false;
	bool haveEnd = false;
	bool haveTo = false;
	bool haveName = false;
	const auto bad = [&](std::size_t word, const std::string& text) { messages.push_back({word, text}); };

	for (std::size_t i = 1; i < words.size(); ++i)
	{
		const std::string& w = words[i];
		const std::size_t eq = w.find('=');
		if (eq == std::string::npos)
		{
			if (isSegment && !haveName)
			{
				if (!validName(w) || w == "self" || w == "return")
				{
					bad(i, "区間の名前 '" + w + "' は、英数字と _ と - だけで書きます (self と return は使えません)");
				}
				seg.name = w;
				haveName = true;
			}
			else
			{
				bad(i, "'" + w + "' は読めません。key=値 の形で書きます");
			}
			continue;
		}
		const std::string key = lowerCopy(w.substr(0, eq));
		const std::string value = w.substr(eq + 1);
		if (isSegment)
		{
			if (key == "name")
			{
				if (!validName(value) || value == "self" || value == "return")
				{
					bad(i, "区間の名前 '" + value + "' は、英数字と _ と - だけで書きます (self と return は使えません)");
				}
				seg.name = value;
				haveName = true;
			}
			else if (key == "start" || key == "end")
			{
				SongPosition p;
				if (!parsePosition(value, p))
				{
					bad(i, "'" + key + "' は、小節 (9)、小節:拍 (9:3)、tick (t1536) のどれかで書きます ('" + value + "' は読めません)");
				}
				else if (key == "start")
				{
					seg.start = p;
					haveStart = true;
				}
				else
				{
					seg.end = p;
					haveEnd = true;
				}
			}
			else if (key == "next")
			{
				seg.next = splitCommas(value);
				if (seg.next.empty())
				{
					bad(i, "'next' には行き先の区間の名前を , で区切って書きます");
				}
			}
			else if (key == "layers")
			{
				seg.layers = splitCommas(value);
			}
			else if (key == "fade")
			{
				double beats = 0.0;
				if (!toNumber(value, beats) || beats < 0.0 || beats > 256.0)
				{
					bad(i, "'fade' は 0 から 256 の拍の数で書きます ('" + value + "' は読めません)");
				}
				else
				{
					seg.fadeBeats = static_cast<float>(beats);
				}
			}
			else
			{
				bad(i, "#segment に '" + key + "' という項目はありません (name、start、end、next、layers、fade)");
			}
			continue;
		}

		if (key == "from")
		{
			trans.from = value;
		}
		else if (key == "to")
		{
			trans.to = value;
			haveTo = true;
		}
		else if (key == "at")
		{
			const std::string v = lowerCopy(value);
			if (v == "immediate") trans.at = TransitionAt::Immediate;
			else if (v == "beat" || v == "nextbeat") trans.at = TransitionAt::NextBeat;
			else if (v == "bar" || v == "nextbar") trans.at = TransitionAt::NextBar;
			else if (v == "end" || v == "endofsegment") trans.at = TransitionAt::EndOfSegment;
			else bad(i, "'at' は immediate、beat、bar、end のどれかで書きます ('" + value + "' は読めません)");
		}
		else if (key == "entry")
		{
			const std::string v = lowerCopy(value);
			if (v == "start") trans.entry = TransitionEntry::SegmentStart;
			else if (v == "position") trans.entry = TransitionEntry::SamePosition;
			else bad(i, "'entry' は start か position で書きます ('" + value + "' は読めません)");
		}
		else if (key == "mode")
		{
			const std::string v = lowerCopy(value);
			if (v == "cut") trans.mode = TransitionMode::Cut;
			else if (v == "crossfade") trans.mode = TransitionMode::Crossfade;
			else bad(i, "'mode' は cut か crossfade で書きます ('" + value + "' は読めません)");
		}
		else if (key == "beats")
		{
			double beats = 0.0;
			if (!toNumber(value, beats) || beats <= 0.0 || beats > 256.0)
			{
				bad(i, "'beats' は 0 より大きく 256 以下の拍の数で書きます ('" + value + "' は読めません)");
			}
			else
			{
				trans.crossfadeBeats = static_cast<float>(beats);
			}
		}
		else
		{
			bad(i, "#transition に '" + key + "' という項目はありません (from、to、at、entry、mode、beats)");
		}
	}

	if (isSegment)
	{
		if (!haveName)
		{
			bad(0, "#segment には区間の名前が要ります (例: #segment battle start=9 end=17)");
		}
		if (!haveStart || !haveEnd)
		{
			bad(0, "#segment には start= と end= が要ります");
		}
	}
	else if (!haveTo)
	{
		bad(0, "#transition には to= が要ります");
	}
	if (messages.empty())
	{
		if (isSegment)
		{
			spec.segments.push_back(std::move(seg));
		}
		else
		{
			spec.transitions.push_back(std::move(trans));
		}
	}
	return messages;
}

} // namespace mitiru_mml
