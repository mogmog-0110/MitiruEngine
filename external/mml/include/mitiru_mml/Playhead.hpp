#pragma once
/// @file Playhead.hpp
/// @brief 出力フレームと tick の対応を少しずつ作る再生位置。終わらない曲、区間の遷移、拍の通知の土台
/// @details 出力レートの時計で tick を 1 つずつ進め、(フレーム、tick、区間) の記録を作る。必要になるまで先へ進めず、
/// 終わらない曲でも古い記録は捨てられる。チップを進める音源 (ChipStreamSource) は、区間の遷移をこの再生位置が決めた
/// 「何番目の tick で、どの tick へ移るか」の記録 (Jump) どおりに動く。音源の時計はチップのレートで進むので、
/// 遷移の位置は音源によって出力レートで 1 フレームほどずれることがある。
///
/// 遷移の要求 (request) とつなぎ先の選択 (setNext) は「このフレーム以降」で効く。ストリームは、すでにチップを進めた
/// 範囲より後ろのフレームを渡すので、要求の時刻が read() の区切り方に左右されない。
/// 先の位置を尋ねる関数 (nextBoundary、segmentAt、request の戻り値) は、状態の写しを進めて答えるので、再生位置は進まない。

#include <mitiru_mml/AdaptiveSegments.hpp>
#include <mitiru_mml/TimeMarks.hpp>
#include <mitiru_mml/Timeline.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mitiru_mml
{

/// @brief ゲームに渡す拍の通知 1 件。frame は出力フレーム番号で、このフレームのサンプルから拍が始まる
struct BeatMarker
{
	std::uint64_t frame = 0;
	std::int64_t tick = 0;
	std::int32_t segment = -1;     ///< 区間の番号。区間を使わない曲は -1
	std::int64_t bar = 0;          ///< 曲の頭から数えた小節 (0 から)
	std::int32_t beat = 0;         ///< 小節の中の拍 (0 から)
	std::uint64_t pass = 0;        ///< ループで折り返した回数 (区間は自分の頭へ戻った回数)
	bool barStart = false;
	bool segmentStart = false;     ///< 遷移でこの区間に入った最初の拍
};

/// @brief 遷移の要求の結果
struct TransitionTicket
{
	std::uint64_t executeFrame = 0;   ///< 遷移先の最初の tick が始まる出力フレーム。要求の時刻から最大でも lead + 1 小節あと
	std::int64_t targetTick = 0;
	std::int32_t segment = -1;
};

/// @brief 終わらない曲の loopCount (0 以下)
inline constexpr int LOOP_FOREVER = -1;

class Playhead
{
public:
	static constexpr std::int64_t TICKS_PER_BEAT = TickClock::TICKS_PER_QUARTER;

	/// @brief tick 1 つの記録。frame はその tick が始まる出力フレーム
	struct TickRecord
	{
		std::uint64_t frame = 0;
		std::int64_t tick = 0;
		std::int32_t segment = -1;
		std::uint64_t wraps = 0;
		bool entered = false;
	};

	/// @brief step 番目の tick を処理する前に、tick を target へ移す指示
	struct Jump
	{
		std::uint64_t step = 0;
		std::uint64_t frame = 0;
		std::int64_t target = 0;
		bool plain = false;     ///< true は #loop と同じ折り返し。音の解放も状態の再生もしない
		int tempoBpm = 0;       ///< plain でないとき、移った先で有効なテンポの整数部
		int tempoMicro = 0;     ///< その端数 (百万分の 1 BPM)
		std::int32_t segment = -1;
	};

	/// @brief ダッキングの合図。tick と、その tick の先頭からのサンプル数 (昇順)
	using TriggerTable = std::unordered_map<std::int64_t, std::vector<std::int32_t>>;

	struct Config
	{
		std::uint32_t outputRate = 44100;
		int initialBpm = 120;
		int initialBpmMicro = 0;          ///< initialBpm に足す端数 (百万分の 1 BPM)
		int loopCount = 1;
		MeterMap meter;                   ///< 小節の頭の判定 (NextBar、拍の通知の小節の番号)
		ResolvedAdaptive adaptive;
		int initialSegment = 0;
		std::int64_t initialTick = -1;    ///< 0 以上なら、最初の区間の頭でなく、この tick から始める (区間の中であること)
		std::uint64_t leadFrames = 0;     ///< 要求が実行されるまでに最低限あける出力フレーム数
		bool prune = false;               ///< 古い記録を捨てる (終わらない曲と区間を使う曲)
		std::vector<TriggerTable> triggers;
	};

	Playhead(Config config, std::shared_ptr<const std::vector<SeqEvent>> events)
		: m_config(std::move(config))
		, m_events(std::move(events))
		, m_gen(TimelineCursor(*m_events, m_config.loopCount),
			TickClock(m_config.outputRate, TickClock::Rounding::CarryRemainder, m_config.initialBpm, m_config.initialBpmMicro))
		, m_adaptive(m_config.adaptive)
		, m_triggerFrames(m_config.triggers.size())
		, m_lastTrigger(m_config.triggers.size(), std::numeric_limits<std::uint64_t>::max())
	{
		for (const SeqEvent& ev : *m_events)
		{
			if (ev.type == SeqEventType::Tempo)
			{
				m_tempos.push_back({ev.tick, ev.a, ev.b});
			}
		}
		if (segmented())
		{
			if (m_config.initialSegment < 0 || m_config.initialSegment >= static_cast<int>(m_adaptive.segments.size()))
			{
				throw std::out_of_range("initial segment " + std::to_string(m_config.initialSegment) + " does not exist");
			}
			m_gen.cursor.setDirected(true);
			const ResolvedSegment& first = m_adaptive.segments[static_cast<std::size_t>(m_config.initialSegment)];
			std::int64_t startTick = first.start;
			if (m_config.initialTick >= 0)
			{
				if (m_config.initialTick < first.start || m_config.initialTick >= first.end)
				{
					throw std::out_of_range("initial tick " + std::to_string(m_config.initialTick) + " is outside segment '" + first.name + "'");
				}
				startTick = m_config.initialTick;
			}
			RealSink sink{this};
			enter(m_gen, sink, m_config.initialSegment, startTick, false);
		}
	}

	[[nodiscard]] bool segmented() const noexcept
	{
		return !m_adaptive.empty();
	}

	[[nodiscard]] const ResolvedAdaptive& adaptive() const noexcept
	{
		return m_adaptive;
	}

	[[nodiscard]] const MeterMap& meter() const noexcept
	{
		return m_config.meter;
	}

	[[nodiscard]] std::uint64_t leadFrames() const noexcept
	{
		return m_config.leadFrames;
	}

	[[nodiscard]] std::uint32_t outputRate() const noexcept
	{
		return m_config.outputRate;
	}

	/// @brief 要求を延ばす先の下限。ここまでに作った記録の末尾のフレーム
	[[nodiscard]] std::uint64_t frontierFrame() const noexcept
	{
		return m_gen.clock.position();
	}

	/// @brief frame より後ろに始まる tick の記録ができるまで進める。曲が終わっていれば進めない
	void ensureFrame(std::uint64_t frame)
	{
		while (!m_gen.finished && (m_recs.empty() || m_recs.back().frame < frame))
		{
			generate();
		}
	}

	/// @brief step 番目の tick の記録 (とそこへの Jump) ができるまで進める
	void ensureStep(std::uint64_t step)
	{
		while (!m_gen.finished && m_gen.step <= step)
		{
			generate();
		}
	}

	/// @brief atOrAfter 以降で、tick が stepTicks の倍数になる最初のフレーム。曲の最後までに無ければ atOrAfter
	/// @param stepTicks 0 なら、曲の拍子 (MeterMap) の小節の頭
	/// @details 記録を捨てたあと (prune) に、捨てた範囲を指すと、残っている最初の境界を返す。
	[[nodiscard]] std::uint64_t nextBoundary(std::uint64_t atOrAfter, std::int64_t stepTicks) const
	{
		const bool byMeter = stepTicks == 0;
		const std::int64_t step = std::max<std::int64_t>(1, stepTicks);
		const MeterMap& meter = m_config.meter;
		auto it = std::lower_bound(m_recs.begin(), m_recs.end(), atOrAfter,
			[](const TickRecord& r, std::uint64_t f) { return r.frame < f; });
		for (; it != m_recs.end(); ++it)
		{
			if (byMeter ? meter.isBarStart(it->tick) : it->tick % step == 0)
			{
				return it->frame;
			}
		}
		struct Finder
		{
			std::uint64_t from;
			std::int64_t step;
			bool byMeter;
			const MeterMap* meter;
			std::uint64_t found = 0;
			bool hit = false;
			void onStep(const TickRecord& r, std::uint32_t) noexcept
			{
				if (!hit && r.frame >= from && (byMeter ? meter->isBarStart(r.tick) : r.tick % step == 0))
				{
					found = r.frame;
					hit = true;
				}
			}
			void onJump(const Jump&) noexcept {}
		} finder{atOrAfter, step, byMeter, &meter};
		Gen copy = m_gen;
		for (std::uint64_t i = 0; i < MAX_PREDICT_STEPS && !finder.hit && stepGen(copy, finder); ++i)
		{
		}
		return finder.hit ? finder.found : atOrAfter;
	}

	/// @brief 最後の tick が終わるフレーム。終わらない曲は 0
	[[nodiscard]] std::uint64_t endFrame() const
	{
		if (m_gen.finished)
		{
			return m_gen.endFrame;
		}
		if (segmented() || m_config.loopCount <= 0)
		{
			return 0;
		}
		struct Null
		{
			void onStep(const TickRecord&, std::uint32_t) noexcept {}
			void onJump(const Jump&) noexcept {}
		} null;
		Gen copy = m_gen;
		while (stepGen(copy, null))
		{
		}
		return copy.endFrame;
	}

	/// @brief frame を含む tick の区間。区間を使わない曲は -1
	[[nodiscard]] std::int32_t segmentAt(std::uint64_t frame) const
	{
		if (!segmented())
		{
			return -1;
		}
		if (!m_recs.empty() && m_recs.back().frame > frame)
		{
			auto it = std::upper_bound(m_recs.begin(), m_recs.end(), frame,
				[](std::uint64_t f, const TickRecord& r) { return f < r.frame; });
			return it == m_recs.begin() ? it->segment : (it - 1)->segment;
		}
		struct Finder
		{
			std::uint64_t frame;
			std::int32_t segment;
			bool done = false;
			void onStep(const TickRecord& r, std::uint32_t) noexcept
			{
				if (r.frame > frame)
				{
					done = true;
				}
				else
				{
					segment = r.segment;
				}
			}
			void onJump(const Jump&) noexcept {}
		} finder{frame, m_recs.empty() ? m_gen.segment : m_recs.back().segment};
		Gen copy = m_gen;
		for (std::uint64_t i = 0; i < MAX_PREDICT_STEPS && !finder.done && stepGen(copy, finder); ++i)
		{
		}
		return finder.segment;
	}

	/// @brief segment への遷移を、effectiveFrame 以降の at に合う最初の tick で実行する。先に出した要求の実行のあとに続く
	/// @throws std::logic_error 区間を使わない曲のとき
	/// @throws std::out_of_range 区間の番号が範囲外のとき
	/// @param commit false なら要求を出さず、出したらどこで実行されるかだけを返す
	TransitionTicket request(int segment, TransitionAt at, TransitionEntry entry, std::uint64_t effectiveFrame, bool commit = true)
	{
		if (!segmented())
		{
			throw std::logic_error("this song has no #segment, so it cannot make a transition");
		}
		checkSegment(segment);
		Request r;
		r.segment = segment;
		r.at = at;
		r.entry = entry;
		r.effective = std::max(effectiveFrame, m_gen.clock.position());
		Gen copy = m_gen;
		copy.requests.push_back(r);
		if (commit)
		{
			m_gen.requests.push_back(r);
		}
		const std::size_t mine = copy.reqOffset + copy.requests.size() - 1;

		struct Catcher
		{
			Jump last;
			void onStep(const TickRecord&, std::uint32_t) noexcept {}
			void onJump(const Jump& j) noexcept { last = j; }
		} catcher;
		for (std::uint64_t i = 0; i < MAX_PREDICT_STEPS && copy.reqDone <= mine && stepGen(copy, catcher); ++i)
		{
		}
		TransitionTicket ticket;
		ticket.executeFrame = catcher.last.frame;
		ticket.targetTick = catcher.last.target;
		ticket.segment = segment;
		return ticket;
	}

	/// @brief segment が終わったあとの行き先を、effectiveFrame 以降 next にする
	/// @param next 区間の番号か ResolvedSegment::SELF、ResolvedSegment::RETURN。segment の next に書いた物だけ選べる
	/// @throws std::invalid_argument next が segment の行き先にないとき
	void setNext(int segment, int next, std::uint64_t effectiveFrame)
	{
		if (!segmented())
		{
			throw std::logic_error("this song has no #segment");
		}
		checkSegment(segment);
		const ResolvedSegment& seg = m_adaptive.segments[static_cast<std::size_t>(segment)];
		if (std::find(seg.next.begin(), seg.next.end(), next) == seg.next.end())
		{
			throw std::invalid_argument("segment '" + seg.name + "' cannot go to that segment next (its next list is fixed by #segment)");
		}
		const std::uint64_t effective = std::max(effectiveFrame, m_gen.clock.position());
		// 同じ区間の古い選択のうち、次の選択に隠されて二度と使われない物を捨てる。呼ばれ続けても長さが増えない
		std::vector<Choice>& choices = m_gen.choices;
		for (std::size_t i = 0; i + 1 < choices.size();)
		{
			const bool dead = choices[i].segment == segment && hasLaterChoice(choices, i, m_gen.clock.position());
			if (dead)
			{
				choices.erase(choices.begin() + static_cast<std::ptrdiff_t>(i));
			}
			else
			{
				++i;
			}
		}
		for (std::size_t i = choices.size(); i-- > 0;)
		{
			if (choices[i].segment == segment)
			{
				if (choices[i].next == next)
				{
					return;
				}
				break;
			}
		}
		choices.push_back({effective, segment, next});
	}

	/// @brief [from, to) に始まる拍を追加する。小節の頭には barStart が付く
	void collectMarkers(std::uint64_t from, std::uint64_t to, std::vector<BeatMarker>& out)
	{
		ensureFrame(to);
		auto it = std::lower_bound(m_recs.begin(), m_recs.end(), from,
			[](const TickRecord& r, std::uint64_t f) { return r.frame < f; });
		for (; it != m_recs.end() && it->frame < to; ++it)
		{
			if (it->tick % TICKS_PER_BEAT != 0)
			{
				continue;
			}
			BeatMarker m;
			m.frame = it->frame;
			m.tick = it->tick;
			m.segment = it->segment;
			const MeterMap& meter = m_config.meter;
			m.bar = meter.barIndex(it->tick);
			m.beat = static_cast<std::int32_t>((it->tick - meter.barStart(it->tick)) / TICKS_PER_BEAT);
			m.barStart = meter.isBarStart(it->tick);
			m.pass = it->wraps;
			m.segmentStart = it->entered;
			out.push_back(m);
		}
	}

	/// @brief frame まで記録を進め、frame より slack フレーム以上前の記録を捨てる。prune が偽なら何もしない
	/// @details 進めておくのは、先の位置を尋ねる関数が、曲の頭から数え直さなくて済むようにするため。
	void pruneBefore(std::uint64_t frame)
	{
		if (!m_config.prune)
		{
			return;
		}
		ensureFrame(frame);
		const std::uint64_t keep = static_cast<std::uint64_t>(m_config.outputRate) * 2;
		if (frame <= keep)
		{
			return;
		}
		const std::uint64_t limit = frame - keep;
		while (m_recs.size() > 1 && m_recs[1].frame <= limit)
		{
			m_recs.pop_front();
		}
	}

	/// @brief 遷移の記録を読む者を登録する。戻り値は setConsumed に渡す番号
	[[nodiscard]] std::size_t addConsumer()
	{
		m_consumed.push_back(m_jumpBase);
		return m_consumed.size() - 1;
	}

	[[nodiscard]] std::uint64_t jumpCount() const noexcept
	{
		return m_jumpBase + m_jumps.size();
	}

	/// @param index 0 から数えた通し番号。jumpCount() 未満で、捨てられていないこと
	[[nodiscard]] const Jump& jump(std::uint64_t index) const
	{
		return m_jumps[static_cast<std::size_t>(index - m_jumpBase)];
	}

	/// @brief 読み者が index 番までの Jump を使い終えたと伝える
	void setConsumed(std::size_t consumer, std::uint64_t index)
	{
		m_consumed[consumer] = index;
		const std::uint64_t low = *std::min_element(m_consumed.begin(), m_consumed.end());
		while (m_jumpBase < low && !m_jumps.empty())
		{
			m_jumps.pop_front();
			++m_jumpBase;
		}
	}

	[[nodiscard]] std::deque<std::uint64_t>& triggers(std::size_t set)
	{
		return m_triggerFrames[set];
	}

	/// @brief 遷移の記録の数 (メモリの検査用)
	[[nodiscard]] std::size_t retainedRecords() const noexcept
	{
		return m_recs.size();
	}

	[[nodiscard]] std::size_t retainedJumps() const noexcept
	{
		return m_jumps.size();
	}

	/// @brief 遷移を待っている要求の数
	[[nodiscard]] std::size_t pendingRequests() const noexcept
	{
		return m_gen.requests.size() - m_gen.reqHead();
	}

	/// @brief テンポ (整数部と端数)
	struct Tempo
	{
		int bpm = 120;
		int micro = 0;
	};

	/// @brief tick より前で最後に有効だったテンポ。無ければ曲の最初のテンポ
	[[nodiscard]] Tempo tempoBefore(std::int64_t tick) const
	{
		const auto it = std::lower_bound(m_tempos.begin(), m_tempos.end(), tick,
			[](const TempoMark& t, std::int64_t v) { return t.tick < v; });
		if (it == m_tempos.begin())
		{
			return {m_config.initialBpm, m_config.initialBpmMicro};
		}
		return {(it - 1)->bpm, (it - 1)->micro};
	}

	/// @brief 残っている記録の範囲の小節の表。BarInfo は LayerGains.hpp。終わらない曲と区間を使う曲は、捨てた範囲を含まない
	[[nodiscard]] std::vector<TickRecord> recordsSnapshot() const
	{
		return std::vector<TickRecord>(m_recs.begin(), m_recs.end());
	}

	/// @brief 区間の終わりでの行き先の選択を effective フレームの時点で決めた値
	[[nodiscard]] int chosenNextAt(int segment, std::uint64_t frame) const
	{
		return chosenNext(m_gen, segment, frame);
	}

private:
	static constexpr std::uint64_t MAX_PREDICT_STEPS = 20'000'000;

	struct TempoMark
	{
		std::int64_t tick = 0;
		int bpm = 120;
		int micro = 0;
	};

	struct Request
	{
		int segment = 0;
		TransitionAt at = TransitionAt::NextBar;
		TransitionEntry entry = TransitionEntry::SegmentStart;
		std::uint64_t effective = 0;
	};

	struct Choice
	{
		std::uint64_t effective = 0;
		int segment = 0;
		int next = 0;
	};

	/// @brief 次の tick を作るのに要る状態の全部。写しを進めて先を調べられる
	struct Gen
	{
		Gen(TimelineCursor c, TickClock k) : cursor(std::move(c)), clock(k) {}

		TimelineCursor cursor;
		TickClock clock;
		std::uint64_t step = 0;
		std::int32_t segment = -1;
		std::uint64_t wraps = 0;
		bool entered = false;
		int returnSegment = -1;
		std::int64_t returnTick = 0;
		std::vector<Request> requests;
		std::size_t reqDone = 0;     ///< 実行した要求の通し番号 (requests の先頭を捨てても減らない)
		std::size_t reqOffset = 0;   ///< 捨てた要求の数
		std::vector<Choice> choices;
		bool finished = false;
		std::uint64_t endFrame = 0;

		/// @brief requests の中で、次に実行する要求の位置
		[[nodiscard]] std::size_t reqHead() const noexcept
		{
			return reqDone - reqOffset;
		}
	};

	struct RealSink
	{
		Playhead* self;
		void onStep(const TickRecord& r, std::uint32_t frames)
		{
			self->m_recs.push_back(r);
			self->recordTriggers(r, frames);
		}
		void onJump(const Jump& j)
		{
			self->m_jumps.push_back(j);
		}
	};

	void generate()
	{
		RealSink sink{this};
		stepGen(m_gen, sink);
		if (m_gen.reqHead() == m_gen.requests.size() && !m_gen.requests.empty())
		{
			m_gen.reqOffset = m_gen.reqDone;
			m_gen.requests.clear();
		}
	}

	void checkSegment(int segment) const
	{
		if (segment < 0 || segment >= static_cast<int>(m_adaptive.segments.size()))
		{
			throw std::out_of_range("segment " + std::to_string(segment) + " does not exist (segment count = "
				+ std::to_string(m_adaptive.segments.size()) + ")");
		}
	}

	[[nodiscard]] static bool hasLaterChoice(const std::vector<Choice>& choices, std::size_t index, std::uint64_t frame) noexcept
	{
		for (std::size_t j = index + 1; j < choices.size(); ++j)
		{
			if (choices[j].segment == choices[index].segment && choices[j].effective <= frame)
			{
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] int chosenNext(const Gen& g, int segment, std::uint64_t frame) const
	{
		const ResolvedSegment& seg = m_adaptive.segments[static_cast<std::size_t>(segment)];
		int value = seg.next.front();
		for (const Choice& c : g.choices)
		{
			if (c.segment == segment && c.effective <= frame)
			{
				value = c.next;
			}
		}
		return value;
	}

	template <class Sink>
	void enter(Gen& g, Sink& sink, int segment, std::int64_t tick, bool plain) const
	{
		Jump j;
		j.step = g.step;
		j.frame = g.clock.position();
		j.target = tick;
		j.plain = plain;
		j.segment = segment;
		if (!plain)
		{
			const Tempo tempo = tempoBefore(tick);
			j.tempoBpm = tempo.bpm;
			j.tempoMicro = tempo.micro;
			g.clock.setTempo(tempo.bpm, tempo.micro);
			g.entered = true;
		}
		else
		{
			++g.wraps;
		}
		g.cursor.jumpTo(tick);
		g.segment = segment;
		sink.onJump(j);
	}

	template <class Sink>
	void jumpToSegment(Gen& g, Sink& sink, int target, TransitionEntry entry, bool viaRequest, std::int64_t sourceTick) const
	{
		const ResolvedSegment& from = m_adaptive.segments[static_cast<std::size_t>(g.segment)];
		const ResolvedSegment& to = m_adaptive.segments[static_cast<std::size_t>(target)];
		std::int64_t tick = to.start;
		if (entry == TransitionEntry::SamePosition)
		{
			tick = to.start + std::max<std::int64_t>(0, sourceTick - from.start) % to.length();
		}
		if (viaRequest)
		{
			const bool wantsReturn = std::find(to.next.begin(), to.next.end(), ResolvedSegment::RETURN) != to.next.end();
			g.returnSegment = wantsReturn ? g.segment : -1;
			g.returnTick = sourceTick >= from.end ? from.start : sourceTick;
		}
		enter(g, sink, target, tick, false);
	}

	template <class Sink>
	void decide(Gen& g, Sink& sink) const
	{
		const ResolvedSegment& seg = m_adaptive.segments[static_cast<std::size_t>(g.segment)];
		const std::int64_t tick = g.cursor.tick();
		const std::uint64_t frame = g.clock.position();
		if (g.reqHead() < g.requests.size())
		{
			const Request& r = g.requests[g.reqHead()];
			if (frame >= r.effective && matches(r.at, tick, seg))
			{
				const Request taken = r;
				++g.reqDone;
				jumpToSegment(g, sink, taken.segment, taken.entry, true, tick);
				return;
			}
		}
		if (tick < seg.end)
		{
			return;
		}
		const int next = chosenNext(g, g.segment, frame);
		if (next == ResolvedSegment::RETURN && g.returnSegment >= 0)
		{
			const int back = g.returnSegment;
			g.returnSegment = -1;
			enter(g, sink, back, g.returnTick, false);
		}
		else if (next >= 0)
		{
			jumpToSegment(g, sink, next, TransitionEntry::SegmentStart, false, tick);
		}
		else
		{
			enter(g, sink, g.segment, seg.start, true);
		}
	}

	[[nodiscard]] bool matches(TransitionAt at, std::int64_t tick, const ResolvedSegment& seg) const noexcept
	{
		switch (at)
		{
		case TransitionAt::Immediate: return true;
		case TransitionAt::NextBeat: return tick % TICKS_PER_BEAT == 0;
		case TransitionAt::NextBar: return m_config.meter.isBarStart(tick);
		case TransitionAt::EndOfSegment: return tick >= seg.end;
		}
		return false;
	}

	/// @brief tick を 1 つ進める。終わった曲では false
	template <class Sink>
	bool stepGen(Gen& g, Sink& sink) const
	{
		if (g.finished)
		{
			return false;
		}
		if (segmented())
		{
			decide(g, sink);
		}
		TickRecord rec;
		rec.frame = g.clock.position();
		rec.tick = g.cursor.tick();
		rec.segment = g.segment;
		rec.wraps = segmented() ? g.wraps : g.cursor.wraps();
		rec.entered = g.entered;
		g.entered = false;
		const std::uint32_t frames = g.cursor.step(g.clock, [](const SeqEvent&) {});
		sink.onStep(rec, frames);
		++g.step;
		if (g.cursor.finished())
		{
			g.finished = true;
			g.endFrame = g.clock.position();
		}
		return true;
	}

	void recordTriggers(const TickRecord& rec, std::uint32_t frames)
	{
		for (std::size_t k = 0; k < m_config.triggers.size(); ++k)
		{
			const auto it = m_config.triggers[k].find(rec.tick);
			if (it == m_config.triggers[k].end())
			{
				continue;
			}
			for (const std::int32_t offset : it->second)
			{
				const std::uint64_t at = rec.frame + std::min<std::uint64_t>(static_cast<std::uint64_t>(std::max(offset, 0)), frames);
				if (at != m_lastTrigger[k])
				{
					m_triggerFrames[k].push_back(at);
					m_lastTrigger[k] = at;
				}
			}
		}
	}

	Config m_config;
	std::shared_ptr<const std::vector<SeqEvent>> m_events;
	Gen m_gen;
	ResolvedAdaptive m_adaptive;
	std::vector<TempoMark> m_tempos;
	std::deque<TickRecord> m_recs;
	std::deque<Jump> m_jumps;
	std::uint64_t m_jumpBase = 0;
	std::vector<std::uint64_t> m_consumed;
	std::vector<std::deque<std::uint64_t>> m_triggerFrames;
	std::vector<std::uint64_t> m_lastTrigger;
};

} // namespace mitiru_mml
