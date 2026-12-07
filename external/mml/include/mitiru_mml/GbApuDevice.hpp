#pragma once
/// @file GbApuDevice.hpp
/// @brief Game Boy (DMG) の APU の Device (層 1): 公開されているレジスタの仕様から自前で書いたエミュレーター
/// @details 矩形波 2 声 (1 番はスイープつき)、波形メモリ 1 声、ノイズ 1 声。外部のソースは使っていない。
///          write() の port は無視し、reg は 0xFF10 を 0 とするオフセット (NR10 = 0x00、NR52 = 0x16、波形メモリ = 0x20〜0x2F)。
///          チップは電源が切れた状態で始まるので、使う前に NR52 (reg 0x16) へ 0x80 を書く (GbApuDriver が済ませる)。
///          ネイティブレートは CPU のクロック (4194304 Hz) の半分。矩形波とノイズのタイマーは 4 クロック、
///          波形メモリのタイマーは 2 クロックの倍数で、どれも整数のまま数えられる。
///          実機のアナログ段 (DAC の非線形、ハイパスの電荷) は作らず、4bit の値を 0〜1 に直して直流を除く。

#include <mitiru_mml/ChipDevice.hpp>
#include <mitiru_mml/DcBlocker.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mitiru_mml
{

/// @brief Game Boy APU のエミュレーター
class GbApuDevice final : public ChipDevice
{
public:
	static constexpr std::uint32_t CLOCK = 4194304;
	static constexpr std::uint32_t NATIVE_RATE = CLOCK / 2;
	/// @brief 出力にかける係数 (矩形波 1 声が最大音量で振幅 0.25 になる)
	static constexpr float OUTPUT_GAIN = 0.5f;

	/// @brief reg の番号 (0xFF10 からのオフセット)
	static constexpr std::uint32_t NR10 = 0x00;
	static constexpr std::uint32_t NR11 = 0x01;
	static constexpr std::uint32_t NR12 = 0x02;
	static constexpr std::uint32_t NR13 = 0x03;
	static constexpr std::uint32_t NR14 = 0x04;
	static constexpr std::uint32_t NR21 = 0x06;
	static constexpr std::uint32_t NR22 = 0x07;
	static constexpr std::uint32_t NR23 = 0x08;
	static constexpr std::uint32_t NR24 = 0x09;
	static constexpr std::uint32_t NR30 = 0x0A;
	static constexpr std::uint32_t NR31 = 0x0B;
	static constexpr std::uint32_t NR32 = 0x0C;
	static constexpr std::uint32_t NR33 = 0x0D;
	static constexpr std::uint32_t NR34 = 0x0E;
	static constexpr std::uint32_t NR41 = 0x10;
	static constexpr std::uint32_t NR42 = 0x11;
	static constexpr std::uint32_t NR43 = 0x12;
	static constexpr std::uint32_t NR44 = 0x13;
	static constexpr std::uint32_t NR50 = 0x14;
	static constexpr std::uint32_t NR51 = 0x15;
	static constexpr std::uint32_t NR52 = 0x16;
	static constexpr std::uint32_t WAVE_RAM = 0x20;

	GbApuDevice()
		: m_dc(NATIVE_RATE)
	{
		reset();
	}

	[[nodiscard]] std::string_view name() const noexcept override
	{
		return "Game Boy APU";
	}

	[[nodiscard]] std::uint32_t nativeRate() const noexcept override
	{
		return NATIVE_RATE;
	}

	void reset() override
	{
		m_s = State{};
		m_s.noise.lfsr = 0x7FFF;
		m_dc.reset();
	}

	/// @brief チャンネル (0 = 矩形波 1、1 = 矩形波 2、2 = 波形、3 = ノイズ) が今鳴っているか
	[[nodiscard]] bool channelEnabled(int channel) const noexcept
	{
		switch (channel)
		{
		case 0: return m_s.pulse[0].enabled;
		case 1: return m_s.pulse[1].enabled;
		case 2: return m_s.wave.enabled;
		case 3: return m_s.noise.enabled;
		default: return false;
		}
	}

	void write(std::uint32_t port, std::uint32_t reg, std::uint32_t value) override
	{
		static_cast<void>(port);
		const auto v = static_cast<std::uint8_t>(value);
		if (reg >= WAVE_RAM)
		{
			if (reg < WAVE_RAM + 16)
			{
				m_s.waveRam[reg - WAVE_RAM] = v;
			}
			return;
		}
		if (reg == NR52)
		{
			writePower(v);
			return;
		}
		if (!m_s.power)
		{
			return;
		}
		switch (reg)
		{
		case NR10: writeSweep(v); break;
		case NR11: writePulseLength(m_s.pulse[0], v); break;
		case NR12: writeEnvelope(m_s.pulse[0], v); break;
		case NR13: m_s.pulse[0].freq = (m_s.pulse[0].freq & 0x700) | v; break;
		case NR14: writePulseHigh(0, v); break;
		case NR21: writePulseLength(m_s.pulse[1], v); break;
		case NR22: writeEnvelope(m_s.pulse[1], v); break;
		case NR23: m_s.pulse[1].freq = (m_s.pulse[1].freq & 0x700) | v; break;
		case NR24: writePulseHigh(1, v); break;
		case NR30:
			m_s.wave.dac = (v & 0x80) != 0;
			if (!m_s.wave.dac)
			{
				m_s.wave.enabled = false;
			}
			break;
		case NR31: m_s.wave.length = 256 - v; break;
		case NR32: m_s.wave.volumeCode = (v >> 5) & 3; break;
		case NR33: m_s.wave.freq = (m_s.wave.freq & 0x700) | v; break;
		case NR34: writeWaveHigh(v); break;
		case NR41: m_s.noise.length = 64 - (v & 0x3F); break;
		case NR42: writeEnvelope(m_s.noise, v); break;
		case NR43:
			m_s.noise.shift = v >> 4;
			m_s.noise.narrow = (v & 0x08) != 0;
			m_s.noise.divisor = v & 7;
			break;
		case NR44: writeNoiseHigh(v); break;
		case NR50: m_s.masterLeft = (v >> 4) & 7; m_s.masterRight = v & 7; break;
		case NR51: m_s.panning = v; break;
		default: break;
		}
	}

	void generate(float* out, std::uint32_t frames) override
	{
		for (std::uint32_t i = 0; i < frames; ++i)
		{
			tick();
			int left = 0;
			int right = 0;
			mix(left, right);
			const float l = static_cast<float>(left * (m_s.masterLeft + 1)) * (OUTPUT_GAIN / (15.0f * 8.0f));
			const float r = static_cast<float>(right * (m_s.masterRight + 1)) * (OUTPUT_GAIN / (15.0f * 8.0f));
			out[i * 2] = m_dc.process(0, l);
			out[i * 2 + 1] = m_dc.process(1, r);
		}
	}

	[[nodiscard]] std::vector<std::uint8_t> saveState() override
	{
		std::vector<std::uint8_t> buffer(sizeof(State) + sizeof(DcBlocker));
		std::memcpy(buffer.data(), &m_s, sizeof(State));
		std::memcpy(buffer.data() + sizeof(State), &m_dc, sizeof(DcBlocker));
		return buffer;
	}

	bool loadState(const std::vector<std::uint8_t>& saved) override
	{
		if (saved.size() != sizeof(State) + sizeof(DcBlocker))
		{
			return false;
		}
		std::memcpy(&m_s, saved.data(), sizeof(State));
		std::memcpy(&m_dc, saved.data() + sizeof(State), sizeof(DcBlocker));
		return true;
	}

private:
	/// @brief 矩形波、ノイズが共有する音量エンベロープとチャンネルの有効状態
	struct Envelope
	{
		bool enabled = false;
		bool dac = false;
		bool lengthEnable = false;
		int length = 0;
		int volume = 0;
		int initialVolume = 0;
		bool up = false;
		int period = 0;
		int timer = 0;
	};

	struct Pulse : Envelope
	{
		int duty = 0;
		int freq = 0;
		int timer2 = 0; ///< 周波数タイマー (ネイティブレートのティック数)
		int position = 0;
		int sweepPeriod = 0;
		int sweepShift = 0;
		bool sweepNegate = false;
		bool sweepActive = false;
		int sweepTimer = 0;
		int shadow = 0;
	};

	struct Wave
	{
		bool enabled = false;
		bool dac = false;
		bool lengthEnable = false;
		int length = 0;
		int volumeCode = 0;
		int freq = 0;
		int timer = 0;
		int position = 0;
	};

	struct Noise : Envelope
	{
		int shift = 0;
		bool narrow = false;
		int divisor = 0;
		int timer2 = 0;
		std::uint16_t lfsr = 0x7FFF;
	};

	struct State
	{
		bool power = false;
		int frameCounter = 0;
		int frameStep = 0;
		int masterLeft = 7;
		int masterRight = 7;
		std::uint8_t panning = 0;
		Pulse pulse[2];
		Wave wave;
		Noise noise;
		std::array<std::uint8_t, 16> waveRam{};
	};
	static_assert(std::is_trivially_copyable_v<State>);

	static constexpr int FRAME_TICKS = 4096; ///< 512 Hz = 2097152 / 4096

	static void writeEnvelope(Envelope& e, std::uint8_t v)
	{
		e.initialVolume = v >> 4;
		e.up = (v & 0x08) != 0;
		e.period = v & 7;
		e.dac = (v & 0xF8) != 0;
		if (!e.dac)
		{
			e.enabled = false;
		}
	}

	static void writePulseLength(Pulse& p, std::uint8_t v)
	{
		p.duty = v >> 6;
		p.length = 64 - (v & 0x3F);
	}

	void writeSweep(std::uint8_t v)
	{
		Pulse& p = m_s.pulse[0];
		p.sweepPeriod = (v >> 4) & 7;
		p.sweepNegate = (v & 0x08) != 0;
		p.sweepShift = v & 7;
	}

	void writePulseHigh(int index, std::uint8_t v)
	{
		Pulse& p = m_s.pulse[index];
		p.freq = (p.freq & 0xFF) | ((v & 7) << 8);
		p.lengthEnable = (v & 0x40) != 0;
		if ((v & 0x80) != 0)
		{
			triggerPulse(index);
		}
	}

	void triggerPulse(int index)
	{
		Pulse& p = m_s.pulse[index];
		p.enabled = p.dac;
		if (p.length == 0)
		{
			p.length = 64;
		}
		p.timer2 = (2048 - p.freq) * 2;
		p.volume = p.initialVolume;
		p.timer = p.period != 0 ? p.period : 8;
		if (index == 0)
		{
			p.shadow = p.freq;
			p.sweepTimer = p.sweepPeriod != 0 ? p.sweepPeriod : 8;
			p.sweepActive = (p.sweepPeriod != 0) || (p.sweepShift != 0);
			if (p.sweepShift != 0 && sweepTarget(p) > 2047)
			{
				p.enabled = false;
			}
		}
	}

	void writeWaveHigh(std::uint8_t v)
	{
		Wave& w = m_s.wave;
		w.freq = (w.freq & 0xFF) | ((v & 7) << 8);
		w.lengthEnable = (v & 0x40) != 0;
		if ((v & 0x80) != 0)
		{
			w.enabled = w.dac;
			if (w.length == 0)
			{
				w.length = 256;
			}
			w.timer = 2048 - w.freq;
			w.position = 0;
		}
	}

	void writeNoiseHigh(std::uint8_t v)
	{
		Noise& n = m_s.noise;
		n.lengthEnable = (v & 0x40) != 0;
		if ((v & 0x80) != 0)
		{
			n.enabled = n.dac;
			if (n.length == 0)
			{
				n.length = 64;
			}
			n.timer2 = noisePeriod(n);
			n.volume = n.initialVolume;
			n.timer = n.period != 0 ? n.period : 8;
			n.lfsr = 0x7FFF;
		}
	}

	void writePower(std::uint8_t v)
	{
		const bool on = (v & 0x80) != 0;
		if (on && !m_s.power)
		{
			m_s.frameCounter = 0;
			m_s.frameStep = 0;
		}
		else if (!on && m_s.power)
		{
			const auto ram = m_s.waveRam;
			m_s = State{};
			m_s.noise.lfsr = 0x7FFF;
			m_s.waveRam = ram;
		}
		m_s.power = on;
	}

	[[nodiscard]] static int noisePeriod(const Noise& n) noexcept
	{
		// 分周比 (クロック数) は 8、16、32、48、...、112。ティックは 2 クロックなので半分
		static constexpr int HALF_DIVISOR[8] = {4, 8, 16, 24, 32, 40, 48, 56};
		return HALF_DIVISOR[n.divisor] << n.shift;
	}

	[[nodiscard]] static int sweepTarget(const Pulse& p) noexcept
	{
		const int delta = p.shadow >> p.sweepShift;
		return p.sweepNegate ? p.shadow - delta : p.shadow + delta;
	}

	void tick()
	{
		if (!m_s.power)
		{
			return;
		}
		if (++m_s.frameCounter >= FRAME_TICKS)
		{
			m_s.frameCounter = 0;
			frameStep();
		}
		for (Pulse& p : m_s.pulse)
		{
			if (--p.timer2 <= 0)
			{
				p.timer2 += (2048 - p.freq) * 2;
				p.position = (p.position + 1) & 7;
			}
		}
		if (--m_s.wave.timer <= 0)
		{
			m_s.wave.timer += 2048 - m_s.wave.freq;
			m_s.wave.position = (m_s.wave.position + 1) & 31;
		}
		Noise& n = m_s.noise;
		if (--n.timer2 <= 0)
		{
			n.timer2 += noisePeriod(n);
			if (n.shift < 14) // 実機は shift 14 と 15 でノイズのクロックが止まる
			{
				const std::uint16_t feedback = static_cast<std::uint16_t>((n.lfsr ^ (n.lfsr >> 1)) & 1u);
				n.lfsr = static_cast<std::uint16_t>((n.lfsr >> 1) | (feedback << 14));
				if (n.narrow)
				{
					n.lfsr = static_cast<std::uint16_t>((n.lfsr & ~0x40u) | (feedback << 6));
				}
			}
		}
	}

	void frameStep()
	{
		const int step = m_s.frameStep;
		m_s.frameStep = (step + 1) & 7;
		if ((step & 1) == 0)
		{
			clockLength(m_s.pulse[0]);
			clockLength(m_s.pulse[1]);
			clockLength(m_s.noise);
			Wave& w = m_s.wave;
			if (w.lengthEnable && w.length > 0 && --w.length == 0)
			{
				w.enabled = false;
			}
		}
		if (step == 2 || step == 6)
		{
			clockSweep(m_s.pulse[0]);
		}
		if (step == 7)
		{
			clockEnvelope(m_s.pulse[0]);
			clockEnvelope(m_s.pulse[1]);
			clockEnvelope(m_s.noise);
		}
	}

	static void clockLength(Envelope& e)
	{
		if (e.lengthEnable && e.length > 0 && --e.length == 0)
		{
			e.enabled = false;
		}
	}

	static void clockEnvelope(Envelope& e)
	{
		if (e.period == 0 || --e.timer > 0)
		{
			return;
		}
		e.timer = e.period;
		if (e.up && e.volume < 15)
		{
			++e.volume;
		}
		else if (!e.up && e.volume > 0)
		{
			--e.volume;
		}
	}

	static void clockSweep(Pulse& p)
	{
		if (--p.sweepTimer > 0)
		{
			return;
		}
		p.sweepTimer = p.sweepPeriod != 0 ? p.sweepPeriod : 8;
		if (!p.sweepActive || p.sweepPeriod == 0)
		{
			return;
		}
		const int target = sweepTarget(p);
		if (target > 2047)
		{
			p.enabled = false;
		}
		else if (p.sweepShift != 0)
		{
			p.shadow = target;
			p.freq = target;
			if (sweepTarget(p) > 2047)
			{
				p.enabled = false;
			}
		}
	}

	[[nodiscard]] static int pulseLevel(const Pulse& p) noexcept
	{
		static constexpr std::uint8_t DUTY_BITS[4] = {0x01, 0x81, 0x87, 0x7E};
		if (!p.enabled)
		{
			return 0;
		}
		return ((DUTY_BITS[p.duty & 3] >> (7 - p.position)) & 1) != 0 ? p.volume : 0;
	}

	[[nodiscard]] int waveLevel() const noexcept
	{
		const Wave& w = m_s.wave;
		if (!w.enabled)
		{
			return 0;
		}
		const std::uint8_t byte = m_s.waveRam[static_cast<std::size_t>(w.position >> 1)];
		const int sample = (w.position & 1) == 0 ? byte >> 4 : byte & 0x0F;
		static constexpr int SHIFT[4] = {4, 0, 1, 2};
		return sample >> SHIFT[w.volumeCode];
	}

	[[nodiscard]] int noiseLevel() const noexcept
	{
		const Noise& n = m_s.noise;
		return (n.enabled && (n.lfsr & 1u) == 0) ? n.volume : 0;
	}

	/// @brief 4 声の 4bit の値を、NR51 の割り当てで左右に足す
	void mix(int& left, int& right) const noexcept
	{
		const int level[4] = {pulseLevel(m_s.pulse[0]), pulseLevel(m_s.pulse[1]), waveLevel(), noiseLevel()};
		for (int c = 0; c < 4; ++c)
		{
			if ((m_s.panning & (0x10 << c)) != 0)
			{
				left += level[c];
			}
			if ((m_s.panning & (0x01 << c)) != 0)
			{
				right += level[c];
			}
		}
	}

	State m_s;
	DcBlocker m_dc;
};

} // namespace mitiru_mml
