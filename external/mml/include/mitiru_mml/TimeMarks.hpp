#pragma once
/// @file TimeMarks.hpp
/// @brief 拍子 (小節の長さ) と、トラックごとの時間の速さの記録
/// @details どちらも、イベントの列には入れずに、MML を読んだ側が別に持ち帰る。イベントの列は今までと同じ形のままなので、
///          使わない曲の出力は変わらない。tick は、MML の中の tick (四分音符 48 tick)。

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief 拍子の変更。tick から先の 1 小節は barTicks tick (M7/8 なら 168)
struct MeterMark
{
	std::int64_t tick = 0;
	std::int64_t barTicks = 192;
};

/// @brief トラックの時間の速さの変更 (Xrate=1.0143)。tick から先、トラックの 1 tick が全体の 1/速さ tick にあたる
struct RateMark
{
	std::int64_t tick = 0;
	std::int32_t micro = 1000000;   ///< 速さ。百万分の 1 単位で、1000000 が等速
};

/// @brief MmlEventBuilder が、イベントの列とは別に持ち帰る、トラックの時間についての記録
struct TrackTimeMarks
{
	std::vector<MeterMark> meters;
	std::vector<RateMark> rates;

	/// @brief 等速でない区間を 1 つでも持つか
	[[nodiscard]] bool hasRate() const noexcept
	{
		return std::any_of(rates.begin(), rates.end(), [](const RateMark& r) { return r.micro != 1000000; });
	}
};

/// @brief #meter の語 1 つ (7/8 か 7/8*4) を読む。読めなければ理由を返し、読めれば空の文字列を返す
/// @param[out] barTicks 1 小節の tick 数
/// @param[out] count 小節の数 (* を書かなければ 0)
[[nodiscard]] inline std::string parseMeterWord(const std::string& word, std::int64_t& barTicks, std::int64_t& count)
{
	const auto toWhole = [](const std::string& text, int& out)
	{
		char* end = nullptr;
		const long v = std::strtol(text.c_str(), &end, 10);
		if (text.empty() || end == text.c_str() || *end != '\0' || v > 100000000L)
		{
			return false;
		}
		out = static_cast<int>(v);
		return true;
	};
	const auto slash = word.find('/');
	if (slash == std::string::npos)
	{
		return "'" + word + "' は 7/8 のように 分子/分母 で書きます";
	}
	const auto star = word.find('*');
	int numerator = 0;
	int denominator = 0;
	int bars = 0;
	const std::string top = word.substr(0, slash);
	const std::string bottom = word.substr(slash + 1, star == std::string::npos ? std::string::npos : star - slash - 1);
	if (!toWhole(top, numerator) || !toWhole(bottom, denominator) || numerator < 1 || denominator < 1)
	{
		return "'" + word + "' は 7/8 のように 分子/分母 の正の整数で書きます";
	}
	const long long total = static_cast<long long>(numerator) * 192;
	if (total % denominator != 0 || total / denominator > 1000000)
	{
		return "拍子 " + std::to_string(numerator) + "/" + std::to_string(denominator)
			+ " は、1 小節が 192 tick (全音符) を割り切れる整数 tick になりません";
	}
	if (star != std::string::npos && (!toWhole(word.substr(star + 1), bars) || bars < 1))
	{
		return "'" + word + "' の * のあとは小節の数 (1 以上の整数) です";
	}
	barTicks = total / denominator;
	count = bars;
	return {};
}

/// @brief 拍子の表。小節の先頭の tick を求める
/// @details 拍子の変更が無い間は 4/4 (192 tick) で、tick 0 から数える。拍子の変更の tick は、そこから新しい小節が始まるマーカーで、
///          前の小節が途中でも切れる。同じ tick に複数あれば、並びの後ろのものが効く。
class MeterMap
{
public:
	static constexpr std::int64_t DEFAULT_BAR_TICKS = 192;

	MeterMap() = default;

	/// @param marks 並びの順を保ったまま、tick で並べ直す。barTicks が 1 未満のものは捨てる
	explicit MeterMap(std::vector<MeterMark> marks)
	{
		marks.erase(std::remove_if(marks.begin(), marks.end(), [](const MeterMark& m) { return m.barTicks < 1 || m.tick < 0; }),
			marks.end());
		std::stable_sort(marks.begin(), marks.end(), [](const MeterMark& a, const MeterMark& b) { return a.tick < b.tick; });
		for (const MeterMark& m : marks)
		{
			if (!m_segments.empty() && m_segments.back().tick == m.tick)
			{
				m_segments.back() = m;
			}
			else
			{
				m_segments.push_back(m);
			}
		}
		if (m_segments.empty() || m_segments.front().tick > 0)
		{
			m_segments.insert(m_segments.begin(), MeterMark{0, DEFAULT_BAR_TICKS});
		}
	}

	/// @brief 4/4 のままか (拍子の変更が無い)
	[[nodiscard]] bool isDefault() const noexcept
	{
		return m_segments.empty() || (m_segments.size() == 1 && m_segments.front().barTicks == DEFAULT_BAR_TICKS);
	}

	/// @brief tick を含む小節の先頭の tick
	[[nodiscard]] std::int64_t barStart(std::int64_t tick) const noexcept
	{
		const MeterMark& seg = segmentAt(tick);
		return seg.tick + ((tick - seg.tick) / seg.barTicks) * seg.barTicks;
	}

	/// @brief tick を含む小節の長さ (tick)。次の拍子の変更で短く切られる前の、拍子本来の長さ
	[[nodiscard]] std::int64_t barTicksAt(std::int64_t tick) const noexcept
	{
		return segmentAt(tick).barTicks;
	}

	/// @brief tick が小節の先頭か
	[[nodiscard]] bool isBarStart(std::int64_t tick) const noexcept
	{
		return tick >= 0 && barStart(tick) == tick;
	}

	/// @brief tick を含む小節の番号 (0 から)。拍子の変更で切れた小節も 1 つに数える
	[[nodiscard]] std::int64_t barIndex(std::int64_t tick) const noexcept
	{
		if (m_segments.empty())
		{
			return tick / DEFAULT_BAR_TICKS;
		}
		std::int64_t index = 0;
		for (std::size_t i = 0; i < m_segments.size(); ++i)
		{
			const MeterMark& seg = m_segments[i];
			if (i + 1 == m_segments.size() || tick < m_segments[i + 1].tick)
			{
				return index + (tick - seg.tick) / seg.barTicks;
			}
			index += (m_segments[i + 1].tick - seg.tick + seg.barTicks - 1) / seg.barTicks;
		}
		return index;
	}

	/// @brief index 番目 (0 から) の小節の先頭の tick。barIndex の逆
	[[nodiscard]] std::int64_t tickOfBar(std::int64_t index) const noexcept
	{
		if (m_segments.empty())
		{
			return index * DEFAULT_BAR_TICKS;
		}
		std::int64_t remaining = index;
		for (std::size_t i = 0; i < m_segments.size(); ++i)
		{
			const MeterMark& seg = m_segments[i];
			if (i + 1 == m_segments.size())
			{
				return seg.tick + remaining * seg.barTicks;
			}
			const std::int64_t bars = (m_segments[i + 1].tick - seg.tick + seg.barTicks - 1) / seg.barTicks;
			if (remaining < bars)
			{
				return seg.tick + remaining * seg.barTicks;
			}
			remaining -= bars;
		}
		return 0;
	}

	/// @brief tick から次の小節の先頭 (tick より後) までの tick 数。次の拍子の変更があれば、そこで切れる
	[[nodiscard]] std::int64_t nextBarStart(std::int64_t tick) const noexcept
	{
		const MeterMark& seg = segmentAt(tick);
		const std::int64_t next = barStart(tick) + seg.barTicks;
		const auto it = std::upper_bound(m_segments.begin(), m_segments.end(), tick,
			[](std::int64_t t, const MeterMark& m) { return t < m.tick; });
		if (it != m_segments.end() && it->tick < next)
		{
			return it->tick;
		}
		return next;
	}

private:
	[[nodiscard]] const MeterMark& segmentAt(std::int64_t tick) const noexcept
	{
		static const MeterMark DEFAULT_SEGMENT{0, DEFAULT_BAR_TICKS};
		if (m_segments.empty())
		{
			return DEFAULT_SEGMENT;
		}
		const auto it = std::upper_bound(m_segments.begin(), m_segments.end(), tick,
			[](std::int64_t t, const MeterMark& m) { return t < m.tick; });
		return it == m_segments.begin() ? m_segments.front() : *(it - 1);
	}

	std::vector<MeterMark> m_segments;
};

/// @brief 速さの変更の表。トラックの tick を、全体の時間軸の位置 (百万分の 1 tick 単位) に直す
/// @details 速さが r のトラックの tick t は、全体の t / r tick にあたる (r が 1 より大きいと、速く進む)。
///          変更の tick の前後で位置が飛ばないよう、変更の位置は、それまでの速さで求めた位置をそのまま引き継ぐ。整数だけで計算する。
class RateMap
{
public:
	static constexpr std::int64_t MICRO = 1000000;

	RateMap() = default;

	/// @param marks tick の並びでなくてもよい。同じ tick は後ろのものが効く。範囲外 (0 以下) の速さは捨てる
	explicit RateMap(std::vector<RateMark> marks)
	{
		marks.erase(std::remove_if(marks.begin(), marks.end(), [](const RateMark& r) { return r.micro < 1 || r.tick < 0; }), marks.end());
		std::stable_sort(marks.begin(), marks.end(), [](const RateMark& a, const RateMark& b) { return a.tick < b.tick; });
		std::vector<RateMark> unique;
		for (const RateMark& m : marks)
		{
			if (!unique.empty() && unique.back().tick == m.tick)
			{
				unique.back() = m;
			}
			else
			{
				unique.push_back(m);
			}
		}
		std::int64_t position = 0;
		std::int64_t lastTick = 0;
		std::int32_t rate = static_cast<std::int32_t>(MICRO);
		for (const RateMark& m : unique)
		{
			position += advance(m.tick - lastTick, rate);
			lastTick = m.tick;
			rate = m.micro;
			m_starts.push_back({m.tick, position, rate});
		}
	}

	/// @brief 等速のままか
	[[nodiscard]] bool isIdentity() const noexcept
	{
		return std::all_of(m_starts.begin(), m_starts.end(), [](const Start& s) { return s.rate == MICRO; });
	}

	/// @brief トラックの tick を、全体の時間軸の位置 (百万分の 1 tick) に直す。単調に増える
	[[nodiscard]] std::int64_t map(std::int64_t tick) const noexcept
	{
		const auto it = std::upper_bound(m_starts.begin(), m_starts.end(), tick,
			[](std::int64_t t, const Start& s) { return t < s.tick; });
		if (it == m_starts.begin())
		{
			return advance(tick, static_cast<std::int32_t>(MICRO));
		}
		const Start& s = *(it - 1);
		return s.position + advance(tick - s.tick, s.rate);
	}

private:
	struct Start
	{
		std::int64_t tick;
		std::int64_t position;
		std::int32_t rate;
	};

	/// @brief 速さ rate の区間で ticks だけ進むと、全体の時間軸で何 (百万分の 1 tick) 進むか。ticks が負でも切り捨てを一定にする
	[[nodiscard]] static std::int64_t advance(std::int64_t ticks, std::int32_t rate) noexcept
	{
		// ticks * 1e12 / rate。ticks が 90 万 tick (約 10 万拍) までなら int64 に収まる
		return ticks * MICRO * MICRO / rate;
	}

	std::vector<Start> m_starts;
};

} // namespace mitiru_mml
