#pragma once
/// @file DoubleTrack.hpp
/// @brief トラックを複製し、遅延、離調、減衰、反対側への定位を加えるダブリングを宣言する。
/// @details 植松伸夫のベースと旋律、古代祐三の Super Saw のように、同じ旋律を少しずらして重ねる。
/// `#track ... double=<遅れms>,<デチューンcent>,<音量dB>,<定位>[,<低域のカットHz>]` でトラックを複製する。
/// 元のイベントをコピーし、`Xarp=random` の乱数がトラック番号で変わらないように MML は読み直さない。
/// 遅れは humanize の bias と同じサンプル精度の時刻差として扱う。
/// 離調と定位はイベントの先頭に置き、MML 内の Xpan と P は複製に反映しない。
/// 複製を遅らせて加えると、モノラルでは遅れの半周期にあたる低音が打ち消し合う。
/// 12 ミリ秒の遅れでは 41 Hz が逆位相になるため、ベースの複製には低域のカットを指定する。
/// 複製だけを高域通過フィルターに通し、低域は元のトラックに残す。

#include <mitiru_mml/Humanize.hpp>
#include <mitiru_mml/MmlExtensions.hpp>
#include <mitiru_mml/Timeline.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

namespace mitiru_mml
{

namespace double_limit
{
inline constexpr float MAX_DELAY_MS = 100.0f;
inline constexpr float MAX_DETUNE_CENTS = 100.0f;
inline constexpr float MIN_GAIN_DB = -60.0f;
inline constexpr float MAX_GAIN_DB = 12.0f;
inline constexpr float MAX_PAN = 100.0f;
inline constexpr float MIN_LOW_CUT_HZ = 20.0f;
inline constexpr float MAX_LOW_CUT_HZ = 2000.0f;
} // namespace double_limit

struct DoubleSpec
{
	bool enabled = false;
	float delayMs = 12.0f;       ///< 複製を遅らせる時間 (ミリ秒)
	float detuneCents = 7.0f;    ///< 複製の音程のずれ (セント)
	float gainDb = -6.0f;        ///< 複製の音量 (dB。元に対して)
	float pan = 60.0f;           ///< 複製の定位 (-100 が左、0 が中央、100 が右)
	float lowCutHz = 0.0f;       ///< 複製の低域を切る周波数 (Hz)。0 は切らない
};

/// @brief `#track` の `double=` を読み取る。`on` の既定値は 12 ミリ秒、+7 セント、-6 dB、右 60、低域のカットなし。
/// @details 遅れ、離調、音量、定位、低域のカットの順で指定し、省略した後ろの項目には既定値を使う。
[[nodiscard]] inline HumanizeParse parseTrackDouble(const std::string& value, DoubleSpec& out)
{
	HumanizeParse parse;
	out = DoubleSpec{};
	out.enabled = true;
	std::string lowered = value;
	for (char& c : lowered)
	{
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	if (lowered == "on")
	{
		return parse;
	}
	struct Field
	{
		const char* name;
		float low;
		float high;
		const char* unit;
		float* target;
	};
	const Field fields[] = {
		{"遅れ", 0.0f, double_limit::MAX_DELAY_MS, "ms", &out.delayMs},
		{"デチューン", -double_limit::MAX_DETUNE_CENTS, double_limit::MAX_DETUNE_CENTS, "cent", &out.detuneCents},
		{"音量", double_limit::MIN_GAIN_DB, double_limit::MAX_GAIN_DB, "dB", &out.gainDb},
		{"定位", -double_limit::MAX_PAN, double_limit::MAX_PAN, "-100 が左、100 が右", &out.pan},
		{"低域のカット", 0.0f, double_limit::MAX_LOW_CUT_HZ, "Hz", &out.lowCutHz},
	};
	std::size_t begin = 0;
	std::size_t index = 0;
	while (begin <= value.size())
	{
		const std::size_t comma = std::min(value.find(',', begin), value.size());
		const std::string item = value.substr(begin, comma - begin);
		begin = comma + 1;
		if (index >= std::size(fields))
		{
			parse.messages.push_back("double= の項目が多すぎます (遅れ,デチューン,音量,定位,低域のカット の 5 つまで)");
			break;
		}
		const Field& field = fields[index++];
		humanizeNumber(std::string("double= の") + field.name, item, field.low, field.high, field.unit, *field.target, parse);
	}
	if (parse.ok() && out.lowCutHz > 0.0f && out.lowCutHz < double_limit::MIN_LOW_CUT_HZ)
	{
		parse.messages.push_back("double= の低域のカット " + std::to_string(static_cast<int>(out.lowCutHz)) + " は 0 (切らない) か 20〜2000 (Hz) で書きます");
	}
	return parse;
}

/// @brief 元のイベントから複製のイベントを作る。
/// @details Tempo、LoopPoint、End は元のトラックに残し、複製にはコピーしない。
/// 定位イベントの P と Xpan は除外し、指定された定位に固定する。
/// Xtune は指定された離調分を加える。
/// 先頭に離調、定位、低域のカットを置く。
/// 遅れと音量は humanize の bias と NoteOn のゲインに反映する。
[[nodiscard]] inline std::vector<SeqEvent> makeDoubleEvents(const std::vector<SeqEvent>& source, const DoubleSpec& spec,
	std::uint32_t track, std::uint32_t chip, int channel)
{
	std::vector<SeqEvent> sorted = source;
	sortSeqEvents(sorted);
	std::vector<SeqEvent> out;
	out.reserve(sorted.size() + 3);
	const auto add = [&](SeqEvent ev)
	{
		ev.track = track;
		ev.chip = chip;
		ev.channel = channel;
		ev.order = static_cast<std::uint32_t>(out.size());
		out.push_back(ev);
	};
	const auto param = [](int id, int value)
	{
		SeqEvent ev;
		ev.tick = 0;
		ev.type = SeqEventType::Param;
		ev.a = id;
		ev.b = value;
		return ev;
	};
	if (spec.detuneCents != 0.0f)
	{
		add(param(modern_param::TUNE, static_cast<int>(std::lround(spec.detuneCents))));
	}
	add(param(modern_param::PAN, std::clamp(static_cast<int>(std::lround(64.0 + static_cast<double>(spec.pan) * 0.635)), 0, 127)));
	if (spec.lowCutHz > 0.0f)
	{
		add(param(modern_param::HPF, static_cast<int>(std::lround(spec.lowCutHz))));
	}
	for (SeqEvent ev : sorted)
	{
		if (ev.type == SeqEventType::Tempo || ev.type == SeqEventType::LoopPoint || ev.type == SeqEventType::End
			|| ev.type == SeqEventType::Pan || (ev.type == SeqEventType::Param && ev.a == modern_param::PAN))
		{
			continue;
		}
		if (ev.type == SeqEventType::Param && ev.a == modern_param::TUNE)
		{
			ev.b = std::clamp(ev.b + static_cast<int>(std::lround(spec.detuneCents)), -2400, 2400);
		}
		add(ev);
	}
	return out;
}

} // namespace mitiru_mml
