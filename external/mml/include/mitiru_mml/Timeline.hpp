#pragma once
/// @file Timeline.hpp
/// @brief チップに依存しないイベントと、整数だけで進む時間軸
/// @details 同じ tick のイベントの順序を (tick, トラック番号, トラック内の通し番号) で一意に決める。
///          tick からサンプル数への変換は 64bit の整数で行い、浮動小数点の丸めを使わない。

#include <algorithm>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief チップに依存しないイベントの種別
enum class SeqEventType : std::uint8_t
{
	NoteOn,    ///< channel、a = MIDI ノート番号、b = 音量 0〜15
	NoteOff,   ///< channel
	Pitch,     ///< channel、a = MIDI ノート番号 (発音を切らずに音程だけ変える)
	Volume,    ///< channel、a = 音量 0〜15
	Pan,       ///< channel、a = 0 左 / 1 中央 / 2 右
	Voice,     ///< channel、a = 音色番号
	Param,     ///< channel、a = パラメーター id、b と c = 値 (ChipDriver::setParam の value と value2)
	Tempo,     ///< a = BPM の整数部、b = 端数 (1 BPM の百万分の 1 単位。0 なら整数の BPM)。全チップ共通
	LoopPoint, ///< ループの戻り先 (全チップ共通)
	End,       ///< 1 周の最後の tick (その tick も含む)。何も鳴らさず、周の長さだけを決める。ModernSong が #loop の周期を全グループで揃えるのに使う
};

/// @brief タイムライン上のイベント 1 件
struct SeqEvent
{
	std::int64_t tick = 0;       ///< 発生する tick (48 tick = 四分音符)
	std::uint32_t track = 0;     ///< 作られたトラックの番号
	std::uint32_t order = 0;     ///< トラック内の通し番号
	std::uint32_t chip = 0;      ///< 宛先のチップ番号
	SeqEventType type = SeqEventType::NoteOff;
	int channel = 0;
	int a = 0;
	int b = 0;
	int c = 0;      ///< NoteOn では 1000 を 1 倍とした音ごとのゲイン (0 は 1 倍)。ChipDriver::noteOnScaled が読む
	std::int32_t sampleOffset = 0; ///< tick の先頭からのサンプル数 (出力レート)。発音の時刻を tick より細かく決める。0 なら tick の先頭
	std::int32_t detune100 = 0;    ///< NoteOn と Pitch の音程を a (12 平均律の鍵) から外す量。1/100 セント単位。#tuning が決める。0 なら a のまま
};

/// @brief 全順序: tick、トラック番号、通し番号の順に比べる
/// @details (track, order) が一意なので同順位が無く、どの標準ライブラリの sort でも並びが同じになる。
[[nodiscard]] inline bool seqEventBefore(const SeqEvent& lhs, const SeqEvent& rhs) noexcept
{
	if (lhs.tick != rhs.tick) return lhs.tick < rhs.tick;
	if (lhs.track != rhs.track) return lhs.track < rhs.track;
	return lhs.order < rhs.order;
}

/// @brief イベント列を全順序で並べる
inline void sortSeqEvents(std::vector<SeqEvent>& events)
{
	std::sort(events.begin(), events.end(), seqEventBefore);
}

/// @brief tick を進めるごとに「その tick が何サンプルか」を整数で返す時計
/// @details 1 tick = 60 / (BPM * 48) 秒。サンプル数 = レート * 60 / (BPM * 48)。
///          割り切れない端数の扱いは 2 通り。
///          TruncatePerTick は tick ごとに切り捨てる。従来の OpnaSequencer と同じ長さになる
///          (チップのレート 998400 Hz、BPM 20〜300 では従来の float 計算と同じ値)。
///          CarryRemainder は切り捨てた端数を次の tick に持ち越し、曲全体でずれない。
///          チップごとにレートが違う複数チップの曲は、こちらを使う。
class TickClock
{
public:
	/// @brief 四分音符あたりの tick 数
	static constexpr std::int64_t TICKS_PER_QUARTER = 48;

	/// @brief 端数の扱い
	enum class Rounding
	{
		TruncatePerTick,
		CarryRemainder,
	};

	/// @param rate サンプルレート (Hz)
	/// @param microBpm bpm に足す端数 (1 BPM の百万分の 1 単位。0〜999999)
	TickClock(std::uint32_t rate, Rounding rounding, int bpm = 120, int microBpm = 0) noexcept
		: m_rate(rate)
		, m_rounding(rounding)
		, m_bpm(clampBpm(bpm))
		, m_micro(microBpm)
	{
	}

	/// @brief テンポを変える。tick の境界で呼ぶこと
	/// @param microBpm bpm に足す端数。0 なら整数の BPM の計算で、従来と同じビット列になる
	void setTempo(int bpm, int microBpm = 0) noexcept
	{
		const std::int64_t oldDen = denominator();
		m_bpm = clampBpm(bpm);
		m_micro = microBpm;
		const std::int64_t newDen = denominator();
		// 持ち越し中の端数は分数なので、新しい分母に合わせて保つ
		m_remainder = rescale(m_remainder, oldDen, newDen);
	}

	/// @brief 現在のテンポの整数部
	[[nodiscard]] int tempo() const noexcept
	{
		return m_bpm;
	}

	/// @brief 現在のテンポの端数 (1 BPM の百万分の 1 単位)
	[[nodiscard]] int tempoMicro() const noexcept
	{
		return m_micro;
	}

	/// @brief 次の 1 tick ぶんのサンプル数を返し、時計を進める
	[[nodiscard]] std::uint32_t advance() noexcept
	{
		const std::int64_t den = denominator();
		const std::int64_t total = totalNext();
		if (m_rounding == Rounding::CarryRemainder)
		{
			m_remainder = total % den;
		}
		const std::int64_t samples = total / den;
		m_position += static_cast<std::uint64_t>(samples);
		return static_cast<std::uint32_t>(samples);
	}

	/// @brief 次の advance() が返すサンプル数。時計は進めない
	[[nodiscard]] std::uint32_t peek() const noexcept
	{
		return static_cast<std::uint32_t>(totalNext() / denominator());
	}

	/// @brief これまでに advance() が返したサンプル数の合計
	[[nodiscard]] std::uint64_t position() const noexcept
	{
		return m_position;
	}

private:
	static constexpr std::int64_t MICRO = 1000000;
	/// @brief 分母どうしの積が int64 に収まる上限 (3e9 の 2 乗は 9e18 で、int64 の最大 9.22e18 より小さい)
	static constexpr std::int64_t SAFE_DENOMINATOR = 3000000000LL;

	[[nodiscard]] static int clampBpm(int bpm) noexcept
	{
		return bpm < 1 ? 1 : bpm;
	}

	/// @brief 端数 (分母 oldDen の分数) を、分母 newDen の分数に直す
	/// @details 整数 BPM どうしは従来の整数の式のまま。小数のテンポは分母が 100 億を超え、積が int64 を超えるので long double を使う。
	[[nodiscard]] static std::int64_t rescale(std::int64_t remainder, std::int64_t oldDen, std::int64_t newDen) noexcept
	{
		if (oldDen <= SAFE_DENOMINATOR && newDen <= SAFE_DENOMINATOR)
		{
			return remainder * newDen / oldDen;
		}
		const long double scaled = static_cast<long double>(remainder) * static_cast<long double>(newDen)
			/ static_cast<long double>(oldDen);
		return static_cast<std::int64_t>(scaled);
	}

	/// @details 端数が 0 のときは従来の整数 BPM の式と同じ値。端数があるときは、分子と分母を同じ 100 万倍にして割り切る
	[[nodiscard]] std::int64_t denominator() const noexcept
	{
		if (m_micro == 0)
		{
			return static_cast<std::int64_t>(m_bpm) * TICKS_PER_QUARTER;
		}
		return (static_cast<std::int64_t>(m_bpm) * MICRO + m_micro) * TICKS_PER_QUARTER;
	}

	[[nodiscard]] std::int64_t totalNext() const noexcept
	{
		const std::int64_t numerator = static_cast<std::int64_t>(m_rate) * 60 * (m_micro == 0 ? 1 : MICRO);
		return m_rounding == Rounding::CarryRemainder ? numerator + m_remainder : numerator;
	}

	std::uint32_t m_rate;
	Rounding m_rounding;
	int m_bpm;
	int m_micro = 0;
	std::int64_t m_remainder = 0;  ///< 持ち越し中の端数。分母は denominator()
	std::uint64_t m_position = 0;
};

/// @brief タイムラインを tick 順に再生する
/// @param events sortSeqEvents() で並べ済みのイベント
/// @param loopCount 曲全体を何回流すか (2 回目以降は最初の LoopPoint から)
/// @param clock サンプル数を決める時計。Tempo イベントでテンポを更新する
/// @param apply Tempo、LoopPoint、End 以外のイベントを受ける関数 (const SeqEvent&)
/// @param renderTick その tick のサンプル数を受けて音を作る関数 (std::uint32_t)
/// @details 最後のイベントの tick まで (その tick も含めて) 進める。従来の OpnaSequencer::render と
///          同じ区切り方。
template <class ApplyEvent, class RenderTick>
void playTimeline(
	const std::vector<SeqEvent>& events,
	int loopCount,
	TickClock& clock,
	ApplyEvent&& apply,
	RenderTick&& renderTick)
{
	std::int64_t totalTicks = 0;
	std::int64_t loopPointTick = 0;
	bool foundLoopPoint = false;
	for (const auto& ev : events)
	{
		totalTicks = std::max(totalTicks, ev.tick);
		if (!foundLoopPoint && ev.type == SeqEventType::LoopPoint)
		{
			loopPointTick = ev.tick;
			foundLoopPoint = true;
		}
	}

	const int passes = std::max(1, loopCount);
	for (int pass = 0; pass < passes; ++pass)
	{
		const std::int64_t startTick = (pass == 0) ? 0 : loopPointTick;
		std::size_t index = 0;
		while (index < events.size() && events[index].tick < startTick)
		{
			++index;
		}

		for (std::int64_t tick = startTick; tick <= totalTicks; ++tick)
		{
			while (index < events.size() && events[index].tick == tick)
			{
				const SeqEvent& ev = events[index];
				if (ev.type == SeqEventType::Tempo)
				{
					clock.setTempo(ev.a, ev.b);
				}
				else if (ev.type != SeqEventType::LoopPoint && ev.type != SeqEventType::End)
				{
					apply(ev);
				}
				++index;
			}

			const std::uint32_t samples = clock.advance();
			if (samples > 0)
			{
				renderTick(samples);
			}
		}
	}
}

/// @brief このチップが、tick の途中 (sampleOffset のサンプル目) に受けるイベントか
/// @details 一括の描画、ストリーミング、ダッキングの合図の位置が同じ判定を使う。Tempo、LoopPoint、End は時間軸の仕事なので含めない。
[[nodiscard]] inline bool isDelayedFor(const SeqEvent& ev, std::uint32_t chip) noexcept
{
	return ev.sampleOffset > 0 && ev.chip == chip && ev.type != SeqEventType::Tempo
		&& ev.type != SeqEventType::LoopPoint && ev.type != SeqEventType::End;
}

/// @brief 1 tick の最後の仕事: tick の途中で受けるイベント (delayed) を、その位置で区切って描く
/// @details delayed が空なら、時計を進めて tick 全体を 1 度に描く。従来の playTimeline と同じ呼び方になる。
///          sampleOffset が tick の長さを超えるイベントは、その tick の最後で受ける
///          (CarryRemainder のため、tick の長さは周ごとに 1 サンプル違うことがある)。
///          イベントを受ける間、時計は tick の先頭の位置にある。
template <class ApplyEvent, class RenderTick>
void finishTickWithOffsets(TickClock& clock, std::vector<const SeqEvent*>& delayed, ApplyEvent&& apply, RenderTick&& renderTick)
{
	if (delayed.empty())
	{
		const std::uint32_t samples = clock.advance();
		if (samples > 0)
		{
			renderTick(samples);
		}
		return;
	}
	std::stable_sort(delayed.begin(), delayed.end(), [](const SeqEvent* a, const SeqEvent* b)
		{
			return a->sampleOffset < b->sampleOffset;
		});
	const std::uint32_t samples = clock.peek();
	std::uint32_t done = 0;
	for (const SeqEvent* ev : delayed)
	{
		const std::uint32_t at = std::min(static_cast<std::uint32_t>(ev->sampleOffset), samples);
		if (at > done)
		{
			renderTick(at - done);
			done = at;
		}
		apply(*ev);
	}
	if (samples > done)
	{
		renderTick(samples - done);
	}
	static_cast<void>(clock.advance());
}

/// @brief playTimeline の、tick の途中のイベントを扱える版
/// @param isDelayed イベントを受け取り、tick の先頭でなく sampleOffset のサンプル目に受けるかを返す関数
/// @details isDelayed が常に false なら playTimeline と同じ呼び出しの列になる。
///          受ける側のチップだけを区切るので、ほかのチップの generate() の区切りは変わらない。
template <class IsDelayed, class ApplyEvent, class RenderTick>
void playTimelineOffsets(
	const std::vector<SeqEvent>& events,
	int loopCount,
	TickClock& clock,
	IsDelayed&& isDelayed,
	ApplyEvent&& apply,
	RenderTick&& renderTick)
{
	std::int64_t totalTicks = 0;
	std::int64_t loopPointTick = 0;
	bool foundLoopPoint = false;
	for (const auto& ev : events)
	{
		totalTicks = std::max(totalTicks, ev.tick);
		if (!foundLoopPoint && ev.type == SeqEventType::LoopPoint)
		{
			loopPointTick = ev.tick;
			foundLoopPoint = true;
		}
	}

	std::vector<const SeqEvent*> delayed;
	const int passes = std::max(1, loopCount);
	for (int pass = 0; pass < passes; ++pass)
	{
		const std::int64_t startTick = (pass == 0) ? 0 : loopPointTick;
		std::size_t index = 0;
		while (index < events.size() && events[index].tick < startTick)
		{
			++index;
		}

		for (std::int64_t tick = startTick; tick <= totalTicks; ++tick)
		{
			delayed.clear();
			while (index < events.size() && events[index].tick == tick)
			{
				const SeqEvent& ev = events[index];
				if (ev.type == SeqEventType::Tempo)
				{
					clock.setTempo(ev.a, ev.b);
				}
				else if (ev.type != SeqEventType::LoopPoint && ev.type != SeqEventType::End)
				{
					if (isDelayed(ev))
					{
						delayed.push_back(&ev);
					}
					else
					{
						apply(ev);
					}
				}
				++index;
			}
			finishTickWithOffsets(clock, delayed, apply, renderTick);
		}
	}
}

/// @brief playTimeline を 1 tick ずつ進められるようにした版
/// @details 小さな塊で PCM を出すストリーミングのために、tick の途中で止めて続きから再開できる。
///          1 回の step() が playTimeline の内側のループの 1 回分で、Tempo と LoopPoint の扱い、
///          最後のイベントの tick を含めること、ループの 2 周目以降が最初の LoopPoint から始まることも同じ。
///          events は cursor より長く生きていて、変わらないこと。
class TimelineCursor
{
public:
	/// @param loopCount 曲全体を流す回数。0 以下は終わらずに繰り返す (LOOP_FOREVER)
	TimelineCursor(const std::vector<SeqEvent>& events, int loopCount)
		: m_events(&events)
		, m_passes(std::max(1, loopCount))
		, m_forever(loopCount <= 0)
	{
		bool foundLoopPoint = false;
		for (const auto& ev : events)
		{
			m_totalTicks = std::max(m_totalTicks, ev.tick);
			if (!foundLoopPoint && ev.type == SeqEventType::LoopPoint)
			{
				m_loopPointTick = ev.tick;
				foundLoopPoint = true;
			}
		}
	}

	/// @brief 最後の tick まで進めたか
	[[nodiscard]] bool finished() const noexcept
	{
		return !m_forever && !m_directed && m_pass >= m_passes;
	}

	/// @brief 周が折り返した回数 (終わらない曲では 64 bit で数える)
	[[nodiscard]] std::uint64_t wraps() const noexcept
	{
		return m_wraps;
	}

	/// @brief 周の折り返しを止め、jumpTo() で動かされるまで 1 tick ずつ進むだけにする (区間の再生用)
	void setDirected(bool directed) noexcept
	{
		m_directed = directed;
	}

	/// @brief 次に処理する tick を変える。events の先頭から二分探索で、その tick のイベントへ進める
	void jumpTo(std::int64_t tick)
	{
		const std::vector<SeqEvent>& events = *m_events;
		m_tick = tick;
		m_index = static_cast<std::size_t>(std::lower_bound(events.begin(), events.end(), tick,
			[](const SeqEvent& ev, std::int64_t t) { return ev.tick < t; }) - events.begin());
		m_delayed.clear();
	}

	/// @brief 次の step() が処理する tick。曲の先頭からの通し番号ではなく、曲の中の位置 (ループの 2 周目は LoopPoint から)
	[[nodiscard]] std::int64_t tick() const noexcept
	{
		return m_tick;
	}

	/// @brief 次の tick を処理し、その tick のサンプル数を返す (0 のこともある)
	/// @param apply Tempo、LoopPoint、End 以外のイベントを受ける関数 (const SeqEvent&)
	/// @pre finished() が false
	template <class ApplyEvent>
	[[nodiscard]] std::uint32_t step(TickClock& clock, ApplyEvent&& apply)
	{
		const std::vector<SeqEvent>& events = *m_events;
		while (m_index < events.size() && events[m_index].tick == m_tick)
		{
			const SeqEvent& ev = events[m_index];
			if (ev.type == SeqEventType::Tempo)
			{
				clock.setTempo(ev.a, ev.b);
			}
			else if (ev.type != SeqEventType::LoopPoint && ev.type != SeqEventType::End)
			{
				apply(ev);
			}
			++m_index;
		}
		const std::uint32_t samples = clock.advance();
		advanceTick();
		return samples;
	}

	/// @brief step() の、tick の途中のイベントを扱える版。時計を進めて、tick のサンプルを renderTick に渡すところまで行う
	/// @details playTimelineOffsets の内側のループの 1 回分。isDelayed が常に false なら step() と renderTick(samples) の組と同じ。
	template <class IsDelayed, class ApplyEvent, class RenderTick>
	void stepWithOffsets(TickClock& clock, IsDelayed&& isDelayed, ApplyEvent&& apply, RenderTick&& renderTick)
	{
		const std::vector<SeqEvent>& events = *m_events;
		m_delayed.clear();
		while (m_index < events.size() && events[m_index].tick == m_tick)
		{
			const SeqEvent& ev = events[m_index];
			if (ev.type == SeqEventType::Tempo)
			{
				clock.setTempo(ev.a, ev.b);
			}
			else if (ev.type != SeqEventType::LoopPoint && ev.type != SeqEventType::End)
			{
				if (isDelayed(ev))
				{
					m_delayed.push_back(&ev);
				}
				else
				{
					apply(ev);
				}
			}
			++m_index;
		}
		finishTickWithOffsets(clock, m_delayed, apply, renderTick);
		advanceTick();
	}

private:
	void advanceTick()
	{
		const std::vector<SeqEvent>& events = *m_events;
		++m_tick;
		if (m_directed)
		{
			return;
		}
		if (m_tick > m_totalTicks)
		{
			++m_wraps;
			if (!m_forever)
			{
				++m_pass;
			}
			m_tick = m_loopPointTick;
			m_index = 0;
			while (m_index < events.size() && events[m_index].tick < m_tick)
			{
				++m_index;
			}
		}
	}

	const std::vector<SeqEvent>* m_events;
	int m_passes;
	bool m_forever = false;
	bool m_directed = false;
	std::uint64_t m_wraps = 0;
	std::int64_t m_totalTicks = 0;
	std::int64_t m_loopPointTick = 0;
	int m_pass = 0;
	std::int64_t m_tick = 0;
	std::size_t m_index = 0;
	std::vector<const SeqEvent*> m_delayed;
};

} // namespace mitiru_mml
