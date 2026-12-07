#pragma once
/// @file TrackRate.hpp
/// @brief トラックごとの時間の速さ (Xrate=) を、イベントの時刻に掛ける
/// @details 速さ r のトラックの tick t は、全体の t / r tick にあたる。tick の途中になる位置は、その tick のサンプル数に比例した
///          sampleOffset にする (humanize と同じ、tick の先頭からのサンプル数)。変換は単調なので、トラックの中の順序は変わらない。
///          Tempo、LoopPoint、End は全体の時間軸のマーカーなので動かさない。

#include <mitiru_mml/TimeMarks.hpp>
#include <mitiru_mml/Timeline.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief 1 トラックのイベントの時刻を、速さの表に従って動かす
/// @param positions tickPositions の結果 (tick の先頭のサンプル位置。末尾の要素は最後の tick の次)。動かしたあとの最後の tick まで届くこと
/// @return tick、sampleOffset の順に並べ、order を 0 から振り直したイベント。表が等速なら events をそのまま返す
[[nodiscard]] inline std::vector<SeqEvent> applyTrackRate(const std::vector<SeqEvent>& events, const RateMap& rates,
	const std::vector<std::uint64_t>& positions)
{
	if (rates.isIdentity() || events.empty() || positions.size() < 2)
	{
		return events;
	}
	struct Item
	{
		SeqEvent event;
		std::int64_t sourceTick;
		std::uint32_t sourceOrder;
	};
	const std::int64_t lastTick = static_cast<std::int64_t>(positions.size()) - 2;
	std::vector<Item> items;
	items.reserve(events.size());
	for (const SeqEvent& source : events)
	{
		Item item{source, source.tick, source.order};
		const bool marker = source.type == SeqEventType::Tempo || source.type == SeqEventType::LoopPoint || source.type == SeqEventType::End;
		if (!marker)
		{
			const std::int64_t position = rates.map(source.tick);
			const std::int64_t tick = std::min(position / RateMap::MICRO, lastTick);
			const std::int64_t fraction = tick == position / RateMap::MICRO ? position % RateMap::MICRO : 0;
			const std::int64_t length = static_cast<std::int64_t>(positions[static_cast<std::size_t>(tick) + 1])
				- static_cast<std::int64_t>(positions[static_cast<std::size_t>(tick)]);
			item.event.tick = tick;
			item.event.sampleOffset = static_cast<std::int32_t>(fraction * length / RateMap::MICRO);
		}
		items.push_back(item);
	}
	std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b)
		{
			if (a.event.tick != b.event.tick) return a.event.tick < b.event.tick;
			if (a.event.sampleOffset != b.event.sampleOffset) return a.event.sampleOffset < b.event.sampleOffset;
			if (a.sourceTick != b.sourceTick) return a.sourceTick < b.sourceTick;
			return a.sourceOrder < b.sourceOrder;
		});
	std::vector<SeqEvent> out;
	out.reserve(items.size());
	for (Item& item : items)
	{
		item.event.order = static_cast<std::uint32_t>(out.size());
		out.push_back(item.event);
	}
	return out;
}

} // namespace mitiru_mml
