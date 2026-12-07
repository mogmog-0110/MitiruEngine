#pragma once
/// @file MmlParser.hpp
/// @brief MML文字列パーサー
/// @details MML文字列を解析してコマンド列に変換する。
///
/// @code
/// auto cmds = mitiru_mml::MmlParser::parse("T120 O4 L8 CDEFGAB>C");
/// @endcode

#include <mitiru_mml/MmlExtensions.hpp>
#include <mitiru_mml/MmlTypes.hpp>
#include <cctype>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <set>
#include <string>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace mitiru_mml
{

/// @brief パーサーが読み捨てた X コマンドの報告
struct MmlParseProblem
{
	int offset = 0;        ///< コマンドの先頭 (X の位置)。MML 文字列の先頭から数えたバイト数
	std::string message;
};

/// @brief MML文字列パーサー
class MmlParser
{
public:
	/// @brief MML文字列をパースしてコマンド列を返す
	/// @param mml MML文字列
	/// @param problems 渡すと、読み捨てた X コマンドの理由をここに集め、stderr へは出さない
	/// @return コマンド列
	[[nodiscard]] static CommandList parse(std::string_view mml, std::vector<MmlParseProblem>* problems = nullptr)
	{
		CommandList result;
		std::size_t pos = 0;
		// 非標準長を 1 値あたり一度だけ警告するための済リスト。
		std::set<int> badLens;
		std::size_t stamped = 0;
		std::size_t lastStart = 0;

		while (pos < mml.size())
		{
			stampOffsets(result, stamped, lastStart);
			lastStart = pos;
			const char c = mml[pos];

			// 空白をスキップ
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
			{
				++pos;
				continue;
			}

			// コメント: ; から行末まで
			if (c == ';')
			{
				while (pos < mml.size() && mml[pos] != '\n') ++pos;
				continue;
			}

			// テンポ
			if (c == 'T' || c == 't')
			{
				++pos;
				result.push_back(readTempo(mml, pos));
				continue;
			}

			// オクターブ
			if (c == 'O' || c == 'o')
			{
				++pos;
				const int val = readNumber(mml, pos, 4);
				result.push_back({CommandType::Octave, val, 0, false, false});
				continue;
			}

			// オクターブ上下
			if (c == '>')
			{
				++pos;
				result.push_back({CommandType::OctaveUp, 0, 0, false, false});
				continue;
			}
			if (c == '<')
			{
				++pos;
				result.push_back({CommandType::OctaveDown, 0, 0, false, false});
				continue;
			}

			// デフォルト音長
			if (c == 'L' || c == 'l')
			{
				++pos;
				const int raw = readNumber(mml, pos, 4);
				MmlCommand cmd;
				cmd.type = CommandType::Length;
				cmd.value = validateNoteLen(raw, 4, badLens);
				cmd.badLength = isValidNoteLen(raw) ? 0 : raw;
				readDots(mml, pos, cmd);
				result.push_back(cmd);
				continue;
			}

			// 音量（V=トラック音量）
			if (c == 'V')
			{
				++pos;
				const int val = readNumber(mml, pos, 12);
				result.push_back({CommandType::Volume, val, 0, false, false});
				continue;
			}

			// ノート毎ベロシティ（v小文字）
			if (c == 'v')
			{
				++pos;
				const int val = readNumber(mml, pos, 12);
				MmlCommand cmd;
				cmd.type = CommandType::Velocity;
				cmd.value = val;
				result.push_back(cmd);
				continue;
			}

			// 波形 / FM合成プリセット
			if (c == '@')
			{
				++pos;
				// @@n: #fmvoice で定義した FM 音色 (@名前 を読み取りの前半がこの形に直す)
				if (pos < mml.size() && mml[pos] == '@')
				{
					++pos;
					MmlCommand cmd;
					cmd.type = CommandType::FmVoiceSlot;
					cmd.value = readNumber(mml, pos, 0);
					result.push_back(cmd);
					continue;
				}
				// @FM0 ~ @FM3: FM合成プリセット
				if (pos + 1 < mml.size()
					&& (mml[pos] == 'F' || mml[pos] == 'f')
					&& (mml[pos + 1] == 'M' || mml[pos + 1] == 'm'))
				{
					pos += 2;
					const int preset = readNumber(mml, pos, 0);
					MmlCommand cmd;
					cmd.type = CommandType::FmWave;
					cmd.value = preset;
					result.push_back(cmd);
				}
				else
				{
					const int val = readNumber(mml, pos, 0);
					result.push_back({CommandType::Waveform, val, 0, false, false});
				}
				continue;
			}

			// クオンタイズ
			if (c == 'Q' || c == 'q')
			{
				++pos;
				const int val = readNumber(mml, pos, 8);
				result.push_back({CommandType::Quantize, val, 0, false, false});
				continue;
			}

			// タイ
			if (c == '&')
			{
				++pos;
				if (!result.empty())
				{
					result.back().tied = true;
				}
				continue;
			}

			// スラー（レガート）: ~ はkey-offスキップを明示
			if (c == '~')
			{
				++pos;
				if (!result.empty())
				{
					result.back().tied = true;
					result.back().slur = true;
				}
				continue;
			}

			// デューティ比: W12, W25, W50, W75
			if (c == 'W' || c == 'w')
			{
				// 次の文字が数字ならデューティ比コマンド
				if (pos + 1 < mml.size()
					&& std::isdigit(static_cast<unsigned char>(mml[pos + 1])))
				{
					++pos;
					const int val = readNumber(mml, pos, 50);
					MmlCommand cmd;
					cmd.type = CommandType::Duty;
					cmd.value = val;
					result.push_back(cmd);
					continue;
				}
				// それ以外は不明文字としてスキップ
				++pos;
				continue;
			}

			// ADSRエンベロープ: EA10, ED20, ES70, ER30
			// 注意: 'E'は音符名でもあるため、EA/ED/ES/ERの2文字を先読みする
			if ((c == 'E' || c == 'e')
				&& pos + 1 < mml.size()
				&& isAdsrSuffix(mml[pos + 1]))
			{
				++pos;
				const char sub = mml[pos];
				++pos;
				const int val = readNumber(mml, pos, 0);
				MmlCommand cmd;
				cmd.type = CommandType::Adsr;
				// value: 0=A, 1=D, 2=S, 3=R
				switch (sub)
				{
				case 'A': case 'a': cmd.value = 0; break;
				case 'D': case 'd': cmd.value = 1; break;
				case 'S': case 's': cmd.value = 2; break;
				case 'R': case 'r': cmd.value = 3; break;
				default: cmd.value = 0; break;
				}
				cmd.extra = val;
				result.push_back(cmd);
				continue;
			}

			// デチューン: H10, H-5
			if (c == 'H' || c == 'h')
			{
				++pos;
				const bool negative = (pos < mml.size() && mml[pos] == '-');
				if (negative) ++pos;
				const int val = readNumber(mml, pos, 0);
				MmlCommand cmd;
				cmd.type = CommandType::Detune;
				cmd.value = negative ? -val : val;
				result.push_back(cmd);
				continue;
			}

			// ビブラート: M5,30 or M5,30,100 (speed Hz, depth cents, delay ms)
			if (c == 'M' || c == 'm')
			{
				MmlCommand meter;
				if (readMeter(mml, pos, meter))
				{
					result.push_back(meter);
					continue;
				}
				++pos;
				const int speed = readNumber(mml, pos, 0);
				int depth = 0;
				int delay = 0;
				if (pos < mml.size() && mml[pos] == ',')
				{
					++pos;
					depth = readNumber(mml, pos, 0);
				}
				if (pos < mml.size() && mml[pos] == ',')
				{
					++pos;
					delay = readNumber(mml, pos, 0);
				}
				MmlCommand cmd;
				cmd.type = CommandType::Vibrato;
				cmd.value = speed;
				cmd.extra = depth;
				cmd.extra2 = delay;
				result.push_back(cmd);
				continue;
			}

			// トレモロ: Y速度,深さ (AM変調)
			if (c == 'Y' || c == 'y')
			{
				++pos;
				const int speed = readNumber(mml, pos, 0);
				int depth = 0;
				if (pos < mml.size() && mml[pos] == ',')
				{
					++pos;
					depth = readNumber(mml, pos, 0);
				}
				MmlCommand cmd;
				cmd.type = CommandType::Tremolo;
				cmd.value = speed;
				cmd.extra = depth;
				result.push_back(cmd);
				continue;
			}

			// ポルタメント: _ (次の音符にスライド)
			if (c == '_')
			{
				++pos;
				result.push_back({CommandType::Portamento, 0, 0, false, false});
				continue;
			}

			// グレースノート: {CD}E
			if (c == '{')
			{
				++pos;
				result.push_back({CommandType::GraceStart, 0, 0, false, false});
				continue;
			}
			if (c == '}')
			{
				++pos;
				result.push_back({CommandType::GraceEnd, 0, 0, false, false});
				continue;
			}

			// クレッシェンド/デクレッシェンド: ( )
			if (c == '(')
			{
				++pos;
				result.push_back({CommandType::CrescStart, 0, 0, false, false});
				continue;
			}
			if (c == ')')
			{
				++pos;
				result.push_back({CommandType::DecrescStart, 0, 0, false, false});
				continue;
			}

			// パン定位: P0=左, P1=中央, P2=右
			if (c == 'P' || c == 'p')
			{
				if (pos + 1 < mml.size()
					&& std::isdigit(static_cast<unsigned char>(mml[pos + 1])))
				{
					++pos;
					const int val = readNumber(mml, pos, 1);
					MmlCommand cmd;
					cmd.type = CommandType::Pan;
					cmd.value = val;
					result.push_back(cmd);
					continue;
				}
			}

			// 拡張パラメーター (Xcutoff=2000 など) と和音 ('CEG')。解釈は MmlExtensions.hpp
			if (c == 'X' || c == 'x')
			{
				MmlCommand cmd;
				std::string why;
				if (MmlExtensionSyntax::parseParam(mml, pos, cmd, problems != nullptr ? &why : nullptr))
				{
					result.push_back(cmd);
				}
				else if (problems != nullptr)
				{
					problems->push_back({static_cast<int>(lastStart), std::move(why)});
				}
				continue;
			}
			if (c == '\'')
			{
				int root = 0;
				int mask = 0;
				if (MmlExtensionSyntax::parseChord(mml, pos, root, mask))
				{
					const int raw = readOptionalNumber(mml, pos);
					MmlCommand cmd;
					cmd.type = CommandType::Note;
					cmd.value = root;
					cmd.duration = validateNoteLen(raw, 0, badLens);
					cmd.badLength = isValidNoteLen(raw) ? 0 : raw;
					readDots(mml, pos, cmd);
					cmd.extra = mask;
					if (!result.empty() && result.back().type == CommandType::Portamento)
					{
						result.pop_back();
						cmd.portamento = true;
					}
					result.push_back(cmd);
				}
				continue;
			}

			// ループポイント: $ (ループ先頭マーカー)
			if (c == '$')
			{
				++pos;
				result.push_back({CommandType::LoopPoint, 0, 0, false, false});
				continue;
			}

			// SSGハードウェアエンベロープ: SE形状,周期
			if (c == 'S')
			{
				if (pos + 1 < mml.size() && (mml[pos + 1] == 'E' || mml[pos + 1] == 'e'))
				{
					pos += 2;
					const int shape = readNumber(mml, pos, 9);
					int period = 0;
					if (pos < mml.size() && mml[pos] == ',')
					{
						++pos;
						period = readNumber(mml, pos, 0);
					}
					MmlCommand cmd;
					cmd.type = CommandType::SsgEnvelope;
					cmd.value = shape;
					cmd.extra = period;
					result.push_back(cmd);
					continue;
				}
			}

			// ループ開始
			if (c == '[')
			{
				++pos;
				result.push_back({CommandType::LoopStart, 0, 0, false, false});
				continue;
			}

			// ループ終了
			if (c == ']')
			{
				++pos;
				int count = readNumber(mml, pos, 2); // デフォルト2回
				result.push_back({CommandType::LoopEnd, count, 0, false, false});
				continue;
			}

			// 休符
			if (c == 'R' || c == 'r')
			{
				++pos;
				const int raw = readOptionalNumber(mml, pos);
				MmlCommand rest;
				rest.type = CommandType::Rest;
				rest.duration = validateNoteLen(raw, 0, badLens);
				rest.badLength = isValidNoteLen(raw) ? 0 : raw;
				readDots(mml, pos, rest);
				result.push_back(rest);
				continue;
			}

			// 鍵の番号で書く音符: N69 (四分音符の L に従う)、N69,8 (八分音符)、N69,8. (付点)。#tuning の度数に直接当てるために使う
			if ((c == 'N' || c == 'n') && pos + 1 < mml.size() && std::isdigit(static_cast<unsigned char>(mml[pos + 1])))
			{
				++pos;
				const int key = readNumber(mml, pos, 0);
				int raw = 0;
				if (pos < mml.size() && mml[pos] == ',')
				{
					++pos;
					raw = readOptionalNumber(mml, pos);
				}
				const int len = validateNoteLen(raw, 0, badLens);
				MmlCommand cmd;
				cmd.type = CommandType::Note;
				cmd.value = key;
				cmd.absoluteKey = std::min(key, 127);
				cmd.duration = len;
				cmd.badLength = isValidNoteLen(raw) ? 0 : raw;
				readDots(mml, pos, cmd);
				if (!result.empty() && result.back().type == CommandType::Portamento)
				{
					result.pop_back();
					cmd.portamento = true;
				}
				result.push_back(cmd);
				continue;
			}

			// 音符: C D E F G A B
			const int noteOffset = noteCharToOffset(c);
			if (noteOffset >= 0)
			{
				++pos;
				// シャープ/フラット
				int semitoneAdj = 0;
				if (pos < mml.size() && (mml[pos] == '+' || mml[pos] == '#'))
				{
					semitoneAdj = 1;
					++pos;
				}
				else if (pos < mml.size() && mml[pos] == '-')
				{
					semitoneAdj = -1;
					++pos;
				}

				const int raw = readOptionalNumber(mml, pos);
				const int len = validateNoteLen(raw, 0, badLens);

				MmlCommand cmd;
				cmd.type = CommandType::Note;
				cmd.value = noteOffset + semitoneAdj;
				cmd.duration = len;
				cmd.badLength = isValidNoteLen(raw) ? 0 : raw;
				readDots(mml, pos, cmd);
				// 直前がPortamentoコマンドならフラグを設定する
				if (!result.empty() && result.back().type == CommandType::Portamento)
				{
					result.pop_back();
					cmd.portamento = true;
				}
				result.push_back(cmd);
				continue;
			}

			// 不明文字はスキップ
			++pos;
		}

		stampOffsets(result, stamped, lastStart);
		return result;
	}

private:
	/// @brief 前の周回で増えた命令に、その周回の先頭の位置を付ける (分岐ごとに書かずに済むよう、周回の頭でまとめて付ける)
	/// @details 音符の直前の _ は、_ を捨てて音符を作り直すので、最後の 1 つは位置が付いていなければ付ける。
	static void stampOffsets(CommandList& commands, std::size_t& stamped, std::size_t start) noexcept
	{
		stamped = std::min(stamped, commands.size());
		for (std::size_t i = (stamped > 0 ? stamped - 1 : 0); i < commands.size(); ++i)
		{
			if (commands[i].offset < 0)
			{
				commands[i].offset = static_cast<int>(start);
			}
		}
		stamped = commands.size();
	}

	/// @brief ノート文字を半音オフセット（C=0）に変換する
	/// @return 0-11 or -1 if not a note
	[[nodiscard]] static int noteCharToOffset(char c) noexcept
	{
		switch (c)
		{
		case 'C': case 'c': return 0;
		case 'D': case 'd': return 2;
		case 'E': case 'e': return 4;
		case 'F': case 'f': return 5;
		case 'G': case 'g': return 7;
		case 'A': case 'a': return 9;
		case 'B': case 'b': return 11;
		default: return -1;
		}
	}

	/// @brief 数値を読み取る（数字が無ければdefaultVal）
	static int readNumber(std::string_view s, std::size_t& pos, int defaultVal)
	{
		if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos])))
		{
			return defaultVal;
		}
		int val = 0;
		while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])))
		{
			val = val * 10 + (s[pos] - '0');
			++pos;
		}
		return val;
	}

	/// @brief オプショナルな数値を読み取る（数字が無ければ0=デフォルト使用）
	static int readOptionalNumber(std::string_view s, std::size_t& pos)
	{
		return readNumber(s, pos, 0);
	}

	/// @brief 1 tick (全音符 = 192 tick) の整数倍になる音長か。1、2、3、4、6、8、12、16、24、32、48、64、96、192
	/// @details 3、6、12、24、48 は 3 連符 (八分の 3 連符 = 12)。0 は「未指定 → デフォルト L 使用」の特例として valid 扱い。
	[[nodiscard]] static bool isValidNoteLen(int len) noexcept
	{
		return len == 0 || (len >= 1 && len <= TICKS_PER_WHOLE && TICKS_PER_WHOLE % len == 0);
	}

	/// @brief 長さ値が標準集合外なら fallback に丸め、不正値ごとに一度だけ
	/// stderr に警告する。MITIRU_MML_QUIET=1 で抑制。
	static int validateNoteLen(int v, int fallback, std::set<int>& reported)
	{
		if (isValidNoteLen(v)) return v;
		if (reported.insert(v).second)
		{
			if (std::getenv("MITIRU_MML_QUIET") == nullptr)
			{
				std::fprintf(stderr,
					"mitiru_mml: note length %d does not divide 192 ticks "
					"(use 1/2/3/4/6/8/12/16/24/32/48/64/96/192 + optional dots) — using default %d\n",
					v, fallback);
			}
		}
		return fallback;
	}

	/// @brief ADSR接尾辞かどうか判定する（EA/ED/ES/ER）
	[[nodiscard]] static bool isAdsrSuffix(char c) noexcept
	{
		return c == 'A' || c == 'a'
			|| c == 'D' || c == 'd'
			|| c == 'S' || c == 's'
			|| c == 'R' || c == 'r';
	}

	/// @brief 全音符の tick 数。音長 n は 192 / n tick
	static constexpr int TICKS_PER_WHOLE = 192;

	/// @brief 付点を 2 つまで読み取り、cmd に付ける。3 つ目以降は今までどおり読み飛ばされる
	static void readDots(std::string_view s, std::size_t& pos, MmlCommand& cmd) noexcept
	{
		if (pos < s.size() && s[pos] == '.')
		{
			++pos;
			cmd.dotted = true;
			if (pos < s.size() && s[pos] == '.')
			{
				++pos;
				cmd.doubleDotted = true;
			}
		}
	}

	/// @brief 小数点と、その次の数字を、百万分の 1 単位の端数で読む。無ければ 0 で、pos は動かない
	/// @details 6 桁より下は切り捨てる。小数点の次が数字でないとき (T120. など) は読まない。
	static int readFractionMicro(std::string_view s, std::size_t& pos) noexcept
	{
		if (pos + 1 >= s.size() || s[pos] != '.' || std::isdigit(static_cast<unsigned char>(s[pos + 1])) == 0)
		{
			return 0;
		}
		++pos;
		int micro = 0;
		int unit = 100000;
		while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])) != 0)
		{
			micro += (s[pos] - '0') * unit;
			unit /= 10;
			++pos;
		}
		return micro;
	}

	static constexpr long long MAX_TEMPO_MICRO = 2000LL * 1000000;

	/// @brief T の次から、テンポ 1 つを読む
	/// @details T120、T120.5 (小数)、T120>150:4 (4 拍かけて 120 から 150 へ。拍は小数も可)、T120>150:30s (30 秒かけて。BPM は時間に対して直線)、
	///          T>150:4 (同じトラックの直前のテンポから)。結果の Tempo は、value = 起点の整数部、extra = 起点の端数 (-1 は直前のテンポから)、
	///          extra2 = 目標 (百万分の 1 BPM 単位。0 ならランプなし)、duration = ランプの tick 数、extra3 = ランプの秒数 (ミリ秒)。
	[[nodiscard]] static MmlCommand readTempo(std::string_view s, std::size_t& pos)
	{
		MmlCommand cmd;
		cmd.type = CommandType::Tempo;
		cmd.value = 120;
		const bool hasStart = pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])) != 0;
		if (hasStart)
		{
			cmd.value = readNumber(s, pos, 120);
			cmd.extra = readFractionMicro(s, pos);
		}
		if (pos < s.size() && s[pos] == '>')
		{
			std::size_t p = pos;
			if (readTempoRamp(s, p, cmd))
			{
				pos = p;
				if (!hasStart)
				{
					cmd.value = 0;
					cmd.extra = -1;
				}
			}
		}
		return cmd;
	}

	/// @brief `>目標:長さ` を読む。書式が合わなければ false で、cmd も pos も変えない (> はオクターブ上げとして残る)
	[[nodiscard]] static bool readTempoRamp(std::string_view s, std::size_t& pos, MmlCommand& cmd)
	{
		std::size_t p = pos + 1;
		if (p >= s.size() || std::isdigit(static_cast<unsigned char>(s[p])) == 0)
		{
			return false;
		}
		const long long targetWhole = readNumber(s, p, 0);
		const long long targetMicro = targetWhole * 1000000 + readFractionMicro(s, p);
		if (p + 1 >= s.size() || s[p] != ':' || std::isdigit(static_cast<unsigned char>(s[p + 1])) == 0)
		{
			return false;
		}
		++p;
		const long long lengthWhole = readNumber(s, p, 0);
		const long long lengthMicro = lengthWhole * 1000000 + readFractionMicro(s, p);
		const bool seconds = p < s.size() && (s[p] == 's' || s[p] == 'S');
		if (seconds)
		{
			++p;
		}
		const long long ticks = seconds ? 0 : (lengthMicro * 48 + 500000) / 1000000;
		const long long millis = seconds ? (lengthMicro + 500) / 1000 : 0;
		pos = p;
		if (targetMicro <= 0 || targetMicro > MAX_TEMPO_MICRO || (ticks < 1 && millis < 1))
		{
			if (std::getenv("MITIRU_MML_QUIET") == nullptr)
			{
				std::fprintf(stderr, "mitiru_mml: tempo ramp is ignored (target must be 1..2000 BPM and the length at least 1/48 beat or 1 ms)\n");
			}
			return true; // 読み捨てて、ランプなしの T として残す
		}
		cmd.extra2 = static_cast<int>(targetMicro);
		cmd.duration = static_cast<int>(std::min<long long>(ticks, 48LL * 3600 * 10));
		cmd.extra3 = static_cast<int>(std::min<long long>(millis, 3600LL * 1000));
		return true;
	}

	/// @brief M の位置から拍子 (M7/8) を読む。M の次が 数字/数字 の形でなければ false で、何も読まない (ビブラートとして読む)
	/// @details 分子 n と分母 d から 1 小節の tick 数 n × 192 / d を作る。割り切れないとき (M7/5 など) は警告し、value = 0 の命令を返す (イベントにはならず、SongLint が報告する)。
	[[nodiscard]] static bool readMeter(std::string_view s, std::size_t& pos, MmlCommand& cmd)
	{
		std::size_t p = pos + 1;
		if (p >= s.size() || std::isdigit(static_cast<unsigned char>(s[p])) == 0)
		{
			return false;
		}
		const int numerator = readNumber(s, p, 0);
		if (p + 1 >= s.size() || s[p] != '/' || std::isdigit(static_cast<unsigned char>(s[p + 1])) == 0)
		{
			return false;
		}
		++p;
		const int denominator = readNumber(s, p, 0);
		pos = p;
		cmd = MmlCommand{};
		cmd.type = CommandType::Meter;
		cmd.extra = numerator;
		cmd.extra2 = denominator;
		const long long total = static_cast<long long>(numerator) * TICKS_PER_WHOLE;
		const long long ticks = denominator > 0 ? total / denominator : 0;
		if (numerator < 1 || ticks < 1 || ticks > 1000000 || ticks * denominator != total)
		{
			if (std::getenv("MITIRU_MML_QUIET") == nullptr)
			{
				std::fprintf(stderr, "mitiru_mml: meter M%d/%d is not a whole number of ticks (192 ticks per whole note) and was skipped\n",
					numerator, denominator);
			}
			return true;
		}
		cmd.value = static_cast<int>(ticks);
		return true;
	}
};

} // namespace mitiru_mml
