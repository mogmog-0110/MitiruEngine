/// @file TestLintLowEnd.cpp
/// @brief SongLint の低域の検査: 低域が重なるグループの組と、音の中央値が低すぎるトラック

#include <catch2/catch_test_macros.hpp>

#include <mitiru_mml/MitiruMML.hpp>

#include <string>
#include <vector>

using namespace mitiru_mml;

namespace
{

std::vector<std::string> warningsOf(const std::string& text)
{
	return MmlValidator::validateSong(text).texts(DiagnosticSeverity::Warning);
}

bool anyContains(const std::vector<std::string>& lines, const std::string& part)
{
	for (const std::string& line : lines)
	{
		if (line.find(part) != std::string::npos)
		{
			return true;
		}
	}
	return false;
}

const char* const KICK_AND_BASS =
	"#track kick chip=drums drum=kick group=kick\nO4 L4 [CCCC]2\n"
	"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C G C]4\n";

} // namespace

TEST_CASE("Lint reports groups that overlap in the low band", "[lint][mix][modern]")
{
	const auto warnings = warningsOf(KICK_AND_BASS);
	REQUIRE(warnings.size() == 1);
	CHECK(anyContains(warnings, "グループ 'kick' と 'bass'"));
	CHECK(anyContains(warnings, "3 行目"));   // あとから出てきたグループ (bass) の最初のトラックの行
	CHECK(anyContains(warnings, "低域が重なります"));
}

TEST_CASE("A duck or a high-pass between the groups silences the overlap warning", "[lint][mix][modern]")
{
	const std::string song = KICK_AND_BASS;
	// グループ名でも、トラック名でも、合図に使える
	CHECK(warningsOf("#duck target=bass by=kick depth=-8\n" + song).empty());
	CHECK(warningsOf("#duck target=bass by=kick mode=signal threshold=-30 ratio=4\n" + song).empty());
	CHECK(warningsOf("#duck target=kick by=bass\n" + song).empty());
	// 関係のないダッキングでは消えない
	CHECK(warningsOf("#duck target=pad by=kick\n" + song).size() == 1);
	// hpf= で低域を切ったグループは、低域に数えない
	CHECK(warningsOf("#group bass hpf=120\n" + song).empty());
	CHECK(warningsOf("#group bass hpf=40\n" + song).size() == 1);
}

TEST_CASE("Lint ignores parts that do not sit in the low band", "[lint][mix][modern]")
{
	// C3 より上のパッドと、キックを含まないハイハット
	CHECK(warningsOf("#track hat chip=drums drum=hat group=hats\nO4 L8 [CCCC]4\n"
		"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C G C]4\n").empty());
	CHECK(warningsOf("#track pad chip=synth voice=pad group=pad\nO4 L1 C G\n"
		"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C G C]4\n").empty());
	// 同じグループの中のベースとキックは、組にならない
	CHECK(warningsOf("#track kick chip=drums drum=kick group=low\nO4 L4 [CCCC]2\n"
		"#track bass chip=synth voice=saw-bass group=low\nO2 L8 [C C G C]4\n").empty());
	// 低いパッドと低いベースは重なる
	CHECK(warningsOf("#track pad chip=synth voice=pad group=pad\nO2 L1 C G\n"
		"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C G C]4\n").size() == 1);
}

TEST_CASE("Lint reports a track whose notes sit below 41 Hz", "[lint][mix][modern]")
{
	const auto low = warningsOf("#track sub chip=synth voice=sub-bass\nO1 L8 [C C D C]2\n");
	REQUIRE(low.size() == 1);
	CHECK(anyContains(low, "1 行目"));   // 宣言の行 (列は付かない)
	CHECK(anyContains(low, "O1 C"));
	CHECK(anyContains(low, "41 Hz"));

	// 中央値が E1 (MIDI 28) 以上なら鳴る
	CHECK(warningsOf("#track sub chip=synth voice=sub-bass\nO1 L8 [E E G E]2\n").empty());
	CHECK(warningsOf("#track bass chip=synth voice=saw-bass\nO2 L8 [C C G C]4\n").empty());
	// 音が少ないと中央値は調べない
	CHECK(warningsOf("#track sub chip=synth voice=sub-bass\nO1 C C C\n").empty());
	// 1 オクターブ下の音が混ざっても、中央値が高ければ鳴る
	CHECK(warningsOf("#track bass chip=synth voice=saw-bass\nO2 L8 C C C <C C C\n").empty());
	// ドラムは音の高さを持たない
	CHECK(warningsOf("#track kick chip=drums drum=kick\nO1 L4 [CCCC]2\n").empty());
}
