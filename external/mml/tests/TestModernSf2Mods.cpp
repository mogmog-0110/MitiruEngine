/// @file TestModernSf2Mods.cpp
/// @brief SF2 のモジュレーターと LFO (mods=on) の検査。切っているときは従来と同じ音であることも確かめる

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"
#include "SyntheticSf2.hpp"
#include "SyntheticSf2Mods.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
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

std::shared_ptr<const Sf2File> modSoundFont()
{
	static std::shared_ptr<const Sf2File> cached;
	if (!cached)
	{
		const auto bytes = buildModSf2();
		auto sf = std::make_shared<Sf2File>();
		REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
		cached = sf;
	}
	return cached;
}

std::shared_ptr<const Sf2File> plainSoundFont()
{
	static std::shared_ptr<const Sf2File> cached;
	if (!cached)
	{
		const auto bytes = buildSyntheticSf2();
		auto sf = std::make_shared<Sf2File>();
		REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
		cached = sf;
	}
	return cached;
}

StereoBuffer renderText(const std::shared_ptr<const Sf2File>& sf, const std::string& tracks, double tail = 0.4)
{
	const std::string text = "#tempo 120\n#limiter off\n#dither off\n#tail " + std::to_string(tail) + "\n" + tracks;
	auto parsed = ModernSongScript::parse(text, sf);
	REQUIRE(parsed.ok());
	return parsed.song.render().mix;
}

/// @brief 1 トラックのサンプラーを mods の入り切りで鳴らす。V15 は発音のベロシティが 127 になる
StereoBuffer renderProgram(int program, bool mods, const std::string& mml, double tail = 0.4)
{
	const std::string track = "#track t chip=sampler voice=" + std::to_string(program)
		+ (mods ? " mods=on" : "") + " group=g\n" + mml + "\n";
	return renderText(modSoundFont(), track, tail);
}

double levelDb(const StereoBuffer& b, double fromSec, double toSec)
{
	const auto mono = monoOf(b);
	const double rate = static_cast<double>(b.sampleRate);
	return rmsDbOf(mono, static_cast<std::size_t>(fromSec * rate), static_cast<std::size_t>((toSec - fromSec) * rate));
}

/// @brief 正弦波に近い信号の 1 周期ごとの周波数 (上向きのゼロ交差の間隔から求める) の、区間のぶんだけ
std::vector<double> cycleFrequencies(const std::vector<float>& x, std::size_t from, std::size_t to, double rate)
{
	std::vector<double> crossings;
	for (std::size_t i = std::max<std::size_t>(from, 1); i < std::min(to, x.size()); ++i)
	{
		if (x[i - 1] < 0.0f && x[i] >= 0.0f)
		{
			const double frac = static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]);
			crossings.push_back(static_cast<double>(i - 1) + frac);
		}
	}
	std::vector<double> out;
	for (std::size_t i = 1; i < crossings.size(); ++i)
	{
		out.push_back(rate / (crossings[i] - crossings[i - 1]));
	}
	return out;
}

struct PitchRange
{
	double meanHz = 0.0;
	double spreadCents = 0.0; ///< 最大と最小の差
};

PitchRange pitchRange(const StereoBuffer& b, double fromSec, double toSec)
{
	const auto mono = monoOf(b);
	const double rate = static_cast<double>(b.sampleRate);
	const auto freqs = cycleFrequencies(mono, static_cast<std::size_t>(fromSec * rate), static_cast<std::size_t>(toSec * rate), rate);
	REQUIRE(freqs.size() > 20);
	PitchRange r;
	double lo = freqs[0];
	double hi = freqs[0];
	for (const double f : freqs)
	{
		r.meanHz += f;
		lo = std::min(lo, f);
		hi = std::max(hi, f);
	}
	r.meanHz /= static_cast<double>(freqs.size());
	r.spreadCents = 1200.0 * std::log2(hi / lo);
	return r;
}

double centsOver(double hz, double baseHz)
{
	return 1200.0 * std::log2(hz / baseHz);
}

bool identical(const StereoBuffer& a, const StereoBuffer& b)
{
	return sameBits(a.samples, b.samples);
}

} // namespace

TEST_CASE("Modulators on with nothing to modulate sound exactly like modulators off", "[mml][modern][sf2mods]")
{
	// V15 はベロシティ 127。既定のベロシティ→減衰は 0 cB になり、ベンドは中央、モジュレーションホイールは 0
	for (const int program : {ModSf2Program::PLAIN, ModSf2Program::NO_VELOCITY, ModSf2Program::LINK_SOURCE})
	{
		INFO("program " << program);
		const auto off = renderProgram(program, false, "V15 O4 L4 A C+ E R");
		const auto on = renderProgram(program, true, "V15 O4 L4 A C+ E R");
		REQUIRE(peakOfStereo(off) > 0.05);
		CHECK(identical(off, on));
	}
	// 既存の SF2 のピアノとドラムでも同じ
	const std::string piano = "#track p chip=sampler voice=0 group=g\nV15 O4 L4 'CEG' R 'FAC' R\n";
	const std::string pianoOn = "#track p chip=sampler voice=0 mods=on group=g\nV15 O4 L4 'CEG' R 'FAC' R\n";
	const std::string kit = "#track d chip=sampler drum=kit group=g\nV15 O2 L8 C F+ D F+ C C D F+\n";
	const std::string kitOn = "#track d chip=sampler drum=kit mods=on group=g\nV15 O2 L8 C F+ D F+ C C D F+\n";
	CHECK(identical(renderText(plainSoundFont(), piano), renderText(plainSoundFont(), pianoOn)));
	CHECK(identical(renderText(plainSoundFont(), kit), renderText(plainSoundFont(), kitOn)));
}

TEST_CASE("The default velocity to attenuation modulator follows the SF2 concave curve", "[mml][modern][sf2mods]")
{
	for (const int v : {15, 12, 8, 4})
	{
		const int velocity = (v * 127 + 7) / 15;
		const double concave = -(40.0 / 96.0) * std::log10((127.0 - static_cast<double>(127 - velocity)) / 127.0);
		const double expectedDb = -960.0 * concave / 10.0;
		const auto off = renderProgram(ModSf2Program::PLAIN, false, "V" + std::to_string(v) + " O4 L1 A");
		const auto on = renderProgram(ModSf2Program::PLAIN, true, "V" + std::to_string(v) + " O4 L1 A");
		const double measured = levelDb(on, 0.3, 1.5) - levelDb(off, 0.3, 1.5);
		INFO("V" << v << " velocity " << velocity << " expected " << expectedDb << " dB measured " << measured);
		CHECK_THAT(measured, Catch::Matchers::WithinAbs(expectedDb, 0.15));
	}
}

TEST_CASE("The pitch wheel bends by the sensitivity and does nothing with modulators off", "[mml][modern][sf2mods]")
{
	const auto freqOf = [](bool mods, const std::string& params)
	{
		return pitchRange(renderProgram(ModSf2Program::PLAIN, mods, "V15 O4 L1 " + params + " A"), 0.3, 1.8).meanHz;
	};
	const double base = freqOf(true, "");
	// 12700 セント × 中央からのずれ × 感度 / 128
	const double full = 12700.0 * (2.0 * 16383.0 / 16384.0 - 1.0);
	CHECK_THAT(centsOver(freqOf(true, "Xbend=8191"), base), Catch::Matchers::WithinAbs(full * 2.0 / 128.0, 0.6));
	CHECK_THAT(centsOver(freqOf(true, "Xbend=-8192"), base), Catch::Matchers::WithinAbs(-12700.0 * 2.0 / 128.0, 0.6));
	CHECK_THAT(centsOver(freqOf(true, "Xbendrange=12 Xbend=8191"), base), Catch::Matchers::WithinAbs(full * 12.0 / 128.0, 0.8));
	CHECK_THAT(centsOver(freqOf(true, "Xbendrange=0 Xbend=8191"), base), Catch::Matchers::WithinAbs(0.0, 0.2));
	CHECK_THAT(centsOver(freqOf(false, "Xbend=8191"), freqOf(false, "")), Catch::Matchers::WithinAbs(0.0, 0.2));
	CHECK_THAT(base, Catch::Matchers::WithinAbs(440.0, 0.4));

	// 同じ値を FFT の山でも測る
	const auto fftHz = [](const std::string& params)
	{
		const auto b = renderProgram(ModSf2Program::PLAIN, true, "V15 O4 L1 " + params + " A");
		return peakHzOf(spectrumOf(monoOf(b), 22050, 32768, 44100.0), 100.0);
	};
	CHECK_THAT(fftHz(""), Catch::Matchers::WithinAbs(440.0, 0.5));
	CHECK_THAT(centsOver(fftHz("Xbend=8191"), fftHz("")), Catch::Matchers::WithinAbs(full * 2.0 / 128.0, 1.0));
	CHECK_THAT(fftHz("Xbend=8191"), Catch::Matchers::WithinAbs(440.0 * std::exp2(198.4 / 1200.0), 0.8));
}

TEST_CASE("A bend ramp moves the pitch smoothly and ends at the target", "[mml][modern][sf2mods]")
{
	const auto out = renderProgram(ModSf2Program::PLAIN, true, "V15 O4 L1 Xbend=0>8191/2 A");
	const double base = pitchRange(renderProgram(ModSf2Program::PLAIN, true, "V15 O4 L1 A"), 0.3, 1.8).meanHz;
	const double early = centsOver(pitchRange(out, 0.1, 0.3).meanHz, base);
	const double middle = centsOver(pitchRange(out, 0.85, 1.15).meanHz, base);
	const double late = centsOver(pitchRange(out, 1.75, 1.95).meanHz, base);
	CHECK(early < middle);
	CHECK(middle < late);
	CHECK(late > 150.0);
	CHECK(late < 200.0);
}

TEST_CASE("The modulation wheel adds vibrato through the default modulator", "[mml][modern][sf2mods]")
{
	const auto spread = [](bool mods, const std::string& params)
	{
		return pitchRange(renderProgram(ModSf2Program::PLAIN, mods, "V15 O4 L1 " + params + " A"), 0.2, 1.8).spreadCents;
	};
	// 深さ 50 セント × 127 / 128 の三角波の LFO (8.176 Hz)。上下で約 99 セント
	CHECK_THAT(spread(true, "Xcc1=127"), Catch::Matchers::WithinAbs(99.2, 6.0));
	CHECK_THAT(spread(true, "Xcc1=64"), Catch::Matchers::WithinAbs(50.0, 4.0));
	CHECK(spread(true, "Xcc1=0") < 1.0);
	CHECK(spread(false, "Xcc1=127") < 1.0);
}

TEST_CASE("The vibrato LFO generator and its delay work only with modulators on", "[mml][modern][sf2mods]")
{
	const auto plain = renderProgram(ModSf2Program::VIBRATO, false, "V15 O4 L1 A");
	CHECK(pitchRange(plain, 0.2, 1.8).spreadCents < 1.0);

	const auto vibrato = renderProgram(ModSf2Program::VIBRATO, true, "V15 O4 L1 A");
	CHECK_THAT(pitchRange(vibrato, 0.2, 1.8).spreadCents, Catch::Matchers::WithinAbs(200.0, 15.0));

	// 待ちは 0.5 秒 (-1200 タイムセント)。その前は音程が動かない
	const auto delayed = renderProgram(ModSf2Program::VIBRATO_DELAY, true, "V15 O4 L1 A");
	CHECK(pitchRange(delayed, 0.1, 0.45).spreadCents < 1.0);
	CHECK_THAT(pitchRange(delayed, 0.7, 1.9).spreadCents, Catch::Matchers::WithinAbs(200.0, 15.0));
}

TEST_CASE("Constant sources, preset modulators and overridden defaults change the level as the SF2 says", "[mml][modern][sf2mods]")
{
	const auto levelChange = [](int program)
	{
		const auto off = renderProgram(program, false, "V15 O4 L1 A");
		const auto on = renderProgram(program, true, "V15 O4 L1 A");
		return levelDb(on, 0.3, 1.5) - levelDb(off, 0.3, 1.5);
	};
	CHECK_THAT(levelChange(ModSf2Program::CONSTANT), Catch::Matchers::WithinAbs(-24.0, 0.1));
	// プリセットのモジュレーターは、同じ識別のインストゥルメントのモジュレーターに量を足す (240 + 120 cB)
	CHECK_THAT(levelChange(ModSf2Program::PRESET_ADD), Catch::Matchers::WithinAbs(-36.0, 0.1));
	CHECK_THAT(levelChange(ModSf2Program::PLAIN), Catch::Matchers::WithinAbs(0.0, 0.01));

	// 既定のベロシティ→減衰を量 0 で置き換えると、V8 でも小さくならない
	const auto off = renderProgram(ModSf2Program::NO_VELOCITY, false, "V8 O4 L1 A");
	const auto on = renderProgram(ModSf2Program::NO_VELOCITY, true, "V8 O4 L1 A");
	CHECK(identical(off, on));
}

TEST_CASE("A CC source can move the filter cutoff and a switch source turns a level on", "[mml][modern][sf2mods]")
{
	const auto centroidOf = [](const StereoBuffer& b)
	{
		return centroidHzOf(spectrumOf(monoOf(b), 22050, 16384, static_cast<double>(b.sampleRate)));
	};
	const auto closed = renderProgram(ModSf2Program::BRIGHT, true, "V15 O4 L1 Xcc74=0 A");
	const auto open = renderProgram(ModSf2Program::BRIGHT, true, "V15 O4 L1 Xcc74=127 A");
	const auto off = renderProgram(ModSf2Program::BRIGHT, false, "V15 O4 L1 Xcc74=127 A");
	const auto offClosed = renderProgram(ModSf2Program::BRIGHT, false, "V15 O4 L1 A");
	CHECK(centroidOf(open) > centroidOf(closed) * 3.0);
	CHECK(identical(closed, offClosed));
	CHECK(identical(off, offClosed));

	const auto switched = [](const std::string& params)
	{
		return levelDb(renderProgram(ModSf2Program::SWITCH, true, "V15 O4 L1 " + params + " A"), 0.3, 1.5);
	};
	const double base = switched("");
	CHECK_THAT(switched("Xcc64=63") - base, Catch::Matchers::WithinAbs(0.0, 0.01));
	CHECK_THAT(switched("Xcc64=64") - base, Catch::Matchers::WithinAbs(-20.0, 0.1));
	CHECK_THAT(switched("Xcc64=127") - base, Catch::Matchers::WithinAbs(-20.0, 0.1));
}

TEST_CASE("The absolute transform and a bipolar source attenuate in both directions", "[mml][modern][sf2mods]")
{
	const auto level = [](const std::string& params)
	{
		return levelDb(renderProgram(ModSf2Program::ABSOLUTE_BEND, true, "V15 O4 L1 " + params + " A"), 0.3, 1.5);
	};
	const double centre = level("");
	CHECK_THAT(level("Xbend=8191") - centre, Catch::Matchers::WithinAbs(-10.0, 0.1));
	CHECK_THAT(level("Xbend=-8192") - centre, Catch::Matchers::WithinAbs(-10.0, 0.1));
	CHECK_THAT(level("Xbend=4096") - centre, Catch::Matchers::WithinAbs(-5.0, 0.1));
}

TEST_CASE("The velocity source can pan a voice", "[mml][modern][sf2mods]")
{
	const auto balanceDb = [](bool mods, const std::string& volume)
	{
		const auto b = renderProgram(ModSf2Program::VELOCITY_PAN, mods, volume + " O4 L1 A");
		const std::size_t from = static_cast<std::size_t>(0.3 * 44100.0);
		return toDb(rmsOf(channelOf(b, 1), from, 44100)) - toDb(rmsOf(channelOf(b, 0), from, 44100));
	};
	CHECK_THAT(balanceDb(false, "V15"), Catch::Matchers::WithinAbs(0.0, 0.1));
	CHECK(balanceDb(true, "V15") > 30.0);
	// ベロシティ 17 は 500 × 17 / 128 = 66 (0.1%) 右へ。左は 1 - 0.133 倍
	CHECK_THAT(balanceDb(true, "V2"), Catch::Matchers::WithinAbs(-20.0 * std::log10(1.0 - 66.4 / 500.0), 0.3));
}

TEST_CASE("Modulator output is deterministic and streaming matches the batch render", "[mml][modern][sf2mods]")
{
	const std::string text =
		"#tempo 120\n#limiter off\n#tail 0.5\n"
		"#track a chip=sampler voice=0 mods=on group=g\nV13 O4 L2 Xbend=0>8191/2 A Xcc1=0>127/2 C Xcc1=0 E L4 Xcc74=100 G R\n"
		"#track b chip=sampler voice=1 mods=on group=g\nV9 O4 L1 Xcc1=60 C+ Xcc64=127 E\n"
		"#track c chip=sampler voice=6 mods=on group=h\nV15 O3 L4 C E G Xcc74=0>127/2 B > C L1 Xcc74=20 E\n"
		"#track d chip=sampler voice=7 mods=on group=h\nV10 O4 L8 A A A A V3 A A A A\n";
	auto parsed = ModernSongScript::parse(text, modSoundFont());
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	const auto second = parsed.song.render();
	CHECK(identical(first.mix, second.mix));
	CHECK(peakOfStereo(first.mix) > 0.05);
	for (const auto& plan : {fixedChunk(97), fixedChunk(511), fixedChunk(4096), fixedChunk(WHOLE_SONG), randomChunks(7, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
}

TEST_CASE("mods= is read from the track line and the MML parameters exist", "[mml][modern][sf2mods][grammar]")
{
	const auto on = SongText::parse("#track a chip=sampler voice=0 mods=on\nC\n");
	REQUIRE(on.errors.empty());
	CHECK(on.tracks[0].mods);
	const auto off = SongText::parse("#track a chip=sampler voice=0 mods=off\nC\n");
	REQUIRE(off.errors.empty());
	CHECK_FALSE(off.tracks[0].mods);
	CHECK_FALSE(SongText::parse("#track a chip=sampler voice=0\nC\n").tracks[0].mods);
	CHECK_FALSE(SongText::parse("#track a chip=sampler mods=maybe\nC\n").errors.empty());
	CHECK_FALSE(SongText::parse("#track a chip=synth mods=on\nC\n").errors.empty());
	CHECK_FALSE(SongText::parse("#track a chip=sampler rhythm mods=on\nB\n").errors.empty());

	CHECK(findModernParam("cc0")->id == modern_param::CC_BASE);
	CHECK(findModernParam("cc74")->id == modern_param::CC_BASE + 74);
	CHECK(findModernParam("cc127")->id == modern_param::CC_BASE + 127);
	CHECK(findModernParam("cc128") == nullptr);
	CHECK(findModernParam(modern_param::CC_BASE + 7)->defaultValue == 100);
	CHECK(findModernParam("mods")->id == modern_param::MODS);
	CHECK(findModernParam("bend")->minValue == -8192);
	CHECK(findModernParam("bendrange")->defaultValue == 2);
}

TEST_CASE("TrackSpec::samplerMods is the same as writing Xmods=on", "[mml][modern][sf2mods]")
{
	const auto build = [](bool flag, const std::string& mml)
	{
		ModernSong song;
		song.setSoundFont(modSoundFont());
		ModernSong::TrackSpec t;
		t.name = "t";
		t.chip = ModernSong::ChipKind::Sampler;
		t.voice = ModSf2Program::PLAIN;
		t.mml = mml;
		t.samplerMods = flag;
		song.addTrack(t);
		return song.render().mix;
	};
	CHECK(identical(build(true, "V8 O4 L2 A"), build(false, "Xmods=on V8 O4 L2 A")));
	CHECK_FALSE(identical(build(true, "V8 O4 L2 A"), build(false, "V8 O4 L2 A")));
}

TEST_CASE("The SF2 file keeps imod and pmod on each zone with the defaults first", "[mml][modern][sf2mods]")
{
	const auto& sf = *modSoundFont();
	const auto zonesOf = [&](int program)
	{
		const int index = sf.findPreset(0, program);
		REQUIRE(index >= 0);
		return sf.buildInstrument(index, 44100);
	};
	const auto plain = zonesOf(ModSf2Program::PLAIN);
	REQUIRE(plain.zoneCount() == 1);
	CHECK(plain.zones()[0].modulators.size() == 3);
	const auto constant = zonesOf(ModSf2Program::CONSTANT);
	REQUIRE(constant.zoneCount() == 1);
	CHECK(constant.zones()[0].modulators.size() == 4);
	const auto add = zonesOf(ModSf2Program::PRESET_ADD);
	REQUIRE(add.zones()[0].modulators.size() == 4);
	CHECK(add.zones()[0].modulators.back().amount == 360);
	const auto none = zonesOf(ModSf2Program::NO_VELOCITY);
	REQUIRE(none.zones()[0].modulators.size() == 3);
	CHECK(none.zones()[0].modulators[0].amount == 0);
	const auto vib = zonesOf(ModSf2Program::VIBRATO_DELAY);
	CHECK(vib.zones()[0].vibLfoToPitchCents == 100);
	CHECK(vib.zones()[0].vibLfoDelayTc == -1200);
	CHECK(vib.zones()[0].modLfoDelayTc == -12000);
	const auto bright = zonesOf(ModSf2Program::BRIGHT);
	CHECK(bright.zones()[0].filterFcCents == 6000);
}

TEST_CASE("The example song for sampler modulators lints clean and renders deterministically", "[mml][modern][sf2mods][examples]")
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/sampler_mods.mml", std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string text = buffer.str();
	REQUIRE_FALSE(text.empty());
	const SongValidation lint = MmlValidator::validateSong(text);
	for (const auto& d : lint.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text, modSoundFont());
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	const auto second = parsed.song.render();
	CHECK(hashPcm16(first.toPcm16(true)) == hashPcm16(second.toPcm16(true)));
	CHECK(peakOfStereo(first.mix) > 0.05);
	CHECK(peakOfStereo(first.mix) <= 0.9999);
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(9, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
}

TEST_CASE("Report SF2 modulator numbers", "[.report][sf2mods]")
{
	const auto centsOf = [](bool mods, const std::string& params)
	{
		const auto b = renderProgram(ModSf2Program::PLAIN, mods, "V15 O4 L1 " + params + " A");
		return peakHzOf(spectrumOf(monoOf(b), 22050, 32768, 44100.0), 100.0);
	};
	const double base = centsOf(true, "");
	std::cout << "sf2 fft base Hz " << base << std::endl;
	for (const char* p : {"Xbend=8191", "Xbend=-8192", "Xbendrange=12 Xbend=8191", "Xbend=4096"})
	{
		std::cout << "sf2 fft bend " << p << " cents " << centsOver(centsOf(true, p), base) << std::endl;
	}
	for (const int v : {15, 12, 8, 4})
	{
		const auto off = renderProgram(ModSf2Program::PLAIN, false, "V" + std::to_string(v) + " O4 L1 A");
		const auto on = renderProgram(ModSf2Program::PLAIN, true, "V" + std::to_string(v) + " O4 L1 A");
		std::cout << "sf2 velocity V" << v << " on-off dB " << levelDb(on, 0.3, 1.5) - levelDb(off, 0.3, 1.5) << std::endl;
	}
	for (const char* p : {"Xcc1=127", "Xcc1=64", "Xcc1=0"})
	{
		std::cout << "sf2 modwheel " << p << " pitch spread cents "
			<< pitchRange(renderProgram(ModSf2Program::PLAIN, true, std::string("V15 O4 L1 ") + p + " A"), 0.2, 1.8).spreadCents << std::endl;
	}
	std::cout << "sf2 vibrato gen 100 cents spread " << pitchRange(renderProgram(ModSf2Program::VIBRATO, true, "V15 O4 L1 A"), 0.2, 1.8).spreadCents
		<< " mods off " << pitchRange(renderProgram(ModSf2Program::VIBRATO, false, "V15 O4 L1 A"), 0.2, 1.8).spreadCents << std::endl;
	const auto delayed = renderProgram(ModSf2Program::VIBRATO_DELAY, true, "V15 O4 L1 A");
	std::cout << "sf2 vibrato delayed spread before 0.5 s " << pitchRange(delayed, 0.1, 0.45).spreadCents
		<< " after " << pitchRange(delayed, 0.7, 1.9).spreadCents << std::endl;
	for (const int program : {ModSf2Program::CONSTANT, ModSf2Program::PRESET_ADD})
	{
		const auto off = renderProgram(program, false, "V15 O4 L1 A");
		const auto on = renderProgram(program, true, "V15 O4 L1 A");
		std::cout << "sf2 program " << program << " on-off dB " << levelDb(on, 0.3, 1.5) - levelDb(off, 0.3, 1.5) << std::endl;
	}
}
