/// @file TestChipScc.cpp
/// @brief Konami SCC (SccDevice、SccDriver) の検査

#include <catch2/catch_test_macros.hpp>

#include "ChipPeriodCheck.hpp"
#include "NewChipCheck.hpp"

#include <mitiru_mml/SccDriver.hpp>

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
	return buildSong(std::make_unique<SccDriver>(), SCC_SONG, std::size(SCC_SONG));
}

/// @brief 声 channel (0 始まり) の波形を waveform に、周波数レジスタを freq に、音量を volume にして有効にする (SCC の並び、port 0)
void setupSccVoice(SccDevice& device, int channel, const std::int8_t* waveform, int freq, int volume)
{
	// SCC の並び (port 0) は 4 声分の波形だけを持ち、5 声目は 4 声目と共有する
	if (channel < 4)
	{
		for (std::uint32_t i = 0; i < 32; ++i)
		{
			device.write(0, static_cast<std::uint32_t>(channel) * 32 + i, static_cast<std::uint8_t>(waveform[i]));
		}
	}
	device.write(0, 0x80 + static_cast<std::uint32_t>(channel) * 2, static_cast<std::uint32_t>(freq) & 0xFFu);
	device.write(0, 0x81 + static_cast<std::uint32_t>(channel) * 2, static_cast<std::uint32_t>(freq) >> 8);
	device.write(0, 0x8A + static_cast<std::uint32_t>(channel), static_cast<std::uint32_t>(volume));
}

} // namespace

TEST_CASE("SccDriver pitch follows the programmed frequency register", "[mml][scc][pitch]")
{
	SccDriver driver;
	checkPeriodChip(driver, 0, 0,
		[](int key) { return SccDriver::keyToPeriod(key); },
		[](int period) { return SccDriver::periodToHz(period); });
	REQUIRE(SccDriver::keyToPeriod(69) == 254);
}

TEST_CASE("SccDriver plays the same pitch on all five voices", "[mml][scc][pitch]")
{
	SccDriver driver;
	const double first = measureNote(driver, 0, 69, 0).peakHz;
	for (int channel = 1; channel < SccDriver::CHANNELS; ++channel)
	{
		INFO("channel " << channel);
		REQUIRE(std::abs(centsBetween(measureNote(driver, channel, 69, 0).peakHz, first)) <= 0.3);
	}
}

TEST_CASE("SccDriver volume zero and note off are silent, and volume is linear", "[mml][scc]")
{
	SccDriver driver;
	REQUIRE(measureNote(driver, 0, 57, 0, 0).rmsDb < -80.0);
	const double v15 = measureNote(driver, 0, 57, 0, 15).rmsDb;
	const double v5 = measureNote(driver, 0, 57, 0, 5).rmsDb;
	REQUIRE(v15 > -30.0);
	REQUIRE(std::abs((v15 - v5) - 20.0 * std::log10(3.0)) < 0.1);

	driver.reset();
	driver.setVolume(2, 15);
	driver.noteOn(2, 57, 15);
	driver.noteOff(2);
	REQUIRE(measureSounding(driver, 0.3).rmsDb < -70.0);
}

TEST_CASE("SccDriver waveform presets have the expected harmonic content", "[mml][scc]")
{
	SccDriver driver;
	// 振幅の山は基音にある波形 (sine、triangle、saw、square、organ、bass) は、周波数の測定が基音に合う
	const double expected = SccDriver::periodToHz(SccDriver::keyToPeriod(57));
	for (const int preset : {0, 1, 2, 3, 4, 6, 7})
	{
		INFO("preset " << preset);
		const DriverTone t = measureNote(driver, 0, 57, preset, 15);
		REQUIRE(t.rmsDb > -30.0);
		REQUIRE(std::abs(centsBetween(t.peakHz, expected)) <= 0.3);
	}
	// sine は同じ振幅で最も実効値が小さく、square は大きい
	const double sine = measureNote(driver, 0, 57, 0, 15).rmsDb;
	const double square = measureNote(driver, 0, 57, 3, 15).rmsDb;
	REQUIRE(square > sine + 2.0);

	// 声ごとに別の波形を持てる
	driver.reset();
	driver.setVoice(0, 0);
	driver.setVoice(1, 3);
	driver.setVolume(0, 15);
	driver.setVolume(1, 15);
	driver.noteOn(0, 57, 15);
	const double soloSine = measureSounding(driver, 0.1).rmsDb;
	driver.noteOn(1, 57, 15);
	const double both = measureSounding(driver, 0.1).rmsDb;
	REQUIRE(both > soloSine + 2.0);
}

TEST_CASE("SccDevice shares the fourth wave with the fifth voice only in SCC mode", "[mml][scc]")
{
	std::int8_t square[32];
	for (int i = 0; i < 32; ++i)
	{
		square[i] = i < 16 ? 100 : -100;
	}
	// SCC (port 0): 5 声目だけ鳴らしても、4 声目に書いた波形が鳴る
	{
		SccDevice device;
		setupSccVoice(device, 3, square, 253, 0);
		device.write(0, 0x80 + 8, 253 & 0xFF); // 5 声目の周波数
		device.write(0, 0x81 + 8, 0);
		device.write(0, 0x8A + 4, 15);
		device.write(0, 0x8F, 0x10);
		REQUIRE(deviceRms(device, framesFor(device, 0.05)) > 0.05);
	}
	// SCC+ (port 1): 5 声目は自分の波形を持つので、無音の波形なら鳴らない
	{
		SccDevice device;
		for (std::uint32_t i = 0; i < 32; ++i)
		{
			device.write(1, 3 * 32 + i, static_cast<std::uint8_t>(square[i]));
			device.write(1, 4 * 32 + i, 0);
		}
		device.write(1, SccDevice::PLUS_FREQUENCY + 8, 253);
		device.write(1, SccDevice::PLUS_VOLUME + 4, 15);
		device.write(1, SccDevice::PLUS_ENABLE, 0x10);
		REQUIRE(deviceRms(device, framesFor(device, 0.05)) == 0.0);
	}
}

TEST_CASE("SccDevice stops a voice whose frequency register is below 9 and a disabled voice", "[mml][scc]")
{
	std::int8_t saw[32];
	for (int i = 0; i < 32; ++i)
	{
		saw[i] = static_cast<std::int8_t>(i * 8 - 128);
	}
	SccDevice device;
	setupSccVoice(device, 0, saw, 8, 15);
	device.write(0, 0x8F, 0x01);
	REQUIRE(deviceRms(device, framesFor(device, 0.02)) == 0.0);
	setupSccVoice(device, 0, saw, 9, 15);
	REQUIRE(deviceRms(device, framesFor(device, 0.02)) > 0.001);
	device.write(0, 0x8F, 0x00);
	REQUIRE(deviceRms(device, framesFor(device, 0.02)) == 0.0);
}

TEST_CASE("SccDriver accepts a custom waveform", "[mml][scc]")
{
	SccDriver driver;
	std::array<std::int8_t, SccDevice::WAVE_LENGTH> pulse{};
	for (std::size_t i = 0; i < pulse.size(); ++i)
	{
		pulse[i] = i < 4 ? 120 : -17;
	}
	driver.setWaveform(0, pulse);
	driver.setVolume(0, 15);
	driver.noteOn(0, 57, 15);
	const DriverTone t = measureSounding(driver, 0.1);
	REQUIRE(t.rmsDb > -40.0);
	REQUIRE(std::abs(centsBetween(t.peakHz, SccDriver::periodToHz(SccDriver::keyToPeriod(57)))) <= 0.3);
}

TEST_CASE("SccDevice saves and restores its state", "[mml][scc]")
{
	checkSaveRestore<SccDriver>();
}

TEST_CASE("SccDriver song renders the same PCM every time and matches the recorded hash", "[mml][scc][hash]")
{
	checkSongHash("scc_song", &buildTestSong);
	checkTextSongHash(toSongText("scc", SCC_SONG), "scc_song");
}

TEST_CASE("SccDriver song is not silent and stays under full scale", "[mml][scc]")
{
	checkSongAudible(&buildTestSong);
}

TEST_CASE("SccDriver song streams the same bits as render()", "[mml][scc][stream]")
{
	auto seq = buildTestSong();
	checkStreamEqualsBatch(*seq);
}

TEST_CASE("Print SccDriver hash", "[.emit]")
{
	auto seq = buildTestSong();
	const RenderedHash h = hashRender(*seq);
	std::cout << "EMIT {\"scc_song\", " << h.frames << "u, \"" << h.sha256 << "\"},\n";
}

TEST_CASE("Print SccDriver pitch table", "[.report]")
{
	std::cout << "REPORT scc key idealHz period chipHz measuredHz centsVs12TET\n";
	SccDriver driver;
	for (int key = PERIOD_FIRST_KEY; key <= PERIOD_LAST_KEY; ++key)
	{
		const int period = SccDriver::keyToPeriod(key);
		const DriverTone t = measureNote(driver, 0, key, 0);
		std::cout << "REPORT scc " << key << " " << keyHz(key) << " " << period << " "
			<< SccDriver::periodToHz(period) << " " << t.peakHz << " " << centsBetween(t.peakHz, keyHz(key)) << "\n";
	}
}
