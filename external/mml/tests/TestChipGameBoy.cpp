/// @file TestChipGameBoy.cpp
/// @brief Game Boy の APU (GbApuDevice、GbApuDriver) の検査

#include <catch2/catch_test_macros.hpp>

#include "ChipPeriodCheck.hpp"
#include "NewChipCheck.hpp"

#include <mitiru_mml/GbApuDriver.hpp>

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
	return buildSong(std::make_unique<GbApuDriver>(), GB_SONG, std::size(GB_SONG));
}

/// @brief 電源を入れ、左右とも全声を最大の音量で出す
void powerOn(GbApuDevice& device)
{
	device.write(0, GbApuDevice::NR52, 0x80);
	device.write(0, GbApuDevice::NR50, 0x77);
	device.write(0, GbApuDevice::NR51, 0xFF);
}

} // namespace

TEST_CASE("GbApuDriver pulse pitch follows the programmed divider", "[mml][gb][pitch]")
{
	GbApuDriver driver;
	checkPeriodChip(driver, GbApuDriver::PULSE_1, 0,
		[](int key) { return GbApuDriver::keyToPeriod(key, false); },
		[](int period) { return GbApuDriver::periodToHz(period, false); });
	REQUIRE(GbApuDriver::keyToPeriod(69, false) == 298);
}

TEST_CASE("GbApuDriver wave channel pitch follows the programmed divider", "[mml][gb][pitch]")
{
	GbApuDriver driver;
	checkPeriodChip(driver, GbApuDriver::WAVE, 0,
		[](int key) { return GbApuDriver::keyToPeriod(key, true); },
		[](int period) { return GbApuDriver::periodToHz(period, true); });
	// 波形メモリの 32 点は矩形波の 8 点の 4 倍ゆっくり進むので、同じ分周比なら 1 オクターブ低い
	REQUIRE(GbApuDriver::keyToPeriod(57, true) == GbApuDriver::keyToPeriod(69, false));
}

TEST_CASE("GbApuDriver second pulse channel plays the same pitch as the first", "[mml][gb][pitch]")
{
	GbApuDriver driver;
	const double first = measureNote(driver, GbApuDriver::PULSE_1, 69, 0).peakHz;
	const double second = measureNote(driver, GbApuDriver::PULSE_2, 69, 0).peakHz;
	REQUIRE(std::abs(centsBetween(first, second)) <= 0.3);
}

TEST_CASE("GbApuDriver volume zero and note off are silent, and duty changes the timbre", "[mml][gb]")
{
	GbApuDriver driver;
	REQUIRE(measureNote(driver, GbApuDriver::PULSE_1, 69, 0, 0).rmsDb < -80.0);
	REQUIRE(measureNote(driver, GbApuDriver::PULSE_1, 69, 0, 15).rmsDb > -30.0);

	for (const int channel : {GbApuDriver::PULSE_1, GbApuDriver::WAVE, GbApuDriver::NOISE})
	{
		driver.reset();
		driver.setVolume(channel, 15);
		driver.noteOn(channel, 69, 15);
		driver.noteOff(channel);
		INFO("channel " << channel);
		REQUIRE(measureSounding(driver, 0.4).rmsDb < -70.0);
	}

	const double duty50 = measureNote(driver, GbApuDriver::PULSE_1, 69, 0, 15).rmsDb;
	const double duty12 = measureNote(driver, GbApuDriver::PULSE_1, 69, 2, 15).rmsDb;
	REQUIRE(duty12 < duty50 - 1.0);
}

TEST_CASE("GbApuDriver pulse volume has 16 steps and the wave channel has 4", "[mml][gb]")
{
	GbApuDriver driver;
	const double v15 = measureNote(driver, GbApuDriver::PULSE_1, 69, 0, 15).rmsDb;
	const double v7 = measureNote(driver, GbApuDriver::PULSE_1, 69, 0, 7).rmsDb;
	REQUIRE(std::abs((v15 - v7) - 20.0 * std::log10(15.0 / 7.0)) < 0.5);

	const double w15 = measureNote(driver, GbApuDriver::WAVE, 57, 0, 15).rmsDb;
	const double w7 = measureNote(driver, GbApuDriver::WAVE, 57, 0, 7).rmsDb;
	const double w3 = measureNote(driver, GbApuDriver::WAVE, 57, 0, 3).rmsDb;
	REQUIRE(std::abs((w15 - w7) - 6.02) < 0.7);
	REQUIRE(std::abs((w15 - w3) - 12.04) < 1.2);
	// V10 以上は同じ 100%
	REQUIRE(std::abs(measureNote(driver, GbApuDriver::WAVE, 57, 0, 10).rmsDb - w15) < 0.01);
}

TEST_CASE("GbApuDriver noise and every wave preset make sound", "[mml][gb]")
{
	GbApuDriver driver;
	REQUIRE(measureNote(driver, GbApuDriver::NOISE, 72, 0, 15).rmsDb > -40.0);
	REQUIRE(measureNote(driver, GbApuDriver::NOISE, 72, 1, 15).rmsDb > -40.0);
	for (int preset = 0; preset < GbApuDriver::WAVE_PRESETS; ++preset)
	{
		const DriverTone t = measureNote(driver, GbApuDriver::WAVE, 57, preset, 15);
		INFO("preset " << preset);
		REQUIRE(t.rmsDb > -40.0);
		REQUIRE(std::abs(centsBetween(t.peakHz, GbApuDriver::periodToHz(GbApuDriver::keyToPeriod(57, true), true))) <= 0.3);
	}
}

TEST_CASE("GbApuDriver pan sends a voice to one side", "[mml][gb]")
{
	checkPanSplit<GbApuDriver>(GbApuDriver::PULSE_1, 69);
	checkPanSplit<GbApuDriver>(GbApuDriver::WAVE, 57);
	checkPanSplit<GbApuDriver>(GbApuDriver::NOISE, 72);
}

TEST_CASE("GbApuDevice length counter, envelope and sweep follow the register meaning", "[mml][gb]")
{
	// 長さ: 64 - 48 = 16 単位 (256 Hz) = 62.5 ms で止まる
	{
		GbApuDevice device;
		powerOn(device);
		device.write(0, GbApuDevice::NR12, 0xF0);
		device.write(0, GbApuDevice::NR11, 0x80 | 48);
		device.write(0, GbApuDevice::NR13, 0xD6);
		device.write(0, GbApuDevice::NR14, 0xC0 | 0x06);
		REQUIRE(device.channelEnabled(0));
		static_cast<void>(deviceRms(device, framesFor(device, 0.03)));
		REQUIRE(device.channelEnabled(0));
		static_cast<void>(deviceRms(device, framesFor(device, 0.07)));
		REQUIRE_FALSE(device.channelEnabled(0));
	}
	// エンベロープ: 音量 15 から 1/64 秒ごとに 1 下がり、約 0.23 秒で 0 になる
	{
		GbApuDevice device;
		powerOn(device);
		device.write(0, GbApuDevice::NR12, 0xF1);
		device.write(0, GbApuDevice::NR13, 0xD6);
		device.write(0, GbApuDevice::NR14, 0x86);
		const double early = deviceRms(device, framesFor(device, 0.05));
		static_cast<void>(deviceRms(device, framesFor(device, 0.07)));
		const double middle = deviceRms(device, framesFor(device, 0.05));
		static_cast<void>(deviceRms(device, framesFor(device, 0.2)));
		const double late = deviceRms(device, framesFor(device, 0.05));
		REQUIRE(early > middle * 1.5);
		REQUIRE(late < early * 0.01);
	}
	// スイープ: 周波数が上がり続けて 2047 を超えると声が止まる
	{
		GbApuDevice device;
		powerOn(device);
		device.write(0, GbApuDevice::NR10, 0x11);
		device.write(0, GbApuDevice::NR12, 0xF0);
		device.write(0, GbApuDevice::NR13, 0xF4);
		device.write(0, GbApuDevice::NR14, 0x81); // 500
		static_cast<void>(deviceRms(device, framesFor(device, 0.004)));
		REQUIRE(device.channelEnabled(0));
		static_cast<void>(deviceRms(device, framesFor(device, 0.1)));
		REQUIRE_FALSE(device.channelEnabled(0));
	}
}

TEST_CASE("GbApuDevice ignores register writes while powered off and reads wave RAM as written", "[mml][gb]")
{
	GbApuDevice device;
	device.write(0, GbApuDevice::NR12, 0xF0);
	device.write(0, GbApuDevice::NR13, 0xD6);
	device.write(0, GbApuDevice::NR14, 0x86);
	REQUIRE_FALSE(device.channelEnabled(0));
	REQUIRE(deviceRms(device, framesFor(device, 0.05)) == 0.0);

	// 電源を入れて波形メモリを矩形波にして鳴らす
	powerOn(device);
	for (std::uint32_t i = 0; i < 16; ++i)
	{
		device.write(0, GbApuDevice::WAVE_RAM + i, i < 8 ? 0xFF : 0x00);
	}
	device.write(0, GbApuDevice::NR30, 0x80);
	device.write(0, GbApuDevice::NR32, 0x20);
	device.write(0, GbApuDevice::NR33, 0x00);
	device.write(0, GbApuDevice::NR34, 0x84);
	REQUIRE(device.channelEnabled(2));
	REQUIRE(deviceRms(device, framesFor(device, 0.1)) > 0.05);
	REQUIRE_FALSE(device.channelEnabled(-1));
	REQUIRE_FALSE(device.channelEnabled(4));

	// 電源を切ると全部止まる
	device.write(0, GbApuDevice::NR52, 0x00);
	REQUIRE_FALSE(device.channelEnabled(2));
	static_cast<void>(deviceRms(device, framesFor(device, 0.4))); // 直流除去の尾が消えるのを待つ
	REQUIRE(deviceRms(device, framesFor(device, 0.05)) < 0.001);
}

TEST_CASE("GbApuDevice saves and restores its state", "[mml][gb]")
{
	checkSaveRestore<GbApuDriver>();
}

TEST_CASE("GbApuDriver song renders the same PCM every time and matches the recorded hash", "[mml][gb][hash]")
{
	checkSongHash("gb_song", &buildTestSong);
	checkTextSongHash(toSongText("gb", GB_SONG), "gb_song");
}

TEST_CASE("GbApuDriver song is not silent and stays under full scale", "[mml][gb]")
{
	checkSongAudible(&buildTestSong);
}

TEST_CASE("GbApuDriver song streams the same bits as render()", "[mml][gb][stream]")
{
	auto seq = buildTestSong();
	checkStreamEqualsBatch(*seq);
}

TEST_CASE("Print GbApuDriver hash", "[.emit]")
{
	auto seq = buildTestSong();
	const RenderedHash h = hashRender(*seq);
	std::cout << "EMIT {\"gb_song\", " << h.frames << "u, \"" << h.sha256 << "\"},\n";
}

TEST_CASE("Print GbApuDriver pitch table", "[.report]")
{
	std::cout << "REPORT gb key idealHz period chipHz measuredHz centsVs12TET\n";
	GbApuDriver driver;
	for (int key = PERIOD_FIRST_KEY; key <= PERIOD_LAST_KEY; ++key)
	{
		const int period = GbApuDriver::keyToPeriod(key, false);
		const DriverTone t = measureNote(driver, GbApuDriver::PULSE_1, key, 0);
		std::cout << "REPORT gb " << key << " " << keyHz(key) << " " << period << " "
			<< GbApuDriver::periodToHz(period, false) << " " << t.peakHz << " " << centsBetween(t.peakHz, keyHz(key)) << "\n";
	}
}
