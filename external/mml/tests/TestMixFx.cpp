/// @file TestMixFx.cpp
/// @brief ミックス段の処理 (EQ、サチュレーション、バスコンプレッサー、低域のモノラル化、グループの hpf と幅) の検査。
///        聞く代わりに、周波数特性、倍音、下げ量、左右差を数字で確かめる。ストリーミングとのビット一致も確かめる

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ModernHashes.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <complex>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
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

/// @brief インパルス応答の、周波数 hz での振幅 (dB)
double responseDb(const std::vector<float>& impulse, double hz)
{
	std::complex<double> sum = 0.0;
	for (std::size_t n = 0; n < impulse.size(); ++n)
	{
		sum += static_cast<double>(impulse[n]) * std::polar(1.0, -TWO_PI * hz * static_cast<double>(n) / RATE);
	}
	return toDb(std::abs(sum));
}

std::vector<float> eqImpulse(const EqSettings& settings)
{
	StereoEq eq(settings, 44100);
	std::vector<float> h(1 << 16);
	for (std::size_t i = 0; i < h.size(); ++i)
	{
		float l = (i == 0) ? 1.0f : 0.0f;
		float r = l;
		eq.process(l, r);
		h[i] = l;
	}
	return h;
}

std::vector<float> sine(double amplitude, double hz, std::size_t frames)
{
	std::vector<float> x(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		x[i] = static_cast<float>(amplitude * std::sin(TWO_PI * hz * static_cast<double>(i) / RATE));
	}
	return x;
}

double dbOf(double a, double b)
{
	return toDb(a / b);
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
	FAIL("no stem " << name);
	return result.mix;
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	INFO(text);
	REQUIRE(parsed.ok());
	return parsed.song.render();
}

const char* const HEAD = "#tempo 120\n#limiter off\n#dither off\n#tail 0.5\n";

} // namespace

TEST_CASE("EQ bands reach the designed gains", "[mix][eq][modern]")
{
	EqSettings low;
	low.lowDb = 6.0f;
	const auto lowH = eqImpulse(low);
	CHECK(std::fabs(responseDb(lowH, 20.0) - 6.0) < 0.4);
	CHECK(std::fabs(responseDb(lowH, 120.0) - 3.0) < 0.3);   // シェルフの折れ点はゲインの半分
	CHECK(std::fabs(responseDb(lowH, 5000.0)) < 0.15);

	EqSettings mid;
	mid.midDb = 4.0f;
	const auto midH = eqImpulse(mid);
	CHECK(std::fabs(responseDb(midH, 1000.0) - 4.0) < 0.05);   // 山の中心はゲインのとおり
	CHECK(std::fabs(responseDb(midH, 40.0)) < 0.3);
	CHECK(std::fabs(responseDb(midH, 16000.0)) < 0.3);

	EqSettings high;
	high.highDb = -5.0f;
	const auto highH = eqImpulse(high);
	CHECK(std::fabs(responseDb(highH, 6000.0) + 2.5) < 0.3);
	CHECK(std::fabs(responseDb(highH, 18000.0) + 5.0) < 0.8);
	CHECK(std::fabs(responseDb(highH, 200.0)) < 0.1);

	// 3 つを重ねた特性は、1 つずつの特性の dB の和
	EqSettings all;
	all.lowDb = 6.0f;
	all.midDb = 4.0f;
	all.highDb = -5.0f;
	const auto allH = eqImpulse(all);
	for (const double hz : {30.0, 90.0, 250.0, 700.0, 1000.0, 2500.0, 6000.0, 12000.0})
	{
		INFO("hz " << hz);
		CHECK(std::fabs(responseDb(allH, hz) - (responseDb(lowH, hz) + responseDb(midH, hz) + responseDb(highH, hz))) < 0.05);
	}
}

TEST_CASE("EQ with every band at 0 dB passes the input through", "[mix][eq][modern]")
{
	StereoEq eq(EqSettings{}, 44100);
	for (int i = 0; i < 100; ++i)
	{
		float l = 0.1f * static_cast<float>(i);
		float r = -l;
		const float l0 = l;
		const float r0 = r;
		eq.process(l, r);
		REQUIRE(l == l0);
		REQUIRE(r == r0);
	}
}

TEST_CASE("Saturator adds odd harmonics and keeps small signals linear", "[mix][saturation][modern]")
{
	const std::size_t frames = 16384;
	const auto run = [&](float driveDb, double amplitude, double hz)
	{
		Saturator sat(driveDb);
		std::vector<float> in = sine(amplitude, hz, frames);
		for (float& s : in)
		{
			s = sat.process(s);
		}
		return in;
	};
	const auto harmonic = [&](const std::vector<float>& y, double hz, int n)
	{
		return toneAmplitude(y, 4096, 8192, hz * n, RATE);
	};

	const auto loud = run(12.0f, 0.5, 1000.0);
	const double h1 = harmonic(loud, 1000.0, 1);
	const double h3 = harmonic(loud, 1000.0, 3);
	const double h5 = harmonic(loud, 1000.0, 5);
	const double h2 = harmonic(loud, 1000.0, 2);
	INFO("h3 " << dbOf(h3, h1) << " dB, h5 " << dbOf(h5, h1) << " dB, h2 " << dbOf(h2, h1) << " dB");
	CHECK(dbOf(h3, h1) > -26.0);
	CHECK(dbOf(h5, h1) > -45.0);
	CHECK(dbOf(h2, h1) < -70.0);   // tanh は奇関数なので偶数次は出ない

	// 入力が小さければ線形で、音量も変わらない
	const auto quiet = run(12.0f, 0.001, 1000.0);
	CHECK(std::fabs(dbOf(harmonic(quiet, 1000.0, 1), 0.001))< 0.05);
	CHECK(dbOf(harmonic(quiet, 1000.0, 3), harmonic(quiet, 1000.0, 1)) < -90.0);

	// 通過域は平らで、遅れも小さい
	for (const double hz : {100.0, 2000.0, 8000.0, 15000.0})
	{
		const auto y = run(12.0f, 0.001, hz);
		INFO("hz " << hz);
		CHECK(std::fabs(dbOf(toneAmplitude(y, 4096, 8192, hz, RATE), 0.001)) < 0.05);
	}
}

TEST_CASE("Saturator oversampling suppresses aliasing", "[mix][saturation][modern]")
{
	// 9 kHz の 3 次倍音 27 kHz は、44.1 kHz では 17.1 kHz に折り返す
	const std::size_t frames = 16384;
	Saturator sat(18.0f);
	std::vector<float> over = sine(0.8, 9000.0, frames);
	std::vector<float> naive = over;
	for (std::size_t i = 0; i < frames; ++i)
	{
		over[i] = sat.process(over[i]);
		naive[i] = sat.shapeOnly(naive[i]);
	}
	const double aliasOver = toneAmplitude(over, 4096, 8192, 17100.0, RATE);
	const double aliasNaive = toneAmplitude(naive, 4096, 8192, 17100.0, RATE);
	const double wanted = toneAmplitude(over, 4096, 8192, 9000.0, RATE);
	INFO("alias " << dbOf(aliasOver, wanted) << " dB with oversampling, " << dbOf(aliasNaive, wanted) << " dB without");
	CHECK(dbOf(aliasNaive, wanted) > -40.0);
	CHECK(dbOf(aliasOver, aliasNaive) < -30.0);
}

TEST_CASE("Bus compressor reduces by the designed amount", "[mix][compressor][modern]")
{
	const auto steady = [](BusCompressorSettings s, double amplitude, int tempo = 120)
	{
		BusCompressor comp(s, 44100, tempo);
		const std::vector<float> x = sine(amplitude, 1000.0, 44100);
		std::vector<float> y(x.size());
		for (std::size_t i = 0; i < x.size(); ++i)
		{
			float l = x[i];
			float r = x[i];
			comp.process(l, r);
			y[i] = l;
		}
		return std::make_pair(comp.currentReductionDb(), y);
	};
	BusCompressorSettings s;
	s.thresholdDb = -18.0f;
	s.ratio = 2.0f;
	s.kneeDb = 0.0f;
	const double amp = std::pow(10.0, -6.0 / 20.0);   // -6 dBFS の正弦波: しきい値より 12 dB 上

	// 2:1 なら 12 dB の超過のうち半分の 6 dB
	const auto two = steady(s, amp);
	CHECK(std::fabs(two.first - 6.0) < 0.05);
	CHECK(std::fabs(dbOf(toneAmplitude(two.second, 30000, 8192, 1000.0, RATE), amp) + 6.0) < 0.1);

	// 3:1 なら 8 dB
	s.ratio = 3.0f;
	CHECK(std::fabs(steady(s, amp).first - 8.0) < 0.05);

	// しきい値の下は何もしない
	CHECK(steady(s, std::pow(10.0, -30.0 / 20.0)).first < 1.0e-6);

	// ソフトニーの中心 (しきい値ちょうど) では、(1 - 1/ratio) * (knee / 2)^2 / (2 * knee)
	s.ratio = 2.0f;
	s.kneeDb = 6.0f;
	CHECK(std::fabs(steady(s, std::pow(10.0, -18.0 / 20.0)).first - 0.375) < 0.03);

	// メイクアップのぶん上がる
	s.kneeDb = 0.0f;
	s.makeupDb = 3.0f;
	const auto made = steady(s, amp);
	CHECK(std::fabs(dbOf(toneAmplitude(made.second, 30000, 8192, 1000.0, RATE), amp) + 3.0) < 0.1);
}

TEST_CASE("Bus compressor attack and tempo-matched release", "[mix][compressor][modern]")
{
	BusCompressorSettings s;
	s.thresholdDb = -18.0f;
	s.ratio = 2.0f;
	s.kneeDb = 0.0f;
	s.attackMs = 30.0f;
	const double amp = std::pow(10.0, -6.0 / 20.0);

	const auto trace = [&](BusCompressorSettings settings, int tempo, std::size_t onFrames, std::size_t offFrames)
	{
		BusCompressor comp(settings, 44100, tempo);
		std::vector<double> reduction;
		for (std::size_t i = 0; i < onFrames + offFrames; ++i)
		{
			const float v = (i < onFrames) ? static_cast<float>(amp * std::sin(TWO_PI * 1000.0 * static_cast<double>(i) / RATE)) : 0.0f;
			float l = v;
			float r = v;
			comp.process(l, r);
			reduction.push_back(comp.currentReductionDb());
		}
		return reduction;
	};
	const auto at = [](const std::vector<double>& r, double ms)
	{
		return r[static_cast<std::size_t>(ms * 0.001 * RATE)];
	};

	// アタック: 目標 6 dB の 63% (時定数) あたりに 30 ミリ秒で届き、5 ミリ秒では 1.5 dB に届かず、200 ミリ秒で目標に着く
	const auto on = trace(s, 120, 44100, 0);
	INFO("at 5 ms " << at(on, 5) << ", at 30 ms " << at(on, 30) << ", at 200 ms " << at(on, 200));
	CHECK(at(on, 5) < 1.5);
	CHECK(at(on, 30) > 2.0);
	CHECK(at(on, 30) < 4.4);
	CHECK(std::fabs(at(on, 200) - 6.0) < 0.2);

	// リリース (auto は半拍): テンポ 120 なら 250 ミリ秒、60 なら 500 ミリ秒の時定数で、下げ量が 1/e になる
	for (const auto& [tempo, tauMs] : {std::pair{120, 250.0}, std::pair{60, 500.0}, std::pair{240, 125.0}})
	{
		s.releaseMs = 0.0f;
		const auto r = trace(s, tempo, 44100, 44100);
		const double t0 = 1000.0 + 100.0;   // 止めてから 100 ミリ秒 (検出器が落ち着いたあと)
		const double ratio = at(r, t0 + tauMs) / at(r, t0);
		INFO("tempo " << tempo << " ratio " << ratio);
		CHECK(std::fabs(ratio - std::exp(-1.0)) < 0.03);
	}

	// release= を書けばテンポに依らない
	s.releaseMs = 100.0f;
	const auto fixed = trace(s, 60, 44100, 44100);
	CHECK(std::fabs(at(fixed, 1200.0) / at(fixed, 1100.0) - std::exp(-1.0)) < 0.03);
}

TEST_CASE("Bus compressor gain is shared by left and right", "[mix][compressor][modern]")
{
	BusCompressorSettings s;
	s.kneeDb = 0.0f;
	BusCompressor comp(s, 44100, 120);
	const std::vector<float> x = sine(0.5, 1000.0, 22050);
	float lastL = 0.0f;
	float lastR = 0.0f;
	for (std::size_t i = 0; i < x.size(); ++i)
	{
		float l = x[i];
		float r = 0.25f * x[i];
		comp.process(l, r);
		lastL = l;
		lastR = r;
		if (i > 10000 && std::fabs(x[i]) > 0.1f)
		{
			REQUIRE(std::fabs(r / l - 0.25f) < 1.0e-5f);
		}
	}
	(void)lastL;
	(void)lastR;
	CHECK(comp.maxReductionDb() > 1.0);
}

TEST_CASE("Mono low removes the side signal below the crossover and keeps the mono sum", "[mix][monolow][modern]")
{
	const auto sideGainDb = [](double hz)
	{
		MonoLow mono(120.0f, 44100);
		const std::vector<float> x = sine(0.5, hz, 44100);
		std::vector<float> diff;
		for (std::size_t i = 0; i < x.size(); ++i)
		{
			float l = x[i];
			float r = -x[i];   // side だけ (mid は 0)
			mono.process(l, r);
			diff.push_back(0.5f * (l - r));
		}
		return dbOf(toneAmplitude(diff, 22050, 16384, hz, RATE), 0.5);
	};
	const double at30 = sideGainDb(30.0);
	const double at60 = sideGainDb(60.0);
	const double at120 = sideGainDb(120.0);
	const double at1k = sideGainDb(1000.0);
	INFO("side gain: 30 Hz " << at30 << " dB, 60 Hz " << at60 << " dB, 120 Hz " << at120 << " dB, 1 kHz " << at1k << " dB");
	CHECK(at30 < -45.0);
	CHECK(at60 < -22.0);
	CHECK(std::fabs(at120 + 6.0) < 1.0);   // 4 次のクロスオーバーの折れ点は -6 dB
	CHECK(std::fabs(at1k) < 0.2);

	// mid (左右同じ) は触らない。L + R は、どの周波数でも変わらない
	MonoLow mono(120.0f, 44100);
	const std::vector<float> a = sine(0.3, 70.0, 20000);
	const std::vector<float> b = sine(0.2, 3000.0, 20000);
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		float l = a[i] + b[i];
		float r = 0.5f * a[i] - b[i];
		const float sum = l + r;
		mono.process(l, r);
		REQUIRE(std::fabs((l + r) - sum) < 1.0e-6f);
	}
}

TEST_CASE("Master chain runs monolow, EQ, saturation, then the compressor", "[mix][modern]")
{
	MasterFxSettings s;
	s.monoLowHz = 150.0f;
	EqSettings eq;
	eq.lowDb = 3.0f;
	eq.highDb = -2.0f;
	s.eq = eq;
	s.driveDb = 6.0f;
	BusCompressorSettings comp;
	comp.thresholdDb = -24.0f;
	s.compressor = comp;

	MasterFx chain(s, 44100, 128);
	MonoLow monoLow(150.0f, 44100);
	StereoEq stereoEq(eq, 44100);
	Saturator satL(6.0f);
	Saturator satR(6.0f);
	BusCompressor compressor(comp, 44100, 128);

	for (std::size_t i = 0; i < 20000; ++i)
	{
		const float a = 0.6f * static_cast<float>(std::sin(TWO_PI * 80.0 * static_cast<double>(i) / RATE));
		const float b = 0.4f * static_cast<float>(std::sin(TWO_PI * 2500.0 * static_cast<double>(i) / RATE));
		float l = a + b;
		float r = 0.5f * a - b;
		float expectedL = l;
		float expectedR = r;
		monoLow.process(expectedL, expectedR);
		stereoEq.process(expectedL, expectedR);
		expectedL = satL.process(expectedL);
		expectedR = satR.process(expectedR);
		compressor.process(expectedL, expectedR);
		chain.process(l, r);
		REQUIRE(l == expectedL);
		REQUIRE(r == expectedR);
	}
	CHECK(chain.compressorReductionDb() == compressor.maxReductionDb());
}

TEST_CASE("Group hpf, drive and width shape the stem", "[mix][group][modern]")
{
	const std::string tracks = "#track a chip=synth voice=saw-bass group=bass\nO2 L2 C G\n"
		"#track b chip=synth voice=supersaw group=lead\nO4 L2 C G\n";
	const ModernSong::Result plain = renderText(std::string(HEAD) + tracks);

	// width=0: 左右が同じ
	const ModernSong::Result narrow = renderText(std::string(HEAD) + "#group lead width=0\n" + tracks);
	const StereoBuffer& narrowLead = stemNamed(narrow, "lead");
	for (std::size_t i = 0; i < narrowLead.frames(); ++i)
	{
		REQUIRE(narrowLead.samples[i * 2] == narrowLead.samples[i * 2 + 1]);
	}
	CHECK(stereoCorrelation(stemNamed(plain, "lead"), 0, 44100) < 0.999);
	// ほかのグループは変わらない
	CHECK(sameBits(stemNamed(narrow, "bass").samples, stemNamed(plain, "bass").samples));

	// hpf: 低域が減って、高域は同じ
	const ModernSong::Result cut = renderText(std::string(HEAD) + "#group bass hpf=300\n" + tracks);
	const auto bassLow = [](const ModernSong::Result& r)
	{
		return toneAmplitude(monoOf(stemNamed(r, "bass")), 4096, 16384, 65.4, RATE);
	};
	INFO("bass fundamental " << bassLow(plain) << " -> " << bassLow(cut));
	CHECK(bassLow(cut) < 0.2 * bassLow(plain));

	// drive: 山が丸まる (ピークが下がる) のに、音量の目安の RMS はほぼ保たれる
	const ModernSong::Result driven = renderText(std::string(HEAD) + "#group bass drive=18\n" + tracks);
	const auto peak = [](const ModernSong::Result& r) { return peakOfStereo(stemNamed(r, "bass")); };
	INFO("bass peak " << peak(plain) << " -> " << peak(driven));
	CHECK(peak(driven) < peak(plain));
	CHECK_FALSE(sameBits(stemNamed(driven, "bass").samples, stemNamed(plain, "bass").samples));

	// 書いたグループ以外とステムの和: ミックスはステムの和のまま
	for (std::size_t i = 0; i < driven.mix.samples.size(); ++i)
	{
		REQUIRE(driven.mix.samples[i] == stemNamed(driven, "bass").samples[i] + stemNamed(driven, "lead").samples[i]);
	}
}

TEST_CASE("Group effects do not feed the sends", "[mix][group][modern]")
{
	const std::string tracks = "#track a chip=synth voice=pad group=g send=reverb:70\nO3 L2 C G\n";
	const ModernSong::Result plain = renderText(std::string(HEAD) + tracks);
	const ModernSong::Result cut = renderText(std::string(HEAD) + "#group g hpf=500 drive=12 width=0\n" + tracks);
	CHECK(sameBits(stemNamed(cut, "send_reverb").samples, stemNamed(plain, "send_reverb").samples));
	CHECK_FALSE(sameBits(stemNamed(cut, "g").samples, stemNamed(plain, "g").samples));
}

TEST_CASE("Master directives set up the chain, and off removes it", "[mix][directive][modern]")
{
	const std::string tracks = "#track a chip=synth voice=saw-bass group=g\nO2 L4 C C G G\n";
	const ModernSong::Result plain = renderText(std::string(HEAD) + tracks);
	// 書いて off にしたものは、書かなかったのと 1 ビットも違わない
	const ModernSong::Result off = renderText(std::string(HEAD) + "#eq low=3\n#eq off\n#compressor\n#compressor off\n" + tracks);
	CHECK(sameBits(off.mix.samples, plain.mix.samples));
	CHECK(off.compressorReductionDb == 0.0f);

	const ModernSong::Result eq = renderText(std::string(HEAD) + "#eq low=6 lowfreq=150\n" + tracks);
	CHECK_FALSE(sameBits(eq.mix.samples, plain.mix.samples));
	const auto low = [](const ModernSong::Result& r) { return toneAmplitude(monoOf(r.mix), 4096, 16384, 65.4, RATE); };
	CHECK(low(eq) > 1.5 * low(plain));

	const ModernSong::Result comp = renderText(std::string(HEAD) + "#compressor threshold=-30 ratio=3 attack=10 release=120\n" + tracks);
	INFO("reduction " << comp.compressorReductionDb);
	CHECK(comp.compressorReductionDb < -2.0);
	CHECK(peakOfStereo(comp.mix) < peakOfStereo(plain.mix));

	auto parsed = ModernSongScript::parse("#master monolow=100 drive=4 gain=-1\n#eq low=2 mid=-1 high=3 midq=1.2\n"
		"#compressor ratio=2.5 release=auto beats=0.25 makeup=1\n#group g hpf=40 drive=3 width=0.7\n");
	REQUIRE(parsed.ok());
	const MasterFxSettings& fx = parsed.song.options().masterFx;
	REQUIRE(fx.monoLowHz.has_value());
	CHECK(*fx.monoLowHz == 100.0f);
	REQUIRE(fx.driveDb.has_value());
	REQUIRE(fx.eq.has_value());
	CHECK(fx.eq->midQ == 1.2f);
	REQUIRE(fx.compressor.has_value());
	CHECK(fx.compressor->releaseMs == 0.0f);
	CHECK(fx.compressor->releaseBeats == 0.25f);
	REQUIRE(parsed.song.groups().size() == 1);
	CHECK(parsed.song.groups()[0].hpfHz == 40.0f);
	CHECK(*parsed.song.groups()[0].width == 0.7f);
	CHECK(*parsed.song.groups()[0].driveDb == 3.0f);

	for (const char* bad : {"#master monolow=5\n", "#eq low=40\n", "#eq midq=0\n", "#compressor ratio=0.5\n", "#compressor release=slow\n",
			"#group g hpf=-3\n", "#group g width=9\n", "#group g drive=abc\n"})
	{
		INFO(bad);
		CHECK(ModernSongScript::parse(bad).errors.size() == 1);
	}
}

TEST_CASE("A group written on several lines keeps what the earlier lines set", "[mix][directive][modern]")
{
	auto parsed = ModernSongScript::parse("#group bass gain=-2 hpf=40\n#group bass drive=6\n#group bass width=0.5\n");
	REQUIRE(parsed.ok());
	REQUIRE(parsed.song.groups().size() == 1);
	const ModernSong::GroupSpec& g = parsed.song.groups()[0];
	CHECK(g.gainDb == 0.0f);   // gain は従来どおり、書かない行で 0 dB に戻る
	CHECK(g.hpfHz == 40.0f);
	CHECK(*g.driveDb == 6.0f);
	CHECK(*g.width == 0.5f);

	auto withGain = ModernSongScript::parse("#group bass hpf=40\n#group bass gain=-3 drive=6\n");
	REQUIRE(withGain.ok());
	CHECK(withGain.song.groups()[0].gainDb == -3.0f);
	CHECK(withGain.song.groups()[0].hpfHz == 40.0f);
}

TEST_CASE("Frequencies near the Nyquist frequency are refused at render time", "[mix][directive][modern]")
{
	const std::string track = "#track a chip=synth voice=pad group=g\nO4 L8 C E G\n";
	const auto render = [&](const std::string& directives)
	{
		auto parsed = ModernSongScript::parse(std::string(HEAD) + directives + track);
		REQUIRE(parsed.ok());
		return parsed.song.render();
	};
	CHECK_THROWS_AS(render("#rate 22050\n#eq high=2 highfreq=15000\n"), std::invalid_argument);
	// ストリーミングも同じ検査を通る
	auto streamed = ModernSongScript::parse(std::string(HEAD) + "#rate 22050\n#eq high=2 highfreq=15000\n" + track);
	REQUIRE(streamed.ok());
	CHECK_THROWS_AS(ModernSongStream(streamed.song), std::invalid_argument);
	// 指示の範囲 (hpf は 2000 Hz まで) では届かない値は、API で渡したときに止める
	const auto renderWith = [&](auto&& configure)
	{
		auto parsed = ModernSongScript::parse(std::string(HEAD) + "#rate 22050\n" + track);
		REQUIRE(parsed.ok());
		configure(parsed.song);
		return parsed.song.render();
	};
	CHECK_THROWS_AS(renderWith([](ModernSong& s) { ModernSong::GroupSpec g; g.name = "g"; g.hpfHz = 12000.0f; s.addGroup(g); }), std::invalid_argument);
	CHECK_THROWS_AS(renderWith([](ModernSong& s) { s.options().stereoReverb = StereoReverbSettings{}; s.options().stereoReverb->hpfHz = 11000.0f; }), std::invalid_argument);
	CHECK_THROWS_AS(renderWith([](ModernSong& s) { s.options().masterFx.monoLowHz = 11000.0f; }), std::invalid_argument);
	// 0 dB のバンドは周波数を使わない
	CHECK_NOTHROW(render("#rate 22050\n#eq low=2\n"));
	CHECK_NOTHROW(render("#rate 22050\n#eq low=2 highfreq=15000\n"));
	CHECK_NOTHROW(render("#eq high=2 highfreq=15000\n"));
}

TEST_CASE("Mix chain matches the streaming output for any chunk size", "[mix][stream][modern]")
{
	const std::string text = std::string(
		"#tempo 132\n#loop 2\n#limiter ceiling=-4 release=60\n#master gain=4 width=1.2 monolow=110 drive=3\n#tail 0.5\n"
		"#eq low=3 mid=-1.5 high=2\n#compressor threshold=-26 ratio=2.5 attack=25 release=auto\n"
		"#reverb type=plate hpf=200\n#delay beats=0.75 pingpong=on\n"
		"#duck target=bass by=kick depth=-8 attack=3 release=140\n"
		"#group kick gain=2 drive=6\n#group bass hpf=30 drive=9 width=0.6\n#group pad gain=-3 width=1.4 hpf=120\n"
		"#track kick chip=drums drum=kick group=kick\nO4 L4 [CCCC]2\n"
		"#track bass chip=synth voice=saw-bass group=bass send=delay:20\nO2 L8 [C C >C< C]2 $ T150 [A- A- >A-< A-]2\n"
		"#track pad chip=synth voice=supersaw group=pad send=reverb:50\nO4 'CEG'1 'ACE'1\n"
		"#track lead chip=opm voice=lead pan=left group=lead\nO5 L8 E G A B >C4 <B A G E4 R4\n");
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100);
	CHECK(batch.compressorReductionDb < -0.5f);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(512), fixedChunk(1000), randomChunks(11, 900), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
		CHECK(stream.compressorReductionDb() == batch.compressorReductionDb);
		CHECK(stream.limiterReductionDb() == batch.limiterReductionDb);
	}
}

TEST_CASE("Mix example songs lint clean, render the recorded PCM and stream the same bits", "[mix][examples][hash][modern]")
{
	for (const char* name : {"stereo_space", "mix_chain"})
	{
		std::ifstream in(std::string(MITIRU_MML_EXAMPLES_DIR) + "/" + name + ".mml", std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		INFO(name);
		REQUIRE(!text.empty());

		const SongValidation lint = MmlValidator::validateSong(text);
		for (const auto& d : lint.diagnostics)
		{
			FAIL_CHECK(d.text());
		}

		auto parsed = ModernSongScript::parse(text);
		REQUIRE(parsed.ok());
		const ModernSong::Result result = parsed.song.render();
		const PcmBuffer pcm = result.toPcm16(true);
		const std::string hash = hashPcm16(pcm);
		std::cout << "example " << name << " " << pcm.size() / 2 << " " << hash << std::endl;
		CHECK(hash == hashPcm16(parsed.song.render().toPcm16(true)));
		CHECK(peakOfStereo(result.mix) > 0.05);
		CHECK(peakOfStereo(result.mix) <= 0.9999);
		CHECK(stereoCorrelation(stemNamed(result, "send_reverb"), 0, result.mix.frames()) < 0.8);

		const ModernHashEntry* expected = findModernHash(name);
		if (expected == nullptr)
		{
			FAIL_CHECK("no recorded hash for " << name);
		}
		else
		{
			CHECK(expected->frames == pcm.size() / 2);
			CHECK(expected->sha256 == hash);
		}

		ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, randomChunks(5, 1500)), result.mix.samples));
		if (std::string(name) == "mix_chain")
		{
			CHECK(result.compressorReductionDb < -0.2f);
		}
	}
}
