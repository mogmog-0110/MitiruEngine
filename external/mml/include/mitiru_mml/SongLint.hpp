#pragma once
/// @file SongLint.hpp
/// @brief 曲のテキストの検査。音域外の音、音量の飽和、ループ点の不整合、未定義のマクロや変数を、行と列つきで報告する
/// @details SongText と同じ読み取りを通すので、検査するのはマクロと変数を展開したあとの MML で、
///          報告する位置は、展開される前のテキストの行と列 (マクロの中の問題は、呼び出した位置)。
///          検査だけで、曲の読み方も鳴らし方も変えない。ビルダーが黙って丸める値 (オクターブ 1〜8、V と v の 15、
///          テンポ 20〜300、音域のチップごとの限界) を、書いたとおりに鳴らないものとして知らせる。
///
///          音域の限界は、各 Driver の音程の変換 (keyToPeriod など) が選んだ値を周波数に戻して、
///          目標との差が 50 セントを超える音 (範囲の端で止まった音と、細かさが足りない音) とする。
///
///          低域の検査は 2 つある。トラックの音の中央値が 41 Hz (O1 E) より低い曲と、2 つ以上のグループが C3 (130 Hz) より下に
///          音を置いていて、#duck でつながっても、#group の hpf= で切ってもいない曲を知らせる。ドラムはキックの入るもの (drum=kick、kit、リズムの B) を低域に数える。

#include <mitiru_mml/AdaptiveSegments.hpp>
#include <mitiru_mml/ChipCatalog.hpp>
#include <mitiru_mml/GroupLofi.hpp>
#include <mitiru_mml/MmlEventBuilder.hpp>
#include <mitiru_mml/MmlParser.hpp>
#include <mitiru_mml/ReverbDirective.hpp>
#include <mitiru_mml/SamplerDevice.hpp>
#include <mitiru_mml/SfzDirective.hpp>
#include <mitiru_mml/SongText.hpp>
#include <mitiru_mml/SynthDevice.hpp>
#include <mitiru_mml/TimeMarks.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace mitiru_mml
{

/// @brief 報告の重さ。Error は書いたとおりに鳴らないか読み取れないもの、Warning は鳴るが意図と違う可能性があるもの
enum class DiagnosticSeverity
{
	Warning,
	Error,
};

struct SongDiagnostic
{
	DiagnosticSeverity severity = DiagnosticSeverity::Warning;
	int line = 0;       ///< 1 から。0 は位置なし
	int column = 0;     ///< 1 から。0 は列なし
	std::string message;

	/// @brief 「N 行目 M 列: ...」の形
	[[nodiscard]] std::string text() const
	{
		return SongProblem{line, column, message}.text();
	}
};

struct TrackTicks
{
	std::string name;
	long totalTicks = 0;      ///< 全部を鳴らす長さ (四分音符 48 tick。ループは繰り返しを含む)
	long loopTick = -1;       ///< 最初の $ の位置。無ければ -1
};

struct SongValidation
{
	std::vector<SongDiagnostic> diagnostics;
	std::vector<TrackTicks> tracks;

	/// @brief 報告を追加する。同じ位置の同じ報告は、繰り返しやマクロの展開で複数回出ても 1 つにまとめる
	void add(SongDiagnostic diagnostic)
	{
		const auto key = std::make_tuple(static_cast<int>(diagnostic.severity), diagnostic.line, diagnostic.column, diagnostic.message);
		if (m_seen.insert(key).second)
		{
			diagnostics.push_back(std::move(diagnostic));
		}
	}

	[[nodiscard]] bool hasErrors() const noexcept
	{
		return std::any_of(diagnostics.begin(), diagnostics.end(), [](const SongDiagnostic& d)
			{
				return d.severity == DiagnosticSeverity::Error;
			});
	}

	[[nodiscard]] std::size_t count(DiagnosticSeverity severity) const noexcept
	{
		return static_cast<std::size_t>(std::count_if(diagnostics.begin(), diagnostics.end(), [severity](const SongDiagnostic& d)
			{
				return d.severity == severity;
			}));
	}

	/// @brief 指定した重さの報告を「N 行目 M 列: ...」の形で返す
	[[nodiscard]] std::vector<std::string> texts(DiagnosticSeverity severity) const
	{
		std::vector<std::string> out;
		for (const SongDiagnostic& d : diagnostics)
		{
			if (d.severity == severity)
			{
				out.push_back(d.text());
			}
		}
		return out;
	}

private:
	std::set<std::tuple<int, int, int, std::string>> m_seen;
};

/// @brief チップごとに正しい音程で鳴らせる MIDI ノートの範囲
struct NoteRange
{
	int low = 0;
	int high = 127;
};

class SongLint
{
public:
	/// @brief 周波数の誤差が 50 セントを超える音を音域外とする
	static constexpr double RANGE_TOLERANCE_CENTS = 50.0;
	/// @brief 音の中央値がこれ (O1 E、41 Hz) より低いトラックは、小さなスピーカーで基音が鳴らない
	static constexpr int LOW_KEY_LIMIT_MIDI = 28;
	/// @brief これ (C3、130 Hz) より下の音を、低域の音とする
	static constexpr int LOW_BAND_LIMIT_MIDI = 48;
	/// @brief この Hz 以上のハイパスを掛けたグループは、低域に音を置かないものとする
	static constexpr float LOW_BAND_HPF_HZ = 80.0f;
	/// @brief 中央値を調べるのに必要な音の数
	static constexpr std::size_t MIN_NOTES_FOR_KEY = 4;

	/// @brief これより低い音 (O3 の C 未満) を double= で複製するとき、低域のカットを勧める
	static constexpr int DOUBLE_LOW_MIDI = 48;

	/// @param songDirectory #tuning の scl= と kbm= の相対パスを、作業ディレクトリのあとに探す、曲のファイルの置き場
	[[nodiscard]] static SongValidation check(std::string_view text, std::string_view songDirectory = {})
	{
		SongValidation result;
		const SongTextResult song = SongText::parse(text, songDirectory);
		for (const SongProblem& problem : song.problems)
		{
			result.add({DiagnosticSeverity::Error, problem.line, problem.column, problem.message});
		}
		std::vector<std::vector<int>> pitches(song.tracks.size());
		checkDirectives(song, result);
		AdaptiveSpec adaptive;
		for (const SongDirectiveLine& directive : song.directives)
		{
			checkAdaptiveDirective(directive, adaptive, result);
		}
		for (const AdaptiveSpec::Problem& problem : adaptive.check())
		{
			int indent = 0;
			for (const SongDirectiveLine& directive : song.directives)
			{
				if (directive.line == problem.line)
				{
					indent = directive.indent;
				}
			}
			result.add({DiagnosticSeverity::Error, problem.line, indent + 1, problem.text});
		}
		const bool doubleDots = readDoubleDots(song);
		for (std::size_t i = 0; i < song.tracks.size(); ++i)
		{
			checkTrack(song, song.tracks[i], result, pitches[i], doubleDots);
			checkUnknownVoiceNames(song.tracks[i], result);
		}
		checkLowKey(song, pitches, result);
		checkLowOverlap(song, pitches, result);
		checkDoubleChannels(song, result);
		checkLoopPoints(song, result);
		checkUnused(song, result);
		std::stable_sort(result.diagnostics.begin(), result.diagnostics.end(), [](const SongDiagnostic& a, const SongDiagnostic& b)
			{
				return std::tie(a.line, a.column) < std::tie(b.line, b.column);
			});
		return result;
	}

	/// @brief チップが正しい音程で鳴らせる範囲。確認しないチップは nullopt
	[[nodiscard]] static std::optional<NoteRange> noteRange(const ChipTrackDecl& track)
	{
		switch (track.kind)
		{
		case ChipKind::OpnaFm:
		case ChipKind::OpnaSsg:
		case ChipKind::Opm:
		case ChipKind::Opl:
		case ChipKind::Opl2:
		case ChipKind::Opl3:
			break;
		case ChipKind::Sn76489:
			if (track.channel == Sn76489Driver::NOISE_CHANNEL) return std::nullopt;
			break;
		case ChipKind::Ay8910:
			if (track.voiceGiven && track.voice == 1) return std::nullopt; // ノイズだけ
			break;
		case ChipKind::Nes:
			if (track.channel == NesApuDriver::NOISE) return std::nullopt;
			break;
		case ChipKind::GameBoy:
			if (track.channel == GbApuDriver::NOISE) return std::nullopt;
			break;
		case ChipKind::Scc:
			break;
		case ChipKind::Sid:
		case ChipKind::Sid8580:
			if (track.voiceGiven && track.voice == 4) return std::nullopt; // noise の音色
			break;
		default:
			return std::nullopt;
		}
		// NES の三角波と Game Boy の波形は、同じチップの矩形波と周波数の式が違う
		const bool alternate = (track.kind == ChipKind::Nes && track.channel == NesApuDriver::TRIANGLE)
			|| (track.kind == ChipKind::GameBoy && track.channel == GbApuDriver::WAVE);
		return scanRange(track.kind, alternate);
	}

	/// @brief MIDI ノート番号を MML の表記 (O4 C+) に変換する
	[[nodiscard]] static std::string noteName(int midi)
	{
		static constexpr std::array<const char*, 12> NAMES = {"C", "C+", "D", "D+", "E", "F", "F+", "G", "G+", "A", "A+", "B"};
		const int octave = midi / 12 - 1;
		return "O" + std::to_string(octave) + " " + NAMES[static_cast<std::size_t>(midi % 12)];
	}

private:
	/// @brief 音のコマンドが展開前のテキストにあった行と列
	struct Where
	{
		int line = 0;
		int column = 0;
		int macro = -1;
	};

	[[nodiscard]] static double targetHz(int key) noexcept
	{
		return 440.0 * std::pow(2.0, (static_cast<double>(key) - 69.0) / 12.0);
	}

	/// @brief Driver が key に選ぶ値を周波数に戻す。範囲の端の値になった音は誤差が大きくなる
	[[nodiscard]] static double playedHz(ChipKind kind, bool alternate, int key)
	{
		switch (kind)
		{
		case ChipKind::OpnaFm:
		{
			const auto fb = OpnaDriver::noteToFnumBlock(key);
			if (fb.fnum == 0)
			{
				return 0.0;
			}
			return static_cast<double>(fb.fnum) * static_cast<double>(OpnaDriver::CLOCK)
				* std::pow(2.0, static_cast<double>(fb.block) - 1.0) / (144.0 * static_cast<double>(1 << 20));
		}
		case ChipKind::OpnaSsg:
		{
			const double effClock = static_cast<double>(OpnaDriver::CLOCK / 4);
			const double period = std::floor(effClock / (16.0 * targetHz(key)));
			if (period < 1.0 || period > 4095.0)
			{
				return 0.0;
			}
			return effClock / (16.0 * period);
		}
		case ChipKind::Opm:
			return (key >= 13 && key <= 108) ? targetHz(key) : 0.0; // OPM は C# から数える 96 音
		case ChipKind::Opl:
		case ChipKind::Opl2:
		case ChipKind::Opl3:
			return OplDriver::fnumBlockToHz(OplDriver::keyToFnumBlock(key));
		case ChipKind::Sn76489:
			return Sn76489Driver::periodToHz(Sn76489Driver::keyToPeriod(key));
		case ChipKind::Ay8910:
			return Ay8910Driver::periodToHz(Ay8910Driver::keyToPeriod(key));
		case ChipKind::Nes:
			return NesApuDriver::timerToHz(NesApuDriver::keyToTimer(key, alternate), alternate);
		case ChipKind::GameBoy:
			return GbApuDriver::periodToHz(GbApuDriver::keyToPeriod(key, alternate), alternate);
		case ChipKind::Scc:
			return SccDriver::periodToHz(SccDriver::keyToPeriod(key));
		case ChipKind::Sid:
		case ChipKind::Sid8580:
			return SidDriver::frequencyToHz(SidDriver::keyToFrequency(key));
		default:
			return targetHz(key);
		}
	}

	[[nodiscard]] static NoteRange scanRange(ChipKind kind, bool alternate)
	{
		int low = -1;
		int high = -1;
		for (int key = 0; key <= 127; ++key)
		{
			const double hz = playedHz(kind, alternate, key);
			if (hz <= 0.0)
			{
				continue;
			}
			const double cents = std::abs(1200.0 * std::log2(hz / targetHz(key)));
			if (cents <= RANGE_TOLERANCE_CENTS)
			{
				low = (low < 0) ? key : low;
				high = key;
			}
		}
		return {low < 0 ? 0 : low, high < 0 ? 127 : high};
	}

	[[nodiscard]] static Where whereOf(const ChipTrackDecl& track, const MmlCommand& cmd)
	{
		if (cmd.offset >= 0 && static_cast<std::size_t>(cmd.offset) < track.origins.size())
		{
			const SourceOrigin& o = track.origins[static_cast<std::size_t>(cmd.offset)];
			return {o.line, o.column, o.macro};
		}
		return {track.line, 0, -1};
	}

	static void report(const SongTextResult& song, SongValidation& out, DiagnosticSeverity severity, const Where& where,
		std::string message)
	{
		if (where.macro >= 0 && static_cast<std::size_t>(where.macro) < song.definitions.macros().size())
		{
			message += " (マクロ '" + song.definitions.macros()[static_cast<std::size_t>(where.macro)].name + "' の中)";
		}
		out.add({severity, where.line, where.column, std::move(message)});
	}

	/// @brief 命令列を実際に鳴る順序で 1 回たどり、音域、音量、テンポ、長さを調べる
	/// @details 繰り返しの前後でオクターブや L が変わる曲 (`O4 [>C]2 C`) も、ループを繰り返して調べる。状態が変わらなくなったら、残りの回は長さだけを掛ける。状態にはオクターブ、L、グレースの内外を含む。同じ位置の同じ報告は 1 つにまとめる。
	class Walk
	{
	public:
		Walk(const SongTextResult& song, const ChipTrackDecl& track, const CommandList& commands, SongValidation& out,
			std::vector<int>& pitches, bool doubleDots)
			: m_song(song), m_track(track), m_commands(commands), m_out(out), m_pitches(pitches), m_range(noteRange(track)),
			  m_extended(chip_catalog::isModernKind(track.kind)), m_doubleDots(doubleDots)
		{
			matchLoops();
		}

		/// @return トラックの長さ (tick)。Xrate= があれば、全体の時間軸に直した長さ
		long run(long& loopTick)
		{
			walk(0, m_commands.size());
			loopTick = m_loopTick;
			if (m_extended && !m_rates.empty())
			{
				const RateMap map(m_rates);
				return static_cast<long>((map.map(m_tick) + RateMap::MICRO - 1) / RateMap::MICRO);
			}
			return m_tick;
		}

		/// @brief 鳴らす音のうち、いちばん低い音の MIDI ノート番号 (音が無ければ 128)
		[[nodiscard]] int lowestMidi() const noexcept
		{
			return m_lowestMidi;
		}

	private:
		struct State
		{
			int octave;
			int length;
			int dots;
			bool grace;
			bool operator==(const State& other) const noexcept
			{
				return octave == other.octave && length == other.length && dots == other.dots && grace == other.grace;
			}
		};

		static constexpr long MAX_STEPS = 5000000;

		[[nodiscard]] State state() const noexcept
		{
			return {m_octave, m_defaultLength, m_defaultDots, m_inGrace};
		}

		/// @brief LoopStart ごとに対応する LoopEnd の添字を求める。対応方法は MmlEventBuilder::expandLoops と同じ
		void matchLoops()
		{
			m_endOf.assign(m_commands.size(), -1);
			std::vector<std::size_t> stack;
			for (std::size_t i = 0; i < m_commands.size(); ++i)
			{
				if (m_commands[i].type == CommandType::LoopStart)
				{
					stack.push_back(i);
				}
				else if (m_commands[i].type == CommandType::LoopEnd && !stack.empty())
				{
					m_endOf[stack.back()] = static_cast<long>(i);
					stack.pop_back();
				}
			}
		}

		void warn(const MmlCommand& cmd, std::string message)
		{
			report(m_song, m_out, DiagnosticSeverity::Warning, whereOf(m_track, cmd), std::move(message));
		}

		void walk(std::size_t from, std::size_t to)
		{
			for (std::size_t i = from; i < to; ++i)
			{
				if (++m_steps > MAX_STEPS)
				{
					return;
				}
				const MmlCommand& cmd = m_commands[i];
				if (cmd.type == CommandType::LoopStart && m_endOf[i] >= 0)
				{
					repeat(i, static_cast<std::size_t>(m_endOf[i]));
					i = static_cast<std::size_t>(m_endOf[i]);
					continue;
				}
				visit(cmd);
			}
		}

		void repeat(std::size_t open, std::size_t close)
		{
			const int count = std::max(1, m_commands[close].value);
			for (int round = 0; round < count; ++round)
			{
				const State before = state();
				const long startTick = m_tick;
				walk(open + 1, close);
				if (state() == before && round + 1 < count)
				{
					m_tick += (m_tick - startTick) * static_cast<long>(count - round - 1);
					return;
				}
			}
		}

		void visit(const MmlCommand& cmd)
		{
			switch (cmd.type)
			{
			case CommandType::Tempo:
				checkTempo(cmd);
				break;
			case CommandType::Meter:
				checkMeter(cmd);
				break;
			case CommandType::Octave:
				if (cmd.value < 1 || cmd.value > 8)
				{
					warn(cmd, "O" + std::to_string(cmd.value) + " はオクターブの範囲 1〜8 の外です (" + std::to_string(std::clamp(cmd.value, 1, 8)) + " に丸められます)");
				}
				m_octave = std::clamp(cmd.value, 1, 8);
				break;
			case CommandType::OctaveUp:
				if (m_octave >= 8)
				{
					warn(cmd, "> でオクターブ 8 より上へは上がれません (8 のままです)");
				}
				m_octave = std::min(8, m_octave + 1);
				break;
			case CommandType::OctaveDown:
				if (m_octave <= 1)
				{
					warn(cmd, "< でオクターブ 1 より下へは下がれません (1 のままです)");
				}
				m_octave = std::max(1, m_octave - 1);
				break;
			case CommandType::Length:
				checkLength(cmd);
				m_defaultLength = std::max(1, cmd.value);
				m_defaultDots = cmd.dotted ? (cmd.doubleDotted ? 2 : 1) : 0;
				break;
			case CommandType::Volume:
			case CommandType::Velocity:
				if (cmd.value > 15)
				{
					warn(cmd, std::string(cmd.type == CommandType::Volume ? "V" : "v") + std::to_string(cmd.value)
						+ " は音量の最大 15 を超えて飽和します (15 に丸められます)");
				}
				break;
			case CommandType::GraceStart:
				m_inGrace = true;
				break;
			case CommandType::GraceEnd:
				m_inGrace = false;
				break;
			case CommandType::Note:
				checkLength(cmd);
				checkNote(m_song, m_track, cmd, m_octave, m_range, m_extended, m_out);
				if (cmd.portamento && m_track.kind == ChipKind::Synth)
				{
					if (!m_glideOn)
					{
						warn(cmd, "_ は、Xglide が 0 (初期値) のあいだ音程を動かしません。先に Xglide=ミリ秒 を書くと、前の音から滑ります");
					}
					else if (cmd.extra != 0)
					{
						warn(cmd, "和音には _ の滑りは効きません (別々の音として鳴ります)");
					}
				}
				m_pitches.push_back(MmlEventBuilder::keyOf(m_octave, cmd));
				m_lowestMidi = std::min(m_lowestMidi, MmlEventBuilder::keyOf(m_octave, cmd));
				if (!m_inGrace)
				{
					m_tick += MmlEventBuilder::noteTicks(cmd, m_defaultLength, m_defaultDots, m_doubleDots);
				}
				break;
			case CommandType::Rest:
				checkLength(cmd);
				m_tick += MmlEventBuilder::noteTicks(cmd, m_defaultLength, m_defaultDots, m_doubleDots);
				break;
			case CommandType::LoopPoint:
				if (m_loopTick < 0)
				{
					m_loopTick = m_tick;
				}
				break;
			case CommandType::Param:
				if (!m_extended)
				{
					warn(cmd, "X のコマンドは、このトラックのチップでは使われません (読み捨てられます)");
				}
				else if (cmd.value == modern_param::RATE)
				{
					m_rates.push_back({m_tick, cmd.extra});
				}
				else
				{
					checkParam(m_song, m_track, cmd, m_out);
					if (cmd.value == modern_param::GLIDE)
					{
						m_glideOn = cmd.extra > 0;
					}
				}
				break;
			default:
				break;
			}
		}

		static std::string tempoText(long long micro)
		{
			std::string text = std::to_string(micro / 1000000);
			if (micro % 1000000 != 0)
			{
				std::string fraction = std::to_string(micro % 1000000 + 1000000).substr(1);
				while (!fraction.empty() && fraction.back() == '0')
				{
					fraction.pop_back();
				}
				text += "." + fraction;
			}
			return text;
		}

		/// @brief T のテンポとランプの目標が 20〜300 の外なら、丸められることを知らせる
		void checkTempo(const MmlCommand& cmd)
		{
			const auto outside = [](long long micro) { return micro < 20000000LL || micro > 300000000LL; };
			const auto rounded = [](long long micro) { return std::clamp(micro, 20000000LL, 300000000LL); };
			if (cmd.extra >= 0)
			{
				const long long start = static_cast<long long>(cmd.value) * 1000000 + cmd.extra;
				if (outside(start))
				{
					warn(cmd, "テンポ T" + tempoText(start) + " は 20〜300 の外です (" + tempoText(rounded(start)) + " に丸められます)");
				}
			}
			if (cmd.extra2 > 0 && outside(cmd.extra2))
			{
				warn(cmd, "テンポのランプの目標 " + tempoText(cmd.extra2) + " は 20〜300 の外です (" + tempoText(rounded(cmd.extra2)) + " に丸められます)");
			}
		}

		/// @brief 音長が 192 tick を割り切れず、既定の音長に落とされたことを、書き直せるように知らせる
		void checkLength(const MmlCommand& cmd)
		{
			if (cmd.badLength > 0)
			{
				report(m_song, m_out, DiagnosticSeverity::Error, whereOf(m_track, cmd),
					"音長 " + std::to_string(cmd.badLength) + " は、全音符 192 tick を割り切れる整数 tick になりません。使える音長は "
					"1、2、3、4、6、8、12、16、24、32、48、64、96、192 です (今は既定の音長で鳴ります。5 連符や 7 連符は、整数 tick に割れないので書けません)");
			}
			if (cmd.doubleDotted && !m_doubleDots)
			{
				warn(cmd, "付点が 2 つあります。#dots 2 を書かないと 2 つ目の付点は数えません (付点 1 つの 3/2 倍の長さで鳴ります)");
			}
		}

		/// @brief 割り切れない拍子 (M7/5) と、前の小節の途中に置いた拍子の変更を知らせる
		void checkMeter(const MmlCommand& cmd)
		{
			if (cmd.value <= 0)
			{
				report(m_song, m_out, DiagnosticSeverity::Error, whereOf(m_track, cmd),
					"拍子 M" + std::to_string(cmd.extra) + "/" + std::to_string(cmd.extra2)
					+ " は、1 小節が 192 tick (全音符) を割り切れる整数 tick になりません (読み捨てられます)");
				return;
			}
			const long inBar = (m_tick - m_meterStart) % m_meterTicks;
			if (inBar != 0)
			{
				warn(cmd, "拍子 M" + std::to_string(cmd.extra) + "/" + std::to_string(cmd.extra2) + " が、前の小節の途中 (小節の頭から "
					+ std::to_string(inBar) + " tick 目) にあります (ここから新しい小節が始まります)");
			}
			m_meterStart = m_tick;
			m_meterTicks = cmd.value;
		}

		const SongTextResult& m_song;
		const ChipTrackDecl& m_track;
		const CommandList& m_commands;
		SongValidation& m_out;
		std::vector<int>& m_pitches;
		std::optional<NoteRange> m_range;
		bool m_extended;
		bool m_doubleDots;
		std::vector<long> m_endOf;
		std::vector<RateMark> m_rates;
		long m_meterStart = 0;
		long m_meterTicks = 192;
		int m_octave = 4;
		int m_defaultLength = 4;
		int m_defaultDots = 0;
		bool m_inGrace = false;
		long m_tick = 0;
		long m_loopTick = -1;
		long m_steps = 0;
		int m_lowestMidi = 128;
		bool m_glideOn = false;   ///< ここまでに Xglide が 0 より大きい値で書かれた
	};

	/// @brief ループを繰り返す前の命令列で、ループの括弧と $ の並びを調べる。繰り返しの数と位置もここで調べる
	static void checkLoopSyntax(const SongTextResult& song, const ChipTrackDecl& track, const CommandList& commands,
		SongValidation& out)
	{
		std::vector<const MmlCommand*> open;
		int points = 0;
		for (const MmlCommand& cmd : commands)
		{
			const Where where = whereOf(track, cmd);
			switch (cmd.type)
			{
			case CommandType::LoopStart:
				open.push_back(&cmd);
				break;
			case CommandType::LoopEnd:
				if (open.empty())
				{
					report(song, out, DiagnosticSeverity::Error, where, "] に対応する [ がありません (読み捨てられます)");
					break;
				}
				open.pop_back();
				if (cmd.value <= 1)
				{
					report(song, out, DiagnosticSeverity::Warning, where,
						"]" + std::to_string(cmd.value) + " は繰り返しになりません (本体は 1 回だけ鳴ります)");
				}
				break;
			case CommandType::LoopPoint:
				++points;
				if (!open.empty())
				{
					report(song, out, DiagnosticSeverity::Warning, where,
						"ループ点 $ が [ ] の中にあります (繰り返しのたびに $ が増え、使われるのは最初の 1 つだけです)");
				}
				if (points > 1)
				{
					report(song, out, DiagnosticSeverity::Warning, where, "ループ点 $ が 2 つ目です (使われるのは 1 つ目の $ だけです)");
				}
				break;
			default:
				break;
			}
		}
		for (const MmlCommand* unclosed : open)
		{
			report(song, out, DiagnosticSeverity::Error, whereOf(track, *unclosed),
				"[ に対応する ] がありません (閉じないループは 1 回だけ鳴ります)");
		}
	}

	/// @brief #dots 2 があるか (付点を 2 つまで数える曲か)
	[[nodiscard]] static bool readDoubleDots(const SongTextResult& song)
	{
		bool on = false;
		for (const SongDirectiveLine& directive : song.directives)
		{
			const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
			if (words.size() >= 2 && chip_catalog::lower(words[0]) == "#dots")
			{
				on = (words[1] == "2");
			}
		}
		return on;
	}

	/// @brief #meter と #dots の語を 1 つずつ読み、読めない語の列に報告する
	static void checkTimeDirective(const SongDirectiveLine& directive, const std::vector<std::string>& words, SongValidation& out)
	{
		const std::string name = chip_catalog::lower(words[0]);
		std::size_t cursor = 0;
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const std::size_t found = directive.text.find(words[i], cursor);
			const std::size_t wordAt = (found == std::string::npos) ? cursor : found;
			cursor = wordAt + words[i].size();
			const int column = directive.indent + static_cast<int>(wordAt) + 1;
			if (name == "#dots")
			{
				if (words[i] != "1" && words[i] != "2")
				{
					out.add({DiagnosticSeverity::Error, directive.line, column, "#dots には 1 か 2 を書きます (2 で付点を 2 つまで数えます)"});
				}
				continue;
			}
			std::int64_t barTicks = 0;
			std::int64_t count = 0;
			const std::string problem = parseMeterWord(words[i], barTicks, count);
			if (!problem.empty())
			{
				out.add({DiagnosticSeverity::Error, directive.line, column, problem});
			}
			else if (count == 0 && i + 1 < words.size())
			{
				out.add({DiagnosticSeverity::Error, directive.line, column,
					"'" + words[i] + "' に小節の数がありません (最後の拍子以外は 7/8*4 のように * で小節の数を書きます)"});
			}
		}
		if (words.size() < 2)
		{
			out.add({DiagnosticSeverity::Error, directive.line, directive.indent + 1,
				name == "#dots" ? "#dots には 1 か 2 を書きます (2 で付点を 2 つまで数えます)" : "#meter には 7/8 のような拍子が要ります"});
		}
	}

	/// @brief 指示の行の検査。#humanize、#reverb (名前付き)、#group、#meter、#dots、#sfz の語を 1 つずつ読み、読めない語の列に報告する (ModernSongScript は同じ読み取りで、行だけを報告する)
	static void checkDirectives(const SongTextResult& song, SongValidation& out)
	{
		const double tail = tailSecondsOf(song);
		std::set<std::string> reverbNames;
		for (const SongDirectiveLine& directive : song.directives)
		{
			const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
			if (words.empty())
			{
				continue;
			}
			const std::string head = chip_catalog::lower(words[0]);
			if (head == "#humanize")
			{
				checkHumanizeDirective(directive, words, out);
			}
			else if (head == "#reverb")
			{
				checkReverbDirective(directive, words, tail, reverbNames, out);
			}
			else if (head == "#group")
			{
				checkGroupDirective(directive, words, out);
				checkGroupSend(song, directive, words, out);
			}
			else if (head == "#meter" || head == "#dots")
			{
				checkTimeDirective(directive, words, out);
			}
			else if (head == "#sfz")
			{
				const SfzDirective read = parseSfzDirective(directive.text, directive.line, directive.indent);
				for (const SongProblem& p : read.problems)
				{
					out.add({DiagnosticSeverity::Error, p.line, p.column, p.message});
				}
			}
		}
	}

	/// @brief 指示の行の words[index] の列 (1 から)
	[[nodiscard]] static std::vector<int> wordColumns(const SongDirectiveLine& directive, const std::vector<std::string>& words)
	{
		std::vector<int> columns;
		std::size_t cursor = 0;
		for (const std::string& word : words)
		{
			const std::size_t found = directive.text.find(word, cursor);
			const std::size_t at = (found == std::string::npos) ? cursor : found;
			cursor = at + word.size();
			columns.push_back(directive.indent + static_cast<int>(at) + 1);
		}
		return columns;
	}

	static void checkHumanizeDirective(const SongDirectiveLine& directive, const std::vector<std::string>& words, SongValidation& out)
	{
		const std::vector<int> columns = wordColumns(directive, words);
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			HumanizeSettings scratch;
			for (const std::string& message : parseHumanizeDirective({words[i]}, scratch).messages)
			{
				out.add({DiagnosticSeverity::Error, directive.line, columns[i], message});
			}
		}
	}

	/// @brief #tail の秒数 (書かなければ ModernSong の既定の 1.5 秒)
	[[nodiscard]] static double tailSecondsOf(const SongTextResult& song)
	{
		double tail = 1.5;
		for (const SongDirectiveLine& directive : song.directives)
		{
			const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
			if (words.size() >= 2 && chip_catalog::lower(words[0]) == "#tail")
			{
				char* end = nullptr;
				const double v = std::strtod(words[1].c_str(), &end);
				if (end != words[1].c_str() && *end == '\0')
				{
					tail = v;
				}
			}
		}
		return tail;
	}

	/// @brief 名前付きの #reverb (name=、type=conv、ir=、preset=、lpf=、duck= など) を読む。従来の書き方の行は調べない
	static void checkReverbDirective(const SongDirectiveLine& directive, const std::vector<std::string>& words, double tail,
		std::set<std::string>& names, SongValidation& out)
	{
		const ReverbDirective parsed = ReverbDirectiveParser::parse(words);
		if (parsed.kind != ReverbDirective::Kind::Named)
		{
			return;
		}
		const std::vector<int> columns = wordColumns(directive, words);
		for (const ReverbDirective::Message& message : parsed.messages)
		{
			out.add({DiagnosticSeverity::Error, directive.line, columns[std::min(message.word, columns.size() - 1)], message.text});
		}
		const std::string& name = parsed.settings.name;
		if (!parsed.messages.empty() || name.empty())
		{
			return;
		}
		if (!names.insert(name).second)
		{
			std::size_t at = 1;
			for (std::size_t i = 1; i < words.size(); ++i)
			{
				if (send_names::reverbNameOf({words[0], words[i]}) == name)
				{
					at = i;
				}
			}
			out.add({DiagnosticSeverity::Error, directive.line, columns[at], "名前 '" + name + "' の #reverb が 2 回書かれています"});
		}
		const SynthIrSettings& synth = parsed.settings.synth;
		const float longest = std::min(std::max({synth.rt60, synth.rtLow, synth.rtHigh}), synth.resolvedLength());
		if (parsed.settings.engine == ReverbEngine::Convolution && parsed.settings.irPath.empty() && static_cast<double>(longest) > tail)
		{
			out.add({DiagnosticSeverity::Warning, directive.line, columns[0],
				"残響時間 " + std::to_string(longest).substr(0, std::to_string(longest).find('.') + 3) + " 秒が #tail の " + std::to_string(tail).substr(0, std::to_string(tail).find('.') + 3)
				+ " 秒より長いので、最後の音のあとの残響が途中で切れます (#tail を延ばしてください)"});
		}
	}

	/// @brief #group の send= の書き方と、送り先の名前を調べる
	static void checkGroupSend(const SongTextResult& song, const SongDirectiveLine& directive, const std::vector<std::string>& words, SongValidation& out)
	{
		std::vector<std::string> named;
		for (const SongDirectiveLine& other : song.directives)
		{
			std::string n = send_names::reverbNameOf(chip_catalog::splitWords(other.text));
			if (!n.empty())
			{
				named.push_back(std::move(n));
			}
		}
		const std::vector<int> columns = wordColumns(directive, words);
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const std::size_t eq = words[i].find('=');
			if (eq == std::string::npos || chip_catalog::lower(words[i].substr(0, eq)) != "send")
			{
				continue;
			}
			std::vector<EffectSend> sends;
			for (const SongProblem& problem : SongText::parseSends(words[i].substr(eq + 1), sends, directive.line, columns[i]))
			{
				out.add({DiagnosticSeverity::Error, problem.line, problem.column, problem.message});
			}
			for (const EffectSend& send : sends)
			{
				if (!send_names::isBuiltInEffect(send.effect) && std::find(named.begin(), named.end(), send.effect) == named.end())
				{
					out.add({DiagnosticSeverity::Error, directive.line, columns[i],
						"エフェクト '" + send.effect + "' は使えません (reverb、delay、chorus、または #reverb name= で付けた名前)"});
				}
			}
		}
	}

	/// @brief #group の項目を 1 語ずつ読み、読めない値は Error、知らない項目名は Warning として、その語の列に報告する (ModernSongScript と同じ読み取り)
	static void checkGroupDirective(const SongDirectiveLine& directive, const std::vector<std::string>& words, SongValidation& out)
	{
		GroupLofi scratch;
		bool hasDrive = false;
		std::size_t cursor = 0;
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const std::size_t found = directive.text.find(words[i], cursor);
			const std::size_t wordAt = (found == std::string::npos) ? cursor : found;
			cursor = wordAt + words[i].size();
			const int column = directive.indent + static_cast<int>(wordAt) + 1;
			const std::size_t eq = words[i].find('=');
			if (eq == std::string::npos)
			{
				continue;
			}
			const std::string key = chip_catalog::lower(words[i].substr(0, eq));
			if (key == "drive")
			{
				hasDrive = true;
			}
			if (key == "gain" || key == "hpf" || key == "drive" || key == "width" || key == "send")
			{
				continue;
			}
			if (!isGroupLofiKey(key))
			{
				out.add({DiagnosticSeverity::Warning, directive.line, column,
					"#group の '" + key + "=' は知らない項目です (gain、hpf、drive、width、send、sat、os、wow、wowrate、flutter、flutterrate、wander、wanderrate、"
					"bits、srate、crushdither、revsend、revtime、revdamp)。無視されます"});
				continue;
			}
			std::string message;
			applyGroupLofiWord(key, words[i].substr(eq + 1), scratch, message);
			if (!message.empty())
			{
				out.add({DiagnosticSeverity::Error, directive.line, column, message});
			}
		}
		for (const std::string& message : checkGroupLofi(scratch, hasDrive))
		{
			out.add({DiagnosticSeverity::Error, directive.line, directive.indent + 1, message});
		}
	}

	/// @brief FM のトラックの @名前 のうち、#fmvoice で定義されていない物を警告する (定義のある物は、読み取りが @@番号 に直している)
	/// @details @FM0 の記法と @SSG、@RHYTHM は、従来どおりの書き方なので警告しない。定義が無い名前は、音色の指定にならず音符として読まれる。
	static void checkUnknownVoiceNames(const ChipTrackDecl& track, SongValidation& out)
	{
		switch (track.kind)
		{
		case ChipKind::OpnaFm:
		case ChipKind::Opm:
		case ChipKind::Opl:
		case ChipKind::Opl2:
		case ChipKind::Opl3:
			break;
		default:
			return;
		}
		const std::string& src = track.mml;
		std::size_t i = 0;
		while (i < src.size())
		{
			if (src[i] == ';')
			{
				while (i < src.size() && src[i] != '\n')
				{
					++i;
				}
				continue;
			}
			if (src[i] != '@' || i + 1 >= src.size() || std::isalpha(static_cast<unsigned char>(src[i + 1])) == 0)
			{
				++i;
				continue;
			}
			std::size_t end = i + 1;
			while (end < src.size() && (std::isalnum(static_cast<unsigned char>(src[end])) != 0 || src[end] == '_'))
			{
				++end;
			}
			const std::string name = src.substr(i + 1, end - i - 1);
			const std::string lowered = chip_catalog::lower(name);
			if (lowered.compare(0, 2, "fm") != 0 && lowered != "ssg" && lowered != "rhythm")
			{
				const SourceOrigin at = i < track.origins.size() ? track.origins[i] : SourceOrigin{};
				out.add({DiagnosticSeverity::Warning, at.line > 0 ? at.line : track.line, at.column,
					"@" + name + " は #fmvoice で定義されていません (音色の指定にならず、音符として読まれます)"});
			}
			i = end;
		}
	}

	/// @brief #segment と #transition の語を読み、読めない語の列に報告する。区間どうしの参照は、全行を足したあとに調べる
	static void checkAdaptiveDirective(const SongDirectiveLine& directive, AdaptiveSpec& spec, SongValidation& out)
	{
		const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
		const std::vector<AdaptiveMessage> messages = parseAdaptiveDirective(words, spec, directive.line);
		for (const AdaptiveMessage& message : messages)
		{
			std::size_t cursor = 0;
			for (std::size_t i = 0; i <= message.word && i < words.size(); ++i)
			{
				const std::size_t found = directive.text.find(words[i], cursor);
				cursor = (found == std::string::npos) ? cursor : found;
				if (i == message.word)
				{
					break;
				}
				cursor += words[i].size();
			}
			out.add({DiagnosticSeverity::Error, directive.line, directive.indent + static_cast<int>(cursor) + 1, message.text});
		}
	}

	static void checkTrackHumanize(const ChipTrackDecl& track, SongValidation& out)
	{
		if (track.humanizeColumn > 0 && !chip_catalog::isModernKind(track.kind))
		{
			out.add({DiagnosticSeverity::Warning, track.line, track.humanizeColumn,
				"humanize= は、このトラックのチップには効きません (synth、sampler、drums のトラックだけを揺らします)"});
		}
	}

	/// @brief 低い音を、低域を切らずに複製すると、モノラルで遅れた複製と打ち消し合って痩せる
	static void checkDoubleLowNotes(const ChipTrackDecl& track, int lowestMidi, SongValidation& out)
	{
		if (track.doubling.enabled && track.doubling.lowCutHz <= 0.0f && lowestMidi < DOUBLE_LOW_MIDI)
		{
			out.add({DiagnosticSeverity::Warning, track.line, track.doubleColumn,
				"double= で低い音 (" + noteName(lowestMidi) + "、MIDI " + std::to_string(lowestMidi) + ") を複製しています。モノラルで聞くと、遅れた複製と打ち消し合って低域が痩せます。"
				"5 つ目の項目 lowcut (Hz) で複製の低域を切ってください (例: double=12,7,-6,50,150)"});
		}
	}

	/// @brief double= の複製も 1 チャンネルを使う。グループの synth と sampler のトラックが、チャンネルの数を超えないか
	static void checkDoubleChannels(const SongTextResult& song, SongValidation& out)
	{
		struct Count
		{
			std::string group;
			ChipKind kind;
			int used = 0;
			bool reported = false;
			const ChipTrackDecl* lastDouble = nullptr;   ///< ここまでで最後の double= のトラック (溢れた原因として報告する位置)
		};
		std::vector<Count> counts;
		for (std::size_t index = 0; index < song.tracks.size(); ++index)
		{
			const ChipTrackDecl& track = song.tracks[index];
			const bool melodic = (track.kind == ChipKind::Synth || track.kind == ChipKind::Sampler) && !track.rhythm && !track.percussion;
			if (!melodic)
			{
				continue;
			}
			// #part の中の同じ名前のトラックは、部品をまたいで 1 本のトラックなので、最初の 1 つだけを数える
			const bool laterPart = track.part >= 0 && std::any_of(song.tracks.begin(), song.tracks.begin() + static_cast<std::ptrdiff_t>(index),
				[&](const ChipTrackDecl& earlier) { return earlier.part >= 0 && earlier.name == track.name; });
			if (laterPart)
			{
				continue;
			}
			auto it = std::find_if(counts.begin(), counts.end(), [&](const Count& c)
				{
					return c.group == track.group && c.kind == track.kind;
				});
			if (it == counts.end())
			{
				counts.push_back({track.group, track.kind});
				it = counts.end() - 1;
			}
			it->used += track.doubling.enabled ? 2 : 1;
			if (track.doubling.enabled)
			{
				it->lastDouble = &track;
			}
			// パーカッションの 9 番は使えないので、sampler の旋律のチャンネルは 15
			const int capacity = track.kind == ChipKind::Synth ? SynthDevice::CHANNELS : SamplerDevice::CHANNELS - 1;
			if (it->used > capacity && !it->reported && it->lastDouble != nullptr)
			{
				it->reported = true;
				out.add({DiagnosticSeverity::Error, it->lastDouble->line, it->lastDouble->doubleColumn,
					"グループ '" + track.group + "' の " + (track.kind == ChipKind::Synth ? "synth" : "sampler") + " のトラックは、double= の複製を含めて "
					+ std::to_string(it->used) + " 本になり、チャンネルの数 " + std::to_string(capacity) + " を超えます (複製も 1 チャンネルを使います)"});
			}
		}
	}

	/// @param pitches 鳴る順にたどった音の MIDI ノート番号が入る
	static void checkTrack(const SongTextResult& song, const ChipTrackDecl& track, SongValidation& out, std::vector<int>& pitches,
		bool doubleDots)
	{
		checkTrackHumanize(track, out);
		TrackTicks summary;
		summary.name = track.name;
		if (!track.rhythm)
		{
			// リズムの文法は B S H の並びだけを読むため、音符の検査は当てはまらない
			std::vector<MmlParseProblem> dropped;
			const CommandList commands = MmlParser::parse(track.mml, &dropped);
			for (const MmlParseProblem& problem : dropped)
			{
				MmlCommand where;
				where.offset = problem.offset;
				report(song, out, DiagnosticSeverity::Error, whereOf(track, where), problem.message);
			}
			checkLoopSyntax(song, track, commands, out);
			Walk walk(song, track, commands, out, pitches, doubleDots);
			summary.totalTicks = walk.run(summary.loopTick);
			checkDoubleLowNotes(track, walk.lowestMidi(), out);
		}
		out.tracks.push_back(summary);
	}

	static void checkNote(const SongTextResult& song, const ChipTrackDecl& track, const MmlCommand& cmd, int octave,
		const std::optional<NoteRange>& range, bool extended, SongValidation& out)
	{
		const Where where = whereOf(track, cmd);
		if (cmd.extra != 0 && !extended)
		{
			report(song, out, DiagnosticSeverity::Warning, where, "和音は、このトラックのチップでは最初の音だけが鳴ります");
		}
		if (!range || (song.tuning && track.tuned))
		{
			return; // 音律の度数は 12 平均律の音域と対応しない
		}
		const int midi = MmlEventBuilder::keyOf(octave, cmd);
		if (midi < range->low || midi > range->high)
		{
			report(song, out, DiagnosticSeverity::Warning, where,
				"音 " + noteName(midi) + " (MIDI " + std::to_string(midi) + ") は、このチップの音域 "
				+ noteName(range->low) + "〜" + noteName(range->high) + " の外です (音程が半音の半分以上ずれます)");
		}
	}

	[[nodiscard]] static bool isSynthExpressionParam(int id) noexcept
	{
		for (const ModernParamInfo& p : modernSynthExprParamTable())
		{
			if (p.id == id)
			{
				return true;
			}
		}
		return false;
	}

	static void checkParam(const SongTextResult& song, const ChipTrackDecl& track, const MmlCommand& cmd, SongValidation& out)
	{
		const ModernParamInfo* info = findModernParam(cmd.value);
		const bool samplerGlide = track.kind == ChipKind::Sampler && info != nullptr && info->id == modern_param::GLIDE;
		if (info != nullptr && track.kind != ChipKind::Synth && isSynthExpressionParam(info->id) && !samplerGlide)
		{
			report(song, out, DiagnosticSeverity::Warning, whereOf(track, cmd),
				std::string("X") + info->name + " は synth のトラックだけに効きます (このトラックでは何も起きません)");
			return;
		}
		if (info != nullptr && track.kind != ChipKind::Sampler
			&& (cmd.value == modern_param::PEDAL || cmd.value == modern_param::VELCUT || cmd.value == modern_param::MODENV))
		{
			report(song, out, DiagnosticSeverity::Warning, whereOf(track, cmd),
				std::string("X") + info->name + " は chip=sampler のトラックだけに効きます (このトラックでは捨てられます)");
			return;
		}
		if (info == nullptr || info->choices != nullptr)
		{
			return;
		}
		const auto outside = [info](int v)
		{
			return v != modern_param::FROM_CURRENT && (v < info->minValue || v > info->maxValue);
		};
		for (const int value : {cmd.extra, cmd.extra2})
		{
			if (outside(value))
			{
				report(song, out, DiagnosticSeverity::Warning, whereOf(track, cmd),
					std::string("X") + info->name + " の値 " + std::to_string(value) + " は "
					+ std::to_string(info->minValue) + "〜" + std::to_string(info->maxValue) + " の外です (範囲に丸められます)");
				return;
			}
		}
	}

	static void checkLoopPoints(const SongTextResult& song, SongValidation& out)
	{
		const TrackTicks* first = nullptr;
		for (const TrackTicks& t : out.tracks)
		{
			if (t.loopTick >= 0 && (first == nullptr || t.loopTick < first->loopTick))
			{
				first = &t; // 曲全体が戻るのは、いちばん早い $。同じ位置なら先のトラック
			}
		}
		if (first == nullptr)
		{
			return;
		}
		std::vector<SongDiagnostic> found;
		for (std::size_t i = 0; i < out.tracks.size(); ++i)
		{
			const TrackTicks& t = out.tracks[i];
			const ChipTrackDecl& decl = song.tracks[i];
			if (decl.rhythm)
			{
				continue;
			}
			if (t.loopTick < 0)
			{
				found.push_back({DiagnosticSeverity::Warning, decl.line, 0,
					"トラック '" + t.name + "' に $ がありません (トラック '" + first->name + "' の $ で曲全体が戻ります)"});
			}
			else if (t.loopTick != first->loopTick)
			{
				found.push_back({DiagnosticSeverity::Warning, decl.line, 0,
					"トラック '" + t.name + "' の $ は " + std::to_string(t.loopTick) + " tick で、トラック '" + first->name + "' の "
					+ std::to_string(first->loopTick) + " tick と違います (曲が戻るのは、いちばん早い $ です)"});
			}
			if (t.totalTicks != first->totalTicks)
			{
				found.push_back({DiagnosticSeverity::Warning, decl.line, 0,
					"トラック '" + t.name + "' の長さ " + std::to_string(t.totalTicks) + " tick が、トラック '" + first->name + "' の "
					+ std::to_string(first->totalTicks) + " tick と違います (ループすると、戻るたびに音がずれます)"});
			}
		}
		for (SongDiagnostic& d : found)
		{
			out.add(std::move(d));
		}
	}

	/// @brief 音程のあるトラックか (ドラム、ノイズ、パーカッションは音の高さを持たない)
	[[nodiscard]] static bool hasPitch(const ChipTrackDecl& track)
	{
		if (track.rhythm)
		{
			return false;
		}
		switch (track.kind)
		{
		case ChipKind::Drums:
		case ChipKind::OpnaRhythm:
			return false;
		case ChipKind::Sampler: return !track.percussion;
		case ChipKind::Sn76489: return track.channel != Sn76489Driver::NOISE_CHANNEL;
		case ChipKind::Ay8910: return !(track.voiceGiven && track.voice == 1);
		case ChipKind::Nes: return track.channel != NesApuDriver::NOISE;
		case ChipKind::GameBoy: return track.channel != GbApuDriver::NOISE;
		case ChipKind::Sid:
		case ChipKind::Sid8580:
			return !(track.voiceGiven && track.voice == 4);
		default:
			return true;
		}
	}

	[[nodiscard]] static int medianOf(std::vector<int> values)
	{
		std::sort(values.begin(), values.end());
		return values[values.size() / 2];
	}

	/// @brief 音の中央値が 41 Hz (O1 E) より低いトラックを知らせる
	static void checkLowKey(const SongTextResult& song, const std::vector<std::vector<int>>& pitches, SongValidation& out)
	{
		for (std::size_t i = 0; i < song.tracks.size(); ++i)
		{
			const ChipTrackDecl& track = song.tracks[i];
			if (!hasPitch(track) || pitches[i].size() < MIN_NOTES_FOR_KEY)
			{
				continue;
			}
			const int median = medianOf(pitches[i]);
			if (median >= LOW_KEY_LIMIT_MIDI)
			{
				continue;
			}
			out.add({DiagnosticSeverity::Warning, track.line, 0,
				"トラック '" + track.name + "' の音の中央値 " + noteName(median) + " (MIDI " + std::to_string(median) + "、"
				+ std::to_string(static_cast<int>(std::lround(targetHz(median)))) + " Hz) は、41 Hz (" + noteName(LOW_KEY_LIMIT_MIDI)
				+ ") より低く、小さなスピーカーでは基音が鳴りません (1 オクターブ上げるか、倍音を足してください)"});
		}
	}

	/// @brief 低域 (C3 より下) に音を置くトラックか。ドラムはキックを含むもの
	[[nodiscard]] static bool occupiesLowBand(const ChipTrackDecl& track, const std::vector<int>& pitches)
	{
		if (track.rhythm)
		{
			return track.mml.find_first_of("Bb") != std::string::npos;
		}
		if (track.kind == ChipKind::OpnaRhythm)
		{
			return true;
		}
		if (track.kind == ChipKind::Drums)
		{
			return track.drum == 0 || track.drum == -1;
		}
		if (!hasPitch(track) || pitches.size() < 2)
		{
			return false;
		}
		const auto low = std::count_if(pitches.begin(), pitches.end(), [](int midi) { return midi < LOW_BAND_LIMIT_MIDI; });
		return static_cast<std::size_t>(low) * 2 >= pitches.size();
	}

	/// @brief 指示の行から読む、#group のハイパスと #duck のつながり
	struct LowBandDirectives
	{
		std::map<std::string, float> hpf;                                      ///< グループ名 -> hpf= の Hz
		std::vector<std::pair<std::vector<std::string>, std::string>> ducks;   ///< (target= のグループ、by=)
	};

	[[nodiscard]] static std::vector<std::string> splitTargets(const std::string& text)
	{
		std::vector<std::string> targets;
		std::string current;
		for (const char c : text + ",")
		{
			if (c == ',')
			{
				if (!current.empty())
				{
					targets.push_back(current);
				}
				current.clear();
			}
			else
			{
				current += c;
			}
		}
		return targets;
	}

	[[nodiscard]] static LowBandDirectives readLowBandDirectives(const SongTextResult& song)
	{
		LowBandDirectives found;
		for (const SongDirectiveLine& directive : song.directives)
		{
			const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
			if (words.empty())
			{
				continue;
			}
			const std::string name = chip_catalog::lower(words[0]);
			std::string positional;
			std::map<std::string, std::string> args;
			for (std::size_t i = 1; i < words.size(); ++i)
			{
				const auto eq = words[i].find('=');
				if (eq == std::string::npos)
				{
					if (positional.empty())
					{
						positional = words[i];
					}
				}
				else
				{
					args[chip_catalog::lower(words[i].substr(0, eq))] = words[i].substr(eq + 1);
				}
			}
			if (name == "#group" && !positional.empty() && args.count("hpf") != 0)
			{
				found.hpf[positional] = std::strtof(args["hpf"].c_str(), nullptr);
			}
			else if (name == "#duck" && args.count("target") != 0 && args.count("by") != 0)
			{
				found.ducks.emplace_back(splitTargets(args["target"]), args["by"]);
			}
		}
		return found;
	}

	/// @brief C3 より下に音を置くグループが 2 つ以上あり、#duck でつながらず、hpf= も無いものを知らせる
	static void checkLowOverlap(const SongTextResult& song, const std::vector<std::vector<int>>& pitches, SongValidation& out)
	{
		const LowBandDirectives directives = readLowBandDirectives(song);
		std::vector<std::string> groups;   // 低域に音を置くグループ (トラックの出てきた順)
		std::map<std::string, int> firstLine;
		for (std::size_t i = 0; i < song.tracks.size(); ++i)
		{
			const ChipTrackDecl& track = song.tracks[i];
			const auto cut = directives.hpf.find(track.group);
			if ((cut != directives.hpf.end() && cut->second >= LOW_BAND_HPF_HZ) || !occupiesLowBand(track, pitches[i]))
			{
				continue;
			}
			if (firstLine.emplace(track.group, track.line).second)
			{
				groups.push_back(track.group);
			}
		}

		// by= はトラック名かグループ名。グループ名に直す
		const auto groupOf = [&song](const std::string& name)
		{
			for (const ChipTrackDecl& track : song.tracks)
			{
				if (track.name == name || track.group == name)
				{
					return track.group;
				}
			}
			return name;
		};
		const auto linked = [&](const std::string& a, const std::string& b)
		{
			for (const auto& [targets, by] : directives.ducks)
			{
				const std::string source = groupOf(by);
				const bool aTarget = std::find(targets.begin(), targets.end(), a) != targets.end();
				const bool bTarget = std::find(targets.begin(), targets.end(), b) != targets.end();
				if ((aTarget && source == b) || (bTarget && source == a))
				{
					return true;
				}
			}
			return false;
		};
		for (std::size_t i = 0; i < groups.size(); ++i)
		{
			for (std::size_t j = i + 1; j < groups.size(); ++j)
			{
				if (linked(groups[i], groups[j]))
				{
					continue;
				}
				out.add({DiagnosticSeverity::Warning, firstLine[groups[j]], 0,
					"グループ '" + groups[i] + "' と '" + groups[j] + "' はどちらも " + noteName(LOW_BAND_LIMIT_MIDI)
					+ " (130 Hz) より下に音があり、低域が重なります (#duck でどちらかを譲るか、片方に #group の hpf= を付けてください)"});
			}
		}
	}

	/// @brief #sfz の宣言と sfz= の突き合わせ (ファイルは開かない)。宣言の重複と、使われない宣言を報告する
	static void checkSfz(const SongTextResult& song, SongValidation& out)
	{
		std::vector<std::pair<std::string, SongDirectiveLine>> declared;
		for (const SongDirectiveLine& directive : song.directives)
		{
			const std::vector<std::string> words = chip_catalog::splitWords(directive.text);
			if (words.empty() || chip_catalog::lower(words[0]) != "#sfz")
			{
				continue;
			}
			const SfzDirective read = parseSfzDirective(directive.text, directive.line, directive.indent);
			if (!read.problems.empty() || read.name.empty())
			{
				continue;
			}
			const bool dup = std::any_of(declared.begin(), declared.end(), [&](const auto& d) { return d.first == read.name; });
			if (dup)
			{
				out.add({DiagnosticSeverity::Error, directive.line, read.nameColumn, "#sfz の名前 '" + read.name + "' は、すでに使われています"});
				continue;
			}
			declared.emplace_back(read.name, directive);
		}
		for (const ChipTrackDecl& track : song.tracks)
		{
			if (!track.sfz.empty() && !std::any_of(declared.begin(), declared.end(), [&](const auto& d) { return d.first == track.sfz; }))
			{
				out.add({DiagnosticSeverity::Error, track.line, track.sfzColumn,
					"sfz '" + track.sfz + "' は #sfz で宣言されていません (#sfz name=" + track.sfz + " path=... を書きます)"});
			}
		}
		for (const auto& [name, directive] : declared)
		{
			const bool used = std::any_of(song.tracks.begin(), song.tracks.end(), [&](const ChipTrackDecl& t) { return t.sfz == name; });
			if (!used)
			{
				out.add({DiagnosticSeverity::Warning, directive.line, directive.indent + 1, "#sfz '" + name + "' はどのトラックにも使われていません"});
			}
		}
	}

	static void checkUnused(const SongTextResult& song, SongValidation& out)
	{
		checkSfz(song, out);
		for (const MacroDef& m : song.definitions.macros())
		{
			if (m.uses == 0)
			{
				out.add({DiagnosticSeverity::Warning, m.at.line, m.at.column,
					"マクロ '" + m.name + "' は使われていません"});
			}
		}
		for (const VariableDef& v : song.definitions.variables())
		{
			if (v.uses == 0)
			{
				out.add({DiagnosticSeverity::Warning, v.at.line, v.at.column,
					"変数 '" + v.name + "' は使われていません"});
			}
		}
	}
};

} // namespace mitiru_mml
