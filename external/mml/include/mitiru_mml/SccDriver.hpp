#pragma once
/// @file SccDriver.hpp
/// @brief Konami SCC の Driver (層 2): 音符を周波数と音量のレジスタ書き込みに変える
/// @details チャンネル 0〜4 の 5 声。SCC+ の並び (port 1) で書くので、5 声とも自分の波形を持つ。
///          音色 (setVoice) は声ごとの波形で、0 = sine、1 = triangle、2 = saw、3 = square、4 = pulse25、5 = pulse12、
///          6 = organ、7 = bass、8 = brass、9 = reed (どれも 8bit × 32 点)。波形そのものを差し替えるときは setWaveform を呼ぶ。
///          音量は 0〜15 でそのままチップの 4bit の音量になり、発音中にも変えられる。モノラルなので setPan は何もしない。
///          音程は 12bit の周波数レジスタの整数で決まるので、高い音ほど 12 平均律からずれる (keyToPeriod と periodToHz)。
///          止める音は音量 0 にするだけで、声は有効のまま残る (波形の位相が続く)。

#include <mitiru_mml/ChipDriver.hpp>
#include <mitiru_mml/SccDevice.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mitiru_mml
{

/// @brief SCC ドライバー
class SccDriver final : public ChipDriver
{
public:
	static constexpr int CHANNELS = SccDevice::CHANNELS;
	static constexpr int WAVE_PRESETS = 10;
	/// @brief 周期 (周波数レジスタ + 1) の範囲。下限は、周波数レジスタが 9 以上でないと声が止まるため
	static constexpr int MIN_PERIOD = SccDevice::MIN_FREQUENCY_REGISTER + 1;
	static constexpr int MAX_PERIOD = 4096;

	SccDriver()
	{
		initState();
	}

	[[nodiscard]] ChipDevice& device() noexcept override
	{
		return m_device;
	}

	void reset() override
	{
		m_device.reset();
		initState();
	}

	[[nodiscard]] int channelCount() const noexcept override
	{
		return CHANNELS;
	}

	[[nodiscard]] ChannelCaps channelCaps(int channel) const noexcept override
	{
		ChannelCaps caps;
		if (valid(channel))
		{
			caps.valid = true;
			caps.pitchSlide = true;
		}
		return caps;
	}

	void noteOn(int channel, int key, int velocity) override
	{
		static_cast<void>(velocity);
		if (!valid(channel))
		{
			return;
		}
		m_sounding[idx(channel)] = true;
		writePeriod(channel, keyToPeriod(key));
		writeVolume(channel);
	}

	void noteOff(int channel) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_sounding[idx(channel)] = false;
		writeVolume(channel);
	}

	void setVoice(int channel, int voice) override
	{
		if (!valid(channel))
		{
			return;
		}
		writePreset(channel, std::max(voice, 0) % WAVE_PRESETS);
	}

	void setVolume(int channel, int volume) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_volume[idx(channel)] = std::clamp(volume, 0, 15);
		writeVolume(channel);
	}

	/// @brief SCC はモノラルなので何もしない
	void setPan(int channel, int pan) override
	{
		static_cast<void>(channel);
		static_cast<void>(pan);
	}

	void setPitch(int channel, int key) override
	{
		if (valid(channel))
		{
			writePeriod(channel, keyToPeriod(key));
		}
	}

	/// @brief 声の波形を 8bit 符号つきの 32 点で差し替える (C++ から使う口。MML からは voice= の名前で選ぶ)
	void setWaveform(int channel, const std::array<std::int8_t, SccDevice::WAVE_LENGTH>& wave)
	{
		if (!valid(channel))
		{
			return;
		}
		for (std::uint32_t i = 0; i < SccDevice::WAVE_LENGTH; ++i)
		{
			m_device.write(1, static_cast<std::uint32_t>(channel) * SccDevice::WAVE_LENGTH + i,
				static_cast<std::uint8_t>(wave[i]));
		}
	}

	/// @brief MIDI のノート番号から、いちばん近い周期 (周波数レジスタ + 1) を選ぶ
	/// @details 周波数 = クロック / (32 * 周期)
	[[nodiscard]] static int keyToPeriod(int key) noexcept
	{
		const double freq = 440.0 * std::pow(2.0, (static_cast<double>(key) - 69.0) / 12.0);
		const long period = std::lround(static_cast<double>(SccDevice::CLOCK) / (32.0 * freq));
		return static_cast<int>(std::clamp(period, static_cast<long>(MIN_PERIOD), static_cast<long>(MAX_PERIOD)));
	}

	[[nodiscard]] static double periodToHz(int period) noexcept
	{
		return static_cast<double>(SccDevice::CLOCK) / (32.0 * static_cast<double>(period));
	}

	[[nodiscard]] static const std::array<std::int8_t, SccDevice::WAVE_LENGTH>& wavePreset(int preset) noexcept
	{
		static constexpr std::array<std::array<std::int8_t, SccDevice::WAVE_LENGTH>, WAVE_PRESETS> TABLE = {{
			{0, 23, 46, 67, 85, 100, 111, 118, 120, 118, 111, 100, 85, 67, 46, 23, 0, -23, -46, -67, -85, -100, -111, -118, -120, -118, -111, -100, -85, -67, -46, -23},
			{-120, -105, -90, -75, -60, -45, -30, -15, 0, 15, 30, 45, 60, 75, 90, 105, 120, 105, 90, 75, 60, 45, 30, 15, 0, -15, -30, -45, -60, -75, -90, -105},
			{-120, -112, -105, -97, -89, -81, -74, -66, -58, -50, -43, -35, -27, -19, -12, -4, 4, 12, 19, 27, 35, 43, 50, 58, 66, 74, 81, 89, 97, 105, 112, 120},
			{120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, 120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120, -120},
			{120, 120, 120, 120, 120, 120, 120, 120, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40, -40},
			{120, 120, 120, 120, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17, -17},
			{0, 76, 118, 120, 100, 81, 66, 50, 32, 23, 29, 39, 36, 15, -9, -15, 0, 15, 9, -15, -36, -39, -29, -23, -32, -50, -66, -81, -100, -120, -118, -76},
			{35, 65, 83, 89, 85, 74, 62, 52, 45, 41, 40, 39, 35, 29, 20, 11, 4, -1, -4, -7, -13, -23, -39, -60, -84, -105, -119, -120, -107, -80, -43, -3},
			{0, 103, 120, 79, 59, 69, 66, 46, 39, 44, 36, 22, 19, 21, 12, 0, 0, 0, -12, -21, -19, -22, -36, -44, -39, -46, -66, -69, -59, -79, -120, -103},
			{0, 112, 120, 79, 69, 69, 57, 56, 62, 56, 57, 69, 69, 79, 120, 112, 0, -112, -120, -79, -69, -69, -57, -56, -62, -56, -57, -69, -69, -79, -120, -112},
		}};
		return TABLE[static_cast<std::size_t>(std::clamp(preset, 0, WAVE_PRESETS - 1))];
	}

private:
	static constexpr int DEFAULT_VOLUME = 12; ///< MML の V の既定値

	[[nodiscard]] static bool valid(int channel) noexcept
	{
		return channel >= 0 && channel < CHANNELS;
	}

	[[nodiscard]] static std::size_t idx(int channel) noexcept
	{
		return static_cast<std::size_t>(channel);
	}

	void initState()
	{
		m_volume.fill(DEFAULT_VOLUME);
		m_sounding.fill(false);
		for (int channel = 0; channel < CHANNELS; ++channel)
		{
			writePreset(channel, 0);
			writeVolume(channel);
			writePeriod(channel, MAX_PERIOD);
		}
		m_device.write(1, SccDevice::PLUS_ENABLE, 0x1F);
	}

	void writePreset(int channel, int preset)
	{
		setWaveform(channel, wavePreset(preset));
	}

	void writePeriod(int channel, int period)
	{
		const auto base = SccDevice::PLUS_FREQUENCY + static_cast<std::uint32_t>(channel) * 2;
		const auto reg = static_cast<std::uint32_t>(period - 1);
		m_device.write(1, base, reg & 0xFFu);
		m_device.write(1, base + 1, reg >> 8);
	}

	void writeVolume(int channel)
	{
		const int volume = m_sounding[idx(channel)] ? m_volume[idx(channel)] : 0;
		m_device.write(1, SccDevice::PLUS_VOLUME + static_cast<std::uint32_t>(channel), static_cast<std::uint32_t>(volume));
	}

	SccDevice m_device;
	std::array<int, CHANNELS> m_volume{};
	std::array<bool, CHANNELS> m_sounding{};
};

} // namespace mitiru_mml
