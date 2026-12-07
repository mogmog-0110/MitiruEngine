#pragma once
/// @file MmlEventBuilder.hpp
/// @brief MML のコマンド列を、チップに依存しないタイムラインのイベントに変える
/// @details チャンネルの能力 (ChannelCaps) だけを見て表現を選ぶ。FM か SSG かといったチップの
///          知識は持たない。従来 OpnaSequencer が持っていた変換をチップ非依存にしたもの。

#include <mitiru_mml/ChipDriver.hpp>
#include <mitiru_mml/FmVoiceDef.hpp>
#include <mitiru_mml/MmlParser.hpp>
#include <mitiru_mml/MmlTypes.hpp>
#include <mitiru_mml/ModernTrackState.hpp>
#include <mitiru_mml/TimeMarks.hpp>
#include <mitiru_mml/Timeline.hpp>
#include <mitiru_mml/Tuning.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace mitiru_mml
{

/// @brief トラック 1 本の宛先
struct TrackTarget
{
	std::uint32_t track = 0;   ///< トラック番号 (イベントの順序に使う)
	std::uint32_t chip = 0;    ///< 宛先のチップ番号
	int channel = 0;           ///< 宛先のチャンネル番号 (Driver が決めた連番)
	ChannelCaps caps;          ///< そのチャンネルの能力
	std::shared_ptr<const Tuning> tuning; ///< 微分音の音律。あれば NoteOn と Pitch の鍵を最も近い 12 平均律の鍵と detune100 に直す
	bool extended = false;     ///< 拡張文法 (@n の音色、X、和音、アルペジオ、Q) を有効にする。caps.extendedSyntax が true のチャンネルでは自動で有効
	bool doubleDots = false;   ///< 付点を 2 つまで数える (C4.. = 1.75 倍)。false なら 2 つ目の付点は今までどおり数えない
	std::int64_t initialTempoMicro = 120000000;  ///< T>150:4 のように起点を書かないランプの、同じトラックに T がまだ無いときの起点 (百万分の 1 BPM 単位)
};

/// @brief MML からイベント列を作る
class MmlEventBuilder
{
public:
	/// @brief tick の基準 (四分音符あたり)
	static constexpr int TICKS_PER_QUARTER = static_cast<int>(TickClock::TICKS_PER_QUARTER);

	/// @brief ループコマンド ([ ]N) を展開する
	[[nodiscard]] static CommandList expandLoops(const CommandList& cmds)
	{
		CommandList result;
		std::vector<std::size_t> loopStack;

		for (std::size_t i = 0; i < cmds.size(); ++i)
		{
			if (cmds[i].type == CommandType::LoopStart)
			{
				loopStack.push_back(result.size());
			}
			else if (cmds[i].type == CommandType::LoopEnd)
			{
				if (!loopStack.empty())
				{
					const std::size_t startIdx = loopStack.back();
					loopStack.pop_back();
					const int repeatCount = std::max(1, cmds[i].value) - 1;
					const std::size_t bodyLen = result.size() - startIdx;
					for (int r = 0; r < repeatCount; ++r)
					{
						for (std::size_t j = 0; j < bodyLen; ++j)
						{
							result.push_back(result[startIdx + j]);
						}
					}
				}
			}
			else
			{
				result.push_back(cmds[i]);
			}
		}
		return result;
	}

	/// @brief 音符の鍵 (MIDI のノート番号)。N<鍵> はオクターブによらず鍵そのもの
	[[nodiscard]] static int keyOf(int octave, const MmlCommand& cmd) noexcept
	{
		return cmd.absoluteKey >= 0 ? cmd.absoluteKey : (octave + 1) * 12 + cmd.value;
	}

	/// @brief 音長値を tick 数に変える
	/// @param lengthVal L 値 (1=全音符、4=四分音符、8=八分音符 ...)
	[[nodiscard]] static int lengthToTicks(int lengthVal, bool dotted) noexcept
	{
		return lengthToTicksDots(lengthVal, dotted ? 1 : 0);
	}

	/// @brief 付点の数 (0〜2) を指定する版。付点 1 つは 3/2 倍、2 つは 7/4 倍で、tick で割り切れないときは切り捨てる
	[[nodiscard]] static int lengthToTicksDots(int lengthVal, int dots) noexcept
	{
		if (lengthVal <= 0) lengthVal = 4;
		int ticks = (TICKS_PER_QUARTER * 4) / lengthVal;
		if (dots == 1)
		{
			ticks = ticks * 3 / 2;
		}
		else if (dots >= 2)
		{
			ticks = ticks * 7 / 4;
		}
		return std::max(1, ticks);
	}

	/// @brief 音符か休符の長さ (tick)。音長を書かなければ L の長さと付点を使い、音符に書いた付点は、その上に足す
	/// @param doubleDots false なら付点は最大 1 つ (従来どおり、2 つ目は数えない)
	[[nodiscard]] static int noteTicks(const MmlCommand& cmd, int defaultLength, int defaultDots, bool doubleDots) noexcept
	{
		const bool explicitLength = cmd.duration > 0;
		const int own = cmd.dotted ? (cmd.doubleDotted ? 2 : 1) : 0;
		const int dots = std::min((explicitLength ? 0 : defaultDots) + own, doubleDots ? 2 : 1);
		return lengthToTicksDots(explicitLength ? cmd.duration : defaultLength, dots);
	}

	/// @brief 旋律用の MML (音符、休符、T O L V ...) をイベント列にする
	/// @details 同じ tick のイベントの並びは、作った順 (order) が決める。
	/// @param endTick 渡すと、末尾の休符まで含めたトラックの長さ (tick) を書き込む。最後のイベントの tick とは限らない
	/// @param marks 渡すと、拍子 (M7/8) と時間の速さ (Xrate=) の変更を、MML の中の tick の位置つきで書き込む。イベントの列には入らない
	[[nodiscard]] static std::vector<SeqEvent> fromMelodic(
		const CommandList& commands, const TrackTarget& target, std::int64_t* endTick = nullptr, TrackTimeMarks* marks = nullptr)
	{
		Sink sink(target);
		int currentTick = 0;
		int octave = 4;
		int defaultLength = 4;
		int defaultDots = 0;
		std::int64_t tempoMicro = target.initialTempoMicro;
		int volume = 12;
		int velocity = -1;            // ノート毎ベロシティ。-1 は未設定
		bool inCrescendo = false;
		bool inDecrescendo = false;
		int crescStartVol = 0;
		int crescNoteCount = 0;
		bool inGrace = false;
		std::vector<MmlCommand> graceNotes;
		int prevMidiNote = -1;        // レガートとポルタメントの起点
		bool voiceHeld = false;       // Xglide のレガート: 次の音へ音程を動かすために、キーオフを置かずに鳴らしている
		int ssgEnvShape = -1;         // ハードウェアエンベロープの形状。-1 は未設定
		int ssgEnvPeriod = 0;
		const bool extended = target.extended || target.caps.extendedSyntax;
		ModernTrackState ext(mixSeed(target.track, target.chip, static_cast<std::uint32_t>(target.channel)));
		const auto emitRaw = [&sink](int tick, SeqEventType type, int channel, int a, int b, int c)
		{
			sink.emit(tick, type, channel, a, b, c);
		};

		for (std::size_t i = 0; i < commands.size(); ++i)
		{
			const auto& cmd = commands[i];

			switch (cmd.type)
			{
			case CommandType::Tempo:
				emitTempo(sink, currentTick, cmd, tempoMicro);
				break;

			case CommandType::Meter:
				if (marks != nullptr && cmd.value > 0)
				{
					marks->meters.push_back({currentTick, cmd.value});
				}
				break;

			case CommandType::Octave:
				octave = std::clamp(cmd.value, 1, 8);
				break;

			case CommandType::OctaveUp:
				octave = std::min(8, octave + 1);
				break;

			case CommandType::OctaveDown:
				octave = std::max(1, octave - 1);
				break;

			case CommandType::Length:
				defaultLength = std::max(1, cmd.value);
				defaultDots = cmd.dotted ? (cmd.doubleDotted ? 2 : 1) : 0;
				break;

			case CommandType::Volume:
				volume = std::clamp(cmd.value, 0, 15);
				sink.emit(currentTick, SeqEventType::Volume, sink.channel(), volume);
				break;

			case CommandType::Velocity:
				velocity = std::clamp(cmd.value, 0, 15);
				break;

			case CommandType::CrescStart:
				inCrescendo = true;
				inDecrescendo = false;
				crescStartVol = volume;
				crescNoteCount = 0;
				break;

			case CommandType::DecrescStart:
				inDecrescendo = true;
				inCrescendo = false;
				crescStartVol = volume;
				crescNoteCount = 0;
				break;

			case CommandType::GraceStart:
				inGrace = true;
				graceNotes.clear();
				break;

			case CommandType::GraceEnd:
				inGrace = false;
				break;

			case CommandType::SsgEnvelope:
				ssgEnvShape = cmd.value;
				ssgEnvPeriod = cmd.extra;
				break;

			case CommandType::Pan:
				sink.emit(currentTick, SeqEventType::Pan, sink.channel(), cmd.value);
				break;

			case CommandType::LoopPoint:
				sink.emit(currentTick, SeqEventType::LoopPoint, 0);
				break;

			case CommandType::Waveform:
				if (extended)
				{
					sink.emit(currentTick, SeqEventType::Voice, sink.channel(), cmd.value);
				}
				break;

			case CommandType::FmVoiceSlot:
				if (!extended)
				{
					sink.emit(currentTick, SeqEventType::Voice, sink.channel(), FM_CUSTOM_VOICE_BASE + cmd.value);
				}
				break;

			case CommandType::Param:
				if (cmd.value == modern_param::RATE)
				{
					if (marks != nullptr)
					{
						marks->rates.push_back({currentTick, cmd.extra});
					}
					break;
				}
				if (extended)
				{
					ext.applyParam(emitRaw, currentTick, sink.channel(), cmd);
				}
				break;

			case CommandType::Quantize:
				if (extended)
				{
					ext.setQuantize(cmd.value);
				}
				break;

			case CommandType::Note:
			{
				// グレースノート収集中は一時バッファに貯める
				if (inGrace)
				{
					graceNotes.push_back(cmd);
					break;
				}

				int totalTicks = noteTicks(cmd, defaultLength, defaultDots, target.doubleDots);

				// Xglide が 0 より大きい synth のトラックの単音は、タイとポルタメントを音程の移動で表す (別の枝で作る)
				const bool glideNote = extended && sink.caps().glideParam && ext.glideOn() && !ext.arpOn()
					&& cmd.extra == 0 && graceNotes.empty();
				std::size_t glideLast = i;
				bool glideConnectOut = false;
				if (glideNote)
				{
					// 隣り合う同じ音程のタイは、1 つの長い音にする
					while (commands[glideLast].tied && glideLast + 1 < commands.size()
						&& commands[glideLast + 1].type == CommandType::Note && commands[glideLast + 1].extra == 0
						&& commands[glideLast + 1].value == cmd.value && !commands[glideLast + 1].portamento)
					{
						++glideLast;
						totalTicks += noteTicks(commands[glideLast], defaultLength, defaultDots, target.doubleDots);
					}
					const NextNote next = findNextNote(commands, glideLast + 1, octave);
					if (next.cmd != nullptr && next.cmd->extra == 0)
					{
						const int here = keyOf(octave, cmd);
						glideConnectOut = next.cmd->portamento || (commands[glideLast].tied && next.midi != here);
					}
				}

				// レガート: タイが付いていて、次のコマンドが異なる音程の音符
				bool isLegato = false;
				if (!glideNote && cmd.tied && i + 1 < commands.size())
				{
					const auto& next = commands[i + 1];
					if (next.type == CommandType::Note && next.value != cmd.value)
					{
						isLegato = true;
					}
				}

				// 同じ音程のタイは、持続時間を足していく
				if (!isLegato && !glideNote)
				{
					std::size_t j = i;
					while (j < commands.size() && commands[j].tied && j + 1 < commands.size())
					{
						++j;
						if (commands[j].type == CommandType::Note)
						{
							if (commands[j].value != cmd.value)
							{
								--j;
								isLegato = true;
								break;
							}
							totalTicks += noteTicks(commands[j], defaultLength, defaultDots, target.doubleDots);
						}
					}
					if (!isLegato) i = j;
				}

				const int midiNote = keyOf(octave, cmd);

				// クレッシェンド/デクレッシェンド中は音量を段階的に変える
				if (inCrescendo || inDecrescendo)
				{
					++crescNoteCount;
					const int targetVol = inCrescendo ? 15 : 0;
					int curVol = crescStartVol + (targetVol - crescStartVol)
						* crescNoteCount / std::max(1, crescNoteCount + 2);
					curVol = std::clamp(curVol, 0, 15);
					sink.emit(currentTick, SeqEventType::Volume, sink.channel(), curVol);
				}

				// ノート毎ベロシティは、その 1 音だけ音量を変える
				if (velocity >= 0)
				{
					sink.emit(currentTick, SeqEventType::Volume, sink.channel(), velocity);
					velocity = -1;
				}

				if (glideNote)
				{
					const int ticks = std::max(1, totalTicks);
					if (voiceHeld)
					{
						sink.emit(currentTick, SeqEventType::Pitch, sink.channel(), midiNote);
					}
					else
					{
						sink.emit(currentTick, SeqEventType::NoteOn, sink.channel(), midiNote, volume);
					}
					if (!glideConnectOut)
					{
						sink.emit(currentTick + ext.gateTicks(ticks), SeqEventType::NoteOff, sink.channel());
					}
					voiceHeld = glideConnectOut;
					prevMidiNote = midiNote;
					currentTick += ticks;
					i = glideLast;
					break;
				}
				if (voiceHeld)
				{
					// 次の音がグライドで受けられないとき (Xglide=0 や和音) は、ここで離す
					sink.emit(currentTick, SeqEventType::NoteOff, sink.channel());
					voiceHeld = false;
				}

				// グレースノートは、直前に貯めた音を 32 分音符で先に鳴らす
				int graceTickTotal = 0;
				if (!graceNotes.empty())
				{
					const int graceLen = 32;
					for (const auto& gn : graceNotes)
					{
						const int gTicks = lengthToTicks(graceLen, false);
						const int gMidi = keyOf(octave, gn);
						sink.emit(currentTick, SeqEventType::NoteOn, sink.channel(), gMidi, volume);
						sink.emit(currentTick + std::max(1, gTicks - 1), SeqEventType::NoteOff, sink.channel());
						currentTick += gTicks;
						graceTickTotal += gTicks;
					}
					graceNotes.clear();
				}

				const int mainTicks = std::max(1, totalTicks - graceTickTotal);
				const int gateTicks = std::max(1, mainTicks - 1);
				const bool canSlide = sink.caps().pitchSlide && prevMidiNote >= 0;

				if (cmd.portamento && canSlide)
				{
					// ポルタメントは、音程だけを変えるイベントの列で表す (キーオンはしない)
					const int steps = 6;
					const int slideTicks = std::min(gateTicks / 2, steps * 2);
					const int tickPerStep = std::max(1, slideTicks / steps);
					for (int s = 0; s < steps; ++s)
					{
						const float t = static_cast<float>(s + 1) / static_cast<float>(steps);
						const int interpNote = prevMidiNote
							+ static_cast<int>(t * static_cast<float>(midiNote - prevMidiNote));
						sink.emit(currentTick + s * tickPerStep, SeqEventType::Pitch, sink.channel(), interpNote);
					}
				}
				else if (isLegato && canSlide)
				{
					sink.emit(currentTick, SeqEventType::Pitch, sink.channel(), midiNote);
				}
				else if (extended)
				{
					ext.emitNote(emitRaw, currentTick, sink.channel(), midiNote, cmd.extra, volume, mainTicks);
				}
				else
				{
					if (sink.caps().hardwareEnvelope && ssgEnvShape >= 0)
					{
						sink.emit(currentTick, SeqEventType::Param, sink.channel(),
							chip_param::ENVELOPE, ssgEnvShape, ssgEnvPeriod);
					}
					sink.emit(currentTick, SeqEventType::NoteOn, sink.channel(), midiNote, volume);
					sink.emit(currentTick + gateTicks, SeqEventType::NoteOff, sink.channel());
				}

				prevMidiNote = midiNote;
				currentTick += mainTicks;
				break;
			}

			case CommandType::Rest:
			{
				currentTick += noteTicks(cmd, defaultLength, defaultDots, target.doubleDots);
				inCrescendo = false;
				inDecrescendo = false;
				break;
			}

			default:
				break;
			}
		}

		if (endTick != nullptr)
		{
			*endTick = currentTick;
		}
		return sink.take();
	}

	/// @brief リズム用の MML (B=キック S=スネア H=ハイハット F=タム Y=シンバル I=リムショット R=休符) を
	///        イベント列にする
	/// @param drumChannelBase ドラム d (0〜5) を鳴らすチャンネル番号は drumChannelBase + d
	/// @param endTick fromMelodic と同じ
	[[nodiscard]] static std::vector<SeqEvent> fromRhythm(
		std::string_view mml, const TrackTarget& target, int drumChannelBase, std::int64_t* endTick = nullptr)
	{
		Sink sink(target);
		int currentTick = 0;
		int defaultLength = 8;

		std::size_t pos = 0;
		while (pos < mml.size())
		{
			const char c = mml[pos];

			if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
			{
				++pos;
				continue;
			}

			if (c == 'T' || c == 't')
			{
				++pos;
				const int val = readInt(mml, pos, 120);
				sink.emit(currentTick, SeqEventType::Tempo, 0, std::clamp(val, 20, 300));
				continue;
			}

			if (c == 'L' || c == 'l')
			{
				++pos;
				defaultLength = std::max(1, readInt(mml, pos, 8));
				continue;
			}

			int drumInst = -1;
			if (c == 'B' || c == 'b') drumInst = 0;
			else if (c == 'S' || c == 's') drumInst = 1;
			else if (c == 'H' || c == 'h') drumInst = 2;
			else if (c == 'F' || c == 'f') drumInst = 3; // T はテンポと衝突するので、タムは F
			else if (c == 'Y' || c == 'y') drumInst = 4;
			else if (c == 'I' || c == 'i') drumInst = 5;

			if (drumInst >= 0)
			{
				++pos;
				int len = readInt(mml, pos, 0);
				bool dotted = false;
				if (pos < mml.size() && mml[pos] == '.')
				{
					dotted = true;
					++pos;
				}
				if (len == 0) len = defaultLength;
				const int ticks = lengthToTicks(len, dotted);

				const int channel = drumChannelBase + drumInst;
				sink.emit(currentTick, SeqEventType::NoteOn, channel, 0, 15);
				sink.emit(currentTick + 2, SeqEventType::NoteOff, channel); // 2 tick 後に自動でキーオフ
				currentTick += ticks;
				continue;
			}

			if (c == 'R' || c == 'r')
			{
				++pos;
				int len = readInt(mml, pos, 0);
				bool dotted = false;
				if (pos < mml.size() && mml[pos] == '.')
				{
					dotted = true;
					++pos;
				}
				if (len == 0) len = defaultLength;
				currentTick += lengthToTicks(len, dotted);
				continue;
			}

			++pos; // 不明な文字は読み飛ばす
		}

		if (endTick != nullptr)
		{
			*endTick = currentTick;
		}
		return sink.take();
	}

private:
	static constexpr std::int64_t MICRO = 1000000;
	static constexpr std::int64_t MIN_TEMPO_MICRO = 20 * MICRO;
	static constexpr std::int64_t MAX_TEMPO_MICRO = 300 * MICRO;

	[[nodiscard]] static std::int64_t clampTempoMicro(std::int64_t micro) noexcept
	{
		return std::clamp(micro, MIN_TEMPO_MICRO, MAX_TEMPO_MICRO);
	}

	/// @brief 四捨五入の割り算 (負の数は 0 から遠ざかる向きに丸める)
	[[nodiscard]] static std::int64_t divRound(std::int64_t numerator, std::int64_t denominator) noexcept
	{
		return numerator >= 0 ? (numerator + denominator / 2) / denominator : -((-numerator + denominator / 2) / denominator);
	}

	template <class SinkT>
	static void emitTempoValue(SinkT& sink, int tick, std::int64_t micro)
	{
		sink.emit(tick, SeqEventType::Tempo, 0, static_cast<int>(micro / MICRO), static_cast<int>(micro % MICRO));
	}

	/// @brief T のコマンド 1 つを Tempo のイベントにする
	/// @details ランプは、tick ごとの Tempo のイベントの並びにする (1 tick の長さはその tick の中で一定)。
	///          各 tick の値は、その tick の真ん中の位置の直線上の値にして、ランプ全体の時間が直線の積分に近くなるようにする。
	///          ランプの終わりの tick で、目標の値を置く。tempoMicro には、このコマンドのあとのテンポを返す。
	template <class SinkT>
	static void emitTempo(SinkT& sink, int tick, const MmlCommand& cmd, std::int64_t& tempoMicro)
	{
		const std::int64_t start = clampTempoMicro(cmd.extra < 0 ? tempoMicro
			: static_cast<std::int64_t>(cmd.value) * MICRO + cmd.extra);
		if (cmd.extra2 == 0 || (cmd.duration <= 0 && cmd.extra3 <= 0))
		{
			emitTempoValue(sink, tick, start);
			tempoMicro = start;
			return;
		}
		const std::int64_t target = clampTempoMicro(cmd.extra2);
		std::int64_t previous = -1;
		int endOffset = 0;
		if (cmd.duration > 0)
		{
			const std::int64_t ticks = cmd.duration;
			for (std::int64_t k = 0; k < ticks; ++k)
			{
				const std::int64_t value = start + divRound((target - start) * (2 * k + 1), 2 * ticks);
				if (value != previous)
				{
					emitTempoValue(sink, tick + static_cast<int>(k), value);
					previous = value;
				}
			}
			endOffset = cmd.duration;
		}
		else
		{
			// 秒で書いたランプ: BPM が時間に対して直線。1 tick の長さは、その tick の真ん中の時刻のテンポで決める
			const double total = static_cast<double>(cmd.extra3) * 1.0e6;   // ナノ秒
			const double slope = static_cast<double>(target - start) / total;
			double elapsed = 0.0;
			const auto tickNanos = [](double micro) { return 1.25e15 / micro; };
			int k = 0;
			const int limit = 48 * 3600 * 10;
			// 終わりの tick は、長さの真ん中が指定の秒数を過ぎない最後の tick の次 (指定の秒数に最も近い tick の境目)
			while (k < limit)
			{
				const double first = static_cast<double>(start) + slope * elapsed;
				if (elapsed + tickNanos(first) * 0.5 >= total)
				{
					break;
				}
				const double middle = std::min(elapsed + tickNanos(first) * 0.5, total);
				const std::int64_t value = clampTempoMicro(static_cast<std::int64_t>(std::llround(static_cast<double>(start) + slope * middle)));
				if (value != previous)
				{
					emitTempoValue(sink, tick + k, value);
					previous = value;
				}
				elapsed += tickNanos(static_cast<double>(value));
				++k;
			}
			endOffset = k;
		}
		emitTempoValue(sink, tick + endOffset, target);
		tempoMicro = target;
	}

	struct NextNote
	{
		const MmlCommand* cmd = nullptr;
		int midi = 0;   ///< その音の MIDI ノート番号
	};

	/// @brief from 以降で最初の音符。休符かグレースノートが先にあれば無し。間のオクターブの命令は読み進める
	[[nodiscard]] static NextNote findNextNote(const CommandList& commands, std::size_t from, int octave)
	{
		for (std::size_t j = from; j < commands.size(); ++j)
		{
			switch (commands[j].type)
			{
			case CommandType::Note: return {&commands[j], keyOf(octave, commands[j])};
			case CommandType::Rest:
			case CommandType::GraceStart:
			case CommandType::GraceEnd: return {};
			case CommandType::Octave: octave = std::clamp(commands[j].value, 1, 8); break;
			case CommandType::OctaveUp: octave = std::min(8, octave + 1); break;
			case CommandType::OctaveDown: octave = std::max(1, octave - 1); break;
			default: break;
			}
		}
		return {};
	}

	/// @brief トラックの通し番号を振りながらイベントを集める
	class Sink
	{
	public:
		explicit Sink(const TrackTarget& target) : m_target(target) {}

		[[nodiscard]] int channel() const noexcept { return m_target.channel; }
		[[nodiscard]] const ChannelCaps& caps() const noexcept { return m_target.caps; }

		void emit(int tick, SeqEventType type, int channel, int a = 0, int b = 0, int c = 0)
		{
			int detune100 = 0;
			if (m_target.tuning && (type == SeqEventType::NoteOn || type == SeqEventType::Pitch))
			{
				double cents = 0.0;
				if (!m_target.tuning->pitchCents(a, cents))
				{
					return; // 鍵盤の対応が鳴らさない鍵
				}
				const int nearest = std::clamp(static_cast<int>(std::lround(cents / 100.0)) + 69, 0, 127);
				a = nearest;
				detune100 = static_cast<int>(std::lround((cents - static_cast<double>(nearest - 69) * 100.0) * 100.0));
			}
			SeqEvent ev;
			ev.tick = tick;
			ev.track = m_target.track;
			ev.order = static_cast<std::uint32_t>(m_events.size());
			ev.chip = m_target.chip;
			ev.type = type;
			ev.channel = channel;
			ev.a = a;
			ev.b = b;
			ev.c = c;
			ev.detune100 = detune100;
			m_events.push_back(ev);
		}

		[[nodiscard]] std::vector<SeqEvent> take() { return std::move(m_events); }

	private:
		TrackTarget m_target;
		std::vector<SeqEvent> m_events;
	};

	static int readInt(std::string_view s, std::size_t& pos, int defaultVal)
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
};

} // namespace mitiru_mml
