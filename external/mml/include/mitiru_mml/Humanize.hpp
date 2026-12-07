#pragma once
/// @file Humanize.hpp
/// @brief 発音のタイミングとベロシティを決定的に揺らす宣言
/// @details 発音時刻は整数の tick でしか持てず、120 BPM では 1 tick が約 10 ミリ秒になる。揺らした時刻は tick と tick の先頭からのサンプル数（SeqEvent::sampleOffset）に直す。
/// ベロシティは 16 段なので、音ごとのゲイン（NoteOn の c。1000 が 1 倍）で細かく揺らす。
/// 揺れはシード、トラック、tick、最初の音名だけで決まり、何度描いても変わらない。
/// 対象は synth、sampler、drums のトラックだけ。チップ音源は、近藤浩治の考え方（機械の正確さを芸にする）に合わせて揺らさない。
///
/// 音を壊さないための決まり
/// - 1 つの音は 1 つの揺れを持つ。和音も 1 つとして扱う。同じ tick、同じチャンネルで NoteOn より前にある音量、定位、音色、X の変更も一緒に動かす。
/// - NoteOff は直前に鳴らした音と同じ量だけ動かし、音の長さを保つ。
/// - 同じチャンネルではイベントの順序を変えない。NoteOff は同じチャンネルの NoteOn に追い越されず、NoteOn は直前の NoteOff を追い越さない。
/// - 時刻は 0 より前、最初のループ点より先、1 周の最後の tick より先へ動かさない。
/// - Tempo、LoopPoint、End は動かさない。

#include <mitiru_mml/ModernRng.hpp>
#include <mitiru_mml/Timeline.hpp>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

/// @brief humanize の指定の上限。超える値は指定どおりに鳴らないため、読み取り時にエラーにする
namespace humanize_limit
{
inline constexpr float MAX_TIME_MS = 100.0f;
inline constexpr float MAX_VEL_PERCENT = 100.0f;
inline constexpr float MAX_BIAS_MS = 200.0f;
} // namespace humanize_limit

/// @brief トラックの humanize= の指定。曲全体の #humanize に重ねる
struct HumanizeSpec
{
	bool off = false;                 ///< humanize=off。曲全体の指定も、このトラックには掛けない (bias は効く)
	std::optional<float> timeMs;      ///< 発音の時刻の揺れの幅 (±ミリ秒)。無ければ曲全体の値
	std::optional<float> velPercent;  ///< 音量の揺れの幅 (±%)。無ければ曲全体の値
	float biasMs = 0.0f;              ///< このトラックを一定の量だけ遅らせる (負なら先に出す)
};

struct HumanizeSettings
{
	float timeMs = 0.0f;
	float velPercent = 0.0f;
	std::uint32_t seed = 0;
};

/// @brief 読み取りの結果。message に報告があるときは値を使わない
struct HumanizeParse
{
	std::vector<std::string> messages;
	[[nodiscard]] bool ok() const noexcept
	{
		return messages.empty();
	}
};

[[nodiscard]] inline bool humanizeToFloat(const std::string& text, float& out)
{
	if (text.empty())
	{
		return false;
	}
	char* end = nullptr;
	const float v = std::strtof(text.c_str(), &end);
	if (end == text.c_str() || *end != '\0' || !std::isfinite(v))
	{
		return false;
	}
	out = v;
	return true;
}

inline void humanizeNumber(const std::string& what, const std::string& text, float low, float high, const char* unit,
	float& out, HumanizeParse& parse)
{
	float v = 0.0f;
	if (!humanizeToFloat(text, v))
	{
		parse.messages.push_back(what + " の値 '" + text + "' は数で書きます");
		return;
	}
	if (v < low || v > high)
	{
		const auto show = [](float x)
		{
			char buffer[32];
			std::snprintf(buffer, sizeof(buffer), "%g", static_cast<double>(x));
			return std::string(buffer);
		};
		parse.messages.push_back(what + " の値 " + text + " は " + show(low) + "〜" + show(high) + " (" + unit + ") の外です");
		return;
	}
	out = v;
}

/// @brief #track の humanize= の値（time:6,vel:10,bias:15 または off）を読む
[[nodiscard]] inline HumanizeParse parseTrackHumanize(const std::string& value, HumanizeSpec& out)
{
	HumanizeParse parse;
	std::size_t begin = 0;
	while (begin <= value.size())
	{
		const std::size_t comma = std::min(value.find(',', begin), value.size());
		const std::string item = value.substr(begin, comma - begin);
		begin = comma + 1;
		const std::size_t colon = item.find(':');
		std::string key = item.substr(0, colon);
		for (char& c : key)
		{
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		if (colon == std::string::npos)
		{
			if (key == "off")
			{
				out.off = true;
			}
			else if (key != "on")
			{
				parse.messages.push_back("humanize の '" + item + "' を読めません (off、on、time:ms、vel:%、bias:ms)");
			}
			continue;
		}
		const std::string number = item.substr(colon + 1);
		float v = 0.0f;
		if (key == "time")
		{
			humanizeNumber("humanize の time", number, 0.0f, humanize_limit::MAX_TIME_MS, "ms", v, parse);
			out.timeMs = v;
		}
		else if (key == "vel")
		{
			humanizeNumber("humanize の vel", number, 0.0f, humanize_limit::MAX_VEL_PERCENT, "%", v, parse);
			out.velPercent = v;
		}
		else if (key == "bias")
		{
			humanizeNumber("humanize の bias", number, -humanize_limit::MAX_BIAS_MS, humanize_limit::MAX_BIAS_MS, "ms", v, parse);
			out.biasMs = v;
		}
		else
		{
			parse.messages.push_back("humanize に知らない項目 '" + key + "' があります (time、vel、bias)");
		}
	}
	return parse;
}

/// @brief #humanize の指示（time=6 vel=10 seed=3 または off）を読む
/// @param words 指示名のあとの語
[[nodiscard]] inline HumanizeParse parseHumanizeDirective(const std::vector<std::string>& words, HumanizeSettings& out)
{
	HumanizeParse parse;
	for (const std::string& word : words)
	{
		const std::size_t eq = word.find('=');
		std::string key = word.substr(0, eq);
		for (char& c : key)
		{
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		if (eq == std::string::npos)
		{
			if (key == "off")
			{
				out = HumanizeSettings{};
			}
			else
			{
				parse.messages.push_back("#humanize の '" + word + "' を読めません (time=ms vel=% seed=n、または off)");
			}
			continue;
		}
		const std::string number = word.substr(eq + 1);
		if (key == "time")
		{
			humanizeNumber("#humanize の time", number, 0.0f, humanize_limit::MAX_TIME_MS, "ms", out.timeMs, parse);
		}
		else if (key == "vel")
		{
			humanizeNumber("#humanize の vel", number, 0.0f, humanize_limit::MAX_VEL_PERCENT, "%", out.velPercent, parse);
		}
		else if (key == "seed")
		{
			// float を通すと 2^24 を超える値が別の整数になるので、整数のまま読む
			char* end = nullptr;
			const unsigned long long v = std::strtoull(number.c_str(), &end, 10);
			if (number.empty() || end == number.c_str() || *end != '\0' || number[0] == '-' || v > 0xFFFFFFFFull)
			{
				parse.messages.push_back("#humanize の seed の値 '" + number + "' は 0〜4294967295 の整数で書きます");
			}
			else
			{
				out.seed = static_cast<std::uint32_t>(v);
			}
		}
		else
		{
			parse.messages.push_back("#humanize に知らない項目 '" + key + "' があります (time、vel、seed)");
		}
	}
	return parse;
}

/// @brief 曲全体とトラックの指定を合わせた、1 トラック分の揺れ
struct HumanizeParams
{
	float timeMs = 0.0f;
	float velPercent = 0.0f;
	float biasMs = 0.0f;
	float gainScale = 1.0f;   ///< すべての NoteOn のゲインに掛ける倍率 (double= の音量)
	std::uint32_t seed = 0;

	[[nodiscard]] bool active() const noexcept
	{
		return timeMs > 0.0f || velPercent > 0.0f || biasMs != 0.0f || gainScale != 1.0f;
	}
};

[[nodiscard]] inline HumanizeParams resolveHumanize(const HumanizeSettings& global, const HumanizeSpec& track) noexcept
{
	HumanizeParams p;
	p.seed = global.seed;
	p.biasMs = track.biasMs;
	if (!track.off)
	{
		p.timeMs = track.timeMs.value_or(global.timeMs);
		p.velPercent = track.velPercent.value_or(global.velPercent);
	}
	return p;
}

/// @brief tick の先頭のサンプル位置。positions[t] は tick t の先頭、末尾の要素は最後の tick の次
/// @details playTimeline と同じ時計を使い、CarryRemainder で 1 周分をたどる。同じ tick の Tempo は後ろのものを使う。
/// ループの 2 周目では端数が 1 サンプルほどずれることがあるが、tick 内の位置は実行時に丸める。
[[nodiscard]] inline std::vector<std::uint64_t> tickPositions(const std::vector<SeqEvent>& sortedTempoEvents, int initialBpm,
	std::uint32_t rate, std::int64_t lastTick, int initialMicro = 0)
{
	std::vector<std::uint64_t> positions;
	positions.reserve(static_cast<std::size_t>(std::max<std::int64_t>(lastTick, 0)) + 2);
	TickClock clock(rate, TickClock::Rounding::CarryRemainder, initialBpm, initialMicro);
	std::size_t index = 0;
	for (std::int64_t tick = 0; tick <= lastTick; ++tick)
	{
		while (index < sortedTempoEvents.size() && sortedTempoEvents[index].tick <= tick)
		{
			clock.setTempo(sortedTempoEvents[index].a, sortedTempoEvents[index].b);
			++index;
		}
		positions.push_back(clock.position());
		static_cast<void>(clock.advance());
	}
	positions.push_back(clock.position());
	return positions;
}

struct HumanizeWindow
{
	std::int64_t loopTick = -1;     ///< 最初の LoopPoint の tick。無ければ -1
	std::int64_t lastTick = 0;      ///< 1 周の最後の tick
};

namespace humanize_detail
{

inline constexpr std::uint32_t TIME_SALT = 0x7117u;
inline constexpr std::uint32_t VEL_SALT = 0x4E10u;

[[nodiscard]] inline std::int64_t msToSamples(float ms, std::uint32_t rate) noexcept
{
	return std::llround(static_cast<double>(ms) * static_cast<double>(rate) / 1000.0);
}

struct Group
{
	bool hasNote = false;
	std::uint32_t firstOrder = 0;   ///< 最初の NoteOn の order
	int firstKey = 0;
	std::int64_t jitter = 0;        ///< 揺れ (サンプル)
};

struct ChannelState
{
	std::int64_t lastJitter = 0;
	std::int64_t barrier = INT64_MIN;  ///< NoteOn 以外のイベントの、これまでで最も遅い時刻
	std::int64_t latest = INT64_MIN;   ///< すべてのイベントの、これまでで最も遅い時刻
};

/// @brief 新しい音程を始めるイベント。Xglide のレガートの Pitch は、NoteOn と同じ揺れを受けて、続く NoteOff を同じだけずらす
[[nodiscard]] inline bool soundsNote(SeqEventType type) noexcept
{
	return type == SeqEventType::NoteOn || type == SeqEventType::Pitch;
}

[[nodiscard]] inline bool pinned(SeqEventType type) noexcept
{
	return type == SeqEventType::Tempo || type == SeqEventType::LoopPoint || type == SeqEventType::End;
}

} // namespace humanize_detail

/// @brief 1 トラック分のイベントの時刻とゲインを揺らす
/// @param events このトラックのイベント。tick、order の順でなくてもよい
/// @param positions tickPositions の結果
/// @param track シードに使うトラック番号
/// @return tick、sampleOffset の順に並べ、order を 0 から振り直したイベント
/// @details ゲインは NoteOn の c に入れる。params.active() が false のときは events をそのまま返す。
[[nodiscard]] inline std::vector<SeqEvent> humanizeEvents(const std::vector<SeqEvent>& events, const HumanizeParams& params,
	const std::vector<std::uint64_t>& positions, std::uint32_t rate, std::uint32_t track, const HumanizeWindow& window)
{
	using namespace humanize_detail;
	if (!params.active() || events.empty() || positions.size() < 2)
	{
		return events;
	}
	std::vector<SeqEvent> sorted = events;
	sortSeqEvents(sorted);
	const std::int64_t lastTick = static_cast<std::int64_t>(positions.size()) - 2;
	const auto at = [&](std::int64_t tick) -> std::int64_t
	{
		return static_cast<std::int64_t>(positions[static_cast<std::size_t>(std::clamp<std::int64_t>(tick, 0, lastTick + 1))]);
	};
	const std::int64_t timeSamples = msToSamples(params.timeMs, rate);
	const std::int64_t biasSamples = msToSamples(params.biasMs, rate);

	// 音のまとまりごとの揺れ。チャンネルと tick の組ごとに 1 つ
	std::map<std::pair<int, std::int64_t>, Group> groups;
	for (const SeqEvent& ev : sorted)
	{
		if (!soundsNote(ev.type))
		{
			continue;
		}
		Group& g = groups[{ev.channel, ev.tick}];
		if (!g.hasNote)
		{
			g.hasNote = true;
			g.firstOrder = ev.order;
			g.firstKey = ev.a;
			if (timeSamples > 0)
			{
				ModernRng rng(mixSeed(mixSeed(params.seed, track, TIME_SALT), static_cast<std::uint32_t>(ev.tick),
					static_cast<std::uint32_t>(ev.a)));
				// 2 つの一様乱数の平均。範囲の中心に寄る三角分布になる
				const float u = 0.5f * (rng.nextSigned() + rng.nextSigned());
				g.jitter = static_cast<std::int64_t>(std::llround(static_cast<double>(u) * static_cast<double>(timeSamples)));
			}
		}
	}

	std::map<int, ChannelState> channels;
	struct Placed
	{
		std::int64_t time = 0;
		std::size_t index = 0;
	};
	std::vector<Placed> placed;
	placed.reserve(sorted.size());
	for (std::size_t i = 0; i < sorted.size(); ++i)
	{
		SeqEvent& ev = sorted[i];
		// Xrate= が tick の途中に置いた発音は、その位置から揺らす (揺れの基準は書いたとおりの時刻)
		const std::int64_t base = at(ev.tick) + ev.sampleOffset;
		std::int64_t time = base;
		if (pinned(ev.type))
		{
			placed.push_back({time, i});
			continue;
		}
		ChannelState& state = channels[ev.channel];
		const auto group = groups.find({ev.channel, ev.tick});
		const bool groupHasNote = group != groups.end();
		std::int64_t jitter = 0;
		if (soundsNote(ev.type))
		{
			jitter = group->second.jitter;
		}
		else if (ev.type == SeqEventType::NoteOff)
		{
			jitter = state.lastJitter;
		}
		else if (groupHasNote && ev.order < group->second.firstOrder)
		{
			jitter = group->second.jitter;
		}
		time += biasSamples + jitter;

		// 最初のループ点をまたがず、1 周の最後の tick に収める
		const bool beforeLoop = window.loopTick >= 0 && ev.tick < window.loopTick;
		const std::int64_t low = (window.loopTick >= 0 && ev.tick >= window.loopTick) ? at(window.loopTick) : 0;
		const std::int64_t high = (beforeLoop ? at(window.loopTick) : at(std::min(window.lastTick, lastTick) + 1)) - 1;
		time = std::clamp(time, low, std::max(low, high));

		if (soundsNote(ev.type))
		{
			time = std::max(time, state.barrier);
			time = std::min(time, std::max(low, high));
			// NoteOff には実際に動いた量を使う。丸めや前の音に押されて動かなかった場合も、音の長さを保つ
			state.lastJitter = time - base - biasSamples;
			state.latest = std::max(state.latest, time);
		}
		else
		{
			time = std::max(time, state.latest);
			state.barrier = std::max(state.barrier, time);
			state.latest = std::max(state.latest, time);
		}
		time = std::min(time, std::max(low, high));
		placed.push_back({time, i});
	}

	std::stable_sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b)
		{
			return a.time < b.time;
		});

	std::vector<SeqEvent> out;
	out.reserve(placed.size());
	for (const Placed& p : placed)
	{
		SeqEvent ev = sorted[p.index];
		if (!pinned(ev.type))
		{
			const auto it = std::upper_bound(positions.begin(), positions.end(), static_cast<std::uint64_t>(p.time));
			const std::int64_t tick = std::clamp<std::int64_t>(static_cast<std::int64_t>(it - positions.begin()) - 1, 0, lastTick);
			ev.tick = tick;
			ev.sampleOffset = static_cast<std::int32_t>(p.time - at(tick));
		}
		if (ev.type == SeqEventType::NoteOn && (params.velPercent > 0.0f || params.gainScale != 1.0f))
		{
			float gain = params.gainScale;
			if (params.velPercent > 0.0f)
			{
				ModernRng rng(mixSeed(mixSeed(params.seed, track, VEL_SALT), static_cast<std::uint32_t>(sorted[p.index].tick),
					static_cast<std::uint32_t>(ev.a)));
				gain *= std::max(0.0f, 1.0f + rng.nextSigned() * params.velPercent * 0.01f);
			}
			ev.c = std::clamp(static_cast<int>(std::lround(static_cast<double>(gain) * 1000.0)), 1, 65535);
		}
		ev.order = static_cast<std::uint32_t>(out.size());
		out.push_back(ev);
	}
	return out;
}

} // namespace mitiru_mml
