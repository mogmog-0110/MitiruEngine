/// @file TestTimeAxis.cpp
/// @brief 音長 (3 連符、付点)、小数のテンポとランプ、拍子 (小節の表)、トラックごとの速さ (Xrate=) の検査
/// @details 時刻は tick と秒の対応を、独立した式 (倍精度の計算) で求めて、描いた音の頭と比べる。
///          使わない曲の出力が変わらないことは、modern_hashes.txt の既存の行と TestModernHash.cpp が見る。
///          ここでは、整数のテンポの時計が従来の式とビットまで同じことと、新しい機能の一括とストリームの一致を見る。

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifndef MITIRU_MML_EXAMPLES_DIR
#define MITIRU_MML_EXAMPLES_DIR "."
#endif

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr std::uint32_t RATE = 44100;

/// @brief 旋律のトラック 1 本を想定した、拡張文法ありのイベント
std::vector<SeqEvent> eventsOf(const std::string& mml, std::int64_t* endTick = nullptr, bool doubleDots = false,
	TrackTimeMarks* marks = nullptr)
{
	TrackTarget target;
	target.caps.valid = true;
	target.caps.volumeEvents = true;
	target.extended = true;
	target.doubleDots = doubleDots;
	return MmlEventBuilder::fromMelodic(MmlParser::parse(mml), target, endTick, marks);
}

std::int64_t lengthOf(const std::string& mml, bool doubleDots = false)
{
	std::int64_t end = 0;
	static_cast<void>(eventsOf(mml, &end, doubleDots));
	return end;
}

std::vector<SeqEvent> only(const std::vector<SeqEvent>& events, SeqEventType type)
{
	std::vector<SeqEvent> out;
	for (const SeqEvent& ev : events)
	{
		if (ev.type == type)
		{
			out.push_back(ev);
		}
	}
	return out;
}

std::string kickSong(const std::string& head, const std::string& body)
{
	return head + "#limiter off\n#dither off\n#tail 0.3\n#track k chip=drums drum=kick group=k\n" + body + "\n";
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	for (const auto& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	return parsed.song.render();
}

const StereoBuffer& stemNamed(const ModernSong::Result& result, const std::string& name)
{
	for (const auto& stem : result.stems)
	{
		if (stem.name == name)
		{
			return stem.audio;
		}
	}
	FAIL("no stem named " << name);
	return result.stems.front().audio;
}

/// @brief 50 ms 以上小さい状態が続いたあと、閾値を超えた最初のフレーム
std::vector<std::int64_t> onsets(const StereoBuffer& audio)
{
	constexpr float THRESHOLD = 1.0e-3f;
	constexpr std::size_t GAP = 2205;
	std::vector<std::int64_t> found;
	std::size_t quiet = GAP;
	for (std::size_t i = 0; i < audio.frames(); ++i)
	{
		const float level = std::max(std::fabs(audio.samples[i * 2]), std::fabs(audio.samples[i * 2 + 1]));
		if (level > THRESHOLD)
		{
			if (quiet >= GAP)
			{
				found.push_back(static_cast<std::int64_t>(i));
			}
			quiet = 0;
		}
		else
		{
			++quiet;
		}
	}
	return found;
}

/// @brief 一括の描画とストリームが、塊の大きさを変えてもビットまで同じこと
void requireStreamMatches(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto bulk = parsed.song.render();
	for (const auto& plan : {fixedChunk(7), fixedChunk(512), fixedChunk(WHOLE_SONG), randomChunks(11, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), bulk.mix.samples));
	}
}

/// @brief 従来の TickClock の式 (整数の BPM だけ)。端数 0 の新しい時計が、これとビットまで同じ値を返すことを確かめるのに使う
class ReferenceClock
{
public:
	ReferenceClock(std::uint32_t rate, bool carry, int bpm) : m_rate(rate), m_carry(carry), m_bpm(bpm) {}

	void setTempo(int bpm)
	{
		const std::int64_t oldDen = static_cast<std::int64_t>(m_bpm) * 48;
		m_bpm = bpm;
		m_remainder = m_remainder * (static_cast<std::int64_t>(m_bpm) * 48) / oldDen;
	}

	std::uint32_t advance()
	{
		const std::int64_t den = static_cast<std::int64_t>(m_bpm) * 48;
		const std::int64_t total = static_cast<std::int64_t>(m_rate) * 60 + (m_carry ? m_remainder : 0);
		if (m_carry)
		{
			m_remainder = total % den;
		}
		return static_cast<std::uint32_t>(total / den);
	}

private:
	std::uint32_t m_rate;
	bool m_carry;
	int m_bpm;
	std::int64_t m_remainder = 0;
};

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// 音長
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("Lengths that divide 192 ticks are accepted, including triplets", "[time][length]")
{
	CHECK(MmlEventBuilder::lengthToTicks(12, false) == 16);   // 八分音符の 3 連符
	CHECK(MmlEventBuilder::lengthToTicks(24, false) == 8);    // 十六分音符の 3 連符
	CHECK(MmlEventBuilder::lengthToTicks(6, false) == 32);    // 四分音符の 3 連符
	CHECK(MmlEventBuilder::lengthToTicks(3, false) == 64);    // 二分音符の 3 連符
	CHECK(MmlEventBuilder::lengthToTicks(48, false) == 4);
	CHECK(MmlEventBuilder::lengthToTicks(64, false) == 3);
	CHECK(MmlEventBuilder::lengthToTicks(96, false) == 2);
	CHECK(MmlEventBuilder::lengthToTicks(192, false) == 1);

	for (const int length : {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 192})
	{
		const auto cmds = MmlParser::parse("C" + std::to_string(length));
		REQUIRE(cmds.size() == 1);
		CHECK(cmds[0].duration == length);
		CHECK(cmds[0].badLength == 0);
		CHECK(lengthOf("C" + std::to_string(length)) == 192 / length);
	}
	// 八分の 3 連符 3 つは、四分音符 1 つ分
	CHECK(lengthOf("C12 D12 E12") == 48);
	CHECK(lengthOf("l12 CDE R R R") == 96);
	CHECK(lengthOf("L24 C R C R C R") == 48);
	// 2 つの 3 連符の四分音符で、二分音符
	CHECK(lengthOf("C6 R6 C6") == 96);
}

TEST_CASE("Lengths that do not divide 192 ticks fall back to the default and are reported", "[time][length][lint]")
{
	for (const int length : {5, 7, 9, 10, 11, 20, 128, 193, 1000})
	{
		const auto cmds = MmlParser::parse("L8 C" + std::to_string(length));
		REQUIRE(cmds.size() == 2);
		CHECK(cmds[1].duration == 0);                 // 既定の音長 (L8) に落ちる
		CHECK(cmds[1].badLength == length);
		CHECK(lengthOf("L8 C" + std::to_string(length)) == 24);
	}
	const std::string text = "#tempo 120\n#track a chip=synth voice=0\nO4 L4 C D5 E7. R9\n";
	const SongValidation lint = MmlValidator::validateSong(text);
	const auto errors = lint.texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 3);
	CHECK(errors[0].find("3 行目 9 列: ") == 0);   // D5 の D
	CHECK(errors[0].find("音長 5") != std::string::npos);
	CHECK(errors[1].find("音長 7") != std::string::npos);
	CHECK(errors[2].find("音長 9") != std::string::npos);
	CHECK(errors[0].find("192") != std::string::npos);
}

TEST_CASE("Dots: one dot, two dots with #dots 2, and the dot of L", "[time][length][dots]")
{
	CHECK(lengthOf("C4.") == 72);
	CHECK(lengthOf("C4..", false) == 72);   // 従来どおり、2 つ目の付点は数えない
	CHECK(lengthOf("C4..", true) == 84);
	CHECK(lengthOf("C2..", true) == 168);
	CHECK(lengthOf("C12.", false) == 24);
	CHECK(lengthOf("R4..", true) == 84);
	CHECK(lengthOf("C4...", true) == 84);   // 3 つ目は読み飛ばされる (従来と同じ)

	// L の付点 (L2. は今まで読まれず落ちていた)
	CHECK(lengthOf("L2. C") == 144);
	CHECK(lengthOf("L2. C R") == 288);
	CHECK(lengthOf("L2. C4") == 48);          // 音長を書いた音符には、L の付点は付かない
	CHECK(lengthOf("L4. C.", false) == 72);   // 付点は最大 1 つ
	CHECK(lengthOf("L4. C.", true) == 84);    // L の付点に音符の付点が重なると 2 つ
	CHECK(lengthOf("L4.. C", true) == 84);
	CHECK(lengthOf("L4.. C", false) == 72);
	CHECK(lengthOf("L4. C4 C") == 48 + 72);
	CHECK(lengthOf("L8. C C C") == 108);   // 付点八分音符 (36 tick) が 3 つ
}

TEST_CASE("Ties combine triplets and dots", "[time][length][tie]")
{
	std::int64_t end = 0;
	const auto events = eventsOf("C12&C12&C12", &end);
	CHECK(end == 48);
	const auto ons = only(events, SeqEventType::NoteOn);
	const auto offs = only(events, SeqEventType::NoteOff);
	REQUIRE(ons.size() == 1);
	REQUIRE(offs.size() == 1);
	CHECK(ons[0].tick == 0);
	CHECK(offs[0].tick == 47);
	CHECK(lengthOf("C4.&C8") == 96);
	CHECK(lengthOf("C4..&C16", true) == 96);
	CHECK(lengthOf("C6&C12") == 48);
	CHECK(lengthOf("C2&C12", false) == 112);
}

TEST_CASE("A double dot without #dots 2 is reported as a warning", "[time][dots][lint]")
{
	const auto dotWarnings = [](const std::string& text)
	{
		std::size_t count = 0;
		for (const std::string& w : MmlValidator::validateSong(text).texts(DiagnosticSeverity::Warning))
		{
			count += (w.find("#dots 2") != std::string::npos) ? 1 : 0;
		}
		return count;
	};
	CHECK(dotWarnings("#tempo 120\n#track a chip=synth voice=0\nO4 C4. D4\n") == 0);
	const std::string two = "#tempo 120\n#track a chip=synth voice=0\nO4 C4.. D4\n";
	const auto warnings = MmlValidator::validateSong(two).texts(DiagnosticSeverity::Warning);
	REQUIRE_FALSE(warnings.empty());
	CHECK(dotWarnings(two) == 1);
	CHECK(dotWarnings("#tempo 120\n#dots 2\n#track a chip=synth voice=0\nO4 C4.. D4\n") == 0);
	const std::string bad = "#tempo 120\n#dots 3\n#track a chip=synth voice=0\nO4 C4\n";
	const auto errors = MmlValidator::validateSong(bad).texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 1);
	CHECK(errors[0].find("2 行目 7 列") == 0);
}

TEST_CASE("The script directive #dots 2 changes the length of a double dot in a rendered song", "[time][dots]")
{
	const std::string track = "#track k chip=drums drum=kick group=k\nO4 C4.. R4 C4\n";
	const auto one = renderText("#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n" + track);
	const auto two = renderText("#tempo 120\n#dots 2\n#limiter off\n#dither off\n#tail 0.3\n" + track);
	const auto gapOne = onsets(one.mix);
	const auto gapTwo = onsets(two.mix);
	REQUIRE(gapOne.size() == 2);
	REQUIRE(gapTwo.size() == 2);
	// 3 つ目の音は、C4.. (72 または 84 tick) と R4 (48 tick) のあと
	CHECK(std::abs((gapOne[1] - gapOne[0]) - static_cast<std::int64_t>(std::floor(120 * 459.375))) <= 2);
	CHECK(std::abs((gapTwo[1] - gapTwo[0]) - static_cast<std::int64_t>(std::floor(132 * 459.375))) <= 2);
}

// ---------------------------------------------------------------------------------------------------------------------
// テンポ
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("TickClock with an integer tempo equals the previous formula bit for bit", "[time][tempo][clock]")
{
	for (const bool carry : {false, true})
	{
		for (const std::uint32_t rate : {44100u, 48000u, 998400u, 49716u})
		{
			TickClock clock(rate, carry ? TickClock::Rounding::CarryRemainder : TickClock::Rounding::TruncatePerTick, 133);
			ReferenceClock reference(rate, carry, 133);
			std::uint32_t seed = 12345u;
			for (int tick = 0; tick < 20000; ++tick)
			{
				if (tick % 37 == 0)
				{
					seed = seed * 1664525u + 1013904223u;
					const int bpm = 20 + static_cast<int>((seed >> 8) % 281);
					clock.setTempo(bpm);
					reference.setTempo(bpm);
				}
				REQUIRE(clock.advance() == reference.advance());
			}
		}
	}
}

TEST_CASE("TickClock with a fractional tempo keeps the exact length over many ticks", "[time][tempo][clock]")
{
	// 120.5 BPM、44100 Hz: 1 tick = 44100 * 60 / (120.5 * 48) サンプル
	TickClock clock(RATE, TickClock::Rounding::CarryRemainder, 120, 500000);
	const std::int64_t ticks = 48 * 600;   // 600 拍
	for (std::int64_t i = 0; i < ticks; ++i)
	{
		static_cast<void>(clock.advance());
	}
	const double exact = static_cast<double>(ticks) * 44100.0 * 60.0 / (120.5 * 48.0);
	CHECK(std::abs(static_cast<double>(clock.position()) - exact) <= 1.0);
	// 端数が 0 の setTempo は整数の BPM に戻る
	clock.setTempo(120, 0);
	CHECK(clock.tempoMicro() == 0);
	CHECK(clock.tempo() == 120);
}

TEST_CASE("T120.5 and the tempo ramp become Tempo events with a fraction", "[time][tempo]")
{
	const auto plain = only(eventsOf("T120.5 C"), SeqEventType::Tempo);
	REQUIRE(plain.size() == 1);
	CHECK(plain[0].a == 120);
	CHECK(plain[0].b == 500000);
	const auto integer = only(eventsOf("T133 C"), SeqEventType::Tempo);
	REQUIRE(integer.size() == 1);
	CHECK(integer[0].a == 133);
	CHECK(integer[0].b == 0);
	// 小数点だけで数字が続かないときは、整数のテンポのまま
	CHECK(only(eventsOf("T133. C"), SeqEventType::Tempo)[0].b == 0);
	// 範囲の外は 20〜300 に丸める
	CHECK(only(eventsOf("T310.5 C"), SeqEventType::Tempo)[0].a == 300);
	CHECK(only(eventsOf("T310.5 C"), SeqEventType::Tempo)[0].b == 0);
	CHECK(only(eventsOf("T10 C"), SeqEventType::Tempo)[0].a == 20);
	// 小数の桁数。6 桁まで読み、それより下は切り捨てる
	const auto fine = only(eventsOf("T159.9744 C"), SeqEventType::Tempo);
	CHECK(fine[0].a == 159);
	CHECK(fine[0].b == 974400);
	CHECK(only(eventsOf("T100.1234567 C"), SeqEventType::Tempo)[0].b == 123456);
}

TEST_CASE("T120>150:4 ramps the tempo linearly with the beat position", "[time][tempo][ramp]")
{
	std::int64_t end = 0;
	const auto tempo = only(eventsOf("T120>150:4 C1 C1 C1", &end), SeqEventType::Tempo);
	REQUIRE(!tempo.empty());
	// 4 拍 = 192 tick。tick k のテンポは、その tick の真ん中の位置の直線上の値 (BPM = 120 + 30 * (k + 0.5) / 192)
	std::int64_t previous = 0;
	for (const SeqEvent& ev : tempo)
	{
		const std::int64_t micro = static_cast<std::int64_t>(ev.a) * 1000000 + ev.b;
		if (ev.tick < 192)
		{
			const double expected = 120.0 + 30.0 * (static_cast<double>(ev.tick) + 0.5) / 192.0;
			CHECK(std::abs(static_cast<double>(micro) * 1.0e-6 - expected) <= 1.0e-6);
		}
		else
		{
			CHECK(ev.tick == 192);
			CHECK(micro == 150000000);
		}
		CHECK(micro >= previous);
		previous = micro;
	}
	CHECK(tempo.back().tick == 192);
	CHECK(tempo.size() > 100);   // 1 tick ごとに値が変わる

	// 時間は、BPM が拍に対して直線のときの積分 (60 / slope * ln(150 / 120)) に合う
	std::vector<SeqEvent> sorted = tempo;
	sortSeqEvents(sorted);
	TickClock clock(RATE, TickClock::Rounding::CarryRemainder, 120);
	std::size_t index = 0;
	for (std::int64_t t = 0; t < 192; ++t)
	{
		while (index < sorted.size() && sorted[index].tick == t)
		{
			clock.setTempo(sorted[index].a, sorted[index].b);
			++index;
		}
		static_cast<void>(clock.advance());
	}
	const double analytic = 60.0 / (30.0 / 4.0) * std::log(150.0 / 120.0) * 44100.0;
	CHECK(std::abs(static_cast<double>(clock.position()) - analytic) / analytic < 1.0e-4);
}

TEST_CASE("T>150:4 ramps from the previous tempo of the track, and a ramp can go down", "[time][tempo][ramp]")
{
	const auto tempo = only(eventsOf("T90 C4 T>60:2 C4"), SeqEventType::Tempo);
	REQUIRE(tempo.size() >= 3);
	CHECK(tempo[0].a == 90);
	CHECK(tempo[0].tick == 0);
	// 48 tick の位置でランプが始まり、起点は直前の 90
	CHECK(tempo[1].tick == 48);
	CHECK(tempo[1].a == 89);
	CHECK(tempo[1].b > 0);
	CHECK(tempo.back().tick == 48 + 96);
	CHECK(tempo.back().a == 60);
	// 起点も目標も同じ値なら、同じ値のまま
	const auto flat = only(eventsOf("T100>100:2 C"), SeqEventType::Tempo);
	REQUIRE(flat.size() == 2);
	CHECK(flat[0].a == 100);
	CHECK(flat[1].tick == 96);
	// 書式が合わなければ、> はオクターブ上げとして残る (T120 のあとに > と 1)
	const auto cmds = MmlParser::parse("T120>1 C");
	REQUIRE(cmds.size() >= 2);
	CHECK(cmds[0].type == CommandType::Tempo);
	CHECK(cmds[0].extra2 == 0);
	CHECK(cmds[1].type == CommandType::OctaveUp);
}

TEST_CASE("A tempo ramp written in seconds makes the BPM linear in time", "[time][tempo][ramp]")
{
	const auto tempo = only(eventsOf("T90>150:60s C1"), SeqEventType::Tempo);
	REQUIRE(tempo.size() > 1000);
	std::vector<SeqEvent> sorted = tempo;
	sortSeqEvents(sorted);
	TickClock clock(RATE, TickClock::Rounding::CarryRemainder, 90);
	std::size_t index = 0;
	std::int64_t ticks = 0;
	for (;; ++ticks)
	{
		while (index < sorted.size() && sorted[index].tick == ticks)
		{
			clock.setTempo(sorted[index].a, sorted[index].b);
			++index;
		}
		if (index >= sorted.size())
		{
			break;   // ランプの終わりの tick の頭
		}
		static_cast<void>(clock.advance());
	}
	// 最後の Tempo は目標の 150 BPM。そこまでの経過時間が 60 秒になる
	CHECK(sorted.back().a == 150);
	CHECK(std::abs(static_cast<double>(clock.position()) / 44100.0 - 60.0) < 0.0025);   // 終わりは、指定の秒数に最も近い tick の境目 (半 tick = 約 2 ms 以内)
	// 途中の 30 秒の位置の BPM は 120 に近い
	TickClock probe(RATE, TickClock::Rounding::CarryRemainder, 90);
	index = 0;
	int atHalf = 0;
	for (std::int64_t t = 0; t < ticks; ++t)
	{
		while (index < sorted.size() && sorted[index].tick == t)
		{
			probe.setTempo(sorted[index].a, sorted[index].b);
			++index;
		}
		if (probe.position() >= 30ull * 44100ull)
		{
			atHalf = probe.tempo();
			break;
		}
		static_cast<void>(probe.advance());
	}
	CHECK(std::abs(atHalf - 120) <= 1);
}

TEST_CASE("Tempo ramp onsets match the sum of tick lengths and the stream matches the bulk render", "[time][tempo][ramp][stream]")
{
	// 120 から 150 へ 4 拍かけて上がり、そのあと 1 拍ごとに音を鳴らす (4 拍のランプ + 4 拍)
	const std::string text = kickSong("#tempo 120\n", "O4 T120>150:4 C4 R4 R4 R4 C4 R4 R4 R4 C4");
	const auto result = renderText(text);
	const auto got = onsets(stemNamed(result, "k"));
	REQUIRE(got.size() == 3);
	// 独立な計算: 各 tick のテンポを式から求め、1 tick の長さを倍精度で足す
	double seconds = 0.0;
	for (int tick = 0; tick < 192; ++tick)
	{
		const double bpm = 120.0 + 30.0 * (static_cast<double>(tick) + 0.5) / 192.0;
		seconds += 60.0 / (48.0 * bpm);
	}
	// 2 つ目の音は 192 tick の位置 (ランプの終わり)、3 つ目はそのあと 192 tick (150 BPM)
	const double second = seconds;
	const double third = seconds + 192.0 * 60.0 / (48.0 * 150.0);
	CHECK(std::abs(static_cast<double>(got[1] - got[0]) - second * 44100.0) <= 3.0);
	CHECK(std::abs(static_cast<double>(got[2] - got[0]) - third * 44100.0) <= 3.0);
	requireStreamMatches(text);
}

TEST_CASE("A fractional #tempo and T give the same length as the exact formula", "[time][tempo]")
{
	const std::string body = "O4 C4 R4 R4 R4 C4";
	const auto script = renderText(kickSong("#tempo 159.9744\n", body));
	const auto inMml = renderText(kickSong("#tempo 120\n", "T159.9744 " + body));
	const auto a = onsets(stemNamed(script, "k"));
	const auto b = onsets(stemNamed(inMml, "k"));
	REQUIRE(a.size() == 2);
	REQUIRE(b.size() == 2);
	const double expected = 4.0 * 60.0 / 159.9744 * 44100.0;
	CHECK(std::abs(static_cast<double>(a[1] - a[0]) - expected) <= 1.5);
	CHECK(std::abs(static_cast<double>(b[1] - b[0]) - expected) <= 1.5);
	CHECK(a[1] - a[0] == b[1] - b[0]);
	requireStreamMatches(kickSong("#tempo 159.9744\n", body));
}

// ---------------------------------------------------------------------------------------------------------------------
// 3 連符の曲
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("Triplet notes sound at tick positions", "[time][length][render]")
{
	// 40 BPM: 1 tick = 1378.125 フレーム (kick の尾が次の音の前に消える遅さ)。四分音符 1 つ (48 tick) に八分の 3 連符 (16 tick) を 3 つ
	const std::string body = "O4 C12 C12 C12 C4 C6 C6 C6 R2";
	const auto result = renderText(kickSong("#tempo 40\n", body));
	const auto got = onsets(stemNamed(result, "k"));
	REQUIRE(got.size() == 7);
	const std::int64_t ticks[] = {0, 16, 32, 48, 96, 128, 160};
	for (std::size_t i = 0; i < 7; ++i)
	{
		const auto expected = static_cast<std::int64_t>(std::floor(static_cast<double>(ticks[i]) * 1378.125));
		CHECK(std::abs((got[i] - got[0]) - expected) <= 2);
	}
}

/// @brief examples/ の曲が lint に何も出さず、ストリームが一括と同じビットで、記録した PCM と同じこと
void checkExampleSong(const std::string& name)
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string text = buffer.str();
	REQUIRE_FALSE(text.empty());
	const SongValidation lint = MmlValidator::validateSong(text);
	for (const auto& d : lint.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	CHECK(peakOfStereo(first.mix) > 0.05);
	CHECK(peakOfStereo(first.mix) <= 0.9999);
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(7, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
	const auto pcm = first.toPcm16(true);
	const std::string hash = hashPcm16(pcm);
	std::cout << "example " << name << " " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash(name);
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);
}

TEST_CASE("The example song time_triplets lints clean, streams the same bits and renders the recorded PCM", "[time][examples][hash]")
{
	checkExampleSong("time_triplets");
}

TEST_CASE("The example song time_meter_rate lints clean, streams the same bits and renders the recorded PCM", "[time][examples][hash]")
{
	checkExampleSong("time_meter_rate");
	// 小節の表は #meter のとおり (7/8 が 2 小節、5/4 が 1 小節、3/4 が 2 小節)
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/time_meter_rate.mml", std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	auto parsed = ModernSongScript::parse(buffer.str());
	REQUIRE(parsed.ok());
	const auto bars = parsed.song.barTable();
	REQUIRE(bars.size() >= 5);
	const std::int64_t expectedTicks[] = {0, 168, 336, 576, 720};
	const std::int64_t expectedLengths[] = {168, 168, 240, 144, 144};
	for (std::size_t i = 0; i < 5; ++i)
	{
		CHECK(bars[i].tick == expectedTicks[i]);
		CHECK(bars[i].ticks == expectedLengths[i]);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// 拍子
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("M7/8 reads a meter and keeps the vibrato M with a comma", "[time][meter]")
{
	TrackTimeMarks marks;
	std::int64_t end = 0;
	static_cast<void>(eventsOf("M7/8 C1 R1 M5/4 C1 M3/4 C1 M4/4 C1", &end, false, &marks));
	REQUIRE(marks.meters.size() == 4);
	CHECK(marks.meters[0].tick == 0);
	CHECK(marks.meters[0].barTicks == 168);
	CHECK(marks.meters[1].tick == 384);
	CHECK(marks.meters[1].barTicks == 240);
	CHECK(marks.meters[2].tick == 576);
	CHECK(marks.meters[2].barTicks == 144);
	CHECK(marks.meters[3].barTicks == 192);
	// ビブラートは今までどおり
	const auto cmds = MmlParser::parse("M5,30 C");
	REQUIRE(cmds.size() == 2);
	CHECK(cmds[0].type == CommandType::Vibrato);
	CHECK(cmds[0].value == 5);
	CHECK(cmds[0].extra == 30);
	// 割り切れない拍子は、イベントにも記録にもならず、命令の value が 0 になる
	const auto bad = MmlParser::parse("M7/5 C");
	REQUIRE(bad.size() == 2);
	CHECK(bad[0].type == CommandType::Meter);
	CHECK(bad[0].value == 0);
	TrackTimeMarks none;
	static_cast<void>(eventsOf("M7/5 C", nullptr, false, &none));
	CHECK(none.meters.empty());
}

TEST_CASE("MeterMap finds bar starts across changing meters", "[time][meter]")
{
	const MeterMap map({{0, 168}, {336, 240}, {816, 144}});
	CHECK(map.isBarStart(0));
	CHECK(map.isBarStart(168));
	CHECK(map.isBarStart(336));
	CHECK(map.isBarStart(576));
	CHECK(map.isBarStart(816));
	CHECK(map.isBarStart(960));
	CHECK_FALSE(map.isBarStart(1));
	CHECK_FALSE(map.isBarStart(192));
	CHECK(map.barStart(500) == 336);
	CHECK(map.barTicksAt(500) == 240);
	CHECK(map.nextBarStart(0) == 168);
	CHECK(map.nextBarStart(336) == 576);
	CHECK(map.nextBarStart(576) == 816);   // 5/4 の 2 小節目は、3/4 の始まりで切れる
	// 変更が小節の途中なら、そこで切れて新しい小節が始まる
	const MeterMap cut({{0, 192}, {100, 48}});
	CHECK(cut.isBarStart(100));
	CHECK(cut.isBarStart(148));
	CHECK_FALSE(cut.isBarStart(192));
	CHECK(cut.nextBarStart(0) == 100);
	// 何も指定しなければ 4/4
	const MeterMap plain;
	CHECK(plain.isDefault());
	CHECK(plain.isBarStart(192));
	CHECK_FALSE(plain.isBarStart(96));
	CHECK(plain.barTicksAt(1000) == 192);
}

TEST_CASE("RateMap maps ticks monotonically and continuously", "[time][rate]")
{
	const RateMap map({{0, 1014300}});
	CHECK(map.map(0) == 0);
	CHECK(map.map(1014300) == static_cast<std::int64_t>(1014300) * 1000000 * 1000000 / 1014300 / 1);
	std::int64_t previous = -1;
	for (std::int64_t t = 0; t < 5000; ++t)
	{
		const std::int64_t g = map.map(t);
		CHECK(g > previous);
		previous = g;
	}
	// 途中で速さが変わっても、変わる点の位置は飛ばない
	const RateMap change({{0, 1000000}, {96, 2000000}});
	CHECK(change.map(96) == 96 * 1000000);
	CHECK(change.map(192) == 96 * 1000000 + 48 * 1000000);   // 倍の速さ: 96 tick が 48 tick になる
	const RateMap identity({{0, 1000000}});
	CHECK(identity.isIdentity());
	CHECK_FALSE(map.isIdentity());
}

TEST_CASE("A song with #meter 7/8*2 5/4 3/4 has a bar table that matches the tick clock", "[time][meter][stream]")
{
	// 7/8 が 2 小節 (168 tick)、5/4 が 1 小節 (240 tick)、3/4 がそのあとずっと (144 tick)
	const std::string text = kickSong("#tempo 120\n#meter 7/8*2 5/4*1 3/4\n",
		"O4 C1 C1 C1 C1 C1 C1 C1 C1 C1");
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	ModernSongStream stream(parsed.song);
	const std::vector<BarInfo> bars = stream.barTable();
	REQUIRE(bars.size() >= 6);
	const std::int64_t expectedTicks[] = {0, 168, 336, 576, 720, 864};
	const std::int64_t expectedLengths[] = {168, 168, 240, 144, 144, 144};
	for (std::size_t i = 0; i < 6; ++i)
	{
		CHECK(bars[i].tick == expectedTicks[i]);
		CHECK(bars[i].ticks == expectedLengths[i]);
		CHECK(bars[i].index == static_cast<std::int64_t>(i));
		CHECK(bars[i].pass == 0);
		// 120 BPM、44100 Hz: tick 位置のフレームは floor(tick * 459.375)
		CHECK(static_cast<std::int64_t>(bars[i].frame) == static_cast<std::int64_t>(std::floor(static_cast<double>(expectedTicks[i]) * 459.375)));
		CHECK(static_cast<std::int64_t>(bars[i].frames)
			== static_cast<std::int64_t>(std::floor(static_cast<double>(expectedTicks[i] + expectedLengths[i]) * 459.375))
				- static_cast<std::int64_t>(bars[i].frame));
	}
	// 小節の頭に層を合わせる。1 フレーム目以降の最初の小節の頭は 168 tick の位置
	CHECK(stream.nextBarFrame(1) == bars[1].frame);
	CHECK(stream.nextBarFrame(bars[2].frame) == bars[2].frame);
	CHECK(stream.nextBarFrame(bars[2].frame + 1) == bars[3].frame);
	// 4/4 の固定の長さを渡せば、従来どおり 192 tick の倍数
	CHECK(stream.nextBarFrame(1, TickGrid::TICKS_PER_BAR_4_4) == static_cast<std::uint64_t>(std::floor(192.0 * 459.375)));
	const std::size_t kick = stream.findLayer("k");
	const std::uint64_t start = stream.scheduleLayerGainAtBar(kick, bars[2].frame - 10, 0.0f, 100);
	CHECK(start == bars[2].frame);
	CHECK(stream.frameOfTick(576) == bars[3].frame);
	CHECK(stream.tickAtFrame(bars[3].frame) == 576);
	CHECK(stream.tickAtFrame(bars[3].frame - 1) == 575);
	// 出力フレームの 1 つ目の小節は、ModernSong が描かずに作る表と同じ
	const std::vector<BarInfo> offline = parsed.song.barTable();
	REQUIRE(offline.size() == bars.size());
	CHECK(offline[3].frame == bars[3].frame);
}

TEST_CASE("The M command in a track gives the same bar table as #meter", "[time][meter]")
{
	const std::string viaScript = kickSong("#tempo 120\n#meter 7/8*2 5/4*1 3/4\n", "O4 C1 C1 C1 C1 C1 C1 C1 C1 C1");
	const std::string viaMml = kickSong("#tempo 120\n", "O4 M7/8 R4 R4 R4 R8 R4 R4 R4 R8 M5/4 R1 R4 M3/4 C1 C1 C1 C1 C1 C1");
	auto a = ModernSongScript::parse(viaScript);
	auto b = ModernSongScript::parse(viaMml);
	REQUIRE(a.ok());
	REQUIRE(b.ok());
	const auto tableA = a.song.barTable();
	const auto tableB = b.song.barTable();
	REQUIRE(tableA.size() >= 5);
	REQUIRE(tableB.size() >= 5);
	for (std::size_t i = 0; i < 5; ++i)
	{
		CHECK(tableA[i].tick == tableB[i].tick);
		CHECK(tableA[i].frame == tableB[i].frame);
	}
}

TEST_CASE("Without a meter the bar table is 4/4 and the layer functions behave as before", "[time][meter][stream]")
{
	const std::string text = kickSong("#tempo 120\n", "O4 C1 C1 C1 C1");
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	ModernSongStream stream(parsed.song);
	const auto bars = stream.barTable();
	REQUIRE(bars.size() >= 4);
	for (std::size_t i = 0; i < 4; ++i)
	{
		CHECK(bars[i].tick == static_cast<std::int64_t>(i) * 192);
		CHECK(bars[i].ticks == 192);
		CHECK(bars[i].frame == static_cast<std::uint64_t>(i) * 88200);
	}
	CHECK(stream.nextBarFrame(1) == 88200);
	CHECK(stream.nextBarFrame(1, TickGrid::TICKS_PER_BEAT) == 22050);
}

TEST_CASE("loopPeriod counts an event on the last tick as part of the loop", "[time][loop]")
{
	// 4 拍 (192 tick) の音符のあと、音と同じ長さの X のランプ (終わりの値が 192 tick 目に置かれる)
	const std::string plain = kickSong("#tempo 120\n#loop 3\n", "O4 C1");
	const std::string ramp = kickSong("#tempo 120\n#loop 3\n", "O4 Xtone=0>100/1 C1");
	auto a = ModernSongScript::parse(plain);
	auto b = ModernSongScript::parse(ramp);
	REQUIRE(a.ok());
	REQUIRE(b.ok());
	const auto pa = a.song.loopPeriod();
	const auto pb = b.song.loopPeriod();
	CHECK(pa.ticks == 192);
	CHECK(pa.frames == 88200);
	CHECK(pb.ticks == 193);
	CHECK(pb.frames == static_cast<std::uint64_t>(std::floor(193.0 * 459.375)));
	// 1 周の描画が、数えた長さと一致する (3 周 + 尾)
	const auto r = a.song.render();
	CHECK(r.mix.frames() == 3 * pa.frames + static_cast<std::size_t>(0.3 * 44100));
}

TEST_CASE("The bar table follows the loop and the tempo changes", "[time][meter][loop]")
{
	// 7/8 が 2 小節 + 4/4 が 1 小節 (3 小節 = 528 tick) を 2 周。ループ点は 168 tick
	const std::string text = kickSong("#tempo 120\n#loop 2\n#meter 7/8*2 4/4\n", "O4 C1 $ C1 C1 T60 C2.. C4");
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto bars = parsed.song.barTable();
	std::vector<BarInfo> secondPass;
	for (const BarInfo& bar : bars)
	{
		if (bar.pass == 1)
		{
			secondPass.push_back(bar);
		}
	}
	REQUIRE(!secondPass.empty());
	// 2 周目は、ループ点 (192 tick) 以降の最初の小節の頭から。拍子の表は曲の中の tick で引くので、最初は 336 tick
	CHECK(secondPass.front().tick >= 192);
	CHECK(secondPass.front().index == 0);
	for (const BarInfo& bar : secondPass)
	{
		CHECK(bar.frame >= bars.front().frame);
	}
	for (std::size_t i = 1; i < bars.size(); ++i)
	{
		CHECK(bars[i].frame >= bars[i - 1].frame + bars[i - 1].frames);
	}
}

TEST_CASE("#meter and M report readable errors with line and column", "[time][meter][lint]")
{
	const std::string text = "#tempo 120\n#meter 7/5 4/4\n#meter 7/8*x\n#track a chip=synth voice=0\nO4 C4 M7/5 C4 M3/4 C4\n";
	const SongValidation lint = MmlValidator::validateSong(text);
	const auto errors = lint.texts(DiagnosticSeverity::Error);
	REQUIRE(errors.size() == 3);
	CHECK(errors[0].find("2 行目 8 列") == 0);
	CHECK(errors[0].find("7/5") != std::string::npos);
	CHECK(errors[1].find("3 行目 8 列") == 0);
	CHECK(errors[2].find("5 行目 7 列: ") == 0);
	CHECK(errors[2].find("M7/5") != std::string::npos);
	// ModernSongScript も同じ理由で、行つきのエラーにする
	auto parsed = ModernSongScript::parse("#tempo 120\n#meter 7/5\n#track a chip=synth voice=0\nO4 C\n");
	REQUIRE_FALSE(parsed.ok());
	CHECK(parsed.errors[0].find("2 行目") == 0);
	auto missing = ModernSongScript::parse("#tempo 120\n#meter 7/8 4/4\n#track a chip=synth voice=0\nO4 C\n");
	REQUIRE_FALSE(missing.ok());
	CHECK(missing.errors[0].find("小節の数") != std::string::npos);
	// 前の小節の途中に置いた拍子の変更は警告
	const std::string cut = "#tempo 120\n#track a chip=synth voice=0\nO4 M7/8 C4 M5/4 C4\n";
	const auto warnings = MmlValidator::validateSong(cut).texts(DiagnosticSeverity::Warning);
	REQUIRE(warnings.size() >= 1);
	CHECK(warnings[0].find("小節の途中") != std::string::npos);
}

// ---------------------------------------------------------------------------------------------------------------------
// トラックごとの速さ
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("Xrate= is recorded as a mark and does not become an event", "[time][rate]")
{
	TrackTimeMarks marks;
	const auto events = eventsOf("Xrate=1.0143 C4 Xrate=0.5 C4", nullptr, false, &marks);
	REQUIRE(marks.rates.size() == 2);
	CHECK(marks.rates[0].tick == 0);
	CHECK(marks.rates[0].micro == 1014300);
	CHECK(marks.rates[1].tick == 48);
	CHECK(marks.rates[1].micro == 500000);
	for (const SeqEvent& ev : events)
	{
		CHECK(ev.type != SeqEventType::Param);
	}
	// 範囲の外 (0.1〜10 倍) と書式の誤りは読み捨て
	TrackTimeMarks bad;
	static_cast<void>(eventsOf("Xrate=0.01 C4 Xrate=11 C4 Xrate=2>3/8 C4 Xrate=abc C4", nullptr, false, &bad));
	CHECK(bad.rates.empty());
}

TEST_CASE("applyTrackRate puts each event at the exact sample of tick / rate", "[time][rate]")
{
	// 8 分音符 (24 tick) ごとに 64 音。120 BPM で 1 tick = 459.375 フレーム
	std::vector<SeqEvent> events;
	for (int i = 0; i < 64; ++i)
	{
		SeqEvent on;
		on.tick = static_cast<std::int64_t>(i) * 24;
		on.order = static_cast<std::uint32_t>(events.size());
		on.type = SeqEventType::NoteOn;
		on.a = 60;
		on.b = 12;
		events.push_back(on);
	}
	const std::vector<std::uint64_t> positions = tickPositions({}, 120, RATE, 24 * 64 + 10);
	const RateMap rates({{0, 1014300}});
	const std::vector<SeqEvent> out = applyTrackRate(events, rates, positions);
	REQUIRE(out.size() == events.size());
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		const double exactTick = static_cast<double>(i * 24) / 1.0143;
		const double exactFrames = exactTick * 459.375;
		const std::int64_t actual = static_cast<std::int64_t>(positions[static_cast<std::size_t>(out[i].tick)]) + out[i].sampleOffset;
		// 2 サンプル以内 (tick の位置の切り捨てと、tick 内の位置の切り捨て)
		CHECK(std::abs(static_cast<double>(actual) - exactFrames) <= 2.0);
		CHECK(out[i].sampleOffset >= 0);
		if (i > 0)
		{
			CHECK(actual > static_cast<std::int64_t>(positions[static_cast<std::size_t>(out[i - 1].tick)]) + out[i - 1].sampleOffset);
		}
		CHECK(out[i].order == i);
	}
	// 等速の表は何もしない
	const RateMap identity({{0, 1000000}});
	const auto same = applyTrackRate(events, identity, positions);
	CHECK(same.size() == events.size());
	CHECK(same[5].tick == events[5].tick);
	CHECK(same[5].sampleOffset == 0);
}

TEST_CASE("Xrate= moves the onsets of a track by the designed amount", "[time][rate][render]")
{
	// 同じ音型を 2 本のトラックで鳴らし、片方だけ 1.0143 倍の速さにする。音は 1 小節 (192 tick = 2 秒) おき
	const std::string notes = "O4 [C4 R2.]24";
	const std::string text = "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
		"#track a chip=drums drum=kick group=a\n" + notes + "\n"
		"#track b chip=drums drum=kick group=b\nXrate=1.0143 " + notes + "\n";
	const auto result = renderText(text);
	const auto a = onsets(stemNamed(result, "a"));
	const auto b = onsets(stemNamed(result, "b"));
	REQUIRE(a.size() == 24);
	REQUIRE(b.size() == 24);
	CHECK(a[0] == b[0]);
	for (std::size_t k = 0; k < 24; ++k)
	{
		const double tick = static_cast<double>(k * 192);
		const double designed = tick * 459.375 - tick / 1.0143 * 459.375;
		const double measured = static_cast<double>(a[k] - b[k]);
		CHECK(std::abs(measured - designed) <= 2.0);
	}
	// 1.0143 倍の声は、最後には 62 tick (約 0.65 秒) 先に進んでいる
	CHECK(a[23] - b[23] > 25000);
	requireStreamMatches(text);
}

TEST_CASE("Xrate= is deterministic, combines with humanize, and streams the same bits", "[time][rate][human][stream]")
{
	const std::string text = "#tempo 126\n#humanize time=5 vel=8 seed=3\n#limiter off\n#dither off\n#tail 0.3\n"
		"#track a chip=synth voice=0 group=a\nO4 [C8 D8 E8 G8]8\n"
		"#track b chip=synth voice=0 group=b\nXrate=1.0143 O4 [C8 D8 E8 G8]8\n"
		"#track c chip=drums drum=kick group=c humanize=off\nXrate=0.97 O4 [C4]16\n";
	const auto first = renderText(text);
	const auto second = renderText(text);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	requireStreamMatches(text);
	// Xrate= を外すと、b の音が動く
	std::string without = text;
	without.erase(without.find("Xrate=1.0143 "), 13);
	const auto plain = renderText(without);
	CHECK_FALSE(sameBits(first.mix.samples, plain.mix.samples));
}

TEST_CASE("Xrate= on a chip track is reported and ignored", "[time][rate][lint]")
{
	const std::string text = "#tempo 120\n#track a chip=opna voice=0\nXrate=1.01 O4 C4\n";
	const SongValidation lint = MmlValidator::validateSong(text);
	const auto warnings = lint.texts(DiagnosticSeverity::Warning);
	REQUIRE_FALSE(warnings.empty());
}

// ---------------------------------------------------------------------------------------------------------------------
// 全部を使う曲と、使わない曲
// ---------------------------------------------------------------------------------------------------------------------

TEST_CASE("A song using tuplets, a ramp, a meter table, Xrate and humanize streams the same bits", "[time][stream]")
{
	const std::string text =
		"#tempo 128.5\n#meter 7/8*2 5/4*1 3/4*2\n#swing 0.58 grid=8\n#humanize time=4 vel=6 seed=9\n#loop 2\n#limiter off\n#dither off\n#tail 0.4\n"
		"#reverb type=hall room=0.5 wet=0.2\n"
		"#track k chip=drums drum=kick group=k\nO4 $ [C12 R12 C12 R12 C12 R12]2 C4 R4 C4 R4 T128.5>96:2 C4 R4 T96>140:3 C4 R4 R4\n"
		"#track p chip=synth voice=0 group=p send=reverb:20\nO4 L12 C D E F G A B >C< Xrate=0.99 C D E F G A B >C< R2\n"
		"#track s chip=synth voice=1 group=s double=10,5,-6,40\nO3 L4. C D E R4\n";
	requireStreamMatches(text);
}

TEST_CASE("Songs that use none of the new syntax keep their meaning", "[time][compat]")
{
	// 従来の文法の曲は、イベントの列が同じ (T の値、音長、付点)
	std::int64_t end = 0;
	const auto events = eventsOf("T140 O4 L8 C D. E16 R4 C4.& C8 L16 D", &end);
	const auto tempo = only(events, SeqEventType::Tempo);
	REQUIRE(tempo.size() == 1);
	CHECK(tempo[0].a == 140);
	CHECK(tempo[0].b == 0);
	CHECK(end == 24 + 36 + 12 + 48 + 72 + 24 + 12);
}
