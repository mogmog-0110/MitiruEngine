#pragma once
/// @file SongText.hpp
/// @brief 曲のテキスト (# の指示の行と、#track の行に続く MML) を読んで、トラックの宣言と指示の行に分ける
/// @details ChipSong (MultiChipSequencer) と ModernSongScript (ModernSong) が同じ読み取りを使う。
///          どちらも同じ `#track` の行で、全部のチップ (opna、opm、opl、opl2、opl3、sn76489、ay8910、nes、
///          synth、drums、sampler) と、voice、ch、pan、vol、group、drum、part の項目を読める。
///          # で始まるほかの行は、意味を調べずに directives へ順番どおり渡す (読むのは呼び出し側)。
///
/// 行の書き方:
///   #track [名前] chip=<チップ> [voice=<名前か番号>] [ch=<チャンネル>] [pan=left|center|right] [vol=0〜15]
///          [group=<グループ>] [drum=<種類>] [part=fm|ssg|rhythm] [rhythm] [noswing] [mods=on|off] [sfz=<名前>]
///   sfz=<名前> は chip=sampler のトラックが、#sfz name=<名前> path=... で読んだ SFZ を鳴らす (voice= とは同時に書けない。ModernSongScript)。
///   名前は #track の直後の 1 語だけ。省くと track1、track2 ... になる。
///   chip を省くと OPNA の FM。opna-ssg は chip=opna part=ssg、opna-rhythm は chip=opna rhythm と同じ。
///   最初の #track より前の MML は、曲に #track が 1 つも無いときだけ、OPNA の FM 1 本になる。#track があるのに
///   その前に MML があるときは、どのトラックにも属さないのでエラーにする。
///   ; で始まる行はコメント。
///   humanize=time:6,vel:10,bias:15 は、そのトラックの発音の時刻の揺れ (±ミリ秒)、音量の揺れ (±%)、一定の遅れ (ミリ秒。負なら先に出す)。
///   humanize=off は、曲全体の #humanize をこのトラックには掛けない。synth、sampler、drums のトラックだけに効く (ModernSongScript)。
///   double=12,7,-6,60,150 は、そのトラックの複製を作る。左から 遅れ (ミリ秒)、デチューン (セント)、音量 (dB)、定位 (-100 が左、100 が右)、
///   複製の低域を切る周波数 (Hz。0 は切らない)。double=on は 12,7,-6,60,0。chip=synth と chip=sampler の旋律のトラックだけ (ModernSongScript)。
///   send=reverb:30,delay:10 は、そのトラックからエフェクトへ送る量 (% 0〜100)。エフェクトは reverb、delay、chorus と、
///   `#reverb name=<名前>` で付けた名前 (send=hall2:35)。名前は曲のどこで定義してもよく、全部読んだあとに照合する。
///   ModernSongScript は ModernSong のミックスに効かせる (SendBus)。ChipSong は send= を読んで無視する。
///   #let と #macro の行はここで読んで、MML の中の %名前、整数の式 (%a+1)、!名前、!名前(引数, ...) を展開する (SongDefinitions.hpp)。

#include <mitiru_mml/ChipCatalog.hpp>
#include <mitiru_mml/DoubleTrack.hpp>
#include <mitiru_mml/FmVoiceDef.hpp>
#include <mitiru_mml/Humanize.hpp>
#include <mitiru_mml/SendNames.hpp>
#include <mitiru_mml/SongDefinitions.hpp>
#include <mitiru_mml/SongDirectives.hpp>
#include <mitiru_mml/Tuning.hpp>
#include <mitiru_mml/Variant.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace mitiru_mml
{

/// @brief トラックからエフェクトへの送り 1 つ
struct EffectSend
{
	std::string effect;    ///< reverb、delay、chorus のどれか、または #reverb name= で付けた名前 (小文字)
	float percent = 0.0f;  ///< 送る量 (% 0〜100)
	int column = 0;        ///< send= の語の列 (名前の照合の報告に使う)
};

/// @brief `#track` の宣言 1 つぶん
struct ChipTrackDecl
{
	ChipKind kind = ChipKind::OpnaFm;
	int channel = -1;      ///< Driver のチャンネル番号。-1 は自動で割り当てる
	int voice = 0;         ///< 音色番号
	bool voiceGiven = false; ///< voice= が書かれていた
	int pan = -1;          ///< 0 左、1 中央、2 右。-1 は指定なし
	int volume = -1;       ///< 0〜15。-1 は指定なし
	std::string mml;       ///< 続く行をつないだ MML (マクロと変数を展開したあと)
	std::vector<SourceOrigin> origins; ///< mml の 1 文字ごとの出どころ (テキストの行と列)
	int line = 0;          ///< 宣言の行番号 (1 から)
	std::string name;      ///< トラックの名前 (ダッキングの合図に使う)。省くと track<通し番号>
	std::string group = "main"; ///< ModernSong のグループ (バス)
	int drum = -1;         ///< drums の種類 0〜7。-1 は GM の割り当て (kit)
	bool percussion = false; ///< sampler のパーカッション (チャンネル 9) に置く
	bool rhythm = false;   ///< MML をリズム文法 (B S H F Y I) として読む
	bool mods = false;     ///< sampler で SF2 のモジュレーターと LFO を効かせる (mods=on)
	std::string sfz;       ///< sampler が使う SFZ の名前 (#sfz の name)。空なら SF2
	int sfzColumn = 0;     ///< sfz= の語の列 (書かれていなければ 0)
	bool swing = true;     ///< 曲のスウィングを掛ける
	std::vector<EffectSend> sends; ///< send= で書いた、エフェクトへの送り
	HumanizeSpec humanize;   ///< humanize= で書いた、発音の揺れ
	int humanizeColumn = 0;  ///< humanize= の語の列 (書かれていなければ 0。SongLint が警告の位置に使う)
	DoubleSpec doubling;     ///< double= で書いた、複製の指定
	int doubleColumn = 0;    ///< double= の語の列 (書かれていなければ 0)
	bool tuned = true;       ///< 曲の #tuning を使う (tuning=off で外す)
	double dcBlockHz = 0.0;  ///< dcblock= で書いた、直流を除く高域通過の遮断周波数 (Hz)。0 は従来のまま。chip=nes だけ
	int part = -1;           ///< #part の中の宣言なら、その部品の番号 (SongTextResult::variant.parts の添字)。-1 は部品の外
	std::string attributes;  ///< #part の中の宣言で、名前のあとの語を並べ替えて小文字にしたもの (2 つ目以降の宣言が、最初と同じ項目か調べる)
};

/// @brief 指示の行 (# で始まる、#track 以外の行)
struct SongDirectiveLine
{
	std::string text;      ///< 前後の空白を除いた行
	int line = 0;          ///< 行番号 (1 から)
	int indent = 0;        ///< 行頭の空白の数 (列の数え直しに使う)
};

/// @brief テキストを読んだ結果
struct SongTextResult
{
	std::vector<ChipTrackDecl> tracks;
	std::vector<SongDirectiveLine> directives;
	std::vector<std::string> errors;    ///< 読めなかった行の説明 ("N 行目: ..." か "N 行目 M 列: ...")
	std::vector<SongProblem> problems;  ///< errors と同じ物を、行と列に分けたもの (同じ順)
	SongDefinitions definitions;        ///< #let と #macro の定義 (展開された回数を含む)
	FmVoiceTable fmVoices;              ///< #fmvoice の定義 (MML の @名前 は読み取りの終わりに @@番号 に直る)
	std::shared_ptr<const Tuning> tuning; ///< #tuning の音律。書かない曲と #tuning off は空
	VariantSpec variant;                ///< #variant と #part の定義 (書かなければ defined が false)
};

/// @brief 曲のテキストの読み取り
class SongText
{
public:
	/// @param songDirectory #tuning の scl= と kbm= の相対パスを、作業ディレクトリのあとに探す、曲のファイルの置き場 (空なら作業ディレクトリだけ)
	[[nodiscard]] static SongTextResult parse(std::string_view text, std::string_view songDirectory = {})
	{
		using namespace chip_catalog;
		SongTextResult result;
		ErrorList errors{result};
		const std::vector<Line> lines = splitLines(text);
		std::vector<bool> consumed(lines.size(), false);
		readDefinitions(lines, consumed, result.definitions, errors);
		readSongDirectives(lines, consumed, result, errors, songDirectory);

		const bool hasTrackLine = [&]()
		{
			for (std::size_t i = 0; i < lines.size(); ++i)
			{
				if (!consumed[i] && isTrackLine(lines[i].text))
				{
					return true;
				}
			}
			return false;
		}();

		ChipTrackDecl* current = nullptr;
		int currentPart = -1;
		for (std::size_t index = 0; index < lines.size(); ++index)
		{
			const Line& line = lines[index];
			if (consumed[index] || line.text.empty() || line.text[0] == ';')
			{
				continue;
			}
			if (line.text[0] == '#')
			{
				if (line.text.size() < 2 || !std::isalpha(static_cast<unsigned char>(line.text[1])))
				{
					errors.add(line.number, "# のあとに指示の名前が要ります");
					continue;
				}
				const std::string directive = substituteDirective(line, result.definitions, errors);
				if (isPartLine(line.text))
				{
					currentPart = readPartLine(directive, line, result.variant, errors);
					current = nullptr;
				}
				else if (isTrackLine(line.text) && currentPart >= 0)
				{
					current = readPartTrack(directive, line, currentPart, result, errors);
				}
				else if (isTrackLine(line.text))
				{
					result.tracks.emplace_back();
					current = &result.tracks.back();
					current->line = line.number;
					current->name = "track" + std::to_string(result.tracks.size());
					readTrackLine(splitWords(directive), directive, line.indent, *current, errors, result.fmVoices);
				}
				else
				{
					result.directives.push_back({directive, line.number, line.indent});
				}
				continue;
			}
			if (current == nullptr)
			{
				if (hasTrackLine)
				{
					errors.add(line.number, "最初の #track より前に MML があります");
					continue;
				}
				// #track が 1 つも無い曲は、全体が OPNA の FM 1 本
				result.tracks.emplace_back();
				current = &result.tracks.back();
				current->line = line.number;
				current->name = "track1";
			}
			appendMml(*current, line, result.definitions, errors);
		}
		checkNamedSends(result, errors);
		for (ChipTrackDecl& track : result.tracks)
		{
			resolveVoiceNames(track, result.fmVoices, errors);
		}
		checkVariant(result, errors);
		return result;
	}

	/// @brief エラーの先頭に付ける「N 行目: 」
	[[nodiscard]] static std::string prefix(int line)
	{
		return std::to_string(line) + " 行目: ";
	}

	/// @brief send= の値 (reverb:30,hall2:20) だけを読む。#group の send= が使う。報告は行と列つき
	/// @param column 報告に付ける列 (0 なら付けない)
	[[nodiscard]] static std::vector<SongProblem> parseSends(const std::string& value, std::vector<EffectSend>& sends, int line, int column)
	{
		SongTextResult scratch;
		ErrorList errors{scratch};
		ChipTrackDecl track;
		track.line = line;
		readSends(value, track, column, errors);
		sends = std::move(track.sends);
		return std::move(scratch.problems);
	}

private:
	static constexpr std::size_t MAX_MACRO_PARAMS = 16;

	struct Line
	{
		std::string text;  ///< 前後の空白を除いた行
		int number = 0;    ///< 1 から
		int indent = 0;    ///< 行頭の空白の数 (列の数え直しに使う)
	};

	/// @brief errors と problems に同じ問題を同じ順で足す
	struct ErrorList
	{
		SongTextResult& result;

		/// @param column 0 なら列を付けない
		void add(int line, int column, std::string message)
		{
			SongProblem problem{line, column, std::move(message)};
			result.errors.push_back(problem.text());
			result.problems.push_back(std::move(problem));
		}

		void add(int line, std::string message)
		{
			add(line, 0, std::move(message));
		}

		void addAll(const std::vector<SongProblem>& found)
		{
			for (const SongProblem& p : found)
			{
				add(p.line, p.column, p.message);
			}
		}
	};

	[[nodiscard]] static std::vector<Line> splitLines(std::string_view text)
	{
		std::vector<Line> lines;
		std::size_t pos = 0;
		int number = 0;
		while (pos <= text.size())
		{
			const std::size_t end = std::min(text.find('\n', pos), text.size());
			++number;
			const std::string_view raw = text.substr(pos, end - pos);
			int indent = 0;
			while (indent < static_cast<int>(raw.size()) && (raw[static_cast<std::size_t>(indent)] == ' ' || raw[static_cast<std::size_t>(indent)] == '	'))
			{
				++indent;
			}
			lines.push_back({chip_catalog::trim(raw), number, indent});
			pos = end + 1;
		}
		return lines;
	}

	/// @brief send=reverb:30,delay:10 を読んで track.sends に足す
	static void readSends(const std::string& value, ChipTrackDecl& track, int column, ErrorList& errors)
	{
		using namespace chip_catalog;
		std::size_t begin = 0;
		while (begin <= value.size())
		{
			const std::size_t comma = std::min(value.find(',', begin), value.size());
			const std::string item = value.substr(begin, comma - begin);
			begin = comma + 1;
			const std::size_t colon = item.find(':');
			const std::string effect = lower(item.substr(0, colon));
			if (colon == std::string::npos || colon + 1 >= item.size())
			{
				errors.add(track.line, column, "send は 名前:量 の形で書きます ('" + item + "')。例: send=reverb:30,delay:10");
				continue;
			}
			if (!send_names::isBuiltInEffect(effect) && !send_names::isValidName(effect))
			{
				errors.add(track.line, column, "エフェクト '" + effect + "' は使えません (reverb、delay、chorus、または #reverb name= で付けた名前)");
				continue;
			}
			const std::string amountText = item.substr(colon + 1);
			char* end = nullptr;
			const float amount = std::strtof(amountText.c_str(), &end);
			if (end == amountText.c_str() || *end != '\0')
			{
				errors.add(track.line, column, "send の量 '" + amountText + "' は数で書きます (% 0〜100)");
				continue;
			}
			if (!(amount >= 0.0f && amount <= 100.0f))
			{
				errors.add(track.line, column, "send " + effect + " の量 " + amountText + " は 0〜100 (%) の外です");
				continue;
			}
			const bool dup = std::any_of(track.sends.begin(), track.sends.end(), [&](const EffectSend& e)
				{
					return e.effect == effect;
				});
			if (dup)
			{
				errors.add(track.line, column, "send で " + effect + " が 2 回書かれています");
				continue;
			}
			track.sends.push_back({effect, amount, column});
		}
	}

	/// @brief send= の名前が、#reverb name= で付けた名前のどれかか照合する。名前は曲のどこで定義してもよいので、全部読んだあとに調べる
	static void checkNamedSends(SongTextResult& result, ErrorList& errors)
	{
		std::vector<std::string> names;
		for (const SongDirectiveLine& directive : result.directives)
		{
			std::string name = send_names::reverbNameOf(chip_catalog::splitWords(directive.text));
			if (!name.empty())
			{
				names.push_back(std::move(name));
			}
		}
		for (const ChipTrackDecl& track : result.tracks)
		{
			for (const EffectSend& send : track.sends)
			{
				if (send_names::isBuiltInEffect(send.effect) || std::find(names.begin(), names.end(), send.effect) != names.end())
				{
					continue;
				}
				errors.add(track.line, send.column, "エフェクト '" + send.effect + "' は使えません (reverb、delay、chorus、または #reverb name= で付けた名前。"
					+ (names.empty() ? "この曲に name= を付けた #reverb はありません)" : "この曲の名前は " + joinNames(names) + ")"));
			}
		}
	}

	[[nodiscard]] static std::string joinNames(const std::vector<std::string>& names)
	{
		std::string out;
		for (const std::string& name : names)
		{
			out += (out.empty() ? "" : "、") + name;
		}
		return out;
	}

	/// @brief # の指示の行の %名前 を変数の値にする (#sf2 のパスは触らない)
	[[nodiscard]] static std::string substituteDirective(const Line& line, SongDefinitions& defs, ErrorList& errors)
	{
		const std::vector<std::string> words = chip_catalog::splitWords(line.text);
		if (!words.empty() && (chip_catalog::lower(words[0]) == "#sf2" || chip_catalog::lower(words[0]) == "#sfz"))
		{
			return line.text;
		}
		std::vector<SongProblem> problems;
		std::string out = defs.substituteVariables(line.text, line.number, line.indent, problems);
		errors.addAll(problems);
		return out;
	}

	/// @brief MML の 1 行を、マクロと変数を展開しながらトラックの MML の末尾に足す
	static void appendMml(ChipTrackDecl& track, const Line& line, SongDefinitions& defs, ErrorList& errors)
	{
		if (!track.mml.empty())
		{
			track.mml += '\n';
			track.origins.push_back({line.number, line.indent + 1, -1});
		}
		std::vector<SourcePos> pos(line.text.size());
		for (std::size_t i = 0; i < pos.size(); ++i)
		{
			pos[i] = {line.number, line.indent + static_cast<int>(i) + 1};
		}
		std::vector<SongProblem> problems;
		defs.expandLine(line.text, pos, track.mml, track.origins, &problems);
		errors.addAll(problems);
	}

	/// @brief 行のうち ; から後ろ (注釈) を除いた長さ
	[[nodiscard]] static std::size_t codeLength(const std::string& text)
	{
		const std::size_t semicolon = text.find(';');
		return semicolon == std::string::npos ? text.size() : semicolon;
	}

	[[nodiscard]] static std::size_t skipSpaces(const std::string& text, std::size_t at)
	{
		while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
		{
			++at;
		}
		return at;
	}

	/// @brief #let と #macro (と #endmacro) の行を全部読んで、読んだ行の consumed を true にする
	static void readDefinitions(const std::vector<Line>& lines, std::vector<bool>& consumed, SongDefinitions& defs,
		ErrorList& errors)
	{
		std::vector<SongProblem> problems;
		for (std::size_t i = 0; i < lines.size(); ++i)
		{
			const Line& line = lines[i];
			if (line.text.size() < 2 || line.text[0] != '#' || !std::isalpha(static_cast<unsigned char>(line.text[1])))
			{
				continue;
			}
			const std::string head = chip_catalog::lower(chip_catalog::splitWords(line.text)[0]);
			if (head == "#let")
			{
				consumed[i] = true;
				readLet(line, defs, problems);
			}
			else if (head == "#macro")
			{
				consumed[i] = true;
				i = readMacro(lines, i, consumed, defs, problems);
			}
			else if (head == "#endmacro")
			{
				consumed[i] = true;
				problems.push_back({line.number, line.indent + 1, "#endmacro に対応する #macro がありません"});
			}
		}
		defs.validate(problems);
		errors.addAll(problems);
	}

	/// @brief 字下げした #fmvoice の続きの行 (項目=値 から始まる) か
	[[nodiscard]] static bool isFmVoiceContinuation(const Line& line)
	{
		return line.indent > 0 && song_directives::startsWithFmVoiceKey(line.text);
	}

	/// @brief 連結した #fmvoice の本文の中で、物理行の 1 行ぶんが始まる位置
	struct JoinedSegment
	{
		int offset = 0;  ///< 連結した本文の中の、この行の先頭の添字
		int line = 0;
		int indent = 0;
	};

	/// @brief #fmvoice の行と、続く字下げした続きの行を、空白 1 つでつないだ本文にする
	/// @details 続きの行は consumed にする。注釈 (;) は行ごとに切る。
	[[nodiscard]] static std::string joinFmVoiceLines(const std::vector<Line>& lines, std::vector<bool>& consumed, std::size_t first,
		SongDefinitions& defs, ErrorList& errors, std::vector<JoinedSegment>& segments)
	{
		std::string joined = substituteDirective(lines[first], defs, errors);
		joined.resize(codeLength(joined));
		for (std::size_t next = first + 1; next < lines.size() && !consumed[next] && isFmVoiceContinuation(lines[next]); ++next)
		{
			consumed[next] = true;
			std::string part = substituteDirective(lines[next], defs, errors);
			part.resize(codeLength(part));
			segments.push_back({static_cast<int>(joined.size()) + 1, lines[next].number, lines[next].indent});
			joined += ' ' + part;
		}
		return joined;
	}

	/// @brief 連結した本文の位置で出た問題を、物理行の行と列に直す
	static void remapJoinedProblems(std::vector<SongProblem>& problems, const Line& first, const std::vector<JoinedSegment>& segments)
	{
		for (SongProblem& problem : problems)
		{
			if (problem.line != first.number || problem.column <= 0)
			{
				continue;
			}
			const int at = problem.column - 1 - first.indent;
			for (auto it = segments.rbegin(); it != segments.rend(); ++it)
			{
				if (at >= it->offset)
				{
					problem.line = it->line;
					problem.column = it->indent + (at - it->offset) + 1;
					break;
				}
			}
		}
	}

	/// @brief #fmvoice と #tuning の行を全部読んで、読んだ行の consumed を true にする
	static void readSongDirectives(const std::vector<Line>& lines, std::vector<bool>& consumed, SongTextResult& result,
		ErrorList& errors, std::string_view songDirectory)
	{
		int tuningLine = 0;
		for (std::size_t i = 0; i < lines.size(); ++i)
		{
			const Line& line = lines[i];
			if (consumed[i] || line.text.size() < 2 || line.text[0] != '#' || !std::isalpha(static_cast<unsigned char>(line.text[1])))
			{
				continue;
			}
			const std::string head = chip_catalog::lower(chip_catalog::splitWords(line.text)[0]);
			if (head != "#fmvoice" && head != "#tuning" && head != "#variant")
			{
				continue;
			}
			consumed[i] = true;
			std::vector<JoinedSegment> segments;
			const std::string text = (head == "#fmvoice")
				? joinFmVoiceLines(lines, consumed, i, result.definitions, errors, segments)
				: substituteDirective(line, result.definitions, errors);
			const std::vector<DirectiveWord> words = song_directives::splitWords(text.substr(0, codeLength(text)), line.indent);
			std::vector<SongProblem> problems;
			if (head == "#fmvoice")
			{
				song_directives::parseFmVoice(words, line.number, result.fmVoices, problems);
				remapJoinedProblems(problems, line, segments);
			}
			else if (head == "#variant")
			{
				song_directives::parseVariant(words, line.number, result.variant, problems);
			}
			else if (tuningLine != 0)
			{
				problems.push_back({line.number, line.indent + 1, "#tuning は " + std::to_string(tuningLine) + " 行目にもあります (曲に 1 つだけ書きます)"});
			}
			else
			{
				tuningLine = line.number;
				result.tuning = song_directives::parseTuning(words, line.number, problems, songDirectory);
				if (!problems.empty())
				{
					result.tuning = nullptr;
				}
			}
			errors.addAll(problems);
		}
	}

	[[nodiscard]] static bool isPartLine(const std::string& line)
	{
		if (line.size() < 2 || line[0] != '#' || !std::isalpha(static_cast<unsigned char>(line[1])))
		{
			return false;
		}
		return chip_catalog::lower(chip_catalog::splitWords(line)[0]) == "#part";
	}

	/// @brief `#part 名前 [weight=N] [next=a,b]` を読んで部品を足し、その番号を返す
	static int readPartLine(const std::string& directive, const Line& line, VariantSpec& variant, ErrorList& errors)
	{
		const std::vector<DirectiveWord> words = song_directives::splitWords(directive.substr(0, codeLength(directive)), line.indent);
		variant.defined = true;
		VariantPart part;
		part.line = line.number;
		part.column = words.empty() ? line.indent + 1 : words[0].column;
		bool named = false;
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const song_directives::KeyValue kv = song_directives::splitKeyValue(words[i]);
			if (kv.key.empty())
			{
				if (i == 1)
				{
					part.name = kv.value;
					named = true;
				}
				else
				{
					errors.add(line.number, kv.column, "'" + kv.value + "' は 項目=値 の形ではありません");
				}
			}
			else if (kv.key == "name")
			{
				part.name = kv.value;
				named = true;
			}
			else if (kv.key == "weight")
			{
				std::vector<SongProblem> problems;
				song_directives::readRanged(kv, 0, 100000, part.weight, problems, line.number);
				errors.addAll(problems);
			}
			else if (kv.key == "next")
			{
				std::size_t begin = 0;
				while (begin <= kv.value.size())
				{
					const std::size_t comma = std::min(kv.value.find(',', begin), kv.value.size());
					const std::string item = kv.value.substr(begin, comma - begin);
					if (!item.empty())
					{
						part.next.push_back(item);
					}
					begin = comma + 1;
				}
				part.nextColumn = kv.valueColumn;
			}
			else
			{
				errors.add(line.number, kv.column, "#part の知らない項目 '" + kv.key + "' です (weight next)");
			}
		}
		if (!named || part.name.empty())
		{
			errors.add(line.number, part.column, "#part には名前が要ります (#part intro)");
			part.name = "part" + std::to_string(variant.parts.size() + 1);
		}
		else
		{
			const bool identifier = std::all_of(part.name.begin(), part.name.end(), [](char c)
				{
					return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
				});
			if (!identifier || part.name == "*")
			{
				errors.add(line.number, part.column, "部品の名前 '" + part.name + "' は、英数字と _ で書きます");
			}
			if (variant.indexOf(part.name) >= 0)
			{
				errors.add(line.number, part.column, "部品 '" + part.name + "' は "
					+ std::to_string(variant.parts[static_cast<std::size_t>(variant.indexOf(part.name))].line) + " 行目ですでに定義されています");
			}
		}
		variant.parts.push_back(std::move(part));
		return static_cast<int>(variant.parts.size()) - 1;
	}

	/// @brief #part の中の `#track 名前 ...`。同じ名前のトラックは、部品をまたいで 1 本のトラックになる
	/// @details 最初の宣言が項目を決める。あとの宣言は名前だけでもよく、項目を書くなら最初と同じにする。
	[[nodiscard]] static ChipTrackDecl* readPartTrack(const std::string& directive, const Line& line, int part, SongTextResult& result,
		ErrorList& errors)
	{
		const std::vector<std::string> words = chip_catalog::splitWords(directive);
		ChipTrackDecl fresh;
		fresh.line = line.number;
		const bool named = words.size() >= 2 && words[1].find('=') == std::string::npos;
		if (!named)
		{
			errors.add(line.number, line.indent + 1, "#part の中の #track には名前が要ります (#track lead chip=synth ...)");
		}
		fresh.name = named ? words[1] : "track" + std::to_string(result.tracks.size() + 1);
		readTrackLine(words, directive, line.indent, fresh, errors, result.fmVoices);
		std::vector<std::string> attributes;
		for (std::size_t i = named ? 2 : 1; i < words.size(); ++i)
		{
			attributes.push_back(chip_catalog::lower(words[i]));
		}
		std::sort(attributes.begin(), attributes.end());
		for (const std::string& a : attributes)
		{
			fresh.attributes += a + ' ';
		}
		fresh.part = part;

		const ChipTrackDecl* first = nullptr;
		for (const ChipTrackDecl& t : result.tracks)
		{
			if (t.part >= 0 && t.name == fresh.name)
			{
				first = &t;
				break;
			}
		}
		if (first != nullptr)
		{
			for (const ChipTrackDecl& t : result.tracks)
			{
				if (t.part == part && t.name == fresh.name)
				{
					errors.add(line.number, line.indent + 1, "トラック '" + fresh.name + "' は、同じ部品の中に 2 回書けません");
					break;
				}
			}
			if (!attributes.empty() && fresh.attributes != first->attributes)
			{
				errors.add(line.number, line.indent + 1, "トラック '" + fresh.name + "' の項目が、最初の宣言 ("
					+ std::to_string(first->line) + " 行目) と違います (2 つ目以降の部品では #track " + fresh.name + " だけで済みます)");
			}
			ChipTrackDecl copy = *first;
			copy.line = line.number;
			copy.mml.clear();
			copy.origins.clear();
			copy.part = part;
			result.tracks.push_back(std::move(copy));
			return &result.tracks.back();
		}
		result.tracks.push_back(std::move(fresh));
		return &result.tracks.back();
	}

	/// @brief #variant と #part と、部品の外のトラックの食い違いを調べる
	static void checkVariant(SongTextResult& result, ErrorList& errors)
	{
		VariantSpec& variant = result.variant;
		if (!variant.defined)
		{
			return;
		}
		if (variant.line == 0)
		{
			errors.add(variant.parts.empty() ? 1 : variant.parts.front().line, variant.parts.empty() ? 1 : variant.parts.front().column,
				"#part があるときは、部品の選び方を決める #variant の行が要ります (#variant seed=1 count=8)");
			variant.line = 1;
		}
		if (variant.parts.empty())
		{
			errors.add(variant.line, "#variant があるのに、#part がありません");
			return;
		}
		for (const ChipTrackDecl& track : result.tracks)
		{
			if (track.part < 0)
			{
				errors.add(track.line, 1, "#part があるときは、トラックは #part の中に書きます");
			}
		}
		const auto known = [&](const std::string& name)
		{
			return variant.indexOf(name) >= 0;
		};
		if (!variant.first.empty() && !known(variant.first))
		{
			errors.add(variant.line, variant.firstColumn, "first の部品 '" + variant.first + "' が #part にありません");
		}
		if (!variant.last.empty() && !known(variant.last))
		{
			errors.add(variant.line, variant.lastColumn, "last の部品 '" + variant.last + "' が #part にありません");
		}
		for (const VariantPart& part : variant.parts)
		{
			for (const std::string& next : part.next)
			{
				if (next != "*" && !known(next))
				{
					errors.add(part.line, part.nextColumn, "部品 '" + part.name + "' の next にある '" + next + "' が #part にありません");
				}
			}
		}
	}

	/// @brief FM のトラックの種類を FM 音色の系列に直す。FM でなければ false
	[[nodiscard]] static bool fmFamilyOf(ChipKind kind, FmFamily& family, int& variant) noexcept
	{
		variant = 0;
		switch (kind)
		{
		case ChipKind::OpnaFm: family = FmFamily::Opn; return true;
		case ChipKind::Opm: family = FmFamily::Opm; return true;
		case ChipKind::Opl: family = FmFamily::Opl; variant = 0; return true;
		case ChipKind::Opl2: family = FmFamily::Opl; variant = 1; return true;
		case ChipKind::Opl3: family = FmFamily::Opl; variant = 2; return true;
		default: return false;
		}
	}

	/// @brief MML の @名前 を、#fmvoice で定義した音色の @@番号 に直す (番号はチップの系列の中の定義の順)
	/// @details 定義の無い名前と、@FM0 の記法 (名前が fm で始まる) と、; から行末の注釈は触らない。定義があるのにそのトラックのチップ用でなければエラー。
	static void resolveVoiceNames(ChipTrackDecl& track, const FmVoiceTable& table, ErrorList& errors)
	{
		FmFamily family = FmFamily::Opn;
		int variant = 0;
		const bool fm = fmFamilyOf(track.kind, family, variant);
		if (table.empty())
		{
			return; // 定義が無い曲は、@ の書き方を従来のまま読む
		}
		const std::string& src = track.mml;
		std::string out;
		std::vector<SourceOrigin> origins;
		out.reserve(src.size());
		bool changed = false;
		const auto copy = [&](std::size_t at)
		{
			out += src[at];
			origins.push_back(at < track.origins.size() ? track.origins[at] : SourceOrigin{});
		};
		std::size_t i = 0;
		while (i < src.size())
		{
			if (src[i] == ';')
			{
				while (i < src.size() && src[i] != '\n')
				{
					copy(i++);
				}
				continue;
			}
			if (src[i] != '@' || i + 1 >= src.size() || std::isalpha(static_cast<unsigned char>(src[i + 1])) == 0)
			{
				copy(i++);
				continue;
			}
			std::size_t end = i + 1;
			while (end < src.size() && (std::isalnum(static_cast<unsigned char>(src[end])) != 0 || src[end] == '_'))
			{
				++end;
			}
			const std::string name = src.substr(i + 1, end - i - 1);
			if (chip_catalog::lower(name).compare(0, 2, "fm") == 0 || !table.hasName(name))
			{
				copy(i++);   // @FM0 の記法と、定義の無い名前は、書いたまま (SongLint が定義の無い名前を警告する)
				continue;
			}
			const int slot = fm ? table.slotOf(name, family, variant) : -1;
			const SourceOrigin at = i < track.origins.size() ? track.origins[i] : SourceOrigin{};
			if (slot < 0)
			{
				const int line = at.line > 0 ? at.line : track.line;
				errors.add(line, at.column, "FM 音色 '" + name + "' は、このトラックのチップ用には定義されていません (#fmvoice の chip= を確かめます)");
				while (i < end)
				{
					copy(i++);
				}
				continue;
			}
			const std::string replacement = "@@" + std::to_string(slot);
			for (const char r : replacement)
			{
				out += r;
				origins.push_back(at);
			}
			changed = true;
			i = end;
		}
		if (changed)
		{
			track.mml = std::move(out);
			track.origins = std::move(origins);
		}
	}

	/// @brief 名前を読む。読めなければ problems に積んで空文字を返す
	[[nodiscard]] static std::string readDefinitionName(const Line& line, std::size_t& at, const char* what,
		std::vector<SongProblem>& problems)
	{
		at = skipSpaces(line.text, at);
		const std::size_t begin = at;
		while (at < line.text.size() && (std::isalnum(static_cast<unsigned char>(line.text[at])) != 0 || line.text[at] == '_'))
		{
			++at;
		}
		const std::string name = line.text.substr(begin, at - begin);
		if (!SongDefinitions::isName(name))
		{
			problems.push_back({line.number, line.indent + static_cast<int>(begin) + 1,
				std::string(what) + "の名前は、英字か _ で始まり英数字と _ が続く形です"});
			return {};
		}
		return name;
	}

	/// @brief #let 名前 = 整数
	static void readLet(const Line& line, SongDefinitions& defs, std::vector<SongProblem>& problems)
	{
		std::size_t at = 4;
		const std::string name = readDefinitionName(line, at, "変数", problems);
		if (name.empty())
		{
			return;
		}
		at = skipSpaces(line.text, at);
		if (at >= line.text.size() || line.text[at] != '=')
		{
			problems.push_back({line.number, line.indent + static_cast<int>(at) + 1, "#let " + name + " のあとに = と整数が要ります"});
			return;
		}
		at = skipSpaces(line.text, at + 1);
		const std::size_t valueBegin = at;
		std::size_t valueEnd = codeLength(line.text);
		while (valueEnd > valueBegin && (line.text[valueEnd - 1] == ' ' || line.text[valueEnd - 1] == '\t'))
		{
			--valueEnd;
		}
		const std::string valueText = line.text.substr(valueBegin, valueEnd - valueBegin);
		char* end = nullptr;
		const long value = std::strtol(valueText.c_str(), &end, 10);
		if (valueText.empty() || *end != '\0' || value < -100000 || value > 100000)
		{
			problems.push_back({line.number, line.indent + static_cast<int>(valueBegin) + 1,
				"変数 " + name + " の値 '" + valueText + "' は整数 (-100000〜100000) で書きます"});
			return;
		}
		VariableDef def;
		def.name = name;
		def.value = static_cast<int>(value);
		def.at = {line.number, line.indent + 1};
		defs.addVariable(std::move(def), problems);
	}

	/// @brief #macro 名前(a, b) の ( ) の中の引数の名前を読む
	/// @param at ( の位置。読めたら ) の次の位置になる
	[[nodiscard]] static bool readParams(const Line& line, std::size_t& at, MacroDef& def, std::vector<SongProblem>& problems)
	{
		const std::size_t close = line.text.find(')', at);
		if (close == std::string::npos)
		{
			problems.push_back({line.number, line.indent + static_cast<int>(at) + 1,
				"#macro " + def.name + " の引数の ( に対応する ) がありません"});
			return false;
		}
		bool ok = true;
		std::size_t begin = at + 1;
		while (true)
		{
			const std::size_t comma = std::min(line.text.find(',', begin), close);
			std::size_t from = skipSpaces(line.text, begin);
			std::size_t to = comma;
			while (to > from && (line.text[to - 1] == ' ' || line.text[to - 1] == '	'))
			{
				--to;
			}
			const std::string param = line.text.substr(from, to - from);
			const int column = line.indent + static_cast<int>(std::min(from, comma)) + 1;
			if (!SongDefinitions::isName(param))
			{
				problems.push_back({line.number, column, "マクロ '" + def.name + "' の引数の名前は、英字か _ で始まり英数字と _ が続く形です"});
				ok = false;
			}
			else if (std::find(def.params.begin(), def.params.end(), param) != def.params.end())
			{
				problems.push_back({line.number, column, "マクロ '" + def.name + "' の引数 '" + param + "' が 2 回書かれています"});
				ok = false;
			}
			else
			{
				def.params.push_back(param);
			}
			if (comma >= close)
			{
				break;
			}
			begin = comma + 1;
		}
		if (def.params.size() > MAX_MACRO_PARAMS)
		{
			problems.push_back({line.number, line.indent + static_cast<int>(at) + 1,
				"マクロ '" + def.name + "' の引数は " + std::to_string(MAX_MACRO_PARAMS) + " 個までです"});
			ok = false;
		}
		at = close + 1;
		return ok;
	}

	/// @brief #macro 名前 = MML、または #macro 名前 から #endmacro までの行
	/// @return 読んだ最後の行の添字
	static std::size_t readMacro(const std::vector<Line>& lines, std::size_t first, std::vector<bool>& consumed,
		SongDefinitions& defs, std::vector<SongProblem>& problems)
	{
		const Line& line = lines[first];
		std::size_t at = 6;
		const std::string name = readDefinitionName(line, at, "マクロ", problems);
		if (name.empty())
		{
			return first;
		}
		MacroDef def;
		def.name = name;
		def.at = {line.number, line.indent + 1};
		if (at < line.text.size() && line.text[at] == '(' && !readParams(line, at, def, problems))
		{
			return first;
		}
		at = skipSpaces(line.text, at);
		std::size_t last = first;
		if (at < line.text.size() && line.text[at] == '=')
		{
			appendBody(def, line, at + 1, codeLength(line.text));
		}
		else if (at >= line.text.size() || line.text[at] == ';')
		{
			bool terminated = false;
			last = readMacroBlock(lines, first, consumed, def, problems, terminated);
			if (!terminated)
			{
				return last;
			}
		}
		else
		{
			problems.push_back({line.number, line.indent + static_cast<int>(at) + 1,
				"#macro " + name + " のあとは = と MML、または行末 (#endmacro までが本体) です"});
			return first;
		}
		if (def.body.empty())
		{
			problems.push_back({line.number, line.indent + 1, "マクロ '" + name + "' の本体が空です"});
			return last;
		}
		defs.addMacro(std::move(def), problems);
		return last;
	}

	/// @brief 行の [from, to) を本体に足す (前の行があれば空白 1 つでつなぐ)
	static void appendBody(MacroDef& def, const Line& line, std::size_t from, std::size_t to)
	{
		from = skipSpaces(line.text, from);
		while (to > from && (line.text[to - 1] == ' ' || line.text[to - 1] == '\t'))
		{
			--to;
		}
		if (from >= to)
		{
			return;
		}
		if (!def.body.empty())
		{
			def.body += ' ';
			def.bodyPos.push_back(def.bodyPos.back());
		}
		for (std::size_t i = from; i < to; ++i)
		{
			def.body += line.text[i];
			def.bodyPos.push_back({line.number, line.indent + static_cast<int>(i) + 1});
		}
	}

	/// @brief 複数行のマクロの本体 (#endmacro まで)
	/// @return 読んだ最後の行の添字
	static std::size_t readMacroBlock(const std::vector<Line>& lines, std::size_t first, std::vector<bool>& consumed,
		MacroDef& def, std::vector<SongProblem>& problems, bool& terminated)
	{
		std::size_t last = first;
		for (std::size_t j = first + 1; j < lines.size(); ++j)
		{
			const Line& body = lines[j];
			const bool directive = body.text.size() >= 2 && body.text[0] == '#'
				&& std::isalpha(static_cast<unsigned char>(body.text[1])) != 0;
			if (directive && chip_catalog::lower(chip_catalog::splitWords(body.text)[0]) == "#endmacro")
			{
				consumed[j] = true;
				terminated = true;
				return j;
			}
			if (directive)
			{
				break;
			}
			consumed[j] = true;
			last = j;
			appendBody(def, body, 0, codeLength(body.text));
		}
		problems.push_back({lines[first].number, lines[first].indent + 1,
			"マクロ '" + def.name + "' の #endmacro がありません (本体の途中に # の行は書けません)"});
		return last;
	}

	[[nodiscard]] static bool isTrackLine(const std::string& line)
	{
		if (line.size() < 2 || line[0] != '#' || !std::isalpha(static_cast<unsigned char>(line[1])))
		{
			return false;
		}
		const std::vector<std::string> words = chip_catalog::splitWords(line);
		return chip_catalog::lower(words[0]) == "#track";
	}

	[[nodiscard]] static int drumIndex(const std::string& lowered)
	{
		if (lowered == "kick") return 0;
		if (lowered == "snare") return 1;
		if (lowered == "hat" || lowered == "closedhat" || lowered == "hihat") return 2;
		if (lowered == "tom") return 3;
		if (lowered == "cymbal" || lowered == "crash") return 4;
		if (lowered == "rim") return 5;
		if (lowered == "clap") return 6;
		if (lowered == "openhat") return 7;
		if (lowered == "kit") return -1;
		return -2;
	}

	/// @brief #track の行を読んで track に入れる
	static void readTrackLine(const std::vector<std::string>& words, const std::string& lineText, int indent,
		ChipTrackDecl& track, ErrorList& errors, const FmVoiceTable& fmVoices)
	{
		using namespace chip_catalog;
		std::string channelText;
		std::string voiceText;
		std::string drumText;
		std::string partText;
		bool rhythmFlag = false;
		std::size_t cursor = 0;
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const std::size_t found = lineText.find(words[i], cursor);
			const std::size_t wordAt = (found == std::string::npos) ? cursor : found;
			cursor = wordAt + words[i].size();
			const int column = indent + static_cast<int>(wordAt) + 1;
			const std::size_t eq = words[i].find('=');
			if (eq == std::string::npos)
			{
				const std::string flag = lower(words[i]);
				if (flag == "rhythm")
				{
					rhythmFlag = true;
				}
				else if (flag == "noswing")
				{
					track.swing = false;
				}
				else if (i == 1)
				{
					track.name = words[i];
				}
				else
				{
					errors.add(track.line, "'" + words[i] + "' は key=value の形ではありません (名前は #track の直後の 1 語だけです)");
				}
				continue;
			}
			if (eq == 0 || eq + 1 == words[i].size())
			{
				errors.add(track.line, "'" + words[i] + "' は key=value の形ではありません");
				continue;
			}
			const std::string key = lower(words[i].substr(0, eq));
			const std::string value = words[i].substr(eq + 1);
			if (key == "chip")
			{
				if (const auto kind = kindFromName(value))
				{
					track.kind = *kind;
				}
				else
				{
					errors.add(track.line, "チップ '" + value + "' は使えません (opna、opm、opl、opl2、opl3、sn76489、ay8910、nes、gb、scc、sid、sid8580、synth、drums、sampler)");
				}
			}
			else if (key == "voice")
			{
				voiceText = value;
			}
			else if (key == "ch")
			{
				channelText = value;
			}
			else if (key == "pan")
			{
				const std::string v = lower(value);
				if (v == "left" || v == "0") track.pan = 0;
				else if (v == "center" || v == "1") track.pan = 1;
				else if (v == "right" || v == "2") track.pan = 2;
				else errors.add(track.line, "pan は left、center、right のどれかです");
			}
			else if (key == "vol")
			{
				const auto v = toInt(value);
				if (v && *v <= 15)
				{
					track.volume = *v;
				}
				else
				{
					errors.add(track.line, "vol は 0〜15 です");
				}
			}
			else if (key == "group")
			{
				track.group = value;
			}
			else if (key == "drum")
			{
				drumText = value;
			}
			else if (key == "percussion")
			{
				track.percussion = (lower(value) == "on");
			}
			else if (key == "part")
			{
				partText = lower(value);
			}
			else if (key == "mods")
			{
				const std::string v = lower(value);
				if (v == "on") track.mods = true;
				else if (v != "off") errors.add(track.line, "mods は on か off です");
			}
			else if (key == "sfz")
			{
				track.sfz = value;
				track.sfzColumn = column;
			}
			else if (key == "tuning")
			{
				const std::string v = lower(value);
				if (v == "off") track.tuned = false;
				else if (v == "on") track.tuned = true;
				else errors.add(track.line, column, "tuning は on か off です (曲の #tuning をこのトラックに使うか)");
			}
			else if (key == "dcblock")
			{
				char* end = nullptr;
				const double hz = std::strtod(value.c_str(), &end);
				if (end == value.c_str() || *end != '\0' || !(hz >= 0.5 && hz <= 50.0))
				{
					errors.add(track.line, column, "dcblock は Hz で 0.5〜50 です (例: dcblock=4)");
				}
				else
				{
					track.dcBlockHz = hz;
				}
			}
			else if (key == "send")
			{
				readSends(value, track, column, errors);
			}
			else if (key == "double")
			{
				track.doubleColumn = column;
				const HumanizeParse parsed = parseTrackDouble(value, track.doubling);
				for (const std::string& message : parsed.messages)
				{
					errors.add(track.line, column, message);
				}
			}
			else if (key == "humanize")
			{
				track.humanizeColumn = column;
				const HumanizeParse parsed = parseTrackHumanize(value, track.humanize);
				for (const std::string& message : parsed.messages)
				{
					errors.add(track.line, column, message);
				}
			}
			else
			{
				errors.add(track.line, "知らない項目 '" + key + "' です");
			}
		}

		resolveOpnaPart(track, partText, rhythmFlag, errors);
		if (!drumText.empty())
		{
			resolveDrum(track, drumText, errors);
		}
		if (!voiceText.empty())
		{
			FmFamily family = FmFamily::Opn;
			int variant = 0;
			int customSlot = -1;
			if (fmFamilyOf(track.kind, family, variant) && !toInt(voiceText))
			{
				customSlot = fmVoices.slotOf(voiceText, family, variant);
			}
			if (customSlot >= 0)
			{
				track.voice = FM_CUSTOM_VOICE_BASE + customSlot;
				track.voiceGiven = true;
			}
			else if (const auto voice = voiceFromName(track.kind, voiceText))
			{
				track.voice = *voice;
				track.voiceGiven = true;
			}
			else
			{
				errors.add(track.line, "音色 '" + voiceText + "' はこのチップにありません");
			}
		}
		if (!channelText.empty())
		{
			if (const auto channel = channelFromName(track.kind, channelText))
			{
				track.channel = *channel;
			}
			else
			{
				errors.add(track.line, "チャンネル '" + channelText + "' を読めません");
			}
		}
		checkGameBoyVoice(track, errors);
		const bool melodicModern = (track.kind == ChipKind::Synth || track.kind == ChipKind::Sampler) && !track.rhythm && !track.percussion;
		if (track.doubling.enabled && !melodicModern)
		{
			errors.add(track.line, track.doubleColumn,
				"double= は chip=synth と chip=sampler の旋律のトラックだけに書けます (ドラムは種類ごとにチャンネルが 1 つで、"
				"複製のデチューンと定位が元のトラックにも掛かるため。リズム文法、パーカッション、チップ音源も同じ)");
		}
		if (!track.sfz.empty())
		{
			if (track.kind != ChipKind::Sampler)
			{
				errors.add(track.line, track.sfzColumn, "sfz= は chip=sampler のトラックだけに書けます");
			}
			else if (track.rhythm)
			{
				errors.add(track.line, track.sfzColumn, "sfz= は rhythm のトラックには付けられません (リズム文法の B S H F Y I は、SF2 のパーカッションの鍵に決まっているため)");
			}
			else if (track.voiceGiven)
			{
				errors.add(track.line, track.sfzColumn, "sfz= と voice= は同時に書けません (SFZ は 1 つの楽器なので、GM のプログラムを選べません)");
			}
		}
		if (track.dcBlockHz > 0.0 && track.kind != ChipKind::Nes)
		{
			errors.add(track.line, "dcblock= は chip=nes のトラックだけに書けます");
		}
		if (track.mods && track.kind != ChipKind::Sampler)
		{
			errors.add(track.line, "mods=on は chip=sampler のトラックだけに書けます");
		}
		else if (track.mods && track.rhythm)
		{
			errors.add(track.line, "mods=on は rhythm のトラックには付けられません (リズム文法のトラックには Xmods を書けないため)");
		}
	}

	/// @brief Game Boy は音色の番号の意味がチャンネルで違う (矩形波は 0〜3、波形は 0〜5、ノイズは 0〜1)。ch= を書いたときは範囲を確かめる
	static void checkGameBoyVoice(const ChipTrackDecl& track, ErrorList& errors)
	{
		if (track.kind != ChipKind::GameBoy || !track.voiceGiven || track.channel < 0)
		{
			return;
		}
		const int last = track.channel == GbApuDriver::WAVE ? 5 : track.channel == GbApuDriver::NOISE ? 1 : 3;
		if (track.voice > last)
		{
			errors.add(track.line, "音色 " + std::to_string(track.voice) + " はこのチャンネルにありません (0〜" + std::to_string(last) + ")");
		}
	}

	/// @brief part= と rhythm の語を、OPNA の FM、SSG、リズムの区別とリズム文法の指定に直す
	static void resolveOpnaPart(ChipTrackDecl& track, const std::string& part, bool rhythmFlag,
		ErrorList& errors)
	{
		if (!part.empty())
		{
			if (track.kind != ChipKind::OpnaFm)
			{
				errors.add(track.line, "part= は chip=opna だけに付けます");
			}
			else if (part == "ssg")
			{
				track.kind = ChipKind::OpnaSsg;
			}
			else if (part == "rhythm")
			{
				track.kind = ChipKind::OpnaRhythm;
			}
			else if (part != "fm")
			{
				errors.add(track.line, "part は fm、ssg、rhythm のどれかです");
			}
		}
		if (rhythmFlag)
		{
			if (track.kind == ChipKind::OpnaFm)
			{
				track.kind = ChipKind::OpnaRhythm;
			}
			else if (track.kind != ChipKind::Drums && track.kind != ChipKind::Sampler && track.kind != ChipKind::OpnaRhythm)
			{
				errors.add(track.line, "rhythm はこのチップには付けられません (opna、drums、sampler)");
			}
		}
		track.rhythm = rhythmFlag || track.kind == ChipKind::OpnaRhythm;
	}

	static void resolveDrum(ChipTrackDecl& track, const std::string& text, ErrorList& errors)
	{
		const int d = drumIndex(chip_catalog::lower(text));
		if (d == -2)
		{
			errors.add(track.line, "ドラムの種類 '" + text + "' を知りません (kick snare hat tom cymbal rim clap openhat kit)");
		}
		else if (track.kind == ChipKind::Sampler)
		{
			track.percussion = true; // サンプラーのパーカッションは、鍵がドラムの種類
		}
		else
		{
			track.drum = d;
		}
	}
};

} // namespace mitiru_mml
