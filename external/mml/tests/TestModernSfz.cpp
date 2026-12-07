/// @file TestModernSfz.cpp
/// @brief SFZ の検査 (opcode、ラウンドロビン、group と off_by、24bit の WAV、#define と #include) と、
///        曲のテキストの #sfz と sfz=、SongLint の報告、サンプラーの新機能を使う曲の一括とストリームの一致

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "SamplerRigTools.hpp"
#include "StreamTestUtil.hpp"
#include "SyntheticSf2.hpp"
#include "SyntheticSf2Rich.hpp"

#include <mitiru_mml/MmlValidator.hpp>
#include <mitiru_mml/ModernSongScript.hpp>
#include <mitiru_mml/ModernSongStream.hpp>
#include <mitiru_mml/SfzFile.hpp>
#include <mitiru_mml/WavReader.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

constexpr std::size_t SECOND = 44100;

std::vector<float> sawWave(std::size_t frames, int period, float amplitude)
{
	std::vector<float> out(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		out[i] = amplitude * (2.0f * static_cast<float>(i % static_cast<std::size_t>(period)) / static_cast<float>(period) - 1.0f);
	}
	return out;
}

/// @brief 1 秒の正弦波 (周期 100 サンプル) を、振幅ごとに a.wav、b.wav、c.wav として書く
void writeLevels(const TempDir& dir, const std::vector<float>& amplitudes)
{
	const char* names[] = {"a.wav", "b.wav", "c.wav", "d.wav"};
	for (std::size_t i = 0; i < amplitudes.size(); ++i)
	{
		dir.write(std::string("smp/") + names[i], makeWav(sineWave(SECOND, 100, amplitudes[i]), 16));
	}
}

struct Loaded
{
	SfzFile sfz;
	std::shared_ptr<const MultiSampleInstrument> instrument;
};

std::unique_ptr<Loaded> loadSfz(const TempDir& dir, const std::string& text)
{
	dir.write("t.sfz", text);
	auto loaded = std::make_unique<Loaded>();
	REQUIRE(loaded->sfz.loadFile(dir.path("t.sfz")));
	loaded->instrument = std::make_shared<const MultiSampleInstrument>(loaded->sfz.buildInstrument(44100));
	return loaded;
}

SamplerRig sfzRig(const Loaded& loaded)
{
	SamplerRig rig;
	rig.device.setInstrument(0, loaded.instrument);
	return rig;
}

double peakOfBuffer(const std::vector<float>& x)
{
	double peak = 0.0;
	for (const float v : x)
	{
		peak = std::max(peak, static_cast<double>(std::fabs(v)));
	}
	return peak;
}

bool contains(const std::vector<std::string>& list, const std::string& part)
{
	return std::any_of(list.begin(), list.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}

} // namespace

TEST_CASE("SFZ round robin plays the regions in order, one cycle per seq_length", "[sfz][sampler]")
{
	const TempDir dir("rr");
	writeLevels(dir, {0.1f, 0.2f, 0.3f});
	const auto loaded = loadSfz(dir,
		"<control> default_path=smp/\n"
		"<group> lokey=60 hikey=60 pitch_keycenter=60 seq_length=3\n"
		"<region> sample=a.wav seq_position=1\n"
		"<region> sample=b.wav seq_position=2\n"
		"<region> sample=c.wav seq_position=3\n");
	SamplerRig rig = sfzRig(*loaded);
	std::vector<int> played;
	double reference = 0.0;
	for (int n = 0; n < 7; ++n)
	{
		const double t = 0.3 * n;
		rig.runUntil(t);
		rig.noteOn(60, 100);
		rig.runUntil(t + 0.2);
		rig.noteOff();
		const double peak = peakOf(rig.mono, frameOf(t + 0.03), frameOf(0.1));
		if (n == 0)
		{
			reference = peak;
		}
		played.push_back(static_cast<int>(std::lround(peak / reference)));
	}
	std::cout << "round robin order (1 = a, 2 = b, 3 = c):";
	for (const int p : played) std::cout << ' ' << p;
	std::cout << std::endl;
	CHECK(played == std::vector<int>{1, 2, 3, 1, 2, 3, 1});
}

TEST_CASE("SFZ lovel and hivel pick the region, and key ranges keep other keys silent", "[sfz][sampler]")
{
	const TempDir dir("vel");
	writeLevels(dir, {0.1f, 0.3f});
	const auto loaded = loadSfz(dir,
		"<control> default_path=smp/\n"
		"<region> sample=a.wav lokey=60 hikey=62 pitch_keycenter=60 lovel=0 hivel=63\n"
		"<region> sample=b.wav lokey=60 hikey=62 pitch_keycenter=60 lovel=64 hivel=127\n");
	SamplerRig soft = sfzRig(*loaded);
	soft.noteOn(61, 30);
	soft.runUntil(0.3);
	SamplerRig hard = sfzRig(*loaded);
	hard.noteOn(61, 100);
	hard.runUntil(0.3);
	CHECK(peakOf(hard.mono, 2000, 4000) / peakOf(soft.mono, 2000, 4000) == Catch::Approx(3.0).margin(0.05));
	SamplerRig outside = sfzRig(*loaded);
	outside.noteOn(70, 100);
	outside.runUntil(0.3);
	CHECK(peakOf(outside.mono, 0, outside.mono.size()) == 0.0);
}

TEST_CASE("SFZ group and off_by close an open hat with a closed hat", "[sfz][sampler]")
{
	const TempDir dir("group");
	dir.write("smp/open.wav", makeWav(sineWave(SECOND, 100, 0.3f), 16));
	dir.write("smp/closed.wav", makeWav(sineWave(441, 100, 0.3f), 16));
	const auto withGroups = loadSfz(dir,
		"<control> default_path=smp/\n"
		"<region> sample=open.wav key=46 group=1 off_by=2\n"
		"<region> sample=closed.wav key=42 group=2\n");
	const auto withoutGroups = loadSfz(dir,
		"<control> default_path=smp/\n"
		"<region> sample=open.wav key=46\n"
		"<region> sample=closed.wav key=42\n");
	const auto tail = [](const Loaded& loaded)
	{
		SamplerRig rig = sfzRig(loaded);
		rig.noteOn(46, 100);
		rig.runUntil(0.2);
		rig.noteOn(42, 100);
		rig.runUntil(0.5);
		return rmsOf(rig.mono, frameOf(0.3), 2000);
	};
	const double closed = tail(*withGroups);
	const double ringing = tail(*withoutGroups);
	std::cout << "off_by: open hat tail rms " << closed << " with groups, " << ringing << " without" << std::endl;
	CHECK(closed < 1.0e-5);
	CHECK(ringing > 0.05);
}

TEST_CASE("SFZ one_shot ignores note off, and ampeg_release sets the tail", "[sfz][sampler]")
{
	const TempDir dir("shot");
	dir.write("smp/a.wav", makeWav(sineWave(SECOND, 100, 0.3f), 16));
	const auto oneShot = loadSfz(dir, "<control> default_path=smp/\n<region> sample=a.wav key=60 loop_mode=one_shot\n");
	const auto normal = loadSfz(dir, "<control> default_path=smp/\n<region> sample=a.wav key=60 loop_mode=loop_continuous loop_start=0 loop_end=44099\n");
	const auto longTail = loadSfz(dir,
		"<control> default_path=smp/\n<region> sample=a.wav key=60 loop_mode=loop_continuous loop_start=0 loop_end=44099 ampeg_release=0.3\n");

	SamplerRig shot = sfzRig(*oneShot);
	shot.noteOn(60, 100);
	shot.runUntil(0.1);
	shot.noteOff();
	shot.runUntil(0.5);
	CHECK(rmsOf(shot.mono, frameOf(0.3), 2000) > 0.05);
	shot.runUntil(1.2);
	CHECK(rmsOf(shot.mono, frameOf(1.1), 2000) < 1.0e-6);   // 最後まで鳴ったら止まる

	const auto tailRms = [](const Loaded& loaded)
	{
		SamplerRig rig = sfzRig(loaded);
		rig.noteOn(60, 100);
		rig.runUntil(0.2);
		rig.noteOff();
		rig.runUntil(0.5);
		return rmsOf(rig.mono, frameOf(0.3), 4000);
	};
	const double shortTail = tailRms(*normal);
	const double longer = tailRms(*longTail);
	std::cout << "ampeg_release: tail rms " << shortTail << " (default 0.05 s) and " << longer << " (0.3 s)" << std::endl;
	CHECK(shortTail < 1.0e-4);
	CHECK(longer > 1.0e-4);
}

TEST_CASE("SFZ cutoff and resonance filter the region", "[sfz][sampler]")
{
	const TempDir dir("filter");
	dir.write("smp/saw.wav", makeWav(sawWave(SECOND, 100, 0.4f), 16));
	const auto open = loadSfz(dir, "<control> default_path=smp/\n<region> sample=saw.wav key=69 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=44099\n");
	const auto dark = loadSfz(dir, "<control> default_path=smp/\n<region> sample=saw.wav key=69 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=44099 cutoff=800 resonance=3\n");
	const auto share = [](const Loaded& loaded)
	{
		SamplerRig rig = sfzRig(loaded);
		rig.noteOn(69, 100);
		rig.runUntil(0.6);
		return toDb(harmonicShare(rig.mono, 22000, 4400, 100, 5));
	};
	const double openDb = share(*open);
	const double darkDb = share(*dark);
	std::cout << "sfz cutoff=800: share of 2.2 kHz and above " << darkDb << " dB, open " << openDb << " dB" << std::endl;
	CHECK(darkDb < openDb - 10.0);
}

TEST_CASE("SFZ lists the opcodes it ignores", "[sfz][sampler]")
{
	const TempDir dir("warn");
	writeLevels(dir, {0.1f});
	dir.write("t.sfz",
		"<control> default_path=smp/\n"
		"<global> amp_veltrack=50\n"
		"<curve> curve_index=7\n"
		"<region> sample=a.wav key=60 lfo01_freq=5 lfo01_pitch=100 amp_veltrack=20\n"
		"<region> sample=a.wav key=61 trigger=release\n"
		"<region> sample=a.wav key=62 cutoff=500 fil_type=hpf_2p\n"
		"<region> sample=missing.wav key=63\n");
	SfzFile sfz;
	REQUIRE(sfz.loadFile(dir.path("t.sfz")));
	CHECK(sfz.zoneCount() == 2);   // 鳴る region は 60 と 62 だけ。release と読めないサンプルは外す
	CHECK(contains(sfz.warnings(), "opcode 'lfo01_freq'"));
	CHECK(contains(sfz.warnings(), "opcode 'lfo01_pitch'"));
	CHECK(contains(sfz.warnings(), "opcode 'amp_veltrack'"));
	CHECK(contains(sfz.warnings(), "<curve>"));
	CHECK(contains(sfz.warnings(), "trigger=release"));
	CHECK(contains(sfz.warnings(), "fil_type=hpf_2p"));
	CHECK(contains(sfz.warnings(), "missing.wav"));
	CHECK_FALSE(contains(sfz.warnings(), "opcode 'sample'"));
	CHECK_FALSE(contains(sfz.warnings(), "opcode 'cutoff'"));
}

TEST_CASE("SFZ reads #define and #include, and 24 bit and float WAV files", "[sfz][sampler]")
{
	const TempDir dir("pre");
	writeLevels(dir, {0.2f});
	dir.write("inc/regions.sfz", "<region> sample=a.wav key=$KEY\n");
	dir.write("main.sfz", "#define $KEY 62\n<control> default_path=smp/\n#include \"inc/regions.sfz\"\n");
	SfzFile sfz;
	REQUIRE(sfz.loadFile(dir.path("main.sfz")));
	REQUIRE(sfz.zoneCount() == 1);
	const MultiSampleInstrument inst = sfz.buildInstrument(44100);
	CHECK(inst.zones()[0].keyLo == 62);
	CHECK(inst.zones()[0].keyHi == 62);

	// 24bit の WAV は、丸めずに float で読む
	std::vector<float> deep;
	for (int i = 0; i < 400; ++i)
	{
		deep.push_back(static_cast<float>(static_cast<std::int32_t>(std::lround(idealSine(i, 100, 1.0 / 1024.0) * 8388608.0))) / 8388608.0f);
	}
	const auto wav24 = makeWav(deep, 24);
	const auto read24 = WavReader::floatFromMemory(wav24.data(), wav24.size());
	REQUIRE(read24.ok);
	CHECK(read24.bits == 24);
	REQUIRE(read24.samples.size() == deep.size());
	CHECK(std::memcmp(read24.samples.data(), deep.data(), deep.size() * sizeof(float)) == 0);
	// 16bit の WAV は、従来の読み方 (int16 / 32768) と同じ値になる
	const auto wav16 = makeWav(sineWave(400, 100, 0.5f), 16);
	const auto old16 = WavReader::fromMemory(wav16.data(), wav16.size());
	const auto new16 = WavReader::floatFromMemory(wav16.data(), wav16.size());
	REQUIRE(old16.ok);
	REQUIRE(new16.ok);
	for (std::size_t i = 0; i < old16.pcm.size(); ++i)
	{
		REQUIRE(new16.samples[i] == static_cast<float>(old16.pcm[i]) / 32768.0f);
	}
}

TEST_CASE("A song can use SFZ instruments declared with #sfz", "[sfz][song]")
{
	const TempDir dir("song");
	writeLevels(dir, {0.1f, 0.2f, 0.3f});
	dir.write("rr.sfz",
		"<control> default_path=smp/\n"
		"<group> lokey=60 hikey=60 pitch_keycenter=60 seq_length=3\n"
		"<region> sample=a.wav seq_position=1\n"
		"<region> sample=b.wav seq_position=2\n"
		"<region> sample=c.wav seq_position=3\n");
	const std::string text =
		"#tempo 120\n#limiter off\n#dither off\n#tail 0.3\n"
		"#sfz name=rr path=" + dir.path("rr.sfz") + "\n"
		"#track a chip=sampler sfz=rr group=g\n"
		"O4 L4 Q4 C C C C\n";
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	CHECK(parsed.warnings.empty());
	CHECK(parsed.sfzNames == std::vector<std::string>{"rr"});
	const auto result = parsed.song.render();
	std::vector<double> peaks;
	for (int n = 0; n < 4; ++n)
	{
		double peak = 0.0;
		for (std::size_t i = frameOf(0.5 * n + 0.03); i < frameOf(0.5 * n + 0.15) && i * 2 < result.mix.samples.size(); ++i)
		{
			peak = std::max(peak, static_cast<double>(std::fabs(result.mix.samples[i * 2])));
		}
		peaks.push_back(peak);
	}
	REQUIRE(peaks[0] > 0.0);
	CHECK(peaks[1] / peaks[0] == Catch::Approx(2.0).margin(0.05));
	CHECK(peaks[2] / peaks[0] == Catch::Approx(3.0).margin(0.05));
	CHECK(peaks[3] / peaks[0] == Catch::Approx(1.0).margin(0.05));
}

TEST_CASE("#sfz and sfz= report mistakes with the line and column", "[sfz][song][lint]")
{
	const auto errorsOf = [](const std::string& text) { return ModernSongScript::parse(text).errors; };
	CHECK(contains(errorsOf("#sfz name=a\n"), "1 行目 1 列: #sfz には path="));
	CHECK(contains(errorsOf("#sfz name=1x path=a.sfz\n"), "1 行目 6 列: #sfz の名前 '1x'"));
	CHECK(contains(errorsOf("#sfz color=red path=a.sfz\n"), "1 行目 6 列: #sfz の項目 'color=red'"));
	CHECK(contains(errorsOf("#sfz path=no/such/file.sfz\n"), "1 行目 11 列: SFZ 'no/such/file.sfz' を読めません"));
	CHECK(contains(errorsOf("#track a chip=sampler sfz=nope\nC\n"), "1 行目 23 列: sfz 'nope' は #sfz で宣言されていません"));
	CHECK(contains(errorsOf("#track a chip=synth sfz=x\nC\n"), "1 行目 21 列: sfz= は chip=sampler"));
	CHECK(contains(errorsOf("#track a chip=sampler sfz=x voice=3\nC\n"), "sfz= と voice= は同時に書けません"));
	CHECK(contains(errorsOf("#track a chip=sampler rhythm sfz=x\nB\n"), "sfz= は rhythm のトラックには付けられません"));

	const TempDir dir("dup");
	writeLevels(dir, {0.1f});
	dir.write("a.sfz", "<control> default_path=smp/\n<region> sample=a.wav key=60\n");
	const std::string a = dir.path("a.sfz");
	CHECK(contains(errorsOf("#sfz name=x path=" + a + "\n#sfz name=x path=" + a + "\n"), "2 行目 6 列: #sfz の名前 'x' は、すでに使われています"));
	CHECK(errorsOf("#sfz path=" + a + "\n#track t chip=sampler sfz=a\nC\n").empty());   // name を省くと、ファイル名の拡張子を除いた部分
}

TEST_CASE("SongLint checks #sfz and sfz= without opening the files", "[sfz][lint]")
{
	const auto diagnostics = [](const std::string& text) { return MmlValidator::validateSong(text); };
	{
		const auto v = diagnostics("#sfz name=a\n#track t chip=sampler sfz=b\nC\n");
		const auto errors = v.texts(DiagnosticSeverity::Error);
		CHECK(contains(errors, "1 行目 1 列: #sfz には path="));
		CHECK(contains(errors, "2 行目 23 列: sfz 'b' は #sfz で宣言されていません"));
	}
	{
		const auto v = diagnostics("#sfz name=a path=x.sfz\n#sfz name=a path=y.sfz\n#track t chip=sampler sfz=a\nC\n");
		CHECK(contains(v.texts(DiagnosticSeverity::Error), "2 行目 6 列: #sfz の名前 'a' は、すでに使われています"));
	}
	{
		const auto v = diagnostics("#sfz name=a path=x.sfz\n#track t chip=sampler\nC\n");
		CHECK(v.texts(DiagnosticSeverity::Error).empty());
		CHECK(contains(v.texts(DiagnosticSeverity::Warning), "1 行目 1 列: #sfz 'a' はどのトラックにも使われていません"));
	}
	{
		const auto v = diagnostics("#track t chip=synth\nXpedal=on C Xvelcut=2400 D\n#track s chip=sampler\nXpedal=on C Xpedal=7 D\n");
		const auto warnings = v.texts(DiagnosticSeverity::Warning);
		CHECK(contains(warnings, "2 行目 1 列: Xpedal は chip=sampler のトラックだけに効きます"));
		CHECK(contains(warnings, "2 行目 13 列: Xvelcut は chip=sampler のトラックだけに効きます"));
		CHECK_FALSE(contains(warnings, "4 行目 1 列"));
	}
	{
		const auto v = diagnostics("#track s chip=sampler\nXvelcut=9000 C Xatk=20000 C\n");
		const auto warnings = v.texts(DiagnosticSeverity::Warning);
		CHECK(contains(warnings, "Xvelcut の値 9000"));
		CHECK(contains(warnings, "Xatk の値 20000"));
	}
}

namespace
{

std::shared_ptr<const Sf2File> syntheticFont()
{
	const auto bytes = buildSyntheticSf2();
	auto sf = std::make_shared<Sf2File>();
	REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
	return sf;
}

} // namespace

TEST_CASE("Sampler songs with SFZ, pedal, envelope, cutoff and velocity cut stream bit for bit", "[sfz][sampler][stream]")
{
	const TempDir dir("stream");
	dir.write("smp/saw.wav", makeWav(sawWave(SECOND, 100, 0.4f), 24));
	dir.write("smp/hit.wav", makeWav(sineWave(SECOND, 80, 0.4f), 16));
	dir.write("kit.sfz",
		"<control> default_path=smp/\n"
		"<group> seq_length=2 lokey=60 hikey=72 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=44099 cutoff=6000\n"
		"<region> sample=saw.wav seq_position=1\n"
		"<region> sample=hit.wav seq_position=2\n"
		"<region> sample=hit.wav lokey=40 hikey=41 group=3\n"
		"<region> sample=saw.wav lokey=42 hikey=43 off_by=3\n");
	const std::string text =
		"#tempo 132\n#tail 1.0\n#loop 2\n"
		"#sfz name=kit path=" + dir.path("kit.sfz") + "\n"
		"#track a chip=sampler sfz=kit group=g\n"
		"Xatk=30 Xdec=300 Xsus=60 Xpedal=on O4 L8 C E G E Xpedal=off C E Xcutoff=900>9000/4 G E R4 O2 C D\n"
		"#track b chip=sampler voice=0 mods=on group=g send=reverb:25\n"
		"Xvelcut=2400 V6 O4 L8 C E G E Xpedal=on V12 C Xpedal=off R4 Xres=40 Xcutoff=2000 G E\n"
		"#reverb type=room\n";
	auto parsed = ModernSongScript::parse(text, syntheticFont());
	REQUIRE(parsed.ok());
	REQUIRE(parsed.warnings.empty());

	const auto batch = parsed.song.render();
	const auto again = parsed.song.render();
	REQUIRE(batch.mix.frames() > SECOND);
	CHECK(sameBits(batch.mix.samples, again.mix.samples));   // 同じ入力から同じ出力
	CHECK(peakOfBuffer(batch.mix.samples) > 0.01);

	for (const std::size_t chunk : {std::size_t{512}, std::size_t{37}, WHOLE_SONG})
	{
		ModernSongStream stream(parsed.song);
		INFO("chunk " << chunk);
		CHECK(sameBits(drain(stream, fixedChunk(chunk)), batch.mix.samples));
	}
	ModernSongStream ragged(parsed.song);
	CHECK(sameBits(drain(ragged, randomChunks(7u, 900)), batch.mix.samples));
}

TEST_CASE("Xbend bends SFZ regions on a mods=on track and does nothing without it", "[sfz][sampler][sf2mods]")
{
	const TempDir dir("bend");
	dir.write("smp/a.wav", makeWav(sineWave(SECOND, 100, 0.5f), 16));
	dir.write("b.sfz", "<region> sample=smp/a.wav lokey=0 hikey=127 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=44099\n");
	const auto hzOf = [&](const std::string& track, const std::string& mml)
	{
		const std::string text = "#tempo 120\n#limiter off\n#dither off\n#tail 0.1\n#sfz name=b path=" + dir.path("b.sfz") + "\n"
			"#track a chip=sampler sfz=b group=g " + track + "\n" + mml + "\n";
		auto parsed = ModernSongScript::parse(text);
		REQUIRE(parsed.ok());
		const auto result = parsed.song.render();
		int rising = 0;
		const std::size_t from = frameOf(0.3);
		const std::size_t to = frameOf(0.8);
		for (std::size_t i = from + 1; i < to; ++i)
		{
			rising += (result.mix.samples[(i - 1) * 2] < 0.0f && result.mix.samples[i * 2] >= 0.0f) ? 1 : 0;
		}
		return static_cast<double>(rising) / 0.5;
	};
	const double base = hzOf("mods=on", "O4 L1 A");
	CHECK(base == Catch::Approx(441.0).margin(4.0));
	CHECK(hzOf("mods=on", "Xbendrange=12 Xbend=-8192 O4 L1 A") == Catch::Approx(base / 2.0).margin(4.0));
	CHECK(hzOf("mods=on", "Xbendrange=2 Xbend=8191 O4 L1 A") == Catch::Approx(base * std::exp2(2.0 / 12.0)).margin(4.0));
	CHECK(hzOf("", "Xbendrange=12 Xbend=-8192 O4 L1 A") == Catch::Approx(base).margin(4.0));
}

TEST_CASE("Xglide on a sampler track slides the held voice to the next note without starting it again", "[sfz][sampler]")
{
	const TempDir dir("legato");
	dir.write("smp/a.wav", makeWav(sineWave(SECOND, 100, 0.5f), 16));
	dir.write("g.sfz", "<region> sample=smp/a.wav lokey=0 hikey=127 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=44099\n");
	const auto render = [&](const std::string& mml)
	{
		const std::string text = "#tempo 120\n#limiter off\n#dither off\n#tail 0.2\n#sfz name=g path=" + dir.path("g.sfz") + "\n"
			"#track a chip=sampler sfz=g group=g\n" + mml + "\n";
		auto parsed = ModernSongScript::parse(text);
		REQUIRE(parsed.ok());
		return parsed.song.render().mix.samples;
	};
	const auto hzBetween = [](const std::vector<float>& x, double from, double to)
	{
		int rising = 0;
		for (std::size_t i = frameOf(from) + 1; i < frameOf(to); ++i)
		{
			rising += (x[(i - 1) * 2] < 0.0f && x[i * 2] >= 0.0f) ? 1 : 0;
		}
		return static_cast<double>(rising) / (to - from);
	};
	const auto rmsBetween = [](const std::vector<float>& x, double from, double to)
	{
		double sum = 0.0;
		for (std::size_t i = frameOf(from); i < frameOf(to); ++i)
		{
			sum += static_cast<double>(x[i * 2]) * static_cast<double>(x[i * 2]);
		}
		return std::sqrt(sum / static_cast<double>(frameOf(to) - frameOf(from)));
	};
	const auto slid = render("Xatk=300 Xglide=80 O4 L2 A >_C+<");
	CHECK(hzBetween(slid, 0.6, 0.95) == Catch::Approx(441.0).margin(5.0));
	CHECK(hzBetween(slid, 1.3, 1.9) == Catch::Approx(441.0 * std::exp2(4.0 / 12.0)).margin(5.0));
	CHECK(rmsBetween(slid, 1.0, 1.03) > 0.9 * rmsBetween(slid, 0.95, 0.99));
	const auto apart = render("Xatk=300 O4 L2 A >C+<");
	CHECK(rmsBetween(apart, 1.0, 1.03) < 0.5 * rmsBetween(apart, 0.95, 0.99));
	const auto plain = render("Xatk=300 O4 L2 A >_C+<");
	CHECK(rmsBetween(plain, 1.0, 1.03) < 0.5 * rmsBetween(plain, 0.95, 0.99));
}
