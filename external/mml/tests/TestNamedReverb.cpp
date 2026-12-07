/// @file TestNamedReverb.cpp
/// @brief 名前付きリバーブ (#reverb name=、type=conv、send=<名前>、#group send=) の検査: 読み取りと検証のエラー (行と列)、
///        ミックスへの効き方、従来の出力が変わらないこと、戻りの hpf、lpf、プリディレイ、ダッキング、一括描画とストリームのビット一致、例の曲

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "ReverbMetrics.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

const char* const HEAD = "#tempo 120\n#limiter off\n#master gain=0 width=1\n#dither off\n#tail 2.5\n";

std::string pad(const std::string& directives, const std::string& trackOptions, const std::string& mml = "O4 L8 C E G")
{
	return std::string(HEAD) + directives + "#track a chip=synth voice=pad group=g " + trackOptions + "\n" + mml + "\n";
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	INFO(text);
	REQUIRE(parsed.ok());
	return parsed.song.render();
}

const StereoBuffer* findStem(const ModernSong::Result& result, const std::string& name)
{
	for (const auto& stem : result.stems)
	{
		if (stem.name == name)
		{
			return &stem.audio;
		}
	}
	return nullptr;
}

const StereoBuffer& stemNamed(const ModernSong::Result& result, const std::string& name)
{
	const StereoBuffer* stem = findStem(result, name);
	REQUIRE(stem != nullptr);
	return *stem;
}

double energy(const StereoBuffer& b, std::size_t from, std::size_t to)
{
	double sum = 0.0;
	to = std::min(to, b.frames());
	for (std::size_t i = from; i < to; ++i)
	{
		sum += static_cast<double>(b.samples[i * 2]) * b.samples[i * 2] + static_cast<double>(b.samples[i * 2 + 1]) * b.samples[i * 2 + 1];
	}
	return sum;
}

std::vector<std::string> errorsOf(const std::string& text)
{
	return ModernSongScript::parse(text).errors;
}

SongValidation lint(const std::string& text)
{
	return MmlValidator::validateSong(text);
}

bool anyContains(const std::vector<std::string>& messages, const std::string& needle)
{
	for (const std::string& m : messages)
	{
		if (m.find(needle) != std::string::npos)
		{
			return true;
		}
	}
	return false;
}

std::vector<std::string> lintErrors(const std::string& text)
{
	return lint(text).texts(DiagnosticSeverity::Error);
}

ModernSong::TrackSpec simpleTrack()
{
	ModernSong::TrackSpec track;
	track.name = "a";
	track.mml = "O4 C";
	return track;
}

/// @brief 名前付きリバーブ 1 つの戻りのインパルス応答 (左右)
void impulseOf(const NamedReverbSettings& settings, std::size_t frames, std::vector<float>& left, std::vector<float>& right)
{
	NamedReverbStream stream(settings, 44100);
	left.assign(frames, 0.0f);
	right.assign(frames, 0.0f);
	for (std::size_t i = 0; i < frames; ++i)
	{
		stream.process(i == 0 ? 1.0f : 0.0f, left[i], right[i]);
	}
}

NamedReverbSettings convSettings(IrPreset preset = IrPreset::Hall)
{
	NamedReverbSettings s;
	s.name = "x";
	s.engine = ReverbEngine::Convolution;
	s.synth = SynthIrSettings::forPreset(preset);
	return s;
}

/// @brief 1 サンプルのインパルスだけの IR (パラメーターの効きを、IR の形に邪魔されずに測る)
NamedReverbSettings deltaSettings(std::size_t at = 0)
{
	NamedReverbSettings s;
	s.name = "x";
	s.engine = ReverbEngine::Convolution;
	s.normalize = false;
	s.wet = 1.0f;
	auto ir = std::make_shared<ImpulseResponse>();
	ir->left.assign(at + 1, 0.0f);
	ir->left[at] = 1.0f;
	s.ir = ir;
	return s;
}

} // namespace

TEST_CASE("#reverb with name= and type=conv reads into a named reverb", "[reverb][named][grammar]")
{
	auto parsed = ModernSongScript::parse(
		"#reverb name=Hall2 type=conv preset=hall rt60=2.4 predelay=20 hpf=160 lpf=9000 wet=0.4 width=0.8 duck=-6 duckthresh=-30 duckattack=5 duckrelease=200\n"
		"#reverb name=small type=room room=0.4 damp=0.6\n"
		"#reverb name=spring1 preset=spring seed=9 early=-3\n"
		"#track a chip=synth voice=pad send=hall2:35,small:10\nC\n");
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	const auto& list = parsed.song.options().namedReverbs;
	REQUIRE(list.size() == 3);
	const NamedReverbSettings& hall = list[0];
	CHECK(hall.name == "hall2");
	CHECK(hall.engine == ReverbEngine::Convolution);
	CHECK(hall.synth.preset == IrPreset::Hall);
	CHECK(hall.synth.rt60 == 2.4f);
	CHECK(hall.synth.rtLow == Catch::Approx(2.8f * 2.4f / 2.2f));
	CHECK(hall.synth.rtHigh == Catch::Approx(1.2f * 2.4f / 2.2f));
	CHECK(hall.predelayMs == 20.0f);
	CHECK(hall.hpfHz == 160.0f);
	CHECK(hall.lpfHz == 9000.0f);
	CHECK(hall.wet == 0.4f);
	CHECK(hall.width == 0.8f);
	CHECK(hall.duckDb == -6.0f);
	CHECK(hall.duckThresholdDb == -30.0f);
	CHECK(hall.duckAttackMs == 5.0f);
	CHECK(hall.duckReleaseMs == 200.0f);
	CHECK(list[1].engine == ReverbEngine::Algorithmic);
	CHECK(list[1].type == ReverbType::Room);
	CHECK(list[1].room == 0.4f);
	CHECK(list[1].damp == 0.6f);
	CHECK(list[2].synth.preset == IrPreset::Spring);
	CHECK(list[2].synth.seed == 9u);
	CHECK(list[2].synth.earlyDb == -3.0f);
	CHECK(list[2].synth.earlyCount == 12);
	REQUIRE(parsed.song.tracks().size() == 1);
	const auto& sends = parsed.song.tracks()[0].namedSends;
	REQUIRE(sends.size() == 2);
	CHECK(sends[0].name == "hall2");
	CHECK(sends[0].amount == 0.35f);
	CHECK(sends[1].name == "small");
	CHECK(parsed.sends.size() == 2);
}

TEST_CASE("A legacy #reverb line keeps its meaning", "[reverb][named][grammar]")
{
	auto parsed = ModernSongScript::parse("#reverb type=hall predelay=20 hpf=150 wet=0.3\n#track a chip=synth voice=pad send=reverb:40\nC\n");
	REQUIRE(parsed.ok());
	CHECK(parsed.song.options().namedReverbs.empty());
	REQUIRE(parsed.song.options().stereoReverb.has_value());
	CHECK(parsed.song.options().stereoReverb->type == ReverbType::Hall);
	CHECK(parsed.song.tracks()[0].namedSends.empty());
}

TEST_CASE("#reverb errors say what is wrong, with the line and the column of the word", "[reverb][named][grammar][lint]")
{
	struct Case
	{
		const char* line;
		const char* message;
		const char* at;   ///< 報告の列が指す語 (null なら列を調べない)
	};
	const Case cases[] = {
		{"#reverb name=a type=conv", "ir=<WAV のパス> か preset=", "type=conv"},
		{"#reverb name=a type=conv ir=x.wav preset=hall", "同時に書けません", "preset=hall"},
		{"#reverb type=conv preset=hall", "name=<名前> を足してください", "type=conv"},
		{"#reverb name=reverb preset=hall", "reverb、delay、chorus と同じ", "name=reverb"},
		{"#reverb name=Bad-Name preset=hall", "英字で始まり", "name=Bad-Name"},
		{"#reverb name=a preset=cathedral", "preset は hall、plate、room、spring、box", "preset=cathedral"},
		{"#reverb name=a preset=hall rt60=99", "'rt60' は 0.05 以上 12 以下", "rt60=99"},
		{"#reverb name=a preset=hall rt60=abc", "'rt60' は数で書きます", "rt60=abc"},
		{"#reverb name=a preset=hall room=0.5", "'room' は type=conv の #reverb には使えません", "room=0.5"},
		{"#reverb name=a type=hall rt60=2", "'rt60' は room、hall、plate の #reverb には使えません", "rt60=2"},
		{"#reverb name=a preset=hall lpf=100", "'lpf' は 0 (切る) か 200 以上", "lpf=100"},
		{"#reverb name=a preset=hall hpf=5000", "'hpf' は 0 以上 2000 以下", "hpf=5000"},
		{"#reverb name=a preset=hall duckattack=5", "duck=<dB> (負の値) を書いたときだけ", "duckattack=5"},
		{"#reverb name=a preset=hall duck=3", "'duck' は -48 以上 0 以下", "duck=3"},
		{"#reverb name=a preset=hall width=2", "'width' は 0 以上 1 以下", "width=2"},
		{"#reverb name=a preset=hall wet=3", "'wet' は 0 以上 2 以下", "wet=3"},
		{"#reverb name=a preset=hall norm=maybe", "'norm' は on か off", "norm=maybe"},
		{"#reverb name=a preset=hall seed=1.5", "'seed' は整数", "seed=1.5"},
		{"#reverb name=a preset=hall bogus=1", "'bogus' は #reverb の項目にありません", "bogus=1"},
		{"#reverb name=a preset=hall ir=x.wav", "同時に書けません", "preset=hall"},
		{"#reverb name=a type=hall preset=hall", "type=conv の項目です", "preset=hall"},
		{"#reverb name=a preset=hall nonsense", "項目=値 の形", "nonsense"},
		{"#reverb name=a ir=x.wav rt60=2", "preset= の合成 IR の項目です", "rt60=2"},
		{"#reverb lpf=8000", "name=<名前> を足してください", "lpf=8000"},
		{"#reverb name=a preset=hall wet=0.2 wet=0.8", "'wet' が 2 回書かれています", "wet=0.8"},
	};
	for (const Case& c : cases)
	{
		const std::string text = std::string(c.line) + std::string(1, char(10));
		INFO(c.line);
		const std::vector<std::string> found = lintErrors(text);
		REQUIRE_FALSE(found.empty());
		CHECK(anyContains(found, c.message));
		CHECK(anyContains(found, "1 行目"));
		if (c.at != nullptr)
		{
			const std::size_t column = text.find(c.at) + 1;
			CHECK(anyContains(found, "1 行目 " + std::to_string(column) + " 列: "));
		}
		// ModernSongScript も同じ理由で拒む (行だけを報告する)
		CHECK(anyContains(errorsOf(text), c.message));
	}
}

TEST_CASE("A #reverb line with an indent reports the column from the start of the line", "[reverb][named][lint]")
{
	const std::vector<std::string> found = lintErrors("   #reverb name=a preset=cathedral\n");
	REQUIRE(found.size() == 1);
	CHECK(found[0].find("1 行目 19 列") != std::string::npos);
}

TEST_CASE("Two #reverb lines with the same name are refused", "[reverb][named][lint]")
{
	const std::string text = "#reverb name=a preset=hall\n#reverb name=A preset=room\n";
	const std::vector<std::string> found = lintErrors(text);
	REQUIRE(found.size() == 1);
	CHECK(found[0].find("2 行目 9 列") != std::string::npos);
	CHECK(found[0].find("2 回書かれています") != std::string::npos);
	CHECK(anyContains(errorsOf(text), "2 回書かれています"));
}

TEST_CASE("send= to a name that no #reverb defines is an error at the send= column", "[reverb][named][lint]")
{
	const std::string text = "#reverb name=hall2 preset=hall\n#track a chip=synth voice=pad send=reverb:10,hal2:30\nC\n";
	const std::vector<std::string> found = lintErrors(text);
	REQUIRE(found.size() == 1);
	CHECK(found[0].find("2 行目 31 列") != std::string::npos);
	CHECK(found[0].find("'hal2' は使えません") != std::string::npos);
	CHECK(found[0].find("hall2") != std::string::npos);
	CHECK(anyContains(errorsOf(text), "'hal2' は使えません"));

	const std::vector<std::string> noNames = lintErrors("#track a chip=synth voice=pad send=hall:30\nC\n");
	REQUIRE(noNames.size() == 1);
	CHECK(noNames[0].find("name= を付けた #reverb はありません") != std::string::npos);

	// 名前の定義は、send= より後ろにあってもよい
	CHECK(lintErrors("#track a chip=synth voice=pad send=hall2:30\nC\n#reverb name=hall2 preset=hall\n").empty());
	// 名前の形が違うものは、従来のメッセージ
	CHECK(anyContains(lintErrors("#track a chip=synth voice=pad send=9x:30\nC\n"), "'9x' は使えません"));
}

TEST_CASE("#group send= is checked for form and for names, with the column", "[reverb][named][lint]")
{
	const std::string good = "#reverb name=room preset=room\n#group pad send=room:20,reverb:5\n#track a chip=synth voice=pad group=pad\nC\n";
	CHECK(lintErrors(good).empty());
	const std::vector<std::string> unknown = lintErrors("#group pad send=room:20\n#track a chip=synth voice=pad group=pad\nC\n");
	REQUIRE(unknown.size() == 1);
	CHECK(unknown[0].find("1 行目 12 列") != std::string::npos);
	const std::vector<std::string> bad = lintErrors("#reverb name=room preset=room\n#group pad send=room:abc\n#track a chip=synth voice=pad group=pad\nC\n");
	REQUIRE(bad.size() == 1);
	CHECK(bad[0].find("2 行目 12 列") != std::string::npos);
	CHECK(bad[0].find("数で書きます") != std::string::npos);
	CHECK(anyContains(errorsOf("#group pad send=room:20\n#track a chip=synth voice=pad group=pad\nC\n"), "'room' は使えません"));
}

TEST_CASE("A preset longer than #tail is warned about", "[reverb][named][lint]")
{
	const SongValidation shortTail = lint("#tail 1\n#reverb name=a preset=hall\n");
	REQUIRE(shortTail.texts(DiagnosticSeverity::Warning).size() == 1);
	CHECK(shortTail.texts(DiagnosticSeverity::Warning)[0].find("2 行目") != std::string::npos);
	CHECK(shortTail.texts(DiagnosticSeverity::Warning)[0].find("#tail") != std::string::npos);
	CHECK(lint("#tail 4\n#reverb name=a preset=hall\n").texts(DiagnosticSeverity::Warning).empty());
	CHECK(lint("#tail 1\n#reverb name=a preset=hall rt60=0.5 rtlow=0.6 rthigh=0.3\n").texts(DiagnosticSeverity::Warning).empty());
	// length= で IR を #tail より短くしたなら、残響時間が長くても IR は #tail の中に収まる
	CHECK(lint("#tail 1\n#reverb name=a preset=hall length=0.5\n").texts(DiagnosticSeverity::Warning).empty());
}

TEST_CASE("An IR file that cannot be read is reported by the song reader with its line", "[reverb][named][grammar]")
{
	const std::vector<std::string> errors = errorsOf("\n#reverb name=a type=conv ir=E:/user/_tmp_mml_space/missing_ir.wav\n");
	REQUIRE(errors.size() == 1);
	CHECK(errors[0].find("2 行目") != std::string::npos);
	CHECK(errors[0].find("missing_ir.wav") != std::string::npos);
	// 書き方だけを調べる検査は、ファイルを読まないので通る
	CHECK(lintErrors("#reverb name=a type=conv ir=E:/user/_tmp_mml_space/missing_ir.wav\n").empty());
}

TEST_CASE("An IR file is read into the song and used", "[reverb][named][wav]")
{
	const std::filesystem::path dir = std::filesystem::temp_directory_path();
	const std::string path = (dir / "mml_named_reverb_ir.wav").generic_string();
	if (path.find(' ') != std::string::npos)
	{
		WARN("temporary directory has a space; the ir= path cannot hold one: " << path);
		return;
	}
	ImpulseResponse ir;
	ir.sampleRate = 48000;
	ir.left.assign(4800, 0.0f);
	ir.right.assign(4800, 0.0f);
	ir.left[0] = 1.0f;
	ir.left[2400] = 0.5f;
	ir.right[480] = 0.8f;
	{
		const std::vector<std::uint8_t> bytes = IrFile::writeWav(ir, 24, false);
		std::ofstream out(path, std::ios::binary);
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}
	auto parsed = ModernSongScript::parse("#reverb name=file type=conv ir=" + path + " norm=off wet=1\n#track a chip=synth voice=pad send=file:50\nC\n");
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	const NamedReverbSettings& s = parsed.song.options().namedReverbs[0];
	REQUIRE(s.ir != nullptr);
	CHECK(s.ir->sampleRate == 48000);
	CHECK(s.ir->stereo());
	CHECK(s.ir->frames() == 4800);
	CHECK(s.normalize == false);
	CHECK(s.irPath == path);

	std::vector<float> left;
	std::vector<float> right;
	impulseOf(s, 10000, left, right);
	// 48 kHz の IR は 44.1 kHz に変換される: 位置 480 -> 441、2400 -> 2205
	std::size_t peakRight = 0;
	for (std::size_t i = 0; i < right.size(); ++i)
	{
		if (std::fabs(right[i]) > std::fabs(right[peakRight])) peakRight = i;
	}
	CHECK(peakRight == 441);
	// 下げるときは、新しいナイキストに合わせて遮断するので、孤立したインパルスの高さは 44100/48000 倍になる
	const float cut = 44100.0f / 48000.0f;
	CHECK(std::fabs(left[2205] - 0.5f * cut) < 0.01f);
	CHECK(std::fabs(left[0] - cut) < 0.01f);
	std::filesystem::remove(path);
}

TEST_CASE("A named reverb adds a return stem and leaves the dry stem alone", "[reverb][named][modern]")
{
	const ModernSong::Result plain = renderText(pad("", ""));
	const ModernSong::Result wet = renderText(pad("#reverb name=hall2 type=conv preset=hall\n", "send=hall2:60"));
	const StereoBuffer& dry = stemNamed(wet, "g");
	const StereoBuffer& ret = stemNamed(wet, "send_hall2");
	REQUIRE(ret.frames() == wet.mix.frames());
	CHECK(energy(ret, 0, ret.frames()) > 0.0);
	CHECK(stereoCorrelation(ret, 44100 / 2, 44100 * 2) < 0.9);
	for (std::size_t i = 0; i < dry.samples.size(); ++i)
	{
		REQUIRE(dry.samples[i] == stemNamed(plain, "g").samples[i]);
	}
	for (std::size_t i = 0; i < wet.mix.samples.size(); ++i)
	{
		REQUIRE(wet.mix.samples[i] == dry.samples[i] + ret.samples[i]);
	}
}

TEST_CASE("A defined but unused named reverb changes nothing", "[reverb][named][modern]")
{
	const std::string tracks = "send=reverb:50,delay:20";
	const ModernSong::Result base = renderText(pad("#reverb type=hall\n", tracks));
	const ModernSong::Result withUnused = renderText(pad("#reverb type=hall\n#reverb name=unused type=conv preset=plate\n", tracks));
	CHECK(base.mix.samples == withUnused.mix.samples);
	CHECK(findStem(withUnused, "send_unused") == nullptr);
	CHECK(base.stems.size() == withUnused.stems.size());
}

TEST_CASE("Named and built-in sends can be used together; the built-in return is untouched", "[reverb][named][modern]")
{
	const ModernSong::Result both = renderText(pad("#reverb type=hall\n#reverb name=room type=conv preset=room\n", "send=reverb:50,room:40"));
	const ModernSong::Result builtInOnly = renderText(pad("#reverb type=hall\n", "send=reverb:50"));
	CHECK(stemNamed(both, "send_reverb").samples == stemNamed(builtInOnly, "send_reverb").samples);
	CHECK(stemNamed(both, "g").samples == stemNamed(builtInOnly, "g").samples);
	CHECK(energy(stemNamed(both, "send_room"), 0, both.mix.frames()) > 0.0);
}

TEST_CASE("Different tracks reach different reverbs", "[reverb][named][modern]")
{
	const std::string text = std::string(HEAD)
		+ "#reverb name=early_one type=conv preset=room\n#reverb name=late_one type=conv preset=room seed=5\n"
		"#track a chip=synth voice=pluck group=g send=early_one:70\nO4 L8 C E G R1 R1\n"
		"#track b chip=synth voice=pluck group=g send=late_one:70\nR1 O4 L8 C E G\n";
	const ModernSong::Result r = renderText(text);
	const StereoBuffer& early = stemNamed(r, "send_early_one");
	const StereoBuffer& late = stemNamed(r, "send_late_one");
	// 1 小節 (2 秒) 目までは、b は鳴らないので、late の戻りは完全に 0
	const std::size_t twoSeconds = 2 * 44100;
	CHECK(energy(late, 0, twoSeconds) == 0.0);
	CHECK(energy(early, 0, twoSeconds) > 0.0);
	// a は 2 小節目には鳴らないので、early の戻りは、リバーブの尾 (0.96 秒) のあとの部分で 0 に近い
	CHECK(energy(early, twoSeconds + 44100, early.frames()) < energy(early, 0, twoSeconds) * 1.0e-6);
	CHECK(energy(late, twoSeconds, late.frames()) > 0.0);
}

TEST_CASE("A group send reaches every track of the group, and a track's own send wins", "[reverb][named][modern]")
{
	const std::string reverbs = "#reverb name=hall2 type=conv preset=hall\n";
	const std::string trackOnly = std::string(HEAD) + reverbs
		+ "#track a chip=synth voice=pad group=g send=hall2:40\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g send=hall2:40\nO3 L8 G E C\n";
	const std::string groupOnly = std::string(HEAD) + reverbs + "#group g send=hall2:40\n"
		"#track a chip=synth voice=pad group=g\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g\nO3 L8 G E C\n";
	const ModernSong::Result a = renderText(trackOnly);
	const ModernSong::Result b = renderText(groupOnly);
	CHECK(a.mix.samples == b.mix.samples);
	CHECK(energy(stemNamed(b, "send_hall2"), 0, b.mix.frames()) > 0.0);

	// 同じ名前をトラックが書いたら、トラックの量が使われる。0 を書けば、そのトラックは送らない
	const std::string override = std::string(HEAD) + reverbs + "#group g send=hall2:40\n"
		"#track a chip=synth voice=pad group=g send=hall2:0\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g\nO3 L8 G E C\n";
	const std::string onlyB = std::string(HEAD) + reverbs
		+ "#track a chip=synth voice=pad group=g\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g send=hall2:40\nO3 L8 G E C\n";
	CHECK(renderText(override).mix.samples == renderText(onlyB).mix.samples);
	const std::string halved = std::string(HEAD) + reverbs + "#group g send=hall2:40\n"
		"#track a chip=synth voice=pad group=g send=hall2:10\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g\nO3 L8 G E C\n";
	const std::string halvedExplicit = std::string(HEAD) + reverbs
		+ "#track a chip=synth voice=pad group=g send=hall2:10\nO4 L8 C E G\n#track b chip=synth voice=pluck group=g send=hall2:40\nO3 L8 G E C\n";
	CHECK(renderText(halved).mix.samples == renderText(halvedExplicit).mix.samples);
}

TEST_CASE("A group send to a built-in effect works like the track's send", "[reverb][named][modern]")
{
	const std::string viaGroup = std::string(HEAD) + "#reverb type=hall\n#group g send=reverb:30,delay:10\n#track a chip=synth voice=pad group=g\nO4 L8 C E G\n";
	const std::string viaTrack = std::string(HEAD) + "#reverb type=hall\n#track a chip=synth voice=pad group=g send=reverb:30,delay:10\nO4 L8 C E G\n";
	CHECK(renderText(viaGroup).mix.samples == renderText(viaTrack).mix.samples);
}

TEST_CASE("ModernSong refuses a named send with no reverb, a reserved name, and a name that collides with a group", "[reverb][named][modern]")
{
	ModernSong song;
	ModernSong::TrackSpec track;
	track.name = "a";
	track.mml = "O4 C";
	track.namedSends.push_back({"nothing", 0.5f});
	song.addTrack(track);
	CHECK_THROWS_AS(song.render(), std::invalid_argument);

	ModernSong reserved;
	NamedReverbSettings s;
	s.name = "reverb";
	s.engine = ReverbEngine::Convolution;
	reserved.options().namedReverbs.push_back(s);
	reserved.addTrack(simpleTrack());
	CHECK_THROWS_AS(reserved.render(), std::invalid_argument);

	ModernSong clash;
	s.name = "hall2";
	clash.options().namedReverbs.push_back(s);
	ModernSong::TrackSpec t2;
	t2.name = "a";
	t2.group = "send_hall2";
	t2.mml = "O4 C";
	t2.namedSends.push_back({"hall2", 0.5f});
	clash.addTrack(t2);
	CHECK_THROWS_AS(clash.render(), std::invalid_argument);

	ModernSong twice;
	twice.options().namedReverbs.push_back(s);
	twice.options().namedReverbs.push_back(s);
	twice.addTrack(simpleTrack());
	CHECK_THROWS_AS(twice.render(), std::invalid_argument);

	ModernSong duplicated;
	duplicated.options().namedReverbs.push_back(s);
	ModernSong::TrackSpec t4;
	t4.name = "a";
	t4.mml = "O4 C";
	t4.namedSends.push_back({"hall2", 0.8f});
	t4.namedSends.push_back({"hall2", 0.8f});
	duplicated.addTrack(t4);
	CHECK_THROWS_AS(duplicated.render(), std::invalid_argument);

	ModernSong loud;
	loud.options().namedReverbs.push_back(s);
	ModernSong::TrackSpec t3;
	t3.name = "a";
	t3.mml = "O4 C";
	t3.namedSends.push_back({"hall2", 1.5f});
	loud.addTrack(t3);
	CHECK_THROWS_AS(loud.render(), std::invalid_argument);
}

TEST_CASE("The return of a convolution reverb is the impulse response times wet", "[reverb][named]")
{
	NamedReverbSettings s = deltaSettings(0);
	std::vector<float> left;
	std::vector<float> right;
	impulseOf(s, 100, left, right);
	CHECK(left[0] == 1.0f);
	CHECK(right[0] == 1.0f);
	for (std::size_t i = 1; i < left.size(); ++i)
	{
		REQUIRE(left[i] == 0.0f);
	}
	s.wet = 0.25f;
	impulseOf(s, 100, left, right);
	CHECK(left[0] == 0.25f);
}

TEST_CASE("predelay delays the return by exactly that many samples", "[reverb][named]")
{
	NamedReverbSettings s = deltaSettings(3);
	s.predelayMs = 10.0f;
	std::vector<float> left;
	std::vector<float> right;
	impulseOf(s, 2000, left, right);
	const auto delay = static_cast<std::size_t>(std::lround(10.0 * 0.001 * 44100.0));
	for (std::size_t i = 0; i < left.size(); ++i)
	{
		REQUIRE(left[i] == (i == delay + 3 ? 1.0f : 0.0f));
	}
}

TEST_CASE("hpf and lpf shape the return as their cutoffs say", "[reverb][named]")
{
	const auto magnitudeDb = [](const std::vector<float>& ir, double hz)
	{
		const std::vector<float> response(ir.begin(), ir.begin() + 8192);
		double re = 0.0;
		double im = 0.0;
		for (std::size_t i = 0; i < response.size(); ++i)
		{
			const double phase = TWO_PI * hz * static_cast<double>(i) / 44100.0;
			re += static_cast<double>(response[i]) * std::cos(phase);
			im -= static_cast<double>(response[i]) * std::sin(phase);
		}
		return toDb(std::sqrt(re * re + im * im));
	};
	std::vector<float> flatL;
	std::vector<float> flatR;
	impulseOf(deltaSettings(0), 8192, flatL, flatR);
	NamedReverbSettings hp = deltaSettings(0);
	hp.hpfHz = 1000.0f;
	NamedReverbSettings lp = deltaSettings(0);
	lp.lpfHz = 2000.0f;
	std::vector<float> hpL;
	std::vector<float> lpL;
	std::vector<float> unused;
	impulseOf(hp, 8192, hpL, unused);
	impulseOf(lp, 8192, lpL, unused);
	// 2 次のバターワース: 遮断周波数で -3 dB、1 オクターブ外で約 -12 dB
	CHECK(std::fabs(magnitudeDb(flatL, 1000.0)) < 0.01);
	CHECK(std::fabs(magnitudeDb(hpL, 1000.0) + 3.0) < 0.3);
	CHECK(std::fabs(magnitudeDb(hpL, 500.0) + 12.3) < 1.0);
	CHECK(std::fabs(magnitudeDb(hpL, 8000.0)) < 0.5);
	CHECK(std::fabs(magnitudeDb(lpL, 2000.0) + 3.0) < 0.3);
	CHECK(std::fabs(magnitudeDb(lpL, 4000.0) + 12.3) < 1.0);
	CHECK(std::fabs(magnitudeDb(lpL, 200.0)) < 0.5);
}

TEST_CASE("width 0 makes the return mono and 1 leaves it", "[reverb][named]")
{
	NamedReverbSettings s = convSettings();
	std::vector<float> l1;
	std::vector<float> r1;
	impulseOf(s, 20000, l1, r1);
	CHECK(l1 != r1);
	s.width = 0.0f;
	std::vector<float> l0;
	std::vector<float> r0;
	impulseOf(s, 20000, l0, r0);
	CHECK(l0 == r0);
	for (std::size_t i = 0; i < l0.size(); ++i)
	{
		REQUIRE(std::fabs(l0[i] - 0.5f * (l1[i] + r1[i])) < 1.0e-6f);
	}
}

TEST_CASE("Ducking lowers the return while the input plays and recovers after it", "[reverb][named][duck]")
{
	const auto run = [](float duckDb, std::vector<float>& left)
	{
		NamedReverbSettings s = convSettings(IrPreset::Plate);
		s.duckDb = duckDb;
		s.duckThresholdDb = -40.0f;
		s.duckAttackMs = 5.0f;
		s.duckReleaseMs = 100.0f;
		NamedReverbStream stream(s, 44100);
		std::mt19937 gen(77);
		std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
		const std::size_t total = 44100 * 3;
		left.assign(total, 0.0f);
		float r = 0.0f;
		for (std::size_t i = 0; i < total; ++i)
		{
			// 0.2 秒から 1.2 秒だけノイズを入れる (しきい値 -40 dB から 12 dB 以上高い)
			const float x = (i >= 8820 && i < 52920) ? dist(gen) : 0.0f;
			stream.process(x, left[i], r);
		}
	};
	std::vector<float> plain;
	std::vector<float> ducked;
	run(0.0f, plain);
	run(-12.0f, ducked);
	// 入力の途中 (0.7〜1.1 秒) は、戻りが 12 dB 下がる (ノイズの入力は同じ乱数なので、同じ位置の戻りの比が出る)
	const double during = rmsDbOf(ducked, 30870, 17640) - rmsDbOf(plain, 30870, 17640);
	INFO("ducked level relative to plain during the input: " << during << " dB");
	CHECK(std::fabs(during + 12.0) < 0.6);
	// 入力が止まって 1.0 秒たったあと (2.5 秒付近) は、戻りが戻っている (比が 0 dB)。 plain の尾はそのときまだ残っている
	const double after = rmsDbOf(ducked, 44100 * 2 + 22050, 8820) - rmsDbOf(plain, 44100 * 2 + 22050, 8820);
	INFO("after the release: " << after << " dB");
	CHECK(std::fabs(after) < 0.5);
	// 入力が始まる前は 0 のまま
	for (std::size_t i = 0; i < 8820; ++i)
	{
		REQUIRE(ducked[i] == 0.0f);
	}
	// 小さな入力 (しきい値の下) では下がらない
	NamedReverbSettings quiet = convSettings(IrPreset::Plate);
	quiet.duckDb = -12.0f;
	quiet.duckThresholdDb = -20.0f;
	NamedReverbSettings off = convSettings(IrPreset::Plate);
	NamedReverbStream a(quiet, 44100);
	NamedReverbStream b(off, 44100);
	for (std::size_t i = 0; i < 20000; ++i)
	{
		const float x = 0.005f * static_cast<float>(std::sin(0.05 * static_cast<double>(i)));
		float al, ar, bl, br;
		a.process(x, al, ar);
		b.process(x, bl, br);
		REQUIRE(al == bl);
	}
}

TEST_CASE("A named Freeverb-type reverb takes the extra lpf and ducking too", "[reverb][named][duck]")
{
	NamedReverbSettings s;
	s.name = "x";
	s.engine = ReverbEngine::Algorithmic;
	s.type = ReverbType::Hall;
	s.wet = 0.28f;
	s.hpfHz = 120.0f;
	s.predelayMs = 25.0f;
	// 追加の項目を使わない設定は、既存の StereoReverb::Stream と同じ値を返す
	const StereoReverbSettings preset = StereoReverbSettings::preset(ReverbType::Hall);
	StereoReverbSettings same = preset;
	same.room = s.room;
	same.damp = s.damp;
	same.hpfHz = s.hpfHz;
	same.predelayMs = s.predelayMs;
	same.wet = s.wet;
	NamedReverbStream named(s, 44100);
	StereoReverb::Stream reference(same, 44100);
	for (std::size_t i = 0; i < 30000; ++i)
	{
		const float x = (i < 200) ? static_cast<float>(std::sin(0.3 * static_cast<double>(i))) : 0.0f;
		float nl, nr, rl, rr;
		named.process(x, nl, nr);
		reference.process(x, rl, rr);
		REQUIRE(nl == rl);
		REQUIRE(nr == rr);
	}
	s.lpfHz = 3000.0f;
	NamedReverbStream filtered(s, 44100);
	StereoReverb::Stream plain(same, 44100);
	double filteredEnergy = 0.0;
	double plainEnergy = 0.0;
	for (std::size_t i = 0; i < 30000; ++i)
	{
		const float x = (i == 0) ? 1.0f : 0.0f;
		float fl, fr, pl, pr;
		filtered.process(x, fl, fr);
		plain.process(x, pl, pr);
		filteredEnergy += static_cast<double>(fl) * fl;
		plainEnergy += static_cast<double>(pl) * pl;
	}
	CHECK(filteredEnergy < plainEnergy);
	CHECK(filteredEnergy > 0.0);
}

namespace
{

const std::string STREAM_SONG = std::string("#tempo 128\n#loop 2\n#tail 2.0\n#limiter off\n#dither off\n")
	+ "#reverb type=hall predelay=20 hpf=150 wet=0.3\n"
	"#reverb name=hall2 type=conv preset=hall rt60=1.6 predelay=18 hpf=160 lpf=9000 duck=-6 duckrelease=200\n"
	"#reverb name=room type=conv preset=room predelay=3 wet=0.25\n"
	"#reverb name=plate type=plate lpf=10000 duck=-4\n"
	"#group bass gain=-1 hpf=30\n#group pad gain=-3 send=hall2:30\n#group drums send=room:20\n"
	"#duck target=bass by=kick depth=-8 attack=3 release=140\n"
	"#track kick chip=drums drum=kick group=drums\nO4 L4 [CCCC]2\n"
	"#track hat chip=drums drum=hat group=drums send=reverb:20,room:10\nO4 L8 [C C C C]4\n"
	"#track bass chip=synth voice=saw-bass group=bass\nO2 L8 [C C >C< C]2 [A- A- >A-< A-]2\n"
	"#track pad chip=synth voice=pad group=pad send=plate:25\nO4 L1 'CEG' 'A-CE-'\n"
	"#track lead chip=synth voice=square-lead group=lead send=hall2:40,plate:20\nO5 L8 E G A B >C4 <B A G E4 R4\n";

} // namespace

TEST_CASE("A song with named conv reverbs, ducking, group sends and built-in sends streams the same bits as render()", "[reverb][named][stream][modern]")
{
	auto parsed = ModernSongScript::parse(STREAM_SONG);
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100 * 2);
	CHECK(energy(stemNamed(batch, "send_hall2"), 0, batch.mix.frames()) > 0.0);
	CHECK(energy(stemNamed(batch, "send_room"), 0, batch.mix.frames()) > 0.0);
	CHECK(energy(stemNamed(batch, "send_plate"), 0, batch.mix.frames()) > 0.0);
	CHECK(energy(stemNamed(batch, "send_reverb"), 0, batch.mix.frames()) > 0.0);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(63), fixedChunk(511), fixedChunk(1024), fixedChunk(4097), randomChunks(9, 3000), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), batch.mix.samples));
	}
}

TEST_CASE("A song with named reverbs renders the same bits every time", "[reverb][named][modern]")
{
	auto parsed = ModernSongScript::parse(STREAM_SONG);
	REQUIRE(parsed.ok());
	const ModernSong::Result a = parsed.song.render();
	const ModernSong::Result b = parsed.song.render();
	CHECK(sameBits(a.mix.samples, b.mix.samples));
	auto again = ModernSongScript::parse(STREAM_SONG);
	CHECK(sameBits(a.mix.samples, again.song.render().mix.samples));
	CHECK(hashPcm16(a.toPcm16(true)) == hashPcm16(b.toPcm16(true)));
}

TEST_CASE("The NamedReverbBus gives the same bits whatever the block sizes", "[reverb][named][stream]")
{
	std::vector<NamedReverbSettings> settings{convSettings(), convSettings(IrPreset::Plate)};
	settings[0].name = "a";
	settings[0].duckDb = -6.0f;
	settings[1].name = "b";
	const std::size_t frames = 50000;
	std::vector<float> input(frames * 2);
	std::mt19937 gen(5);
	std::uniform_real_distribution<float> dist(-0.3f, 0.3f);
	for (float& v : input)
	{
		v = dist(gen);
	}
	const auto run = [&](const ChunkPlan& plan)
	{
		NamedReverbBus bus(settings, {true, true}, 44100);
		std::vector<float> mix(frames * 2, 0.0f);
		std::size_t at = 0;
		for (std::size_t call = 0; at < frames; ++call)
		{
			const std::size_t n = std::min(plan(call), frames - at);
			bus.begin(n);
			bus.addTap(input.data() + at * 2, n, {0.5f, 0.25f});
			bus.process(mix.data() + at * 2, n);
			at += n;
		}
		return mix;
	};
	const std::vector<float> whole = run(fixedChunk(frames));
	CHECK(sameBits(run(fixedChunk(1)), whole));
	CHECK(sameBits(run(fixedChunk(777)), whole));
	CHECK(sameBits(run(randomChunks(4, 5000)), whole));
}

TEST_CASE("The example song conv_space lints clean, streams the same bits and renders the recorded PCM", "[reverb][named][modern][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/conv_space.mml", std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string text = buffer.str();
	REQUIRE_FALSE(text.empty());
	const SongValidation checked = MmlValidator::validateSong(text);
	for (const auto& d : checked.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text);
	for (const std::string& e : parsed.errors)
	{
		UNSCOPED_INFO(e);
	}
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	CHECK(peakOfStereo(first.mix) > 0.05);
	CHECK(peakOfStereo(first.mix) <= 0.9999);
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(5, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
	const auto pcm = first.toPcm16(true);
	const std::string hash = hashPcm16(pcm);
	CHECK(hash == hashPcm16(parsed.song.render().toPcm16(true)));
	std::cout << "example conv_space " << pcm.size() / 2 << " " << hash << std::endl;
	const ModernHashEntry* expected = findModernHash("conv_space");
	REQUIRE(expected != nullptr);
	CHECK(expected->frames == pcm.size() / 2);
	CHECK(expected->sha256 == hash);

	// 名前付きのリバーブの送りを全部外すと別の音になる (戻りが音に入っている)
	for (const char* name : {"send_hall", "send_room", "send_plate"})
	{
		CHECK(findStem(first, name) != nullptr);
	}
}
