/// @file TestMiscFmVoice.cpp
/// @brief `#fmvoice` (FM 音色を MML のテキストで書く入口) の検査
/// @details 読み取り (各チップの範囲、行と列つきのエラー)、オペレーターの番号とレジスタの対応、`@名前` と `voice=名前` で鳴る音の高さ、
///          V がキャリアとモジュレーターの TL に効く量 (vel=、velmod=)、定位と LFO の設定、ストリームとのビット一致、ChipSong で鳴ること。

#include <catch2/catch_test_macros.hpp>

#include "MiscTestUtil.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::string header()
{
	return "#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n";
}

int columnOf(const std::string& text, const std::string& marker, std::size_t offset = 0)
{
	const std::size_t at = text.find(marker);
	REQUIRE(at != std::string::npos);
	const std::size_t lineStart = text.rfind(static_cast<char>(10), at);
	return static_cast<int>(at - (lineStart == std::string::npos ? 0 : lineStart + 1) + offset + 1);
}

struct ErrorCase
{
	std::string text;
	int line;
	int column;
	std::string message;
};

/// @brief 4 つのオペレーターを全部書いた OPM と OPNA の音色の本体 (op2 から op4 は無音)
std::string quadOps(const std::string& op1)
{
	return " op1=" + op1 + " op2=tl:127 op3=tl:127 op4=tl:127";
}

/// @brief 1 本のチップのトラックを鳴らして、音量 (dB) と周波数 (Hz) を測る
struct Played
{
	double rmsDb;
	double hz;
	double centroidHz;
};

Played playOne(const std::string& voiceLine, const std::string& chip, const std::string& mml)
{
	const auto result = miscRender(header() + voiceLine + "\n#track t chip=" + chip + " voice=v group=g\n" + mml + "\n");
	const std::vector<float> mono = monoOf(result.mix);
	const auto start = static_cast<std::size_t>(0.3 * MISC_RATE);
	const auto count = static_cast<std::size_t>(0.4 * MISC_RATE);
	Played p;
	p.rmsDb = rmsDbOf(mono, start, count);
	const Spectrum s = spectrumOf(mono, start, count, MISC_RATE);
	p.hz = peakHzOf(s, 40.0);
	p.centroidHz = centroidHzOf(s);
	return p;
}

} // namespace

TEST_CASE("#fmvoice maps op numbers to the register slots and keeps every field", "[fmvoice][modern]")
{
	const std::string text =
		"#fmvoice name=brass chip=opna algo=4 fb=5 pan=left pms=3 ams=2 lfo=5 vel=6 velmod=2 "
		"op1=ar:31,d1r:5,d2r:2,rr:7,d1l:3,tl:20,ks:1,mul:2,dt1:3,am:on op2=tl:10 op3=tl:30 op4=tl:40,mul:0\n"
		"#fmvoice name=horn chip=opm algo=5 fb=7 pms=7 ams=3 lfo=200 pmd=90 amd=40 lfowave=tri "
		"op1=tl:1,dt2:2,dt1:5,am:on op2=tl:2 op3=tl:3 op4=tl:4,d2r:9,rr:15\n"
		"#fmvoice name=pluck chip=opl3 algo=1 fb=4 pan=right deepam=on deepvib=off "
		"op1=ar:15,d1r:7,rr:3,d1l:5,tl:30,ksl:2,mul:3,wave:7,am:on,vib:on,egt:off,ksr:on op2=tl:0\n"
		"#track t chip=opna voice=brass\nC\n"
		"#track u chip=opm voice=horn\nC\n"
		"#track w chip=opl3 voice=pluck\nC\n";
	const SongTextResult read = SongText::parse(text);
	for (const auto& p : read.problems) UNSCOPED_INFO(p.text());
	REQUIRE(read.problems.empty());
	const auto library = read.fmVoices.library();
	REQUIRE(library->opn.size() == 1);
	REQUIRE(library->opm.size() == 1);
	REQUIRE(library->opl.size() == 1);

	const OpnaCustomVoice& brass = library->opn[0];
	CHECK(brass.voice.algorithm == 4);
	CHECK(brass.voice.feedback == 5);
	// op1 はレジスタの 1 番目、op2 は 3 番目、op3 は 2 番目、op4 は 4 番目のスロット
	CHECK(brass.voice.ops[0].totalLevel == 20);
	CHECK(brass.voice.ops[2].totalLevel == 10);
	CHECK(brass.voice.ops[1].totalLevel == 30);
	CHECK(brass.voice.ops[3].totalLevel == 40);
	CHECK(brass.voice.ops[3].multiple == 0);
	CHECK(brass.voice.ops[0].multiple == 2);
	CHECK(brass.voice.ops[0].detune == 3);
	CHECK(brass.voice.ops[0].keyScale == 1);
	CHECK(brass.voice.ops[0].attackRate == 31);
	CHECK(brass.voice.ops[0].decayRate == (5 | 0x80));
	CHECK(brass.voice.ops[0].sustainRate == 2);
	CHECK(brass.voice.ops[0].sustainLevel == 3);
	CHECK(brass.voice.ops[0].releaseRate == 7);
	CHECK(brass.extras.pan == 0);
	CHECK(brass.extras.velCarrier == 6);
	CHECK(brass.extras.velModulator == 2);
	CHECK(brass.extras.lfoRate == 5);
	CHECK(brass.pmSensitivity == 3);
	CHECK(brass.amSensitivity == 2);

	const OpmCustomVoice& horn = library->opm[0];
	CHECK(horn.voice.algorithm == 5);
	CHECK(horn.voice.ops[0].detune2 == 2);
	CHECK(horn.voice.ops[0].detune1 == 5);
	CHECK(horn.voice.ops[0].amEnable);
	CHECK(horn.voice.ops[1].totalLevel == 2);    // op2 は OPM の op 配列の 2 番目 (レジスタのスロットへの並べ替えは Driver)
	CHECK(horn.voice.ops[3].decay2Rate == 9);
	CHECK(horn.voice.ops[3].releaseRate == 15);
	CHECK(horn.extras.lfoRate == 200);
	CHECK(horn.extras.lfoPmd == 90);
	CHECK(horn.extras.lfoAmd == 40);
	CHECK(horn.extras.lfoWave == 2);
	CHECK(horn.voice.pmSensitivity == 7);

	const OplCustomVoice& pluck = library->opl[0];
	CHECK(pluck.voice.additive);
	CHECK(pluck.voice.feedback == 4);
	CHECK(pluck.voice.modulator.waveform == 7);
	CHECK(pluck.voice.modulator.tremolo);
	CHECK(pluck.voice.modulator.vibrato);
	CHECK_FALSE(pluck.voice.modulator.sustain);
	CHECK(pluck.voice.modulator.keyScaleRate);
	CHECK(pluck.voice.modulator.keyScaleLevel == 2);
	CHECK(pluck.voice.carrier.totalLevel == 0);
	CHECK(pluck.minVariant == 2);
	CHECK(pluck.extras.pan == 2);
	CHECK(pluck.extras.deepAm);
	CHECK_FALSE(pluck.extras.deepVib);

	REQUIRE(read.tracks.size() == 3);
	CHECK(read.tracks[0].voice == FM_CUSTOM_VOICE_BASE + 0);
	CHECK(read.tracks[1].voice == FM_CUSTOM_VOICE_BASE + 0);
	CHECK(read.tracks[2].voice == FM_CUSTOM_VOICE_BASE + 0);
}

TEST_CASE("#fmvoice errors name the line and column, per chip", "[fmvoice][modern][lint]")
{
	const std::string ok4 = " op2=tl:0 op3=tl:0 op4=tl:0";
	std::vector<ErrorCase> cases;
	{
		const std::string t = "#fmvoice name=a chip=opm algo=8 op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "algo=", 5), "0〜7"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opna fb=9 op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "fb=", 3), "0〜7"});
	}
	{
		const std::string t = "; note\n#fmvoice name=a chip=opm op1=tl:200" + ok4 + "\n";
		cases.push_back({t, 2, columnOf(t, "200"), "0〜127"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opna op1=dt2:1" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "dt2:1"), "dt2"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl2 op1=d2r:3 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "d2r:3"), "d2r"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl2 op1=wave:4 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "wave:4", 5), "0〜3"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl op1=wave:1 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "wave:1", 5), "0〜0"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl2 pms=2 op1=tl:0 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "pms="), "OPL2"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl2 pan=left op1=tl:0 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "pan="), "OPL3 だけ"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl3 op1=tl:0 op2=tl:0 op3=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "op3="), "op1〜op2"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opl3 algo=2 op1=tl:0 op2=tl:0\n";
		cases.push_back({t, 1, columnOf(t, "algo=", 5), "4 オペレーター"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm op1=tl:0 op2=tl:0 op3=tl:0\n";
		cases.push_back({t, 1, 1, "op4 がありません"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm" + ok4 + " op1=tl:0 op1=tl:1\n";
		cases.push_back({t, 1, columnOf(t, "op1=tl:0 op1", 9), "2 回"});
	}
	{
		const std::string t = "#fmvoice name=fm1 chip=opm op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "fm1"), "fm で始められません"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opn2 op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "opn2"), "chip 'opn2'"});
	}
	{
		const std::string t = "#fmvoice name=a op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, 1, "chip="});
	}
	{
		const std::string t = "#fmvoice chip=opm op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, 1, "名前"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opna lfowave=tri op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "lfowave="), "OPNA"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm op1=am:maybe" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "maybe"), "on か off"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm op1=tl" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "tl op2"), "項目名:値"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm bogus=1 op1=tl:0" + ok4 + "\n";
		cases.push_back({t, 1, columnOf(t, "bogus"), "bogus"});
	}
	{
		const std::string t = "#fmvoice name=a chip=opm" + quadOps("tl:0") + "\n#fmvoice name=a chip=opm" + quadOps("tl:0") + "\n";
		cases.push_back({t, 2, columnOf(t.substr(t.find('\n') + 1), "name=a", 5), "1 行目"});
	}
	{
		const std::string t = "#fmvoice name=v chip=opna" + quadOps("tl:0") + "\n#track t chip=opm\nC @v D\n";
		cases.push_back({t, 3, columnOf("C @v D", "@v"), "このトラックのチップ用には定義されていません"});
	}
	{
		const std::string t = "#fmvoice name=v chip=opl3" + std::string(" op1=tl:0 op2=tl:0") + "\n#track t chip=opl2\nC @v D\n";
		cases.push_back({t, 3, columnOf("C @v D", "@v"), "定義されていません"});
	}
	for (const ErrorCase& c : cases)
	{
		CAPTURE(c.text);
		const auto problems = SongText::parse(c.text).problems;
		REQUIRE(problems.size() >= 1);
		const SongProblem& p = problems.front();
		INFO(p.text());
		CHECK(p.line == c.line);
		CHECK(p.column == c.column);
		CHECK(p.message.find(c.message) != std::string::npos);
	}
	// 定義の無い @名前 は、従来どおり書いたままで、SongLint が警告する。@FM0 と @SSG と @RHYTHM は警告しない
	{
		const std::string t = "#track t chip=opm\n@missing C @FM1 D @SSG @RHYTHM E\n";
		CHECK(SongText::parse(t).problems.empty());
		const auto lint = MmlValidator::validateSong(t);
		std::vector<SongDiagnostic> unknown;
		for (const auto& d : lint.diagnostics)
		{
			if (d.message.find("@missing") != std::string::npos) unknown.push_back(d);
			CHECK(d.message.find("@FM1") == std::string::npos);
			CHECK(d.message.find("@SSG") == std::string::npos);
			CHECK(d.message.find("@RHYTHM") == std::string::npos);
		}
		REQUIRE(unknown.size() == 1);
		CHECK(unknown[0].line == 2);
		CHECK(unknown[0].column == 1);
		CHECK(unknown[0].severity == DiagnosticSeverity::Warning);
	}
	// 定義が無い曲では、@ を含む MML を従来のまま読む (@FM0 など)
	CHECK(SongText::parse("#track t chip=opna\n@FM2 C D E\n").tracks[0].mml == "@FM2 C D E");
	// SongLint (validateSong) も同じ報告を行と列つきで返す
	const auto lint = MmlValidator::validateSong("#fmvoice name=a chip=opm algo=9 op1=tl:0 op2=tl:0 op3=tl:0 op4=tl:0\n");
	REQUIRE_FALSE(lint.diagnostics.empty());
	CHECK(lint.diagnostics.front().line == 1);
	CHECK(lint.diagnostics.front().column > 0);
}

TEST_CASE("Custom FM voices play the written pitch through @name on every chip", "[fmvoice][modern]")
{
	const std::string quad = " algo=7" + quadOps("tl:0,ar:31,mul:1");
	struct ChipCase
	{
		const char* chip;
		std::string voice;
	};
	const std::vector<ChipCase> chips = {
		{"opm", "#fmvoice name=v chip=opm" + quad},
		{"opna", "#fmvoice name=v chip=opna" + quad},
		{"opl2", "#fmvoice name=v chip=opl2 algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1"},
		{"opl3", "#fmvoice name=v chip=opl3 algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1"},
	};
	for (const ChipCase& c : chips)
	{
		for (const int key : {57, 69, 81})
		{
			// トラックの先頭は既定の音色で、@v で切り替える
			const std::string mml = "@v N" + std::to_string(key) + ",2";
			const Played p = playOne(c.voice, c.chip, mml);
			const double expected = 440.0 * std::pow(2.0, static_cast<double>(key - 69) / 12.0);
			INFO("chip " << c.chip << " key " << key << " measured " << p.hz << " Hz expected " << expected);
			CHECK(std::abs(centsBetween(p.hz, expected)) <= 10.0);
			CHECK(p.rmsDb > -50.0);
		}
		// 音名 (O4 A = 440 Hz、O5 C = 523.25 Hz) で書いても、書いた音名の高さになる
		for (const auto& [mml, expected] : {std::pair<const char*, double>{"@v O4 L2 A", 440.0}, std::pair<const char*, double>{"@v O5 L2 C", 523.2511}})
		{
			const Played q = playOne(c.voice, c.chip, mml);
			INFO("chip " << c.chip << " mml " << mml << " measured " << q.hz << " Hz");
			CHECK(std::abs(centsBetween(q.hz, expected)) <= 10.0);
		}
	}
}

TEST_CASE("Only the carriers named by the algorithm are heard: op numbers match the standard FM diagram", "[fmvoice][modern]")
{
	// アルゴリズム 4 のキャリアは op2 と op4。op1 は op2 を、op3 は op4 を変調する
	const auto level = [](const char* chip, int loud)
	{
		std::string line = std::string("#fmvoice name=v chip=") + chip + " algo=4";
		for (int op = 1; op <= 4; ++op)
		{
			line += " op" + std::to_string(op) + "=ar:31,mul:1,tl:" + (op == loud ? "0" : "127");
		}
		return playOne(line, chip, "@v N69,2").rmsDb;
	};
	for (const char* chip : {"opm", "opna"})
	{
		INFO("chip " << chip);
		const double op1 = level(chip, 1);
		const double op2 = level(chip, 2);
		const double op3 = level(chip, 3);
		const double op4 = level(chip, 4);
		CHECK(op2 > -40.0);
		CHECK(op4 > -40.0);
		CHECK(op1 < op2 - 40.0);
		CHECK(op3 < op4 - 40.0);
	}
}

TEST_CASE("vel= and velmod= set how many TL steps a drop in V adds to carriers and modulators", "[fmvoice][modern]")
{
	const auto dropDb = [](const char* chip, const std::string& line)
	{
		const auto result = miscRender(header() + line + "\n#track t chip=" + chip + " voice=v group=g\n@v V15 N69,2 V8 N69,2\n");
		const std::vector<float> mono = monoOf(result.mix);
		const auto count = static_cast<std::size_t>(0.4 * MISC_RATE);
		const double loud = rmsDbOf(mono, static_cast<std::size_t>(0.3 * MISC_RATE), count);
		const double soft = rmsDbOf(mono, static_cast<std::size_t>(1.3 * MISC_RATE), count);
		return loud - soft;
	};
	const std::string quad = " algo=7" + quadOps("tl:0,ar:31,mul:1");
	const std::string opl = " algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1";
	struct Case
	{
		const char* chip;
		std::string def;
	};
	for (const Case& c : {Case{"opm", "#fmvoice name=v chip=opm" + quad}, Case{"opna", "#fmvoice name=v chip=opna" + quad},
		Case{"opl3", "#fmvoice name=v chip=opl3" + opl}})
	{
		INFO("chip " << c.chip);
		const double drop4 = dropDb(c.chip, c.def);
		const double drop8 = dropDb(c.chip, c.def + " vel=8");
		const double drop0 = dropDb(c.chip, c.def + " vel=0");
		WARN("chip " << c.chip << " V15-V8 drop: vel=4 " << drop4 << " dB, vel=8 " << drop8 << " dB, vel=0 " << drop0 << " dB");
		// 既定は V 1 段あたり 4 段 (3 dB)。V15 と V8 の差は 7 段 x 4 x 0.75 dB = 21 dB
		CHECK(std::abs(drop4 - 21.0) <= 2.0);
		CHECK(std::abs(drop8 - 42.0) <= 3.0);
		CHECK(std::abs(drop0) <= 1.0);
	}

	// モジュレーターの TL を弱い音で足すと、変調が浅くなって音が暗くなる (キャリアの量は同じ)
	const std::string fm = "#fmvoice name=v chip=opm algo=4 op1=tl:20,ar:31,mul:1 op2=tl:0,ar:31,mul:1 op3=tl:127 op4=tl:127";
	const auto centroidAtV8 = [&](const std::string& extra)
	{
		return playOne(fm + extra, "opm", "@v V8 N69,2").centroidHz;
	};
	const double plain = centroidAtV8("");
	const double darker = centroidAtV8(" velmod=8");
	INFO("centroid plain " << plain << " Hz, velmod=8 " << darker << " Hz");
	WARN("V8 centroid: plain " << plain << " Hz, velmod=8 " << darker << " Hz");
	CHECK(plain > 550.0);
	CHECK(darker < plain * 0.75);
}

TEST_CASE("A voice's pan puts its sound on one side", "[fmvoice][modern]")
{
	const std::string quad = " algo=7" + quadOps("tl:0,ar:31,mul:1");
	const std::string opl = " algo=0 op1=tl:63,ar:15,mul:1 op2=tl:0,ar:15,mul:1";
	struct Case
	{
		const char* chip;
		std::string def;
	};
	for (const Case& c : {Case{"opm", "#fmvoice name=v chip=opm pan=left" + quad}, Case{"opna", "#fmvoice name=v chip=opna pan=left" + quad},
		Case{"opl3", "#fmvoice name=v chip=opl3 pan=left" + opl}})
	{
		INFO("chip " << c.chip);
		const auto result = miscRender(header() + c.def + "\n#track t chip=" + c.chip + " voice=v group=g\nN69,2\n");
		const auto count = static_cast<std::size_t>(0.4 * MISC_RATE);
		const auto start = static_cast<std::size_t>(0.3 * MISC_RATE);
		const double left = rmsDbOf(channelOf(result.mix, 0), start, count);
		const double right = rmsDbOf(channelOf(result.mix, 1), start, count);
		CHECK(left > -50.0);
		CHECK(right < left - 30.0);
	}
}

TEST_CASE("Custom voices stream the same bits as the batch render and are deterministic", "[fmvoice][modern][stream]")
{
	const std::string text = header()
		+ "#fmvoice name=bell chip=opm algo=4 fb=3 pan=right pms=4 ams=1 lfo=120 pmd=30 amd=20 vel=3 velmod=1 "
		  "op1=tl:18,ar:31,d1r:12,mul:7,dt1:1 op2=tl:0,ar:31,d1r:8,d2r:3,rr:6,mul:1 op3=tl:30,ar:28,mul:3 op4=tl:4,ar:31,d1r:9,mul:2,dt2:1\n"
		  "#fmvoice name=pad chip=opna algo=7 fb=2 pan=center pms=2 ams=2 lfo=4 vel=5 velmod=0 "
		  "op1=tl:20,ar:20,mul:1,dt1:2 op2=tl:25,ar:18,mul:2 op3=tl:25,ar:18,mul:1,dt1:5 op4=tl:22,ar:20,mul:2\n"
		  "#fmvoice name=pluck chip=opl3 algo=0 fb=5 pan=left deepam=on deepvib=on "
		  "op1=tl:22,ar:15,d1r:9,mul:3,am:on,vib:on op2=tl:0,ar:15,d1r:6,rr:5,mul:1,wave:2\n"
		"#track b chip=opm voice=bell group=a\nL8 @bell N69 N72 N76 R V9 N74 N71 @bell V14 N60\n"
		"#track p chip=opna voice=pad group=b\nL4 @pad N57 N61 V10 N64 N60\n"
		"#track q chip=opl3 voice=pluck group=c\nL8 @pluck N81 N79 N76 N74 V8 N72 N71 N69 N67\n"
		"#track r chip=opm group=d\nL4 N60 N62 N64 N65\n";
	const auto first = miscRender(text);
	const auto second = miscRender(text);
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(peakOfStereo(first.mix) > 0.0);
	requireStreamMatches(text);
}

TEST_CASE("ChipSong plays #fmvoice voices and refuses #variant", "[fmvoice][modern]")
{
	const ChipSongResult built = ChipSong::build("#fmvoice name=v chip=opm algo=7 op1=tl:0 op2=tl:127 op3=tl:127 op4=tl:127\n"
		"#track t chip=opm voice=v\nO4 L4 A\n");
	for (const std::string& error : built.errors) UNSCOPED_INFO(error);
	REQUIRE(built.ok());
	const StereoBuffer out = built.sequencer->render();
	CHECK(peakOfStereo(out) > 0.01);

	const ChipSongResult variant = ChipSong::build("#variant seed=1\n#part a\n#track t chip=opm\nC\n");
	CHECK_FALSE(variant.ok());
}

namespace
{

/// @brief pms=4 の OPM の音色を、pmd と amd を変えて 1 音鳴らしたミックス (ams=0 なので、amd は音に出ない)
std::vector<float> opmLfoDepthMix(int pmd, int amd)
{
	const std::string voice = "#fmvoice name=v chip=opm algo=4 fb=4 pan=center pms=4 ams=0 lfo=202 pmd=" + std::to_string(pmd)
		+ " amd=" + std::to_string(amd) + " lfowave=tri op1=ar:28,d1r:6,rr:6,d1l:4,tl:26,mul:1 op2=ar:24,rr:7,tl:6,mul:1,dt1:3 "
		  "op3=ar:26,d1r:5,rr:6,d1l:5,tl:34,mul:2,dt1:5 op4=ar:24,rr:7,tl:8,mul:1,dt1:7";
	return miscRender(header() + voice + "\n#track t chip=opm voice=v group=g\nV15 O4 A1\n").mix.samples;
}

} // namespace

TEST_CASE("OPM #fmvoice pmd= is the vibrato depth and amd= the tremolo depth", "[fmvoice][modern][opm]")
{
	const std::vector<float> none = opmLfoDepthMix(0, 0);
	// PMD は pms=4 のビブラートの深さ。入れると音が変わる
	CHECK_FALSE(sameBits(opmLfoDepthMix(40, 0), none));
	// AMD は ams=0 と op の am:off のあいだは音に出ない。pmd= と入れ替わって書かれると、ビブラートが掛かってしまう
	CHECK(sameBits(opmLfoDepthMix(0, 40), none));
}

TEST_CASE("A track's pan= and a voice's pan= are applied in the order they appear: the later one wins", "[fmvoice][modern][pan]")
{
	// トラックの pan= は MML の先頭の P と同じ。音色の pan= は、その音色を選んだ (voice= か @名前) ときに掛かる
	const std::string quad = " algo=7" + quadOps("tl:0,ar:31,mul:1");
	const std::string text = header()
		+ "#fmvoice name=va chip=opm pan=center" + quad + "\n"
		+ "#fmvoice name=vb chip=opm pan=right" + quad + "\n"
		+ "#fmvoice name=vn chip=opm" + quad + "\n"
		+ "#track t chip=opm voice=va pan=left group=g\n"
		+ "V15 O4 A2 R2 @vb A2 R2 @vn A2 R2 @vb P0 A2 R2\n";
	const auto result = miscRender(text);
	const auto left = channelOf(result.mix, 0);
	const auto right = channelOf(result.mix, 1);
	struct Expected
	{
		double startSec;
		bool left;
		bool right;
		const char* why;
	};
	// 音は 1 秒、休符は 1 秒。1 音ずつ 0.2〜0.8 秒の RMS を見る
	for (const Expected& e : {Expected{0.0, true, false, "voice=va (pan=center) のあと、トラックの pan=left (先頭の P) が掛かる"},
		Expected{2.0, false, true, "@vb (pan=right) が、トラックの pan=left を上書きする"},
		Expected{4.0, false, true, "pan= を書かない @vn は、定位を変えない (@vb の右のまま)"},
		Expected{6.0, true, false, "@vb のあとの P0 は、音色の pan=right を上書きする"}})
	{
		INFO(e.why);
		const auto start = static_cast<std::size_t>((e.startSec + 0.2) * MISC_RATE);
		const auto count = static_cast<std::size_t>(0.6 * MISC_RATE);
		const double l = rmsDbOf(left, start, count);
		const double r = rmsDbOf(right, start, count);
		CHECK((e.left ? l > -50.0 : l < -80.0));
		CHECK((e.right ? r > -50.0 : r < -80.0));
	}
}

TEST_CASE("SE is the AY hardware envelope: it changes an AY track and leaves OPM and OPNA FM tracks bit-identical", "[fmvoice][modern][opm]")
{
	const std::string voice = "#fmvoice name=v chip=opm algo=7" + quadOps("tl:0,ar:31,mul:1") + "\n";
	const auto render = [&](const std::string& track, const std::string& mml)
	{
		return miscRender(header() + voice + "#track t " + track + " group=g\n" + mml + "\n").mix.samples;
	};
	CHECK(sameBits(render("chip=opm voice=v", "V15 O4 A2 R2 A2"), render("chip=opm voice=v", "V15 SE7 O4 A2 R2 A2")));
	CHECK(sameBits(render("chip=opna", "V15 O4 A2 R2 A2"), render("chip=opna", "V15 SE7 O4 A2 R2 A2")));
	CHECK_FALSE(sameBits(render("chip=ay8910", "V15 O4 A2 R2 A2"), render("chip=ay8910", "V15 SE9,500 O4 A2 R2 A2")));
}
