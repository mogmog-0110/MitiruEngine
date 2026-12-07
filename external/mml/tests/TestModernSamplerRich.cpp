/// @file TestModernSamplerRich.cpp
/// @brief サンプラーの質と表現の検査: 24bit (sm24)、SF3 (Ogg Vorbis)、サステインペダル、アタックとサステインの上書き、
///        チャンネルのカットオフ、ベロシティによるカットオフ。測った数字は INFO と標準出力に残す。

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "SamplerRigTools.hpp"
#include "SyntheticOgg.hpp"
#include "SyntheticSf2Rich.hpp"

#include <mitiru_mml/Sf2File.hpp>

#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::shared_ptr<const Sf2File> loadBytes(const std::vector<std::uint8_t>& bytes)
{
	auto sf = std::make_shared<Sf2File>();
	REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
	return sf;
}

/// @brief 周期 100 サンプルの繰り返しを 2000 サンプルのループにした 1 ゾーンの SF2。原音は A4 (441 Hz にほぼ一致)
RichSample loopSample(const std::vector<std::int16_t>& pcm)
{
	RichSample s;
	s.pcm = pcm;
	s.loopStart = 0;
	s.loopEnd = static_cast<std::uint32_t>(pcm.size());
	return s;
}

std::vector<std::int16_t> sawPcm()
{
	std::vector<std::int16_t> pcm;
	for (int i = 0; i < 2000; ++i)
	{
		pcm.push_back(static_cast<std::int16_t>(std::lround(16000.0 * (2.0 * static_cast<double>(i % 100) / 100.0 - 1.0))));
	}
	return pcm;
}

std::vector<std::int16_t> sinePcm(double amplitude)
{
	std::vector<std::int16_t> pcm;
	for (int i = 0; i < 2000; ++i)
	{
		pcm.push_back(static_cast<std::int16_t>(std::lround(idealSine(i, 100, amplitude))));
	}
	return pcm;
}

std::shared_ptr<const Sf2File> sineSoundFont()
{
	return loadBytes(buildRichSf2({loopSample(sinePcm(20000.0))}, {RichZone{}}));
}

std::shared_ptr<const Sf2File> sawSoundFont()
{
	return loadBytes(buildRichSf2({loopSample(sawPcm())}, {RichZone{}}));
}

/// @brief 理想の正弦波に最小二乗で合わせた残りの、信号に対するエネルギー (dB)
double residualDb(const std::vector<float>& out, std::size_t from, std::size_t count, int period)
{
	double xy = 0.0;
	double yy = 0.0;
	for (std::size_t i = 0; i < count; ++i)
	{
		const double ideal = idealSine(static_cast<int>((from + i) % static_cast<std::size_t>(period)), period, 1.0);
		xy += static_cast<double>(out[from + i]) * ideal;
		yy += ideal * ideal;
	}
	const double scale = xy / yy;
	double err = 0.0;
	double sig = 0.0;
	for (std::size_t i = 0; i < count; ++i)
	{
		const double ideal = scale * idealSine(static_cast<int>((from + i) % static_cast<std::size_t>(period)), period, 1.0);
		const double d = static_cast<double>(out[from + i]) - ideal;
		err += d * d;
		sig += ideal * ideal;
	}
	return toDb(err / sig);
}

std::vector<float> playOnce(const std::shared_ptr<const Sf2File>& sf, int key, int velocity, double seconds)
{
	SamplerRig rig(sf);
	rig.noteOn(key, velocity);
	rig.runUntil(seconds);
	return rig.mono;
}

} // namespace

TEST_CASE("sm24 raises the sampler's quantization floor by about 48 dB", "[sampler][sm24][rich]")
{
	constexpr double AMPLITUDE = 1.0 / 1024.0;   // 16bit で 32 段。量子化の雑音が目立つ小ささ
	RichSample deep;
	RichSample shallow;
	for (int i = 0; i < 2000; ++i)
	{
		const double ideal = idealSine(i, 100, AMPLITUDE);
		const auto v24 = static_cast<std::int32_t>(std::lround(ideal * 8388608.0));
		deep.pcm.push_back(static_cast<std::int16_t>(v24 >> 8));
		deep.low8.push_back(static_cast<std::uint8_t>(v24 & 0xFF));
		shallow.pcm.push_back(static_cast<std::int16_t>(std::lround(ideal * 32768.0)));
	}
	deep.loopEnd = shallow.loopEnd = 2000;

	const auto deepFont = loadBytes(buildRichSf2({deep}, {RichZone{}}));
	const auto shallowFont = loadBytes(buildRichSf2({shallow}, {RichZone{}}));
	REQUIRE(deepFont->has24bit());
	REQUIRE_FALSE(shallowFont->has24bit());

	// 読み込んだ値が 24bit の値そのもの (float の仮数に収まるので丸めない)
	const MultiSampleInstrument inst = deepFont->buildInstrument(0, 44100);
	REQUIRE(inst.zones().size() == 1);
	const auto& data = inst.zones()[0].voice.samples();
	REQUIRE(data.size() == 2000);
	for (int i = 0; i < 2000; ++i)
	{
		const auto v24 = (static_cast<std::int32_t>(deep.pcm[static_cast<std::size_t>(i)]) * 256) + deep.low8[static_cast<std::size_t>(i)];
		REQUIRE(data[static_cast<std::size_t>(i)] == static_cast<float>(v24) / 8388608.0f);
	}

	const auto deepOut = playOnce(deepFont, 69, 100, 0.6);
	const auto shallowOut = playOnce(shallowFont, 69, 100, 0.6);
	const double deepDb = residualDb(deepOut, 22050, 4400, 100);
	const double shallowDb = residualDb(shallowOut, 22050, 4400, 100);
	std::cout << "sm24 residual: 24bit " << deepDb << " dB, 16bit " << shallowDb << " dB, difference " << (shallowDb - deepDb) << " dB" << std::endl;
	CHECK(shallowDb > -45.0);
	CHECK(shallowDb < -30.0);
	CHECK(deepDb < -80.0);
	CHECK(shallowDb - deepDb > 40.0);
}

TEST_CASE("An sm24 chunk of zeros gives the same output as a 16bit file", "[sampler][sm24][rich]")
{
	RichSample plain = loopSample(sawPcm());
	RichSample padded = plain;
	padded.low8.assign(plain.pcm.size(), 0);
	const auto plainFont = loadBytes(buildRichSf2({plain}, {RichZone{}}));
	const auto paddedFont = loadBytes(buildRichSf2({padded}, {RichZone{}}));
	REQUIRE(paddedFont->has24bit());
	const auto a = playOnce(plainFont, 64, 100, 0.3);
	const auto b = playOnce(paddedFont, 64, 100, 0.3);
	REQUIRE(a.size() == b.size());
	CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

namespace
{

/// @brief SF3: 441 Hz の正弦波の Ogg を持つサンプル (ループは展開後の先頭からの位置)
RichSample oggSample()
{
	RichSample s;
	s.name = "OggSine";
	s.ogg.assign(sineOgg().begin(), sineOgg().end());
	s.loopStart = 0;
	s.loopEnd = 4400;
	return s;
}

/// @brief 同じ正弦波を 16bit の PCM で持つサンプル (Ogg の元の波形)
RichSample referenceSample()
{
	RichSample s;
	s.name = "RefSine";
	for (int i = 0; i < SINE_OGG_FRAMES; ++i)
	{
		s.pcm.push_back(static_cast<std::int16_t>(std::lround(idealSine(i, 100, 20000.0))));
	}
	s.loopStart = 0;
	s.loopEnd = 4400;
	return s;
}

} // namespace

TEST_CASE("SF3 samples are decoded when the file is loaded", "[sampler][sf3][rich]")
{
	const auto sf3 = loadBytes(buildRichSf2({oggSample()}, {RichZone{}}, true, 3));
	CHECK(sf3->decodedVorbisCount() == 1);
	CHECK(sf3->sampleBytes() == static_cast<std::size_t>(SINE_OGG_FRAMES) * 2);
	CHECK_FALSE(sf3->has24bit());

	const MultiSampleInstrument inst = sf3->buildInstrument(0, 44100);
	REQUIRE(inst.zones().size() == 1);
	const auto& voice = inst.zones()[0].voice;
	CHECK(voice.samples().size() == static_cast<std::size_t>(SINE_OGG_FRAMES));
	CHECK(voice.loopStart() == 0);
	CHECK(voice.loopEnd() == 4400);   // SF3 のループは先頭からの位置で、展開後も同じ
}

TEST_CASE("SF3 and SF2 play the same sound within the codec error", "[sampler][sf3][rich]")
{
	const auto sf3 = loadBytes(buildRichSf2({oggSample()}, {RichZone{}}, true, 3));
	const auto sf2 = loadBytes(buildRichSf2({referenceSample()}, {RichZone{}}));
	const auto fromSf3 = playOnce(sf3, 69, 100, 0.6);
	const auto fromSf2 = playOnce(sf2, 69, 100, 0.6);
	REQUIRE(fromSf3.size() == fromSf2.size());

	// 残りのエネルギー (SF3 の出力から SF2 の出力を引いた分の、SF2 に対する割合)
	double err = 0.0;
	double sig = 0.0;
	for (std::size_t i = 22050; i < 22050 + 4400; ++i)
	{
		const double d = static_cast<double>(fromSf3[i]) - static_cast<double>(fromSf2[i]);
		err += d * d;
		sig += static_cast<double>(fromSf2[i]) * static_cast<double>(fromSf2[i]);
	}
	const double errorDb = toDb(err / sig);
	// 基音 (441 Hz) の大きさの比と、基音の外のエネルギー (SF2 を理想の正弦波とみなして最小二乗の残り)
	const double sf2Floor = residualDb(fromSf2, 22050, 4400, 100);
	const double sf3Floor = residualDb(fromSf3, 22050, 4400, 100);
	const double ratio = rmsOf(fromSf3, 22050, 4400) / rmsOf(fromSf2, 22050, 4400);
	std::cout << "sf3 vs sf2: difference " << errorDb << " dB, SF2 floor " << sf2Floor << " dB, SF3 floor " << sf3Floor
		<< " dB, level ratio " << ratio << std::endl;
	CHECK(errorDb < -25.0);
	CHECK(ratio > 0.97);
	CHECK(ratio < 1.03);
	CHECK(sf3Floor < -25.0);
}

TEST_CASE("SF3 and SF2 samples can share one file, and the loop positions follow", "[sampler][sf3][rich]")
{
	RichSample ogg = oggSample();
	RichSample pcm = loopSample(sawPcm());
	RichZone low;
	low.sample = 0;
	low.keyHi = 59;
	RichZone high;
	high.sample = 1;
	high.keyLo = 60;
	const auto mixed = loadBytes(buildRichSf2({ogg, pcm}, {low, high}, true, 3));
	REQUIRE(mixed->decodedVorbisCount() == 1);
	const auto alone = loadBytes(buildRichSf2({pcm}, {RichZone{}}));
	// 同じ鍵 (原音の A4 から 3 半音上) を、混ぜたファイルの PCM と、PCM だけのファイルで鳴らす。ループの位置がずれると波形が違う
	const auto a = playOnce(mixed, 72, 100, 0.5);
	const auto b = playOnce(alone, 72, 100, 0.5);
	REQUIRE(a.size() == b.size());
	CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
	CHECK(peakOf(playOnce(mixed, 48, 100, 0.6), 22050, 4400) > 0.01);   // Ogg の側の鍵も鳴る
}

TEST_CASE("SF3 loading fails with a clear message when the decoded size is over the limit or the data is broken", "[sampler][sf3][rich]")
{
	const auto bytes = buildRichSf2({oggSample()}, {RichZone{}}, true, 3);
	{
		Sf2File limited;
		limited.setMaxDecodedBytes(1000);
		CHECK_FALSE(limited.loadFromMemory(bytes.data(), bytes.size()));
		CHECK(limited.error().find("exceeds limit") != std::string::npos);
	}
	{
		RichSample broken = oggSample();
		broken.ogg[0] = 'X';   // "OggS" の頭を壊す
		const auto bad = buildRichSf2({broken}, {RichZone{}}, true, 3);
		Sf2File file;
		CHECK_FALSE(file.loadFromMemory(bad.data(), bad.size()));
		CHECK(file.error().find("cannot decode Vorbis") != std::string::npos);
	}
	{
		RichSample truncated = oggSample();
		truncated.ogg.resize(100);   // ヘッダーの途中で切れる
		const auto bad = buildRichSf2({truncated}, {RichZone{}}, true, 3);
		Sf2File file;
		CHECK_FALSE(file.loadFromMemory(bad.data(), bad.size()));
	}
}

TEST_CASE("The sustain pedal holds the release until it is lifted", "[sampler][pedal][rich]")
{
	const auto font = sineSoundFont();
	const auto lastLoud = [](const std::vector<float>& x)
	{
		const double steady = rmsOf(x, frameOf(0.1), 2000);
		std::size_t last = 0;
		for (std::size_t at = 0; at + 100 <= x.size(); at += 100)
		{
			if (rmsOf(x, at, 100) > 0.5 * steady)
			{
				last = at;
			}
		}
		return static_cast<double>(last + 100) / SamplerRig::RATE;
	};

	SamplerRig plain(font);
	plain.noteOn(69, 100);
	plain.runUntil(0.2);
	plain.noteOff();
	plain.runUntil(0.8);

	SamplerRig pedal(font);
	pedal.write(SamplerDevice::REG_PEDAL, 1);
	pedal.noteOn(69, 100);
	pedal.runUntil(0.2);
	pedal.noteOff();
	pedal.runUntil(0.5);
	pedal.write(SamplerDevice::REG_PEDAL, 0);
	pedal.runUntil(0.8);

	const double plainEnd = lastLoud(plain.mono);
	const double pedalEnd = lastLoud(pedal.mono);
	std::cout << "pedal: sound ends at " << plainEnd << " s without the pedal, " << pedalEnd << " s with the pedal lifted at 0.5 s" << std::endl;
	CHECK(plainEnd == Catch::Approx(0.2).margin(0.006));
	CHECK(pedalEnd == Catch::Approx(0.5).margin(0.006));
	CHECK(rmsOf(pedal.mono, frameOf(0.3), 2000) > 0.5 * rmsOf(pedal.mono, frameOf(0.1), 2000));
	CHECK(rmsOf(pedal.mono, frameOf(0.6), 2000) < 1.0e-6);
}

TEST_CASE("Notes started while the pedal is down are released together when it is lifted", "[sampler][pedal][rich]")
{
	SamplerRig rig(sineSoundFont());
	rig.write(SamplerDevice::REG_PEDAL, 1);
	for (int i = 0; i < 3; ++i)
	{
		rig.noteOn(60 + i * 4, 100);
		rig.runUntil(0.1 * (i + 1) - 0.02);
		rig.noteOff();
		rig.runUntil(0.1 * (i + 1));
	}
	CHECK(rig.device.activeVoiceCount() == 3);
	rig.runUntil(0.5);
	CHECK(rig.device.activeVoiceCount() == 3);
	rig.write(SamplerDevice::REG_PEDAL, 0);
	rig.runUntil(0.6);
	CHECK(rig.device.activeVoiceCount() == 0);
}

TEST_CASE("The pedal leaves a song that never touches it unchanged", "[sampler][pedal][rich]")
{
	const auto font = sawSoundFont();
	SamplerRig a(font);
	SamplerRig b(font);
	b.write(SamplerDevice::REG_PEDAL, 1);
	b.write(SamplerDevice::REG_PEDAL, 0);   // 踏んで離しただけ。鳴っている音が無いので何も変わらない
	for (SamplerRig* rig : {&a, &b})
	{
		rig->noteOn(64, 90);
		rig->runUntil(0.2);
		rig->noteOff();
		rig->runUntil(0.5);
	}
	REQUIRE(a.mono.size() == b.mono.size());
	CHECK(std::memcmp(a.mono.data(), b.mono.data(), a.mono.size() * sizeof(float)) == 0);
}

TEST_CASE("Attack, decay and sustain overrides follow the written values", "[sampler][adsr][rich]")
{
	const auto font = sineSoundFont();
	const auto envelopeAt = [](const std::vector<float>& x, double level, double steady)
	{
		for (std::size_t at = 0; at + 100 <= x.size(); at += 50)
		{
			if (peakOf(x, at, 100) >= level * steady)
			{
				return static_cast<double>(at) / SamplerRig::RATE;
			}
		}
		return -1.0;
	};

	SamplerRig rig(font);
	rig.write(SamplerDevice::REG_ATTACK, 200);
	rig.noteOn(69, 100);
	rig.runUntil(1.0);
	const double steady = peakOf(rig.mono, frameOf(0.5), 4000);
	const double t10 = envelopeAt(rig.mono, 0.1, steady);
	const double t90 = envelopeAt(rig.mono, 0.9, steady);
	std::cout << "Xatk=200: 10% at " << t10 << " s, 90% at " << t90 << " s, rise " << (t90 - t10) << " s" << std::endl;
	CHECK(t90 - t10 == Catch::Approx(0.8 * 0.2).margin(0.008));

	SamplerRig fast(font);
	fast.noteOn(69, 100);
	fast.runUntil(1.0);
	CHECK(envelopeAt(fast.mono, 0.9, peakOf(fast.mono, frameOf(0.5), 4000)) < 0.01);   // 書かなければ SF2 の値 (約 1 ミリ秒)

	SamplerRig held(font);
	held.write(SamplerDevice::REG_DECAY, 100);
	held.write(SamplerDevice::REG_SUSTAIN, 50);
	held.noteOn(69, 100);
	held.runUntil(1.5);
	const double late = peakOf(held.mono, frameOf(1.2), 4000);
	const double reference = peakOf(fast.mono, frameOf(0.5), 4000);
	std::cout << "Xsus=50: level after the decay / level of the SF2 sustain = " << (late / reference) << std::endl;
	CHECK(late / reference == Catch::Approx(0.5).margin(0.02));
}

TEST_CASE("The channel cutoff darkens playing notes and leaves the sound alone when it is open", "[sampler][filter][rich]")
{
	const auto font = sawSoundFont();
	const auto share = [](const std::vector<float>& x) { return harmonicShare(x, 22000, 4400, 100, 5); };

	SamplerRig open(font);
	open.noteOn(69, 100);
	open.runUntil(0.6);

	SamplerRig dark(font);
	dark.write(SamplerDevice::REG_CUTOFF, 800);
	dark.noteOn(69, 100);
	dark.runUntil(0.6);

	SamplerRig swept(font);
	swept.noteOn(69, 100);
	swept.runUntil(0.2);
	swept.write(SamplerDevice::REG_CUTOFF, 800);   // 鳴っている音にも効く
	swept.runUntil(0.6);

	const double openDb = toDb(share(open.mono));
	const double darkDb = toDb(share(dark.mono));
	const double sweptDb = toDb(share(swept.mono));
	std::cout << "channel cutoff 800 Hz: share of 2.2 kHz and above " << openDb << " dB open, " << darkDb << " dB set before the note, "
		<< sweptDb << " dB set during the note" << std::endl;
	CHECK(darkDb < openDb - 10.0);
	CHECK(sweptDb < openDb - 10.0);

	// 写すだけで開けた場合 (鳴っている音が無い間に 20000 を書く) は、一度も書かない場合とビットまで同じ
	SamplerRig reopened(font);
	reopened.write(SamplerDevice::REG_CUTOFF, 800);
	reopened.write(SamplerDevice::REG_CUTOFF, 20000);
	reopened.noteOn(69, 100);
	reopened.runUntil(0.6);
	REQUIRE(reopened.mono.size() == open.mono.size());
	CHECK(std::memcmp(reopened.mono.data(), open.mono.data(), open.mono.size() * sizeof(float)) == 0);
}

TEST_CASE("Velocity to cutoff darkens soft notes, and the default modulators do not", "[sampler][velocity][rich]")
{
	const auto font = sawSoundFont();
	struct Case
	{
		const char* name;
		bool mods;
		int cut;
	};
	const Case cases[] = {{"plain, no velcut", false, 0}, {"mods=on, no velcut (SF2 default modulators only)", true, 0},
		{"plain, velcut 2400", false, 2400}, {"mods=on, velcut 2400", true, 2400}, {"plain, velcut 4800", false, 4800}, {"mods=on, velcut 4800", true, 4800}};
	double weakDb[6] = {};
	double strongDb[6] = {};
	for (int c = 0; c < 6; ++c)
	{
		for (const int velocity : {20, 127})
		{
			SamplerRig rig(font);
			rig.write(SamplerDevice::REG_MODS, cases[c].mods ? 1u : 0u);
			rig.write(SamplerDevice::REG_VELCUT, static_cast<std::uint32_t>(cases[c].cut));
			rig.noteOn(69, velocity);
			rig.runUntil(0.6);
			const double db = toDb(harmonicShare(rig.mono, 22000, 4400, 100, 5));
			(velocity == 20 ? weakDb : strongDb)[c] = db;
		}
		std::cout << "velocity to cutoff, " << cases[c].name << ": 2.2 kHz and above is " << weakDb[c] << " dB at velocity 20, "
			<< strongDb[c] << " dB at velocity 127" << std::endl;
	}
	// SF2 の既定のモジュレーター (ベロシティ → 減衰だけ) では、弱くしても音色は変わらない
	CHECK(weakDb[0] == Catch::Approx(strongDb[0]).margin(1.0e-3));
	CHECK(weakDb[1] == Catch::Approx(strongDb[1]).margin(1.0e-3));
	// velcut を書くと、弱いほど高域の割合が減る。plain と mods=on で同じ向き
	for (const int c : {2, 3, 4, 5})
	{
		CHECK(weakDb[c] < strongDb[c] - 0.05);
	}
	CHECK(weakDb[4] < strongDb[4] - 3.0);
	CHECK(weakDb[5] < strongDb[5] - 3.0);
	// 強い音 (ベロシティ 127) は、ほぼ開いたまま
	CHECK(strongDb[4] == Catch::Approx(strongDb[0]).margin(0.1));
}

TEST_CASE("The modulation envelope opens and closes the filter when Xmodenv is on", "[sampler][modenv][rich]")
{
	RichZone zone;
	zone.gens = {{8, 4800},     // 初期のカットオフ 131 Hz
		{11, 7200},             // モジュレーションエンベロープが、最大で 12000 セント (約 8.4 kHz) まで開く
		{28, -1586},            // ディケイ 0.4 秒
		{29, 1000}};            // 0 まで下がる
	const auto font = loadBytes(buildRichSf2({loopSample(sawPcm())}, {zone}));
	const auto share = [&font](bool mods, bool modEnv, std::size_t from)
	{
		SamplerRig rig(font);
		rig.write(SamplerDevice::REG_MODS, mods ? 1u : 0u);
		rig.write(SamplerDevice::REG_MODENV, modEnv ? 1u : 0u);
		rig.noteOn(69, 100);
		rig.runUntil(1.2);
		return toDb(harmonicShare(rig.mono, from, 1000, 100, 5));
	};
	const double earlyOn = share(true, true, 900);
	const double lateOn = share(true, true, frameOf(0.8));
	const double earlyOff = share(true, false, 900);
	const double lateOff = share(true, false, frameOf(0.8));
	const double plainEarly = share(false, true, 900);
	std::cout << "modulation envelope: share of 2.2 kHz and above, early / late " << earlyOn << " / " << lateOn << " dB with Xmodenv=on, "
		<< earlyOff << " / " << lateOff << " dB without, " << plainEarly << " dB when mods is off" << std::endl;
	CHECK(earlyOn > lateOn + 15.0);
	CHECK(earlyOn > earlyOff + 15.0);
	CHECK(lateOn == Catch::Approx(lateOff).margin(3.0));   // 閉じきったあとは、モジュレーションエンベロープが無いときと同じ暗さ
	CHECK(plainEarly == Catch::Approx(earlyOff).margin(1.0e-3));   // mods=on でなければ、Xmodenv は何もしない
}

TEST_CASE("The modulation envelope's release follows note off", "[sampler][modenv][rich]")
{
	RichZone zone;
	zone.gens = {{8, 4800}, {11, 7200}, {29, 0}, {30, 0}, {38, 1200}};   // サステインは最大のまま。リリースは 1 秒 (音量は 2 秒)
	const auto font = loadBytes(buildRichSf2({loopSample(sawPcm())}, {zone}));
	SamplerRig rig(font);
	rig.write(SamplerDevice::REG_MODS, 1);
	rig.write(SamplerDevice::REG_MODENV, 1);
	rig.noteOn(69, 100);
	rig.runUntil(0.3);
	const double held = harmonicShare(rig.mono, 12000, 1000, 100, 5);
	rig.noteOff();
	rig.runUntil(1.0);
	const double releasing = harmonicShare(rig.mono, frameOf(0.9), 1000, 100, 5);
	std::cout << "modulation envelope release: share before note off " << toDb(held) << " dB, 0.6 s after " << toDb(releasing) << " dB" << std::endl;
	CHECK(toDb(releasing) < toDb(held) - 6.0);
}
