#pragma once
/// @file GbApuDriver.hpp
/// @brief Game Boy の APU の Driver (層 2): 音符を周期と音量のレジスタ書き込みに変える
/// @details チャンネル 0 と 1 が矩形波、2 が波形メモリ、3 がノイズ。
///          音色 (setVoice): 矩形波は 0 = デューティ 50%、1 = 25%、2 = 12.5%、3 = 75% (NES と同じ並び)。
///          波形は 0 = triangle、1 = saw、2 = square、3 = pulse25、4 = sine、5 = organ (4bit × 32 点)。
///          ノイズは 0 = 長周期 (15bit)、1 = 短周期 (7bit、金属的)。
///          音量は 0〜15。矩形波とノイズは 16 段そのまま使うが、波形チャンネルのチップの音量は 100%、50%、25%、ミュートの
///          4 段しかないので、V10 以上 = 100%、V5〜9 = 50%、V1〜4 = 25%、V0 = ミュートになる。
///          音程は 11bit の分周比の整数で決まるので、高い音ほど 12 平均律からずれる (keyToPeriod と periodToHz)。
///          左右の定位は NR51 で声ごとに切り替わる (左、中央、右の 3 通り)。

#include <mitiru_mml/ChipDriver.hpp>
#include <mitiru_mml/GbApuDevice.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mitiru_mml
{

/// @brief Game Boy APU ドライバー
class GbApuDriver final : public ChipDriver
{
public:
	static constexpr int PULSE_1 = 0;
	static constexpr int PULSE_2 = 1;
	static constexpr int WAVE = 2;
	static constexpr int NOISE = 3;
	static constexpr int CHANNELS = 4;
	static constexpr int WAVE_PRESETS = 6;
	static constexpr int MAX_PERIOD = 2048;

	GbApuDriver()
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
			caps.pitchSlide = (channel != NOISE);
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
		switch (channel)
		{
		case PULSE_1:
		case PULSE_2:
			writePulseSetup(channel);
			writePulseFrequency(channel, keyToPeriod(key, false), true);
			break;
		case WAVE:
			m_device.write(0, GbApuDevice::NR30, 0x80);
			writeWaveVolume();
			writeWaveFrequency(keyToPeriod(key, true), true);
			break;
		default:
			writeNoiseNote(key);
			break;
		}
	}

	void noteOff(int channel) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_sounding[idx(channel)] = false;
		switch (channel)
		{
		case PULSE_1: m_device.write(0, GbApuDevice::NR12, 0); break;
		case PULSE_2: m_device.write(0, GbApuDevice::NR22, 0); break;
		case WAVE: m_device.write(0, GbApuDevice::NR30, 0); break;
		default: m_device.write(0, GbApuDevice::NR42, 0); break;
		}
	}

	void setVoice(int channel, int voice) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_voice[idx(channel)] = std::max(voice, 0);
		if (channel == WAVE)
		{
			writeWaveTable(m_voice[idx(WAVE)] % WAVE_PRESETS);
		}
		else if (channel != NOISE && m_sounding[idx(channel)])
		{
			writePulseSetup(channel);
		}
	}

	void setVolume(int channel, int volume) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_volume[idx(channel)] = std::clamp(volume, 0, 15);
		if (!m_sounding[idx(channel)])
		{
			return;
		}
		if (channel == WAVE)
		{
			writeWaveVolume();
			return;
		}
		// 音量の書き込みはエンベロープの初期値を変えるだけなので、鳴らし直して反映する (デューティの位相は保たれる)
		const std::uint32_t volumeRegister = channel == PULSE_1 ? GbApuDevice::NR12
			: channel == PULSE_2 ? GbApuDevice::NR22 : GbApuDevice::NR42;
		const std::uint32_t triggerRegister = channel == PULSE_1 ? GbApuDevice::NR14
			: channel == PULSE_2 ? GbApuDevice::NR24 : GbApuDevice::NR44;
		m_device.write(0, volumeRegister, static_cast<std::uint32_t>(m_volume[idx(channel)]) << 4);
		m_device.write(0, triggerRegister, 0x80u | (channel == NOISE ? 0u : (m_period[idx(channel)] >> 8)));
	}

	void setPan(int channel, int pan) override
	{
		if (!valid(channel))
		{
			return;
		}
		const auto left = static_cast<std::uint8_t>(0x10u << channel);
		const auto right = static_cast<std::uint8_t>(0x01u << channel);
		m_panning = static_cast<std::uint8_t>(m_panning | left | right);
		if (pan == 0)
		{
			m_panning = static_cast<std::uint8_t>(m_panning & ~right);
		}
		else if (pan == 2)
		{
			m_panning = static_cast<std::uint8_t>(m_panning & ~left);
		}
		m_device.write(0, GbApuDevice::NR51, m_panning);
	}

	void setPitch(int channel, int key) override
	{
		if (channel == PULSE_1 || channel == PULSE_2)
		{
			writePulseFrequency(channel, keyToPeriod(key, false), false);
		}
		else if (channel == WAVE)
		{
			writeWaveFrequency(keyToPeriod(key, true), false);
		}
	}

	/// @brief MIDI のノート番号から、いちばん近い分周比 (1〜2048) を選ぶ
	/// @details 矩形波は 131072 / 分周比 Hz、波形は 65536 / 分周比 Hz。レジスタには 2048 - 分周比 を書く。
	[[nodiscard]] static int keyToPeriod(int key, bool wave) noexcept
	{
		const double freq = 440.0 * std::pow(2.0, (static_cast<double>(key) - 69.0) / 12.0);
		const double base = wave ? 65536.0 : 131072.0;
		return static_cast<int>(std::clamp(std::lround(base / freq), 1L, static_cast<long>(MAX_PERIOD)));
	}

	[[nodiscard]] static double periodToHz(int period, bool wave) noexcept
	{
		return (wave ? 65536.0 : 131072.0) / static_cast<double>(period);
	}

	/// @brief 波形メモリ用の 4bit × 32 点の波形 (preset は 0〜WAVE_PRESETS - 1)
	[[nodiscard]] static const std::array<std::uint8_t, 32>& wavePreset(int preset) noexcept
	{
		static constexpr std::array<std::array<std::uint8_t, 32>, WAVE_PRESETS> TABLE = {{
			{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0},
			{0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15},
			{15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
			{15, 15, 15, 15, 15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
			{8, 10, 11, 12, 13, 14, 15, 15, 15, 15, 14, 13, 12, 11, 10, 8, 7, 5, 4, 3, 2, 1, 0, 0, 0, 0, 1, 2, 3, 4, 5, 7},
			{8, 11, 14, 15, 15, 14, 12, 11, 11, 11, 11, 10, 10, 9, 8, 8, 8, 7, 7, 6, 5, 5, 4, 4, 4, 4, 3, 1, 0, 0, 1, 4},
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
		m_voice.fill(0);
		m_period.fill(0);
		m_sounding.fill(false);
		m_panning = 0xFF;
		m_device.write(0, GbApuDevice::NR52, 0x80); // 電源を入れる
		m_device.write(0, GbApuDevice::NR50, 0x77);
		m_device.write(0, GbApuDevice::NR51, m_panning);
		writeWaveTable(0);
	}

	/// @brief 矩形波の NR11/NR21 の上位 2bit。voice 0 = 50%、1 = 25%、2 = 12.5%、3 = 75%
	[[nodiscard]] std::uint32_t dutyBits(int channel) const noexcept
	{
		static constexpr std::array<std::uint32_t, 4> BITS = {2, 1, 0, 3};
		return BITS[static_cast<std::size_t>(m_voice[idx(channel)] & 3)];
	}

	void writePulseSetup(int channel)
	{
		const std::uint32_t lengthRegister = channel == PULSE_1 ? GbApuDevice::NR11 : GbApuDevice::NR21;
		const std::uint32_t volumeRegister = channel == PULSE_1 ? GbApuDevice::NR12 : GbApuDevice::NR22;
		m_device.write(0, lengthRegister, dutyBits(channel) << 6);
		m_device.write(0, volumeRegister, static_cast<std::uint32_t>(m_volume[idx(channel)]) << 4);
	}

	void writePulseFrequency(int channel, int period, bool trigger)
	{
		m_period[idx(channel)] = 2048 - period;
		const std::uint32_t x = static_cast<std::uint32_t>(2048 - period);
		const std::uint32_t lowRegister = channel == PULSE_1 ? GbApuDevice::NR13 : GbApuDevice::NR23;
		const std::uint32_t highRegister = channel == PULSE_1 ? GbApuDevice::NR14 : GbApuDevice::NR24;
		m_device.write(0, lowRegister, x & 0xFFu);
		m_device.write(0, highRegister, (trigger ? 0x80u : 0u) | (x >> 8));
	}

	void writeWaveFrequency(int period, bool trigger)
	{
		m_period[idx(WAVE)] = 2048 - period;
		const std::uint32_t x = static_cast<std::uint32_t>(2048 - period);
		m_device.write(0, GbApuDevice::NR33, x & 0xFFu);
		m_device.write(0, GbApuDevice::NR34, (trigger ? 0x80u : 0u) | (x >> 8));
	}

	void writeWaveVolume()
	{
		const int v = m_volume[idx(WAVE)];
		const std::uint32_t code = v >= 10 ? 1u : v >= 5 ? 2u : v >= 1 ? 3u : 0u;
		m_device.write(0, GbApuDevice::NR32, code << 5);
	}

	void writeWaveTable(int preset)
	{
		const auto& table = wavePreset(preset);
		for (std::uint32_t i = 0; i < 16; ++i)
		{
			const std::uint32_t byte = (static_cast<std::uint32_t>(table[i * 2]) << 4) | table[i * 2 + 1];
			m_device.write(0, GbApuDevice::WAVE_RAM + i, byte);
		}
	}

	/// @brief ノイズの音の高さ (高い音は速く、低い音は遅い) を分周比とシフトで選び、鳴らす
	void writeNoiseNote(int key)
	{
		const double target = 32.0 * 440.0 * std::pow(2.0, (static_cast<double>(key) - 69.0) / 12.0);
		static constexpr int HALF_DIVISOR[8] = {4, 8, 16, 24, 32, 40, 48, 56};
		double bestError = 1.0e30;
		std::uint32_t bestRegister = 0;
		for (int shift = 0; shift < 14; ++shift)
		{
			for (int divisor = 0; divisor < 8; ++divisor)
			{
				const double rate = static_cast<double>(GbApuDevice::NATIVE_RATE) / static_cast<double>(HALF_DIVISOR[divisor] << shift);
				const double error = std::abs(std::log(rate / target));
				if (error < bestError)
				{
					bestError = error;
					bestRegister = static_cast<std::uint32_t>((shift << 4) | divisor);
				}
			}
		}
		const std::uint32_t narrow = (m_voice[idx(NOISE)] % 2 == 1) ? 0x08u : 0u;
		m_device.write(0, GbApuDevice::NR43, bestRegister | narrow);
		m_device.write(0, GbApuDevice::NR42, static_cast<std::uint32_t>(m_volume[idx(NOISE)]) << 4);
		m_device.write(0, GbApuDevice::NR44, 0x80);
	}

	GbApuDevice m_device;
	std::array<int, CHANNELS> m_volume{};
	std::array<int, CHANNELS> m_voice{};
	std::array<int, CHANNELS> m_period{}; ///< 直近に書いた周波数レジスタの値 (2048 - 分周比)。音量の変更で鳴らし直すときに使う
	std::array<bool, CHANNELS> m_sounding{};
	std::uint8_t m_panning = 0xFF;
};

} // namespace mitiru_mml
