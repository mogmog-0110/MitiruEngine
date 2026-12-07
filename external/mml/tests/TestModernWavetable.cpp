/// @file TestModernWavetable.cpp
/// @brief ウェーブテーブルのシンセ (表の作り方、帯域制限、音程、位置の動かし方、決定性、ストリーミング、MML の書き方) の検査

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"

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

constexpr double RATE = 44100.0;

MultiChipSequencer::Options rawOptions()
{
	MultiChipSequencer::Options o;
	o.masterGain = 1.0f;
	o.softClip = false;
	return o;
}

/// @brief フィルターを開き、持続音にしたウェーブテーブルの音色
SynthPatch wtPatch(int table, float position)
{
	SynthPatch p;
	p.wave1 = SynthPatch::Wave::Wavetable;
	p.table = table;
	p.wtPos = position;
	p.cutoffHz = 20000.0f;
	p.resonance = 0.0f;
	p.keyTrack = 0.0f;
	p.ampAttack = 0.002f;
	p.ampDecay = 0.0f;
	p.ampSustain = 1.0f;
	p.ampRelease = 0.01f;
	p.gain = 0.5f;
	return p;
}

StereoBuffer renderSynth(const SynthPatch& patch, const std::string& mml)
{
	MultiChipSequencer seq(rawOptions());
	auto driver = std::make_unique<SynthDriver>();
	driver->setPatch(0, patch);
	const int chip = seq.addChip(std::move(driver));
	seq.addTrack(chip, 0, mml, -1);
	return seq.render();
}

/// @brief 2 秒の音 (A を 2 秒) を描く。最後の X は、リリースの尾までタイムラインを伸ばす
StereoBuffer renderHeld(const SynthPatch& patch, int octave, const std::string& prefix = "")
{
	return renderSynth(patch, "T120 O" + std::to_string(octave) + " L1 " + prefix + " A R1 Xvol=127");
}

double lineDb(const std::vector<float>& mono, double hz)
{
	return toDb(toneAmplitude(mono, 8192, 32768, hz, RATE));
}

double centroidAt(const std::vector<float>& mono, std::size_t start, std::size_t count = 8192)
{
	return centroidHzOf(spectrumOf(mono, start, count, RATE));
}

/// @brief 基音の倍数の線と、その中間の線の強さの差 (dB)
double combDb(const std::vector<float>& mono, double f0)
{
	double onLine = 0.0;
	double between = 0.0;
	for (int h = 1; h <= 16; ++h)
	{
		onLine = std::max(onLine, toneAmplitude(mono, 8192, 32768, f0 * static_cast<double>(h), RATE));
		between = std::max(between, toneAmplitude(mono, 8192, 32768, f0 * (static_cast<double>(h) + 0.5), RATE));
	}
	return toDb(onLine) - toDb(between);
}

/// @brief 表のフレームを FFT して、高調波 h の振幅を返す (x = Σ a[h] sin(...) のときの a[h] の大きさ)
std::vector<double> harmonicsOf(const WavetableBank& bank, int frame, int level)
{
	std::vector<wavetable_detail::Complex> a(WavetableBank::SIZE);
	const float* t = bank.table(frame, level);
	for (int i = 0; i < WavetableBank::SIZE; ++i)
	{
		a[static_cast<std::size_t>(i)] = {static_cast<double>(t[i]), 0.0};
	}
	wavetable_detail::fft(a, false);
	std::vector<double> out(WavetableBank::SIZE / 2);
	for (std::size_t h = 0; h < out.size(); ++h)
	{
		out[h] = 2.0 * std::abs(a[h]) / static_cast<double>(WavetableBank::SIZE);
	}
	return out;
}

std::string readExample(const std::string& name)
{
	std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
	std::ostringstream out;
	out << in.rdbuf();
	return out.str();
}

} // namespace

TEST_CASE("Built-in wavetables have 24 frames, peak 1 and the same data every time", "[mml][modern][wavetable]")
{
	std::string names = findModernParam("table")->choices;
	for (int id = 0; id < WAVETABLE_COUNT; ++id)
	{
		INFO("table " << id << " " << wavetableName(id));
		const WavetableBank& bank = builtinWavetable(id);
		REQUIRE(bank.frames() == wavetable_detail::BUILTIN_FRAMES);
		CHECK(names.rfind(std::string(wavetableName(id)), 0) == 0);
		names.erase(0, std::min(names.size(), wavetableName(id).size() + 1));
		CHECK(wavetableIndex(wavetableName(id)) == id);

		const WavetableBank again = wavetable_detail::buildBuiltin(id);
		for (int f = 0; f < bank.frames(); ++f)
		{
			double peak = 0.0;
			for (int i = 0; i < WavetableBank::SIZE; ++i)
			{
				peak = std::max(peak, static_cast<double>(std::fabs(bank.table(f, 0)[i])));
			}
			CHECK_THAT(peak, Catch::Matchers::WithinAbs(1.0, 1.0e-5));
			for (int level = 0; level < WavetableBank::LEVELS; ++level)
			{
				CHECK(std::memcmp(bank.table(f, level), again.table(f, level), sizeof(float) * WavetableBank::SIZE) == 0);
			}
		}
	}
	CHECK(names.empty());
	CHECK(wavetableIndex("nosuch") == -1);
}

TEST_CASE("Each mip level of a wavetable keeps no harmonics above its limit", "[mml][modern][wavetable]")
{
	for (const int id : {0, 4, 5})
	{
		const WavetableBank& bank = builtinWavetable(id);
		for (const int frame : {bank.frames() - 1, bank.frames() / 2})
		{
			for (int level = 0; level < WavetableBank::LEVELS; ++level)
			{
				const auto h = harmonicsOf(bank, frame, level);
				const std::size_t limit = std::min<std::size_t>((WavetableBank::SIZE / 2) >> level, WavetableBank::MAX_HARMONICS);
				double above = 0.0;
				double below = 0.0;
				for (std::size_t k = 1; k < h.size(); ++k)
				{
					(k > limit ? above : below) += h[k] * h[k];
				}
				INFO("table " << id << " frame " << frame << " level " << level);
				CHECK(above < 1.0e-9 * below);
			}
		}
	}
}

TEST_CASE("The basic, pwm and fold tables have the spectra their formulas give", "[mml][modern][wavetable]")
{
	const WavetableBank& basic = builtinWavetable(0);
	const auto sine = harmonicsOf(basic, 0, 0);
	CHECK_THAT(sine[1], Catch::Matchers::WithinAbs(1.0, 1.0e-4));
	CHECK(sine[2] < 1.0e-5);
	CHECK(sine[3] < 1.0e-5);

	const auto saw = harmonicsOf(basic, basic.frames() - 1, 0);
	CHECK_THAT(saw[2] / saw[1], Catch::Matchers::WithinAbs(1.0 / 2.0, 0.005));
	CHECK_THAT(saw[3] / saw[1], Catch::Matchers::WithinAbs(1.0 / 3.0, 0.005));
	CHECK_THAT(saw[10] / saw[1], Catch::Matchers::WithinAbs(1.0 / 10.0, 0.005));

	const WavetableBank& pwm = builtinWavetable(2);
	const auto square = harmonicsOf(pwm, 0, 0);
	CHECK(square[2] < 1.0e-4 * square[1]);
	CHECK_THAT(square[3] / square[1], Catch::Matchers::WithinAbs(1.0 / 3.0, 0.005));
	const auto narrow = harmonicsOf(pwm, pwm.frames() - 1, 0);
	// デューティ 5% の高調波は |sin(π h d)| / h
	const double pi = 3.14159265358979323846;
	CHECK_THAT(narrow[2] / narrow[1], Catch::Matchers::WithinAbs(std::sin(pi * 2 * 0.05) / 2.0 / std::sin(pi * 0.05), 0.005));

	const WavetableBank& fold = builtinWavetable(5);
	const auto gentle = harmonicsOf(fold, 0, 0);
	CHECK(gentle[3] < 0.01 * gentle[1]);
	const auto wild = harmonicsOf(fold, fold.frames() - 1, 0);
	int strong = 0;
	for (std::size_t k = 1; k < wild.size(); ++k)
	{
		strong += (wild[k] > 0.02 * wild[1] || wild[k] > 0.02) ? 1 : 0;
	}
	CHECK(strong >= 15);
}

TEST_CASE("Wavetable voices play the written pitch within one cent", "[mml][modern][wavetable]")
{
	struct Case
	{
		int table;
		float position;
	};
	// 基音がいちばん強い位置 (basic の正弦波とノコギリ、pwm の矩形波、organ の笛、fold の正弦波に近い端)
	for (const Case c : {Case{0, 0.0f}, Case{0, 1.0f}, Case{2, 0.0f}, Case{3, 0.0f}, Case{5, 0.0f}})
	{
		for (const int octave : {2, 3, 4, 5})
		{
			const auto out = renderHeld(wtPatch(c.table, c.position), octave);
			const double expected = midiHz(static_cast<double>((octave + 1) * 12 + 9));
			const double measured = peakHzOf(spectrumOf(monoOf(out), 8192, 32768, RATE), 30.0);
			INFO("table " << c.table << " position " << c.position << " octave " << octave << " measured " << measured);
			CHECK(std::fabs(centsBetween(measured, expected)) < 1.0);
		}
	}
}

TEST_CASE("Every table at every position is a harmonic series of the written pitch", "[mml][modern][wavetable]")
{
	for (int table = 0; table < WAVETABLE_COUNT; ++table)
	{
		for (const float position : {0.25f, 0.5f, 0.75f})
		{
			for (const int octave : {3, 4})
			{
				const auto mono = monoOf(renderHeld(wtPatch(table, position), octave));
				const double f0 = midiHz(static_cast<double>((octave + 1) * 12 + 9));
				INFO("table " << table << " position " << position << " octave " << octave);
				CHECK(combDb(mono, f0) > 40.0);
			}
		}
	}
}

TEST_CASE("A high wavetable note does not alias below the fundamental", "[mml][modern][wavetable]")
{
	// B7 付近 (3951 Hz)。帯域制限が無いと折り返しが基音より下に落ちる
	for (const int table : {0, 4, 5})
	{
		const auto mono = monoOf(renderSynth(wtPatch(table, 1.0f), "T120 O7 L1 B R1 Xvol=127"));
		const auto spec = spectrumOf(mono, 8192, 32768, RATE);
		INFO("table " << table);
		CHECK(bandRatio(spec, 100.0, midiHz(107.0) * 0.8) < 1.0e-3);
	}
}

TEST_CASE("The position sets the brightness: Xwtpos moves from sine to saw", "[mml][modern][wavetable]")
{
	const auto dark = monoOf(renderHeld(wtPatch(0, 0.0f), 3));
	const auto bright = monoOf(renderHeld(wtPatch(0, 0.0f), 3, "Xwtpos=100"));
	const auto middle = monoOf(renderHeld(wtPatch(0, 0.0f), 3, "Xwtpos=50"));
	const double f0 = midiHz(57.0);
	CHECK(centroidAt(dark, 8192) < f0 * 1.1);
	CHECK(centroidAt(bright, 8192) > f0 * 3.0);
	CHECK(centroidAt(middle, 8192) > centroidAt(dark, 8192) * 1.3);
	CHECK(centroidAt(middle, 8192) < centroidAt(bright, 8192));
	// 飛ばずにつながる: 位置を動かしている間、音量は 6 dB 以内で安定する
	const auto sweep = monoOf(renderHeld(wtPatch(0, 0.0f), 3, "Xwtpos=0>100/1"));
	double lo = 1.0e9;
	double hi = 0.0;
	for (std::size_t at = 4410; at + 2048 < 88200; at += 2048)
	{
		const double rms = rmsOf(sweep, at, 2048);
		lo = std::min(lo, rms);
		hi = std::max(hi, rms);
	}
	CHECK(hi / lo < 2.0);
}

TEST_CASE("The LFO moves the position back and forth", "[mml][modern][wavetable]")
{
	SynthPatch moving = wtPatch(0, 0.5f);
	moving.wtLfo = 1.0f;
	moving.lfoRateHz = 2.0f;
	SynthPatch still = moving;
	still.wtLfo = 0.0f;
	const auto windows = [](const SynthPatch& p)
	{
		const auto mono = monoOf(renderHeld(p, 3));
		std::vector<double> centroids;
		for (std::size_t at = 4410; at + 8192 < 88200; at += 11025)
		{
			centroids.push_back(centroidAt(mono, at));
		}
		return centroids;
	};
	const auto m = windows(moving);
	const auto s = windows(still);
	CHECK(*std::max_element(m.begin(), m.end()) > 2.0 * *std::min_element(m.begin(), m.end()));
	CHECK(*std::max_element(s.begin(), s.end()) < 1.05 * *std::min_element(s.begin(), s.end()));
}

TEST_CASE("The filter envelope moves the position: bright at the start, dark after the decay", "[mml][modern][wavetable]")
{
	SynthPatch p = wtPatch(0, 0.0f);
	p.wtEnv = 1.0f;
	p.filterAttack = 0.0f;
	p.filterDecay = 0.4f;
	p.filterSustain = 0.0f;
	const auto mono = monoOf(renderHeld(p, 3));
	const double early = centroidAt(mono, 0, 2048);
	const double late = centroidAt(mono, 44100);
	INFO("early " << early << " late " << late);
	CHECK(early > 2.0 * late);
	// エンベロープの深さを逆にすると、暗いまま始まらない
	SynthPatch down = p;
	down.wtPos = 1.0f;
	down.wtEnv = -1.0f;
	const auto reversed = monoOf(renderHeld(down, 3));
	CHECK(centroidAt(reversed, 0, 2048) < 0.5 * centroidAt(reversed, 44100));
}

TEST_CASE("Velocity moves the position: a harder note is brighter", "[mml][modern][wavetable]")
{
	SynthPatch p = wtPatch(0, 0.0f);
	p.wtVel = 1.0f;
	const auto hard = monoOf(renderHeld(p, 3, "V15"));
	const auto soft = monoOf(renderHeld(p, 3, "V6"));
	CHECK(centroidAt(hard, 8192) > 1.5 * centroidAt(soft, 8192));
	SynthPatch blind = wtPatch(0, 0.0f);
	const auto a = monoOf(renderHeld(blind, 3, "V15"));
	const auto b = monoOf(renderHeld(blind, 3, "V6"));
	CHECK_THAT(centroidAt(a, 8192) / centroidAt(b, 8192), Catch::Matchers::WithinAbs(1.0, 0.03));
}

TEST_CASE("MML selects the wavetable oscillator and the table by name", "[mml][modern][wavetable][grammar]")
{
	SynthPatch saw = wtPatch(0, 1.0f);
	saw.wave1 = SynthPatch::Wave::Saw;
	// 鋸歯波の音色でも、Xwave=wt と Xtable で表に替わる。pwm の 0 (矩形波) は偶数次の倍音を持たない
	const auto mono = monoOf(renderHeld(saw, 3, "Xwave=wt Xtable=pwm Xwtpos=0"));
	const double f0 = midiHz(57.0);
	CHECK(lineDb(mono, 2.0 * f0) < lineDb(mono, f0) - 50.0);
	CHECK(lineDb(mono, 3.0 * f0) > lineDb(mono, f0) - 10.5);
	const auto sawMono = monoOf(renderHeld(saw, 3, "Xwave=wt Xtable=basic Xwtpos=100"));
	CHECK_THAT(lineDb(sawMono, 2.0 * f0) - lineDb(sawMono, f0), Catch::Matchers::WithinAbs(-6.0, 0.3));
	// 番号でも書ける
	const auto byNumber = monoOf(renderHeld(saw, 3, "Xwave=5 Xtable=2 Xwtpos=0"));
	CHECK(sameBits(monoOf(renderHeld(saw, 3, "Xwave=wt Xtable=pwm Xwtpos=0")), byNumber));
}

TEST_CASE("The second oscillator can be a wavetable too", "[mml][modern][wavetable]")
{
	SynthPatch p;
	p.wave1 = SynthPatch::Wave::Sine;
	p.wave2 = SynthPatch::Wave::Wavetable;
	p.table = 2;
	p.wtPos = 0.0f;
	p.mix2 = 1.0f;
	p.cutoffHz = 20000.0f;
	p.resonance = 0.0f;
	p.keyTrack = 0.0f;
	p.ampDecay = 0.0f;
	p.ampSustain = 1.0f;
	p.gain = 0.5f;
	const auto mono = monoOf(renderHeld(p, 3));
	const double f0 = midiHz(57.0);
	// 正弦波 1 + 矩形波 1.17 の基音に、矩形波の 3 倍音 0.39 が乗る (約 -15 dB)
	CHECK_THAT(lineDb(mono, 3.0 * f0) - lineDb(mono, f0), Catch::Matchers::WithinAbs(-15.0, 2.0));
	CHECK(lineDb(mono, 2.0 * f0) < lineDb(mono, f0) - 50.0);
}

TEST_CASE("A custom table from time-domain frames plays and an invalid one is silent", "[mml][modern][wavetable]")
{
	std::vector<float> sine(1024);
	std::vector<float> third(1024);
	for (std::size_t i = 0; i < sine.size(); ++i)
	{
		const double theta = 2.0 * 3.14159265358979323846 * static_cast<double>(i) / 1024.0;
		sine[i] = static_cast<float>(std::sin(theta));
		third[i] = static_cast<float>(std::sin(3.0 * theta));
	}
	auto custom = std::make_shared<WavetableBank>(WavetableBank::fromFrames({sine, third}));
	REQUIRE(custom->frames() == 2);
	SynthPatch p = wtPatch(0, 0.0f);
	p.customTable = custom;
	const double f0 = midiHz(57.0);
	const auto first = monoOf(renderHeld(p, 3));
	CHECK(std::fabs(centsBetween(peakHzOf(spectrumOf(first, 8192, 32768, RATE), 30.0), f0)) < 1.0);
	p.wtPos = 1.0f;
	const auto second = monoOf(renderHeld(p, 3));
	CHECK(std::fabs(centsBetween(peakHzOf(spectrumOf(second, 8192, 32768, RATE), 30.0), 3.0 * f0)) < 1.0);

	p.customTable = std::make_shared<WavetableBank>(WavetableBank::fromFrames({std::vector<float>(100, 0.5f)}));
	CHECK(peakOfStereo(renderHeld(p, 3)) == 0.0);

	// 空の表を直に読んでも範囲の外へ出ない
	const WavetableBank empty;
	CHECK_FALSE(empty.valid());
	int frame0 = 7;
	int frame1 = 7;
	float frac = 1.0f;
	empty.locate(0.5f, frame0, frame1, frac);
	for (int i = 0; i < WavetableBank::SIZE; ++i)
	{
		CHECK(empty.table(frame0, 3)[i] == 0.0f);
		CHECK(empty.table(-5, 99)[i] == 0.0f);
	}
}

TEST_CASE("The built-in wavetable presets sound, stay under full scale and keep the old presets as they were", "[mml][modern][wavetable]")
{
	REQUIRE(SYNTH_PRESET_COUNT == 10);
	REQUIRE(SYNTH_ALL_PRESET_COUNT == 10 + SYNTH_WAVETABLE_PRESET_COUNT);
	for (int i = 0; i < SYNTH_PRESET_COUNT; ++i)
	{
		CHECK(synthPreset(i).wave1 != SynthPatch::Wave::Wavetable);
	}
	for (int i = SYNTH_PRESET_COUNT; i < SYNTH_ALL_PRESET_COUNT; ++i)
	{
		const SynthPatch preset = synthPreset(i);
		CHECK(preset.wave1 == SynthPatch::Wave::Wavetable);
		CHECK(synthPresetIndex(preset.name) == i);

		MultiChipSequencer seq(rawOptions());
		auto driver = std::make_unique<SynthDriver>();
		driver->setPatch(0, preset);
		const int chip = seq.addChip(std::move(driver));
		seq.addTrack(chip, 0, "T120 O3 V15 L1 'CEG' R1 Xvol=127", -1);
		const auto out = seq.render();
		INFO("preset " << i << " " << preset.name << " peak " << peakOfStereo(out));
		CHECK(peakOfStereo(out) > 0.05);
		CHECK(peakOfStereo(out) <= 1.0);
	}
}

TEST_CASE("Wavetable presets are selected by name or number in a song text", "[mml][modern][wavetable][grammar]")
{
	const auto render = [](const std::string& text)
	{
		auto parsed = ModernSongScript::parse("#tempo 120\n#limiter off\n#dither off\n#tail 0.4\n" + text);
		REQUIRE(parsed.ok());
		return parsed.song.render().mix;
	};
	for (int i = 0; i < SYNTH_WAVETABLE_PRESET_COUNT; ++i)
	{
		const std::string name = synthPreset(SYNTH_PRESET_COUNT + i).name;
		const auto byName = render("#track t chip=synth voice=" + name + " group=g\nO3 L2 C E\n");
		const auto byNumber = render("#track t chip=synth voice=" + std::to_string(SYNTH_PRESET_COUNT + i) + " group=g\nO3 L2 C E\n");
		const auto byAt = render("#track t chip=synth group=g\n@" + std::to_string(SYNTH_PRESET_COUNT + i) + " O3 L2 C E\n");
		INFO(name);
		CHECK(peakOfStereo(byName) > 0.02);
		CHECK(sameBits(byName.samples, byNumber.samples));
		CHECK(sameBits(byName.samples, byAt.samples));
	}
	CHECK_FALSE(ModernSongScript::parse("#track t chip=synth voice=wt-nosuch\nC\n").ok());
}

TEST_CASE("The moving pad preset changes its tone over time while the classic presets do not", "[mml][modern][wavetable]")
{
	const auto spread = [](int preset)
	{
		MultiChipSequencer seq(rawOptions());
		auto driver = std::make_unique<SynthDriver>();
		driver->setPatch(0, synthPreset(preset));
		const int chip = seq.addChip(std::move(driver));
		seq.addTrack(chip, 0, "T120 O3 L1 C L1 C Xvol=127", -1);
		const auto mono = monoOf(seq.render());
		double lo = 1.0e9;
		double hi = 0.0;
		for (std::size_t at = 44100; at + 8192 < 4 * 44100; at += 8820)
		{
			const double c = centroidAt(mono, at);
			lo = std::min(lo, c);
			hi = std::max(hi, c);
		}
		return hi / lo;
	};
	CHECK(spread(SYNTH_PRESET_COUNT + 0) > 1.15); // wt-pad
	CHECK(spread(SYNTH_PRESET_COUNT + 5) > 1.3);  // wt-sweep
	CHECK(spread(5) < 1.1);                        // 従来の sub-bass
}

TEST_CASE("Wavetable songs render the same twice, with groups in parallel, and stream the same bits", "[mml][modern][wavetable]")
{
	const std::string text =
		"#tempo 120\n#limiter off\n#tail 0.5\n"
		"#track pad chip=synth voice=wt-pad group=a\nO3 L1 'ACE' 'FAC'\n"
		"#track bass chip=synth voice=wt-bass group=b\nO2 L8 [A A R A]4\n"
		"#track lead chip=synth voice=wt-lead group=b\nO4 L8 V15 A V5 B V15 >C V8 E< Xwtpos=100>0/2 L2 A\n"
		"#track pluck chip=synth voice=wt-pluck group=c\nO4 L16 [A C E A]6\n"
		"#track organ chip=synth voice=wt-organ group=c\nO3 L4 C E G >C\n"
		"#track sweep chip=synth voice=wt-sweep group=c\nO3 L1 Xwtlfo=-80 E Xtable=vowel Xwtpos=20 G\n";
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	const auto second = parsed.song.render();
	CHECK(sameBits(first.mix.samples, second.mix.samples));
	CHECK(peakOfStereo(first.mix) > 0.05);
	for (const auto& plan : {fixedChunk(97), fixedChunk(511), fixedChunk(4096), fixedChunk(WHOLE_SONG), randomChunks(11, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}

	auto parallel = ModernSongScript::parse(text);
	REQUIRE(parallel.ok());
	parallel.song.options().parallelGroups = true;
	CHECK(sameBits(parallel.song.render().mix.samples, first.mix.samples));
}

TEST_CASE("The example song for the wavetable synth lints clean and renders deterministically", "[mml][modern][wavetable][examples]")
{
	const std::string text = readExample("wavetable_motion");
	REQUIRE_FALSE(text.empty());
	const SongValidation lint = MmlValidator::validateSong(text);
	for (const auto& d : lint.diagnostics)
	{
		FAIL_CHECK(d.text());
	}
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const auto first = parsed.song.render();
	const auto second = parsed.song.render();
	CHECK(hashPcm16(first.toPcm16(true)) == hashPcm16(second.toPcm16(true)));
	CHECK(peakOfStereo(first.mix) > 0.05);
	CHECK(peakOfStereo(first.mix) <= 0.9999);
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(5, 3000)})
	{
		ModernSongStream stream(parsed.song);
		CHECK(sameBits(drain(stream, plan), first.mix.samples));
	}
}

TEST_CASE("Report wavetable pitch and brightness numbers", "[.report][wavetable]")
{
	struct Case
	{
		int table;
		float position;
	};
	double worst = 0.0;
	for (const Case c : {Case{0, 0.0f}, Case{0, 1.0f}, Case{2, 0.0f}, Case{3, 0.0f}, Case{5, 0.0f}})
	{
		for (const int octave : {2, 3, 4, 5})
		{
			const auto out = renderHeld(wtPatch(c.table, c.position), octave);
			const double expected = midiHz(static_cast<double>((octave + 1) * 12 + 9));
			const double measured = peakHzOf(spectrumOf(monoOf(out), 8192, 32768, RATE), 30.0);
			const double cents = centsBetween(measured, expected);
			worst = std::max(worst, std::fabs(cents));
			std::cout << "wt pitch table " << wavetableName(c.table) << " pos " << c.position << " A" << octave
				<< " expected " << expected << " measured " << measured << " cents " << cents << std::endl;
		}
	}
	std::cout << "wt pitch worst cents " << worst << std::endl;
	for (int table = 0; table < WAVETABLE_COUNT; ++table)
	{
		std::cout << "wt centroid " << wavetableName(table);
		for (const float position : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
		{
			std::cout << " pos" << position << "=" << centroidAt(monoOf(renderHeld(wtPatch(table, position), 3)), 8192);
		}
		std::cout << std::endl;
	}
}
