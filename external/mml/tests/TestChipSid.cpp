/// @file TestChipSid.cpp
/// @brief SID (SidDevice、SidDriver) の検査

#include <catch2/catch_test_macros.hpp>

#include "ChipPeriodCheck.hpp"
#include "NewChipCheck.hpp"

#include <mitiru_mml/SidDriver.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::unique_ptr<MultiChipSequencer> buildTestSong()
{
	return buildSong(std::make_unique<SidDriver>(), SID_SONG, std::size(SID_SONG));
}

/// @brief 声 voice の周波数、コントロール、ADSR を直に書く (パルス幅は 50%)。ゲートは立てる
void startVoice(SidDevice& device, int voice, std::uint32_t frequency, std::uint32_t control,
	std::uint32_t attackDecay, std::uint32_t sustainRelease)
{
	const auto base = static_cast<std::uint32_t>(voice) * SidDevice::VOICE_SPAN;
	device.write(0, base + SidDevice::FREQ_LO, frequency & 0xFFu);
	device.write(0, base + SidDevice::FREQ_HI, frequency >> 8);
	device.write(0, base + SidDevice::PULSE_HI, 0x08);
	device.write(0, base + SidDevice::ATTACK_DECAY, attackDecay);
	device.write(0, base + SidDevice::SUSTAIN_RELEASE, sustainRelease);
	device.write(0, base + SidDevice::CONTROL, control | SidDevice::GATE);
}

/// @brief 声 0 だけが鳴るようにする (声 1 と 2 は音量 0。声 2 の位相は進み続ける)
void silenceOtherVoices(SidDevice& device)
{
	device.write(0, SidDevice::VOICE_GAIN + 1, 0);
	device.write(0, SidDevice::VOICE_GAIN + 2, 0);
	device.write(0, SidDevice::MODE_VOLUME, 0x0F);
}

[[nodiscard]] std::vector<double> measureMono(SidDevice& device, double seconds)
{
	return deviceMono(device, seconds, device.nativeRate() / 25000);
}

} // namespace

TEST_CASE("SidDriver pitch follows the 16 bit frequency register", "[mml][sid][pitch]")
{
	SidDriver driver;
	for (int key = 36; key <= 96; ++key)
	{
		const int value = SidDriver::keyToFrequency(key);
		const double chipHz = SidDriver::frequencyToHz(value);
		const double ideal = keyHz(key);
		INFO("key " << key << " register " << value << " chip " << chipHz << " ideal " << ideal);
		REQUIRE(std::abs(centsBetween(chipHz, ideal)) <= quantizationBoundCents(value) + 0.01);
		const DriverTone t = measureNote(driver, 0, key, 3); // triangle
		REQUIRE(std::abs(centsBetween(t.peakHz, chipHz)) <= 0.3);
	}
	REQUIRE(SidDriver::keyToFrequency(69) == 7493);
}

TEST_CASE("SidDriver pitch is the same on all three voices and on the 8580", "[mml][sid][pitch]")
{
	SidDriver driver;
	const double first = measureNote(driver, 0, 69, 3).peakHz;
	for (int channel = 1; channel < SidDriver::CHANNELS; ++channel)
	{
		INFO("channel " << channel);
		REQUIRE(std::abs(centsBetween(measureNote(driver, channel, 69, 3).peakHz, first)) <= 0.3);
	}
	SidDriver driver8580(SidModel::Mos8580);
	REQUIRE(std::abs(centsBetween(measureNote(driver8580, 0, 69, 3).peakHz, first)) <= 0.3);
	REQUIRE(std::string(driver8580.device().name()) == "MOS 8580");
	REQUIRE(std::string(driver.device().name()) == "MOS 6581");
}

TEST_CASE("SidDriver volume zero is silent, volume is linear, and note off leaves only the release", "[mml][sid]")
{
	SidDriver driver;
	REQUIRE(measureNote(driver, 0, 57, 3, 0).rmsDb < -80.0);
	const double v15 = measureNote(driver, 0, 57, 3, 15).rmsDb;
	const double v5 = measureNote(driver, 0, 57, 3, 5).rmsDb;
	REQUIRE(v15 > -30.0);
	REQUIRE(std::abs((v15 - v5) - 20.0 * std::log10(3.0)) < 0.1);

	// triangle のリリースは R4 で、全部下がるのに約 0.11 秒。0.4 秒あとには消えている
	driver.reset();
	driver.setVoice(0, 3);
	driver.setVolume(0, 15);
	driver.noteOn(0, 57, 15);
	driver.noteOff(0);
	REQUIRE(measureSounding(driver, 0.4).rmsDb < -70.0);
}

TEST_CASE("SidDevice envelope follows the attack, decay, sustain and release settings", "[mml][sid]")
{
	const auto levelAfter = [](SidDevice& device, double seconds)
	{
		static_cast<void>(deviceRms(device, framesFor(device, seconds)));
		return device.envelopeLevel(0);
	};
	// アタック 0 (2 ms) は、すぐ 255 になる
	{
		SidDevice device;
		device.write(0, SidDevice::MODE_VOLUME, 0x0F);
		startVoice(device, 0, 7493, SidDevice::PULSE, 0x00, 0xF0);
		REQUIRE(levelAfter(device, 0.004) == 255);
	}
	// アタック 8 (100 ms) は、50 ms で半分あたり
	{
		SidDevice device;
		device.write(0, SidDevice::MODE_VOLUME, 0x0F);
		startVoice(device, 0, 7493, SidDevice::PULSE, 0x80, 0xF0);
		const int half = levelAfter(device, 0.05);
		REQUIRE(half > 100);
		REQUIRE(half < 155);
		REQUIRE(levelAfter(device, 0.1) == 255);
	}
	// サステイン 8 は 136 (8 * 17) で止まる
	{
		SidDevice device;
		device.write(0, SidDevice::MODE_VOLUME, 0x0F);
		startVoice(device, 0, 7493, SidDevice::PULSE, 0x03, 0x80);
		REQUIRE(levelAfter(device, 1.0) == 136);
		REQUIRE(levelAfter(device, 0.5) == 136);
	}
	// ゲートを下げるとリリースで 0 まで下がる (R5 = 220 サイクル × 指数の係数)
	{
		SidDevice device;
		device.write(0, SidDevice::MODE_VOLUME, 0x0F);
		startVoice(device, 0, 7493, SidDevice::PULSE, 0x00, 0xF5);
		REQUIRE(levelAfter(device, 0.02) == 255);
		device.write(0, SidDevice::CONTROL, SidDevice::PULSE);
		const int soon = levelAfter(device, 0.02);
		REQUIRE(soon < 255);
		REQUIRE(soon > 0);
		REQUIRE(levelAfter(device, 1.0) == 0);
	}
}

TEST_CASE("SidDevice noise, filter and synchronisation change the sound the way the registers say", "[mml][sid]")
{
	const double rate = static_cast<double>(SidDevice().nativeRate()) / static_cast<double>(SidDevice().nativeRate() / 25000);

	// ノイズは音程の山を持たず、サンプルが広く散らばる
	{
		SidDevice device;
		device.write(0, SidDevice::MODE_VOLUME, 0x0F);
		startVoice(device, 0, 20000, SidDevice::NOISE, 0x00, 0xF0);
		const auto mono = measureMono(device, 1.0);
		double sum = 0.0;
		for (const double v : mono)
		{
			sum += v * v;
		}
		REQUIRE(std::sqrt(sum / static_cast<double>(mono.size())) > 0.01);
	}

	// ローパスは高い倍音を削り、ハイパスは基音を削る。8580 と 6581 でカットオフの曲線が違う
	{
		const auto saw = [&](std::uint32_t modeBits, std::uint32_t cutoff, SidModel model)
		{
			SidDevice device(model);
			device.write(0, SidDevice::FILTER_LO, cutoff & 7u);
			device.write(0, SidDevice::FILTER_HI, cutoff >> 3);
			device.write(0, SidDevice::FILTER_ROUTE, 0x01);
			device.write(0, SidDevice::MODE_VOLUME, (modeBits << 4) | 0x0F);
			startVoice(device, 0, 3746, SidDevice::SAWTOOTH, 0x00, 0xF0); // 220 Hz
			static_cast<void>(deviceRms(device, framesFor(device, 0.05)));
			return measureMono(device, 0.9);
		};
		const auto energy = [&](const std::vector<double>& x, double lowHz, double highHz)
		{
			double total = 0.0;
			for (double hz = lowHz; hz <= highHz; hz += 110.0)
			{
				const double m = spectrumAt(x, hz, rate);
				total += m * m;
			}
			return total;
		};
		const auto open = saw(1, 2047, SidModel::Mos8580);       // ローパスが全開 (12 kHz): ほぼ素通し
		const auto closed = saw(1, 100, SidModel::Mos8580);       // ローパスが約 0.6 kHz
		REQUIRE(energy(closed, 2200.0, 8800.0) < energy(open, 2200.0, 8800.0) * 0.05);
		REQUIRE(energy(closed, 220.0, 220.0) > energy(open, 220.0, 220.0) * 0.1);
		const auto high = saw(4, 100, SidModel::Mos8580);         // ハイパス (約 0.6 kHz)
		REQUIRE(energy(high, 220.0, 220.0) < energy(open, 220.0, 220.0) * 0.1);
		REQUIRE(energy(high, 2200.0, 8800.0) > energy(open, 2200.0, 8800.0) * 0.3);
		REQUIRE(SidDevice::cutoffToHz(SidModel::Mos8580, 1024) > SidDevice::cutoffToHz(SidModel::Mos6581, 1024) * 1.5);
		REQUIRE(std::abs(SidDevice::cutoffToHz(SidModel::Mos8580, 2047) - SidDevice::cutoffToHz(SidModel::Mos6581, 2047)) < 1.0e-6);
	}

	// ハードシンク: 声 0 (330 Hz 相当) が声 2 (220 Hz) に同期すると、声 2 の周期 (220 Hz) の線が現れる
	{
		const auto render = [&](bool sync)
		{
			SidDevice device;
			silenceOtherVoices(device); // 声 2 は音量 0 にして、同期の合図だけにする
			startVoice(device, 2, 3746, SidDevice::SAWTOOTH, 0x00, 0xF0); // 220 Hz
			startVoice(device, 0, 5619 + 600, SidDevice::SAWTOOTH | (sync ? SidDevice::SYNC : 0u), 0x00, 0xF0);
			static_cast<void>(deviceRms(device, framesFor(device, 0.05)));
			return measureMono(device, 0.9);
		};
		const double with = spectrumAt(render(true), 220.0, rate);
		const double without = spectrumAt(render(false), 220.0, rate);
		INFO("with " << with << " without " << without);
		REQUIRE(with > without * 5.0);
	}
}

TEST_CASE("SidDriver presets sound, and bass and brass go through the filter", "[mml][sid]")
{
	SidDriver driver;
	for (int preset = 0; preset < SidDriver::PRESETS; ++preset)
	{
		INFO("preset " << preset);
		const DriverTone t = measureNote(driver, 0, 48, preset, 15);
		if (preset != 4 && preset != 8) // noise と pluck は S0 の打楽器なので、測る区間では消えている
		{
			REQUIRE(t.rmsDb > -50.0);
			REQUIRE(std::abs(centsBetween(t.peakHz, keyHz(48))) <= 40.0); // フィルターと倍音で山が基音から動くことがあるので、粗く見る
		}
	}
	// pluck (S0) は鳴らし続けると減衰して小さくなる
	driver.reset();
	driver.setVoice(0, 8);
	driver.setVolume(0, 15);
	driver.noteOn(0, 60, 15);
	const double early = measureSounding(driver, 0.0).rmsDb;
	std::vector<float> skip(2 * static_cast<std::size_t>(driver.device().nativeRate()));
	driver.device().generate(skip.data(), driver.device().nativeRate());
	const double late = measureSounding(driver, 0.0).rmsDb;
	REQUIRE(late < early - 20.0);
}

TEST_CASE("SidDevice saves and restores its state", "[mml][sid]")
{
	checkSaveRestore<SidDriver>();
}

TEST_CASE("SidDriver song renders the same PCM every time and matches the recorded hash", "[mml][sid][hash]")
{
	checkSongHash("sid_song", &buildTestSong);
	checkTextSongHash(toSongText("sid", SID_SONG), "sid_song");
	checkTextSongHash(toSongText("sid8580", SID_SONG), "sid8580_song");
}

TEST_CASE("SidDriver song is not silent and stays under full scale", "[mml][sid]")
{
	checkSongAudible(&buildTestSong);
}

TEST_CASE("SidDriver song streams the same bits as render()", "[mml][sid][stream]")
{
	auto seq = buildTestSong();
	checkStreamEqualsBatch(*seq);
}

TEST_CASE("Print SidDriver hash", "[.emit]")
{
	auto seq = buildTestSong();
	const RenderedHash h = hashRender(*seq);
	std::cout << "EMIT {\"sid_song\", " << h.frames << "u, \"" << h.sha256 << "\"},\n";
	const auto result = ChipSong::build(toSongText("sid8580", SID_SONG));
	const RenderedHash h2 = hashRender(*result.sequencer);
	std::cout << "EMIT {\"sid8580_song\", " << h2.frames << "u, \"" << h2.sha256 << "\"},\n";
}

TEST_CASE("Print SidDriver pitch table", "[.report]")
{
	std::cout << "REPORT sid key idealHz register chipHz measuredHz centsVs12TET\n";
	SidDriver driver;
	for (int key = 36; key <= 96; ++key)
	{
		const int value = SidDriver::keyToFrequency(key);
		const DriverTone t = measureNote(driver, 0, key, 3);
		std::cout << "REPORT sid " << key << " " << keyHz(key) << " " << value << " "
			<< SidDriver::frequencyToHz(value) << " " << t.peakHz << " " << centsBetween(t.peakHz, keyHz(key)) << "\n";
	}
}
