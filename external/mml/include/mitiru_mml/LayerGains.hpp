#pragma once
/// @file LayerGains.hpp
/// @brief ゲームの状態に応じて層をミュートするゲイン操作と、小節位置の表
/// @details 層は鳴らしたまま出口のゲインだけを変えるため、ミュート中も曲の位置が進み、戻したときにほかの層とずれない。
/// ゲインは出力フレーム番号だけで決まり、実時間と乱数は使わない。
/// 同じ命令列と曲からは、命令が処理済みフレームより前を指さない限り、処理単位によらず同じ PCM を出力する。
/// MultiChipStream と ModernSongStream も参照。

#include <mitiru_mml/Playhead.hpp>
#include <mitiru_mml/TimeMarks.hpp>
#include <mitiru_mml/Timeline.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

enum class FadeCurve : std::uint8_t
{
	Linear,      ///< 振幅が直線的に変わる
	EqualPower,  ///< 上がるときは sin、下がるときは cos。入れる層と外す層を同時に動かすと、二乗の和が一定になる
};

/// @brief 1 層のゲインをフレーム順に返す
/// @details schedule() は、startFrame から rampFrames かけて target へ変化させる。
/// 前の変化の途中なら、その時点の値から続ける。
/// 同じ startFrame の命令は追加順に処理する。
class LayerGainTrack
{
public:
	/// @param startFrame 変化を始める出力フレーム番号。処理済みなら次のフレームから始める
	/// @param target 変化後のゲイン。1 は元の音量、0 は無音
	/// @param rampFrames 変化にかけるフレーム数。0 なら startFrame で切り替える
	/// @throws std::invalid_argument target が 0 から 1 の範囲外か NaN のとき。負値は位相を反転し、NaN は以降の出力へ伝わる
	void schedule(std::uint64_t startFrame, float target, std::uint32_t rampFrames, FadeCurve curve = FadeCurve::EqualPower)
	{
		if (!(target >= 0.0f && target <= 1.0f))
		{
			throw std::invalid_argument("layer gain target must be within 0 to 1, got " + std::to_string(target));
		}
		Segment seg;
		seg.start = std::max(startFrame, m_frame);
		seg.target = static_cast<double>(target);
		seg.ramp = rampFrames;
		seg.curve = curve;
		const auto it = std::upper_bound(m_pending.begin() + static_cast<std::ptrdiff_t>(m_next), m_pending.end(), seg,
			[](const Segment& a, const Segment& b) { return a.start < b.start; });
		m_pending.insert(it, seg);
	}

	[[nodiscard]] float next()
	{
		while (m_next < m_pending.size() && m_pending[m_next].start <= m_frame)
		{
			m_active = m_pending[m_next];
			m_from = m_value;
			m_running = true;
			++m_next;
		}
		if (m_running)
		{
			const std::uint64_t elapsed = m_frame - m_active.start + 1;
			if (m_active.ramp == 0 || elapsed >= m_active.ramp)
			{
				m_value = m_active.target;
				m_running = false;
			}
			else
			{
				m_value = m_from + (m_active.target - m_from) * shape(static_cast<double>(elapsed) / static_cast<double>(m_active.ramp));
			}
		}
		if (m_next > 64 && m_next == m_pending.size())
		{
			m_pending.clear();
			m_next = 0;
		}
		++m_frame;
		return static_cast<float>(m_value);
	}

	/// @brief 次に next() が返すフレーム番号。処理済みのフレーム数でもある
	[[nodiscard]] std::uint64_t frame() const noexcept
	{
		return m_frame;
	}

	/// @brief 変化中か、開始前の命令があるか
	[[nodiscard]] bool busy() const noexcept
	{
		return m_running || m_next < m_pending.size();
	}

	/// @brief 直前に返したゲイン。まだ返していなければ 1
	[[nodiscard]] float value() const noexcept
	{
		return static_cast<float>(m_value);
	}

private:
	struct Segment
	{
		std::uint64_t start = 0;
		double target = 1.0;
		std::uint32_t ramp = 0;
		FadeCurve curve = FadeCurve::EqualPower;
	};

	[[nodiscard]] double shape(double t) const
	{
		if (m_active.curve == FadeCurve::Linear)
		{
			return t;
		}
		const double halfPi = 1.57079632679489661923;
		return (m_active.target >= m_from) ? std::sin(t * halfPi) : 1.0 - std::cos(t * halfPi);
	}

	std::vector<Segment> m_pending;
	std::size_t m_next = 0;
	Segment m_active;
	bool m_running = false;
	double m_from = 1.0;
	double m_value = 1.0;
	std::uint64_t m_frame = 0;
};

/// @brief 小節 1 つ。拍子が小節ごとに違う曲では、長さも違う
struct BarInfo
{
	int pass = 0;                  ///< 何周目か (0 から)。ループの 2 周目以降は、ループ点より後ろの最初の小節の頭から数える
	std::int64_t index = 0;        ///< その周の中での通し番号 (0 から)
	std::int64_t tick = 0;         ///< 小節の頭の、曲の中の tick (ループの 2 周目も、曲の中の位置)
	std::int64_t ticks = 0;        ///< 小節の長さ (tick)。次の拍子の変更か、周の最後で切れた小節は短い
	std::uint64_t frame = 0;       ///< 小節の頭の出力フレーム番号
	std::uint64_t frames = 0;      ///< 小節の長さ (出力フレーム)
};

/// @brief 小節や拍の先頭に対応する出力フレーム番号の表
/// @details 出力レートに合わせて、テンポの変化とループを 1 度たどって作る。
/// 境界は、曲中の tick 番号が ticksPerStep の倍数になる位置。拍子の表 (MeterMap) を渡すと、拍子の変更に従う小節の頭も使える。
/// ループの 2 周目は LoopPoint の tick から数える。
/// チップのネイティブレートで進む時計とは、整数の丸めにより 1 フレームほどずれることがある。
///
/// 終わらない曲 (loopCount が 0 以下) と、区間を使う曲は、曲全体の表を作れないので、中身を Playhead にして、必要になった分だけ作る。
/// この場合の bars()、frameOfTick()、tickAtFrame() は、Playhead が残している範囲 (再生位置の 2 秒前から先) だけを見る。
/// passCount()、passTicks()、passFrames() は 0 を返し、endFrame() は 0 を返す。
class TickGrid
{
public:
	static constexpr std::int64_t TICKS_PER_BEAT = TickClock::TICKS_PER_QUARTER;
	static constexpr std::int64_t TICKS_PER_BAR_4_4 = TICKS_PER_BEAT * 4;
	/// @brief nextBoundary の ticksPerStep に渡すと、曲の拍子 (M や #meter。無ければ 4/4) の小節の頭を使う
	static constexpr std::int64_t SONG_METER = 0;

	TickGrid() = default;

	/// @param events Tempo と LoopPoint を含む、並べ替え済みの全イベント
	/// @param meter 曲の拍子の表。空なら 4/4
	/// @param initialMicro 最初のテンポの端数 (百万分の 1 BPM 単位)
	TickGrid(const std::vector<SeqEvent>& events, int loopCount, std::uint32_t outputRate, int initialBpm,
		MeterMap meter = MeterMap(), int initialMicro = 0)
		: m_meter(std::move(meter))
	{
		if (loopCount <= 0)
		{
			Playhead::Config config;
			config.outputRate = outputRate;
			config.initialBpm = initialBpm;
			config.initialBpmMicro = initialMicro;
			config.loopCount = loopCount;
			config.meter = m_meter;
			config.prune = true;
			m_playhead = std::make_shared<Playhead>(std::move(config), std::make_shared<const std::vector<SeqEvent>>(events));
			return;
		}
		TickClock clock(outputRate, TickClock::Rounding::CarryRemainder, initialBpm, initialMicro);
		TimelineCursor cursor(events, loopCount);
		int pass = 0;
		std::int64_t previousTick = -1;
		while (!cursor.finished())
		{
			const std::int64_t tick = cursor.tick();
			if (previousTick >= 0 && tick <= previousTick)
			{
				++pass;
			}
			previousTick = tick;
			m_frames.push_back(clock.position());
			m_ticks.push_back(tick);
			m_passes.push_back(pass);
			static_cast<void>(cursor.step(clock, [](const SeqEvent&) {}));
		}
		m_endFrame = clock.position();
	}

	/// @brief 終わらない曲か区間を使う曲の表。Playhead を共有する
	explicit TickGrid(std::shared_ptr<Playhead> playhead)
		: m_playhead(std::move(playhead))
	{
		if (m_playhead)
		{
			m_meter = m_playhead->meter();
		}
	}

	/// @brief 中身の Playhead。有限の曲で区間も使わないときは null
	[[nodiscard]] const std::shared_ptr<Playhead>& playhead() const noexcept
	{
		return m_playhead;
	}

	/// @brief atOrAfterFrame 以降で、tick が ticksPerStep の倍数になる最初のフレーム番号
	/// @param ticksPerStep SONG_METER (0) なら、曲の拍子の小節の頭
	/// @details 曲の最後までに境界がなければ atOrAfterFrame を返す。
	[[nodiscard]] std::uint64_t nextBoundary(std::uint64_t atOrAfterFrame, std::int64_t ticksPerStep = TICKS_PER_BAR_4_4) const
	{
		if (m_playhead)
		{
			return m_playhead->nextBoundary(atOrAfterFrame, ticksPerStep);
		}
		const bool byMeter = ticksPerStep == SONG_METER;
		const std::int64_t step = std::max<std::int64_t>(1, ticksPerStep);
		auto it = std::lower_bound(m_frames.begin(), m_frames.end(), atOrAfterFrame);
		for (std::size_t i = static_cast<std::size_t>(it - m_frames.begin()); i < m_frames.size(); ++i)
		{
			if (byMeter ? m_meter.isBarStart(m_ticks[i]) : (m_ticks[i] % step == 0))
			{
				return m_frames[i];
			}
		}
		return atOrAfterFrame;
	}

	/// @brief 最後の tick が終わるフレーム番号。チップの尾は含まない
	[[nodiscard]] std::uint64_t endFrame() const
	{
		return m_playhead ? m_playhead->endFrame() : m_endFrame;
	}

	/// @brief 曲を何周流すか (ループ点より後ろを繰り返した回数を含む)
	[[nodiscard]] int passCount() const noexcept
	{
		return m_passes.empty() ? 0 : m_passes.back() + 1;
	}

	/// @brief pass 周目の tick の数。範囲外は 0
	[[nodiscard]] std::int64_t passTicks(int pass) const noexcept
	{
		return static_cast<std::int64_t>(std::count(m_passes.begin(), m_passes.end(), pass));
	}

	/// @brief pass 周目の長さ (出力フレーム)。範囲外は 0
	[[nodiscard]] std::uint64_t passFrames(int pass) const noexcept
	{
		const auto first = std::find(m_passes.begin(), m_passes.end(), pass);
		if (first == m_passes.end())
		{
			return 0;
		}
		const auto last = std::find(first, m_passes.end(), pass + 1);
		const std::uint64_t begin = m_frames[static_cast<std::size_t>(first - m_passes.begin())];
		const std::uint64_t end = last == m_passes.end() ? m_endFrame : m_frames[static_cast<std::size_t>(last - m_passes.begin())];
		return end - begin;
	}

	/// @brief 曲の拍子の表
	[[nodiscard]] const MeterMap& meter() const noexcept
	{
		return m_meter;
	}

	/// @brief 全部の周の小節の表。ループがあれば、周ごとに並ぶ
	/// @details 小節の頭は、曲の拍子 (M や #meter) で決まる。拍子の指定が無ければ 4/4 (192 tick) の小節。
	[[nodiscard]] std::vector<BarInfo> bars() const
	{
		if (m_playhead)
		{
			return playheadBars();
		}
		std::vector<BarInfo> out;
		std::int64_t index = 0;
		int pass = -1;
		for (std::size_t i = 0; i < m_frames.size(); ++i)
		{
			if (m_passes[i] != pass)
			{
				pass = m_passes[i];
				index = 0;
			}
			if (!m_meter.isBarStart(m_ticks[i]))
			{
				continue;
			}
			std::size_t end = i + 1;
			while (end < m_frames.size() && m_passes[end] == pass && !m_meter.isBarStart(m_ticks[end]))
			{
				++end;
			}
			BarInfo bar;
			bar.pass = pass;
			bar.index = index++;
			bar.tick = m_ticks[i];
			bar.ticks = static_cast<std::int64_t>(end - i);
			bar.frame = m_frames[i];
			bar.frames = (end < m_frames.size() ? m_frames[end] : m_endFrame) - m_frames[i];
			out.push_back(bar);
		}
		return out;
	}

	/// @brief 曲の中の tick が pass 周目で始まる出力フレーム番号
	/// @return その周に tick が無ければ最後の tick の終わり (endFrame())
	[[nodiscard]] std::uint64_t frameOfTick(std::int64_t tick, int pass = 0) const
	{
		if (m_playhead)
		{
			for (const Playhead::TickRecord& r : m_playhead->recordsSnapshot())
			{
				if (r.tick == tick && static_cast<int>(r.wraps) == pass)
				{
					return r.frame;
				}
			}
			return 0;
		}
		for (std::size_t i = 0; i < m_frames.size(); ++i)
		{
			if (m_passes[i] == pass && m_ticks[i] == tick)
			{
				return m_frames[i];
			}
		}
		return m_endFrame;
	}

	/// @brief 出力フレーム番号が入る tick (曲の中の位置。ループの 2 周目も曲の中の位置)
	/// @return 曲の終わり以降なら最後の tick
	[[nodiscard]] std::int64_t tickAtFrame(std::uint64_t frame) const
	{
		if (m_playhead)
		{
			std::int64_t tick = 0;
			for (const Playhead::TickRecord& r : m_playhead->recordsSnapshot())
			{
				if (r.frame > frame)
				{
					break;
				}
				tick = r.tick;
			}
			return tick;
		}
		if (m_frames.empty())
		{
			return 0;
		}
		const auto it = std::upper_bound(m_frames.begin(), m_frames.end(), frame);
		const std::size_t i = it == m_frames.begin() ? 0 : static_cast<std::size_t>(it - m_frames.begin()) - 1;
		return m_ticks[i];
	}

private:
	/// @brief Playhead が残している範囲の小節の表 (bars() の Playhead 版)
	[[nodiscard]] std::vector<BarInfo> playheadBars() const
	{
		const std::vector<Playhead::TickRecord> recs = m_playhead->recordsSnapshot();
		std::vector<BarInfo> out;
		std::int64_t index = 0;
		std::uint64_t pass = ~std::uint64_t{0};
		for (std::size_t i = 0; i < recs.size(); ++i)
		{
			if (recs[i].wraps != pass)
			{
				pass = recs[i].wraps;
				index = 0;
			}
			if (!m_meter.isBarStart(recs[i].tick))
			{
				continue;
			}
			std::size_t end = i + 1;
			while (end < recs.size() && recs[end].wraps == pass && !m_meter.isBarStart(recs[end].tick))
			{
				++end;
			}
			if (end >= recs.size())
			{
				break;   // 最後の小節は、終わりのフレームがまだ分からない
			}
			BarInfo bar;
			bar.pass = static_cast<int>(pass);
			bar.index = index++;
			bar.tick = recs[i].tick;
			bar.ticks = static_cast<std::int64_t>(end - i);
			bar.frame = recs[i].frame;
			bar.frames = recs[end].frame - recs[i].frame;
			out.push_back(bar);
		}
		return out;
	}

	std::vector<std::uint64_t> m_frames;
	std::vector<std::int64_t> m_ticks;
	std::vector<int> m_passes;
	std::uint64_t m_endFrame = 0;
	MeterMap m_meter;
	std::shared_ptr<Playhead> m_playhead;
};

/// @brief 層ごとのゲイン操作と小節位置の表。ストリームが持つ
class LayerControl
{
public:
	LayerControl() = default;

	LayerControl(std::size_t layerCount, TickGrid grid)
		: m_tracks(layerCount)
		, m_grid(std::move(grid))
	{
	}

	[[nodiscard]] std::size_t layerCount() const noexcept
	{
		return m_tracks.size();
	}

	/// @throws std::out_of_range layer が範囲外のとき
	void schedule(std::size_t layer, std::uint64_t startFrame, float target, std::uint32_t rampFrames, FadeCurve curve)
	{
		check(layer).schedule(startFrame, target, rampFrames, curve);
	}

	/// @brief atOrAfterFrame 以降の最初の境界から層のゲインを変える。既定の境界は 4/4 拍子の小節の先頭
	/// @return 変化を始めるフレーム番号
	std::uint64_t scheduleAtBoundary(std::size_t layer, std::uint64_t atOrAfterFrame, float target,
		std::uint32_t rampFrames, FadeCurve curve, std::int64_t ticksPerStep)
	{
		const std::uint64_t start = m_grid.nextBoundary(atOrAfterFrame, ticksPerStep);
		check(layer).schedule(start, target, rampFrames, curve);
		return start;
	}

	[[nodiscard]] std::uint64_t nextBoundary(std::uint64_t atOrAfterFrame, std::int64_t ticksPerStep) const
	{
		return m_grid.nextBoundary(atOrAfterFrame, ticksPerStep);
	}

	[[nodiscard]] const TickGrid& grid() const noexcept
	{
		return m_grid;
	}

	[[nodiscard]] std::vector<LayerGainTrack>& tracks() noexcept
	{
		return m_tracks;
	}

	/// @brief ゲインを処理したフレーム数。この番号より前の命令は遅れたものとして扱う
	[[nodiscard]] std::uint64_t processedFrames() const noexcept
	{
		return m_tracks.empty() ? 0 : m_tracks.front().frame();
	}

private:
	LayerGainTrack& check(std::size_t layer)
	{
		if (layer >= m_tracks.size())
		{
			throw std::out_of_range("layer " + std::to_string(layer) + " does not exist (layer count = "
				+ std::to_string(m_tracks.size()) + ")");
		}
		return m_tracks[layer];
	}

	std::vector<LayerGainTrack> m_tracks;
	TickGrid m_grid;
};

} // namespace mitiru_mml
