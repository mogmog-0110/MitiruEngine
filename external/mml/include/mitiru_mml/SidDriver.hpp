#pragma once
/// @file SidDriver.hpp
/// @brief SID (MOS 6581 / 8580) の Driver (層 2): 音符を周波数、波形、ゲートのレジスタ書き込みに変える
/// @details チャンネル 0〜2 の 3 声。音色 (setVoice) は波形と ADSR とパルス幅 (と、フィルターを通すかどうか) をまとめた物:
///          0 = pulse、1 = pulse25、2 = saw、3 = triangle、4 = noise、5 = bass、6 = pad、7 = lead、8 = pluck、9 = brass。
///          bass と brass はローパスのフィルターを通し、選んだ時点でカットオフ、レゾナンス、モードを書き換える
///          (フィルターは 3 声で 1 つなので、あとから選んだ音色の設定が全部の声に効く)。
///          音量 (V) は実機に声ごとの音量が無いので、SidDevice の拡張のレジスタ (声ごとの係数) に書く。
///          noteOff はゲートを下げるだけで、ADSR のリリースの分だけ音が残る。モノラルなので setPan は何もしない。
///          音程は 16bit の周波数レジスタで決まり、12 平均律からのずれは 0.5 セント以内 (高い音ほど大きい)。

#include <mitiru_mml/ChipDriver.hpp>
#include <mitiru_mml/SidDevice.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mitiru_mml
{

/// @brief SID ドライバー
class SidDriver final : public ChipDriver
{
public:
	static constexpr int CHANNELS = 3;
	static constexpr int PRESETS = 10;
	static constexpr int MAX_FREQUENCY = 65535;
	/// @brief setParam の id (C++ から使う口。MML からは voice= で音色を選ぶ)
	static constexpr int PARAM_PULSE_WIDTH = chip_param::FIRST_CHIP_SPECIFIC;     ///< value = 0〜4095
	static constexpr int PARAM_FILTER_CUTOFF = chip_param::FIRST_CHIP_SPECIFIC + 1;  ///< value = 0〜2047 (全部の声に効く)
	static constexpr int PARAM_FILTER_RESONANCE = chip_param::FIRST_CHIP_SPECIFIC + 2; ///< value = 0〜15
	static constexpr int PARAM_FILTER_MODE = chip_param::FIRST_CHIP_SPECIFIC + 3;      ///< value = 1 (ローパス) | 2 (バンドパス) | 4 (ハイパス)
	static constexpr int PARAM_RING_MOD = chip_param::FIRST_CHIP_SPECIFIC + 4;         ///< value = 0 か 1 (前の声で三角波を変調)
	static constexpr int PARAM_SYNC = chip_param::FIRST_CHIP_SPECIFIC + 5;             ///< value = 0 か 1 (前の声に同期)

	explicit SidDriver(SidModel model = SidModel::Mos6581)
		: m_device(model)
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
		const std::size_t ch = idx(channel);
		writeFrequency(channel, keyToFrequency(key));
		if (m_sounding[ch])
		{
			writeControl(channel, false); // ゲートを一度下げて、エンベロープをアタックからやり直す
		}
		m_sounding[ch] = true;
		writeControl(channel, true);
	}

	void noteOff(int channel) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_sounding[idx(channel)] = false;
		writeControl(channel, false);
	}

	void setVoice(int channel, int voice) override
	{
		if (!valid(channel))
		{
			return;
		}
		applyPreset(channel, std::max(voice, 0) % PRESETS);
	}

	void setVolume(int channel, int volume) override
	{
		if (!valid(channel))
		{
			return;
		}
		m_volume[idx(channel)] = std::clamp(volume, 0, 15);
		m_device.write(0, SidDevice::VOICE_GAIN + static_cast<std::uint32_t>(channel), static_cast<std::uint32_t>(m_volume[idx(channel)]));
	}

	/// @brief SID はモノラルなので何もしない
	void setPan(int channel, int pan) override
	{
		static_cast<void>(channel);
		static_cast<void>(pan);
	}

	void setPitch(int channel, int key) override
	{
		if (valid(channel))
		{
			writeFrequency(channel, keyToFrequency(key));
		}
	}

	void setParam(int channel, int id, int value, int value2) override
	{
		static_cast<void>(value2);
		if (!valid(channel))
		{
			return;
		}
		const std::size_t ch = idx(channel);
		switch (id)
		{
		case PARAM_PULSE_WIDTH: m_pulseWidth[ch] = std::clamp(value, 0, 4095); writePulseWidth(channel); break;
		case PARAM_FILTER_CUTOFF: m_cutoff = std::clamp(value, 0, 2047); writeFilter(); break;
		case PARAM_FILTER_RESONANCE: m_resonance = std::clamp(value, 0, 15); writeFilter(); break;
		case PARAM_FILTER_MODE: m_filterMode = value & 7; writeFilter(); break;
		case PARAM_RING_MOD: m_ring[ch] = value != 0; writeControl(channel, m_sounding[ch]); break;
		case PARAM_SYNC: m_sync[ch] = value != 0; writeControl(channel, m_sounding[ch]); break;
		default: break;
		}
	}

	/// @brief MIDI のノート番号から、いちばん近い周波数レジスタの値を選ぶ (周波数 = 値 * クロック / 2^24)
	[[nodiscard]] static int keyToFrequency(int key) noexcept
	{
		const double freq = 440.0 * std::pow(2.0, (static_cast<double>(key) - 69.0) / 12.0);
		const long value = std::lround(freq * 16777216.0 / static_cast<double>(SidDevice::CLOCK_PAL));
		return static_cast<int>(std::clamp(value, 1L, static_cast<long>(MAX_FREQUENCY)));
	}

	[[nodiscard]] static double frequencyToHz(int value) noexcept
	{
		return static_cast<double>(value) * static_cast<double>(SidDevice::CLOCK_PAL) / 16777216.0;
	}

private:
	static constexpr int DEFAULT_VOLUME = 12; ///< MML の V の既定値

	struct Preset
	{
		std::uint32_t wave;
		int pulseWidth;
		int attack;
		int decay;
		int sustain;
		int release;
		bool filtered;
		int cutoff;
		int resonance;
	};

	[[nodiscard]] static const Preset& preset(int index) noexcept
	{
		static constexpr std::array<Preset, PRESETS> TABLE = {{
			{SidDevice::PULSE, 0x800, 0, 6, 11, 5, false, 0, 0},    // pulse
			{SidDevice::PULSE, 0x400, 0, 6, 11, 5, false, 0, 0},    // pulse25
			{SidDevice::SAWTOOTH, 0x800, 0, 6, 11, 5, false, 0, 0}, // saw
			{SidDevice::TRIANGLE, 0x800, 0, 6, 12, 4, false, 0, 0}, // triangle
			{SidDevice::NOISE, 0x800, 0, 5, 0, 3, false, 0, 0},     // noise
			{SidDevice::PULSE, 0x600, 0, 8, 8, 4, true, 0x2A0, 6},  // bass
			{SidDevice::SAWTOOTH, 0x800, 9, 9, 12, 9, false, 0, 0}, // pad
			{SidDevice::PULSE, 0x700, 0, 9, 13, 6, false, 0, 0},    // lead
			{SidDevice::PULSE, 0x500, 0, 5, 0, 4, false, 0, 0},     // pluck
			{SidDevice::SAWTOOTH, 0x800, 5, 7, 11, 5, true, 0x5C0, 4}, // brass
		}};
		return TABLE[static_cast<std::size_t>(std::clamp(index, 0, PRESETS - 1))];
	}

	[[nodiscard]] static bool valid(int channel) noexcept
	{
		return channel >= 0 && channel < CHANNELS;
	}

	[[nodiscard]] static std::size_t idx(int channel) noexcept
	{
		return static_cast<std::size_t>(channel);
	}

	[[nodiscard]] static std::uint32_t base(int channel) noexcept
	{
		return static_cast<std::uint32_t>(channel) * SidDevice::VOICE_SPAN;
	}

	void initState()
	{
		m_volume.fill(DEFAULT_VOLUME);
		m_sounding.fill(false);
		m_ring.fill(false);
		m_sync.fill(false);
		m_waveBits.fill(SidDevice::PULSE);
		m_pulseWidth.fill(0x800);
		m_route = 0;
		m_cutoff = 0x400;
		m_resonance = 0;
		m_filterMode = 0;
		for (int channel = 0; channel < CHANNELS; ++channel)
		{
			m_device.write(0, SidDevice::VOICE_GAIN + static_cast<std::uint32_t>(channel), static_cast<std::uint32_t>(DEFAULT_VOLUME));
			applyPreset(channel, 0);
		}
		writeFilter();
	}

	void applyPreset(int channel, int index)
	{
		const Preset& p = preset(index);
		const std::size_t ch = idx(channel);
		m_waveBits[ch] = p.wave;
		m_pulseWidth[ch] = p.pulseWidth;
		m_device.write(0, base(channel) + SidDevice::ATTACK_DECAY, static_cast<std::uint32_t>((p.attack << 4) | p.decay));
		m_device.write(0, base(channel) + SidDevice::SUSTAIN_RELEASE, static_cast<std::uint32_t>((p.sustain << 4) | p.release));
		writePulseWidth(channel);
		if (p.filtered)
		{
			m_route |= (1 << channel);
			m_cutoff = p.cutoff;
			m_resonance = p.resonance;
			m_filterMode = 1;
		}
		else
		{
			m_route &= ~(1 << channel);
		}
		writeFilter();
		writeControl(channel, m_sounding[ch]);
	}

	void writeControl(int channel, bool gate)
	{
		const std::size_t ch = idx(channel);
		std::uint32_t value = m_waveBits[ch];
		if (m_ring[ch])
		{
			value |= SidDevice::RING;
		}
		if (m_sync[ch])
		{
			value |= SidDevice::SYNC;
		}
		if (gate)
		{
			value |= SidDevice::GATE;
		}
		m_device.write(0, base(channel) + SidDevice::CONTROL, value);
	}

	void writeFrequency(int channel, int value)
	{
		m_device.write(0, base(channel) + SidDevice::FREQ_LO, static_cast<std::uint32_t>(value) & 0xFFu);
		m_device.write(0, base(channel) + SidDevice::FREQ_HI, static_cast<std::uint32_t>(value) >> 8);
	}

	void writePulseWidth(int channel)
	{
		const auto pw = static_cast<std::uint32_t>(m_pulseWidth[idx(channel)]);
		m_device.write(0, base(channel) + SidDevice::PULSE_LO, pw & 0xFFu);
		m_device.write(0, base(channel) + SidDevice::PULSE_HI, pw >> 8);
	}

	void writeFilter()
	{
		m_device.write(0, SidDevice::FILTER_LO, static_cast<std::uint32_t>(m_cutoff) & 7u);
		m_device.write(0, SidDevice::FILTER_HI, static_cast<std::uint32_t>(m_cutoff) >> 3);
		m_device.write(0, SidDevice::FILTER_ROUTE, static_cast<std::uint32_t>((m_resonance << 4) | m_route));
		m_device.write(0, SidDevice::MODE_VOLUME, static_cast<std::uint32_t>((m_filterMode << 4) | 0x0F));
	}

	SidDevice m_device;
	std::array<int, CHANNELS> m_volume{};
	std::array<bool, CHANNELS> m_sounding{};
	std::array<bool, CHANNELS> m_ring{};
	std::array<bool, CHANNELS> m_sync{};
	std::array<std::uint32_t, CHANNELS> m_waveBits{};
	std::array<int, CHANNELS> m_pulseWidth{};
	int m_route = 0;
	int m_cutoff = 0;
	int m_resonance = 0;
	int m_filterMode = 0;
};

} // namespace mitiru_mml
