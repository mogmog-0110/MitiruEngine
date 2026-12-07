/// @file TestMiscTuning.cpp
/// @brief 微分音 (#tuning、N<鍵>) の検査
/// @details 12 平均律の音律が出力を変えないこと、cent の表と .scl と .kbm の読み取り (行と列つきのエラーを含む)、
///          synth、sampler、OPM、OPNA、OPL の音高が音律どおりになること (和音の声ごと)、ストリームとのビット一致、決定性。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

const char* const SINE_FM_VOICES =
	"#fmvoice name=sine_opm chip=opm algo=7 op1=tl:0,ar:31,mul:1 op2=tl:127,ar:31 op3=tl:127,ar:31 op4=tl:127,ar:31\n"
	"#fmvoice name=sine_opna chip=opna algo=7 op1=tl:0,ar:31,mul:1 op2=tl:127,ar:31 op3=tl:127,ar:31 op4=tl:127,ar:31\n"
	"#fmvoice name=sine_opl2 chip=opl2 algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1\n"
	"#fmvoice name=sine_opl3 chip=opl3 algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1\n";

std::string header(const std::string& extra = "")
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n" + extra;
}

std::filesystem::path tempFile(const std::string& name)
{
	return std::filesystem::temp_directory_path() / name;
}

void writeFile(const std::filesystem::path& path, const std::string& text)
{
	std::ofstream out(path, std::ios::binary);
	out << text;
}

/// @brief 音符 1 つずつ (各 1 秒) の基音を測って、期待の周波数との差 (セント) を返す
std::vector<double> measureNotes(const std::vector<float>& mono, const std::vector<double>& expectedHz)
{
	std::vector<double> errors;
	for (std::size_t i = 0; i < expectedHz.size(); ++i)
	{
		const double hz = peakHzAt(mono, static_cast<double>(i) + 0.3, 0.3);
		errors.push_back(centsBetween(hz, expectedHz[i]));
	}
	return errors;
}

} // namespace

TEST_CASE("A 12-tone equal tuning leaves every chip's output bit-identical", "[tuning][modern]")
{
	const std::string tracks = std::string(SINE_FM_VOICES)
		+ "#track s chip=synth group=a\n" + SINE_SYNTH + "O4 L8 'CEG' C D E F G A B\n"
		"#track m chip=opm voice=sine_opm group=b\nO4 L8 C D E F G A B\n"
		"#track n chip=opna voice=sine_opna group=c\nO4 L8 C D E F G A B\n"
		"#track l chip=opl2 voice=sine_opl2 group=d\nO4 L8 C D E F G A B\n"
		"#track p chip=sampler voice=0 group=e\nO4 L8 'CEG' C D E F G A B\n"
		"#track k chip=drums drum=kick group=f\nO4 L8 C R C R\n";
	const auto plain = miscRender(header() + tracks, miscSoundFont());
	const auto tuned = miscRender(header("#tuning edo=12\n") + tracks, miscSoundFont());
	CHECK(sameBits(plain.mix.samples, tuned.mix.samples));
}

TEST_CASE("Notes written with N<key> resolve to the nearest 12-tone key plus a detune in 1/100 cents", "[tuning][modern]")
{
	// 鍵 60 を度数 0、鍵 69 を 261.6255653 Hz × ... ではなく A4 = 440 Hz にする 3 度数の音階 (9/8、5/4、2/1)
	std::vector<SongProblem> problems;
	const std::vector<DirectiveWord> words = song_directives::splitWords("#tuning 0 9/8 5/4 2/1 tonic=60 ref=60:261.6255653", 0);
	const auto tuning = song_directives::parseTuning(words, 1, problems);
	REQUIRE(problems.empty());
	REQUIRE(tuning);
	CHECK(tuning->degreeCount() == 3);

	TrackTarget target;
	target.track = 0;
	target.chip = 0;
	target.channel = 0;
	target.caps.valid = true;
	target.extended = true;
	target.tuning = tuning;
	const auto events = MmlEventBuilder::fromMelodic(MmlEventBuilder::expandLoops(MmlParser::parse("N60 N61 N62 N63")), target);
	std::vector<SeqEvent> noteOns;
	for (const SeqEvent& ev : events)
	{
		if (ev.type == SeqEventType::NoteOn) noteOns.push_back(ev);
	}
	REQUIRE(noteOns.size() == 4);
	// 鍵 60 = 261.6255653 Hz = 12 平均律の C4 (鍵 60)。鍵 61 は度数 1 (203.91 cent)、鍵 62 は度数 2 (386.31 cent)、鍵 63 は 1 周期上の度数 0
	CHECK(noteOns[0].a == 60);
	CHECK(noteOns[0].detune100 == 0);
	CHECK(noteOns[1].a == 62);
	CHECK(std::abs(noteOns[1].detune100 - 391) <= 2);          // 203.91 - 200 = +3.91 cent
	CHECK(noteOns[2].a == 64);
	CHECK(std::abs(noteOns[2].detune100 - (-1369)) <= 2);      // 386.31 - 400 = -13.69 cent
	CHECK(noteOns[3].a == 72);                                 // 周期の 1200 cent 上
	CHECK(noteOns[3].detune100 == 0);
}

TEST_CASE("The #tuning line reads a cent table, ratios, edo, .scl and .kbm", "[tuning][modern]")
{
	const auto tuningOf = [](const std::string& line, std::vector<SongProblem>& problems)
	{
		return song_directives::parseTuning(song_directives::splitWords(line, 0), 1, problems);
	};
	double cents = 0.0;
	{
		std::vector<SongProblem> problems;
		const auto t = tuningOf("#tuning 0 204 386 551 702 841 969 1200", problems);
		REQUIRE(problems.empty());
		REQUIRE(t);
		CHECK(t->degreeCount() == 7);
		REQUIRE(t->pitchCents(69, cents));
		CHECK(std::abs(cents) < 1.0e-9);                       // A4 = 440 Hz が基準
		REQUIRE(t->pitchCents(63, cents));                     // 鍵 63 = 度数 3 (鍵 60 が度数 0) = 551 cent 上
		const double c60 = [&]() { double v = 0.0; REQUIRE(t->pitchCents(60, v)); return v; }();
		CHECK(std::abs(cents - c60 - 551.0) < 1.0e-9);
	}
	{
		std::vector<SongProblem> problems;
		const auto t = tuningOf("#tuning edo=19 tonic=69", problems);
		REQUIRE(problems.empty());
		REQUIRE(t->pitchCents(70, cents));
		CHECK(std::abs(cents - 1200.0 / 19.0) < 1.0e-9);
		REQUIRE(t->pitchCents(88, cents));                     // 19 度数上 = 1 周期上
		CHECK(std::abs(cents - 1200.0) < 1.0e-9);
	}
	{
		// 周期が 1200 でない音階 (Bohlen-Pierce 風の 3/1)
		std::vector<SongProblem> problems;
		const auto t = tuningOf("#tuning 0 133.2 266.4 3/1 tonic=69", problems);
		REQUIRE(problems.empty());
		CHECK(t->degreeCount() == 3);
		CHECK(std::abs(t->periodCents - 1200.0 * std::log2(3.0)) < 1.0e-9);
		REQUIRE(t->pitchCents(72, cents));
		CHECK(std::abs(cents - 1200.0 * std::log2(3.0)) < 1.0e-9);
	}
	{
		const auto scl = tempFile("mml_misc_test.scl");
		const auto kbm = tempFile("mml_misc_test.kbm");
		writeFile(scl, "! mml_misc_test.scl\nTest just scale\n 3\n 9/8\n 5/4\n 2/1\n");
		// 対応の大きさ 4、最初と最後の鍵、中央の鍵 60、基準の鍵 60 = 261.6255653 Hz、オクターブの度数 3、対応 0 1 x 2
		writeFile(kbm, "! mml_misc_test.kbm\n4\n0\n127\n60\n60\n261.6255653\n3\n0\n1\nx\n2\n");
		std::vector<SongProblem> problems;
		const auto t = tuningOf("#tuning scl=" + scl.generic_string() + " kbm=" + kbm.generic_string(), problems);
		for (const auto& p : problems) UNSCOPED_INFO(p.text());
		REQUIRE(problems.empty());
		REQUIRE(t);
		REQUIRE(t->pitchCents(60, cents));
		CHECK(std::abs(cents - 1200.0 * std::log2(261.6255653 / 440.0)) < 1.0e-6);
		double c60 = cents;
		REQUIRE(t->pitchCents(61, cents));
		CHECK(std::abs(cents - c60 - 1200.0 * std::log2(9.0 / 8.0)) < 1.0e-6);
		CHECK_FALSE(t->pitchCents(62, cents));                 // x の鍵は鳴らさない
		REQUIRE(t->pitchCents(63, cents));
		CHECK(std::abs(cents - c60 - 1200.0 * std::log2(5.0 / 4.0)) < 1.0e-6);
		REQUIRE(t->pitchCents(64, cents));                     // 対応が 1 周した先の度数 0 は、オクターブの度数 3 ぶん上
		CHECK(std::abs(cents - c60 - 1200.0) < 1.0e-6);
		std::filesystem::remove(scl);
		std::filesystem::remove(kbm);
	}
}

TEST_CASE("Tuning errors name the line and column of the word", "[tuning][modern][lint]")
{
	const auto problemsOf = [](const std::string& text)
	{
		return SongText::parse(text).problems;
	};
	{
		const std::string text = "#tuning 0 204 100 1200\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].line == 1);
		CHECK(problems[0].column == static_cast<int>(text.find("0 204") + 1));
		CHECK(problems[0].message.find("度数") != std::string::npos);
	}
	{
		const std::string text = "; comment\n#tuning edo=0\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].line == 2);
		CHECK(problems[0].column == static_cast<int>(std::string("#tuning edo=").size() + 1));
	}
	{
		const auto problems = problemsOf("#tuning\n");
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == 1);
	}
	{
		const std::string text = "#tuning edo=19 0 204\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].message.find("どれか 1 つだけ") != std::string::npos);
	}
	{
		const std::string text = "#tuning scl=E:/no/such/file.scl\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == static_cast<int>(text.find("E:/") + 1));
	}
	{
		const std::string text = "#tuning edo=12 ref=69\n#tuning edo=19\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].line == 2);
	}
	{
		const std::string text = "#tuning 0 204 xyz 1200\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == static_cast<int>(text.find("xyz") + 1));
	}
	{
		const std::string text = "#tuning edo=19 ref=200:440\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == static_cast<int>(text.find("200:440") + 1));
	}
	{
		// #tuning off は何も言わない。track の tuning= も同じ
		CHECK(problemsOf("#tuning off\n#track t chip=synth tuning=off\nC\n").empty());
		const std::string text = "#track t chip=synth tuning=maybe\nC\n";
		const auto problems = problemsOf(text);
		REQUIRE(problems.size() == 1);
		CHECK(problems[0].column == static_cast<int>(text.find("tuning=maybe") + 1));
	}
}

TEST_CASE("A synth in 19 equal divisions plays the written pitches within 10 cents", "[tuning][modern]")
{
	const std::vector<int> keys = {60, 66, 69, 72, 78, 84};
	std::string mml = std::string(SINE_SYNTH) + "L2 ";
	std::vector<double> expected;
	for (const int key : keys)
	{
		mml += "N" + std::to_string(key) + " ";
		expected.push_back(440.0 * std::pow(2.0, static_cast<double>(key - 69) / 19.0));
	}
	const auto result = miscRender(header("#tuning edo=19\n") + "#track t chip=synth group=g\n" + mml + "\n");
	const std::vector<double> errors = measureNotes(monoOf(result.mix), expected);
	{
		double worst = 0.0;
		for (const double e : errors) worst = std::max(worst, std::abs(e));
		WARN("synth 19-edo: max |error| " << worst << " cents over " << errors.size() << " notes");
	}
	for (std::size_t i = 0; i < errors.size(); ++i)
	{
		INFO("key " << keys[i] << " expected " << expected[i] << " Hz");
		CHECK(std::abs(errors[i]) <= 10.0);
	}
}

TEST_CASE("The seven-degree harmonic scale of the exp3 piece is within 10 cents on a synth", "[tuning][modern]")
{
	// 倍音 8〜14 の純正律。根音 A4 = 440 Hz (鍵 69)。度数 d は鍵 69 + d。リードの動機の度数 0 3 5 3 1 -1 (exp3_report の表)
	const std::vector<int> degrees = {0, 3, 5, 3, 1, -1};
	const std::vector<double> expectedHz = {440.0, 605.0, 715.0, 605.0, 495.0, 385.0};
	std::string mml = std::string(SINE_SYNTH) + "L2 ";
	for (const int d : degrees)
	{
		mml += "N" + std::to_string(69 + d) + " ";
	}
	const auto result = miscRender(header("#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69\n") + "#track lead chip=synth group=g\n" + mml + "\n");
	const std::vector<double> errors = measureNotes(monoOf(result.mix), expectedHz);
	{
		double worst = 0.0;
		for (const double e : errors) worst = std::max(worst, std::abs(e));
		WARN("synth exp3 harmonic scale: max |error| " << worst << " cents over " << errors.size() << " notes");
	}
	for (std::size_t i = 0; i < errors.size(); ++i)
	{
		INFO("degree " << degrees[i] << " expected " << expectedHz[i] << " Hz");
		CHECK(std::abs(errors[i]) <= 10.0);
	}
}

TEST_CASE("Each voice of a chord on one synth track gets its own tuned pitch", "[tuning][modern]")
{
	// 鍵 60、64、67 の和音。19 等分では 316.9、367.7、409.0 Hz (12 平均律の 261.6、329.6、392.0 Hz から大きく外れる)
	const auto result = miscRender(header("#tuning edo=19\n") + "#track t chip=synth group=g\n" + SINE_SYNTH + "L1 'CEG'\n");
	const std::vector<float> mono = monoOf(result.mix);
	for (const int key : {60, 64, 67})
	{
		const double expected = 440.0 * std::pow(2.0, static_cast<double>(key - 69) / 19.0);
		const double measured = peakNear(mono, 0.4, 0.4, expected, 12.0, 0.2);
		INFO("key " << key << " expected " << expected << " Hz measured " << measured << " Hz");
		REQUIRE(measured > 0.0);
		CHECK(std::abs(centsBetween(measured, expected)) <= 10.0);
	}
}

TEST_CASE("Tuned pitches on OPM, OPNA and OPL stay within 10 cents of the written pitch", "[tuning][modern]")
{
	const std::vector<int> keys = {57, 62, 69, 74, 79};
	std::string mml = "L2 ";
	std::vector<double> expected;
	for (const int key : keys)
	{
		mml += "N" + std::to_string(key) + " ";
		expected.push_back(440.0 * std::pow(2.0, static_cast<double>(key - 69) / 19.0));
	}
	struct ChipCase
	{
		const char* chip;
		const char* voice;
	};
	for (const ChipCase& c : {ChipCase{"opm", "sine_opm"}, ChipCase{"opna", "sine_opna"}, ChipCase{"opl2", "sine_opl2"}, ChipCase{"opl3", "sine_opl3"}})
	{
		INFO("chip " << c.chip);
		const std::string tuned = header("#tuning edo=19\n") + SINE_FM_VOICES + "#track t chip=" + c.chip + " voice=" + c.voice + " group=g\n" + mml + "\n";
		const std::string plain = header() + SINE_FM_VOICES + "#track t chip=" + c.chip + " voice=" + c.voice + " group=g\nL2 N69\n";
		// 12 平均律の A4 で、チップごとの系統的なずれ (F-Number の丸めなど) を測る
		const double baseline = centsBetween(peakHzAt(monoOf(miscRender(plain).mix), 0.3, 0.3), 440.0);
		const std::vector<double> errors = measureNotes(monoOf(miscRender(tuned).mix), expected);
		{
			double worst = 0.0;
			for (const double e : errors) worst = std::max(worst, std::abs(e));
			WARN("chip " << c.chip << " 19-edo: baseline (12-tone A4) " << baseline << " cents, max |error| " << worst << " cents over " << errors.size() << " notes");
		}
		for (std::size_t i = 0; i < errors.size(); ++i)
		{
			INFO("key " << keys[i] << " expected " << expected[i] << " Hz baseline " << baseline << " cents");
			CHECK(std::abs(errors[i]) <= 10.0);
			CHECK(std::abs(errors[i] - baseline) <= 10.0);
		}
	}
}

TEST_CASE("A sampler plays the same sample shifted by the tuned detune", "[tuning][modern]")
{
	// 19 等分で鍵 70 は 63.16 cent 上。最も近い鍵は 70 で、そこから -36.84 cent の差で鳴る
	const std::string body = "#track t chip=sampler voice=0 group=g\nL2 N70\n";
	const auto sf = miscSoundFont();
	const double plain = peakHzAt(monoOf(miscRender(header() + body, sf).mix), 0.2, 0.3);
	const double tuned = peakHzAt(monoOf(miscRender(header("#tuning edo=19\n") + body, sf).mix), 0.2, 0.3);
	const double expectedCents = 1200.0 / 19.0 - 100.0;
	CHECK(std::abs(centsBetween(tuned, plain) - expectedCents) <= 3.0);
	// 絶対の音高: 441 Hz の原音を鍵 69 の A4 に置いた物が、19 等分の鍵 70 の周波数 (440 Hz × 2^(1/19)) になる
	CHECK(std::abs(centsBetween(tuned, 440.0 * std::pow(2.0, 1.0 / 19.0))) <= 10.0);
}

TEST_CASE("A tuned song is deterministic and streams the same bits as the batch render", "[tuning][modern][stream]")
{
	const std::string text = header("#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69\n") + SINE_FM_VOICES
		+ "#track s chip=synth voice=pad group=a\nL4 N69 N70 N72 N68\n"
		"#track c chip=synth voice=square-lead group=a\nL8 N69 N72 N74 N72 N70 N68 N69 R\n"
		"#track m chip=opm voice=sine_opm group=b\nL4 N69 N71 N72 N70\n"
		"#track n chip=opna voice=sine_opna group=c\nL4 N65 N66 N67 N68\n"
		"#track l chip=opl3 voice=sine_opl3 group=d\nL4 N69 N72 N74 N76\n"
		"#track p chip=sampler voice=0 group=e\nL4 N69 N70 N72 N75\n"
		"#track k chip=drums drum=kick group=f tuning=off\nO4 L4 C C C C\n";
	const auto sf = miscSoundFont();
	const auto first = miscRender(text, sf);
	const auto second = miscRender(text, sf);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(peakOfStereo(first.mix) > 0.0);
	requireStreamMatches(text, sf);
}

TEST_CASE("N<key> without a tuning is the plain MIDI key and ignores the octave", "[tuning][modern]")
{
	TrackTarget target;
	target.channel = 0;
	target.caps.valid = true;
	target.extended = true;
	const auto build = [&](const char* mml)
	{
		std::vector<int> keys;
		for (const SeqEvent& ev : MmlEventBuilder::fromMelodic(MmlEventBuilder::expandLoops(MmlParser::parse(mml)), target))
		{
			if (ev.type == SeqEventType::NoteOn) keys.push_back(ev.a);
		}
		return keys;
	};
	CHECK(build("O2 N69 O6 N60") == std::vector<int>({69, 60}));
	CHECK(build("N69,8 N70,16.") == std::vector<int>({69, 70}));
	CHECK(build("N127 N200") == std::vector<int>({127, 127}));
}

namespace
{

/// @brief 作業ディレクトリを一時的に変える (抜けると戻す)
class ScopedCurrentPath
{
public:
	explicit ScopedCurrentPath(const std::filesystem::path& to) : m_old(std::filesystem::current_path())
	{
		std::filesystem::current_path(to);
	}
	~ScopedCurrentPath()
	{
		std::error_code ignored;
		std::filesystem::current_path(m_old, ignored);
	}
	ScopedCurrentPath(const ScopedCurrentPath&) = delete;
	ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;

private:
	std::filesystem::path m_old;
};

std::filesystem::path freshDirectory(const std::string& name)
{
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
	std::filesystem::remove_all(dir);
	std::filesystem::create_directories(dir);
	return dir;
}

const char* const SCL_3 = "! near.scl\nThree notes\n 3\n 9/8\n 5/4\n 2/1\n";
const char* const SCL_5 = "! near.scl\nFive notes\n 5\n 9/8\n 5/4\n 3/2\n 7/4\n 2/1\n";
const char* const KBM_3 = "! near.kbm\n4\n0\n127\n60\n60\n261.6255653\n3\n0\n1\nx\n2\n";

} // namespace

TEST_CASE("#tuning scl= and kbm= are also looked up beside the song file", "[tuning][modern][lint]")
{
	const std::filesystem::path songDir = freshDirectory("mml_misc_song_dir");
	const std::filesystem::path elsewhere = freshDirectory("mml_misc_other_cwd");
	writeFile(songDir / "near.scl", SCL_3);
	writeFile(songDir / "near.kbm", KBM_3);
	const std::string text = "#tempo 120\n#tuning scl=near.scl kbm=near.kbm\n#track t chip=opm\nO4 A\n";
	const std::string dir = songDir.generic_string();
	{
		const ScopedCurrentPath inElsewhere(elsewhere);

		// 曲の場所を渡さなければ、今までどおり作業ディレクトリだけを見て、読めないと行と列つきで言う
		const auto without = SongText::parse(text);
		REQUIRE_FALSE(without.problems.empty());
		CHECK(without.problems[0].line == 2);
		CHECK(without.problems[0].message.find(".scl 'near.scl' を読めません") != std::string::npos);

		const auto with = SongText::parse(text, dir);
		for (const auto& p : with.problems) UNSCOPED_INFO(p.text());
		CHECK(with.problems.empty());
		REQUIRE(with.tuning);
		CHECK(with.tuning->degreeCount() == 3);

		const auto chip = ChipSong::parse(text, dir);
		for (const std::string& e : chip.errors) UNSCOPED_INFO(e);
		CHECK(chip.errors.empty());
		CHECK(chip.tuning);

		const auto modern = ModernSongScript::parse(text, nullptr, dir);
		for (const std::string& e : modern.errors) UNSCOPED_INFO(e);
		CHECK(modern.ok());

		CHECK(MmlValidator::validateSong(text).hasErrors());
		CHECK_FALSE(MmlValidator::validateSong(text, dir).hasErrors());

		// 曲の場所にも無ければ、読めないと言う。絶対パスは曲の場所と組み合わせない
		CHECK_FALSE(SongText::parse("#tuning scl=missing.scl\n", dir).problems.empty());
		CHECK_FALSE(SongText::parse("#tuning scl=" + (songDir / "gone.scl").generic_string() + "\n", dir).problems.empty());
	}
	std::filesystem::remove_all(songDir);
	std::filesystem::remove_all(elsewhere);
}

TEST_CASE("#tuning scl= finds the file in the working directory before the song's directory", "[tuning][modern]")
{
	const std::filesystem::path songDir = freshDirectory("mml_misc_song_dir2");
	const std::filesystem::path cwd = freshDirectory("mml_misc_cwd2");
	writeFile(songDir / "near.scl", SCL_3);
	writeFile(cwd / "near.scl", SCL_5);
	{
		const ScopedCurrentPath inCwd(cwd);

		const auto read = SongText::parse("#tuning scl=near.scl\n", songDir.generic_string());
		for (const auto& p : read.problems) UNSCOPED_INFO(p.text());
		REQUIRE(read.problems.empty());
		REQUIRE(read.tuning);
		CHECK(read.tuning->degreeCount() == 5);
	}
	std::filesystem::remove_all(songDir);
	std::filesystem::remove_all(cwd);
}
