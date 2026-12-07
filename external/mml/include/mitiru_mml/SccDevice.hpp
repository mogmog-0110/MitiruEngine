#pragma once
/// @file SccDevice.hpp
/// @brief Konami SCC (K051649) と SCC+ (K052539) の Device (層 1): 公開されているレジスタの仕様から自前で書いたエミュレーター
/// @details 8bit 符号つきの 32 点の波形を持つ声が 5 つ。外部のソースは使っていない。
///          write() の port 0 は SCC のレジスタの並び (0x00〜0x7F 波形 4 声分、0x80〜0x89 周波数、0x8A〜0x8E 音量、0x8F 有効ビット)。
///          波形の 4 声目 (0x60〜0x7F) は 5 声目と共有する。port 1 は SCC+ の並び (0x00〜0x9F 波形 5 声分、
///          0xA0〜0xA9 周波数、0xAA〜0xAE 音量、0xAF 有効ビット) で、5 声目が自分の波形を持つ。
///          1 点の長さは (周波数レジスタ + 1) クロックで、周波数レジスタが 9 未満の声は止まる。ネイティブレートは
///          クロックそのもの (3.579545 MHz) で、声が変わる点まで同じ値を詰めて生成するので、速くはない代わりに周期の端数を丸めない。
///          モノラルで、直流除去はしない (波形が 0 を中心に振れるため)。

#include <mitiru_mml/ChipDevice.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mitiru_mml
{

/// @brief SCC / SCC+ のエミュレーター
class SccDevice final : public ChipDevice
{
public:
	static constexpr std::uint32_t CLOCK = 3579545;
	static constexpr std::uint32_t NATIVE_RATE = CLOCK;
	static constexpr int CHANNELS = 5;
	static constexpr int WAVE_LENGTH = 32;
	/// @brief 周波数レジスタがこの値より小さい声は鳴らない
	static constexpr int MIN_FREQUENCY_REGISTER = 9;
	/// @brief 出力にかける係数 (1 声が最大音量で振幅 0.25 になる)
	static constexpr float OUTPUT_GAIN = 0.25f;

	/// @brief SCC+ の並びの reg (port 1)
	static constexpr std::uint32_t PLUS_FREQUENCY = 0xA0;
	static constexpr std::uint32_t PLUS_VOLUME = 0xAA;
	static constexpr std::uint32_t PLUS_ENABLE = 0xAF;

	SccDevice()
	{
		reset();
	}

	[[nodiscard]] std::string_view name() const noexcept override
	{
		return "Konami SCC";
	}

	[[nodiscard]] std::uint32_t nativeRate() const noexcept override
	{
		return NATIVE_RATE;
	}

	void reset() override
	{
		m_s = State{};
	}

	void write(std::uint32_t port, std::uint32_t reg, std::uint32_t value) override
	{
		const auto v = static_cast<std::uint8_t>(value);
		const bool plus = (port != 0);
		const std::uint32_t waveEnd = plus ? 0xA0u : 0x80u;
		const std::uint32_t freqBase = waveEnd;
		const std::uint32_t volBase = waveEnd + 0x0Au;
		const std::uint32_t enableReg = waveEnd + 0x0Fu;
		if (reg < waveEnd)
		{
			const auto channel = static_cast<std::size_t>(reg / WAVE_LENGTH);
			const auto at = static_cast<std::size_t>(reg % WAVE_LENGTH);
			m_s.wave[channel][at] = static_cast<std::int8_t>(v);
			if (!plus && channel == 3)
			{
				m_s.wave[4][at] = static_cast<std::int8_t>(v); // SCC は 4 声目と 5 声目が波形メモリを共有する
			}
		}
		else if (reg < freqBase + 10)
		{
			const auto channel = static_cast<std::size_t>((reg - freqBase) / 2);
			int& freq = m_s.freq[channel];
			if (((reg - freqBase) & 1u) == 0)
			{
				freq = (freq & 0xF00) | v;
			}
			else
			{
				freq = (freq & 0x0FF) | ((v & 0x0F) << 8);
			}
			m_s.counter[channel] = std::min(m_s.counter[channel], freq + 1);
		}
		else if (reg >= volBase && reg < volBase + 5)
		{
			m_s.volume[reg - volBase] = v & 0x0F;
		}
		else if (reg == enableReg)
		{
			m_s.enable = v & 0x1F;
		}
	}

	void generate(float* out, std::uint32_t frames) override
	{
		std::uint32_t done = 0;
		while (done < frames)
		{
			const float level = currentLevel();
			std::uint32_t run = frames - done;
			for (int c = 0; c < CHANNELS; ++c)
			{
				if (running(c))
				{
					run = std::min(run, static_cast<std::uint32_t>(std::max(1, m_s.counter[static_cast<std::size_t>(c)])));
				}
			}
			float* p = out + static_cast<std::size_t>(done) * 2;
			std::fill(p, p + static_cast<std::size_t>(run) * 2, level);
			done += run;
			for (int c = 0; c < CHANNELS; ++c)
			{
				if (!running(c))
				{
					continue;
				}
				const auto u = static_cast<std::size_t>(c);
				m_s.counter[u] -= static_cast<int>(run);
				if (m_s.counter[u] <= 0)
				{
					m_s.counter[u] = m_s.freq[u] + 1;
					m_s.position[u] = (m_s.position[u] + 1) & (WAVE_LENGTH - 1);
				}
			}
		}
	}

	[[nodiscard]] std::vector<std::uint8_t> saveState() override
	{
		std::vector<std::uint8_t> buffer(sizeof(State));
		std::memcpy(buffer.data(), &m_s, sizeof(State));
		return buffer;
	}

	bool loadState(const std::vector<std::uint8_t>& saved) override
	{
		if (saved.size() != sizeof(State))
		{
			return false;
		}
		std::memcpy(&m_s, saved.data(), sizeof(State));
		return true;
	}

private:
	struct State
	{
		std::array<std::array<std::int8_t, WAVE_LENGTH>, CHANNELS> wave{};
		std::array<int, CHANNELS> freq{};
		std::array<int, CHANNELS> volume{};
		std::array<int, CHANNELS> counter{};
		std::array<int, CHANNELS> position{};
		int enable = 0;
	};
	static_assert(std::is_trivially_copyable_v<State>);

	[[nodiscard]] bool running(int channel) const noexcept
	{
		const auto u = static_cast<std::size_t>(channel);
		return ((m_s.enable >> channel) & 1) != 0 && m_s.freq[u] >= MIN_FREQUENCY_REGISTER;
	}

	/// @brief 5 声の今の値を足して、-1〜1 の範囲に直す (波形 ±128 × 音量 15 で 1 声ぶんが OUTPUT_GAIN)
	[[nodiscard]] float currentLevel() const noexcept
	{
		int sum = 0;
		for (int c = 0; c < CHANNELS; ++c)
		{
			if (running(c))
			{
				const auto u = static_cast<std::size_t>(c);
				sum += m_s.wave[u][static_cast<std::size_t>(m_s.position[u])] * m_s.volume[u];
			}
		}
		return static_cast<float>(sum) * (OUTPUT_GAIN / (128.0f * 15.0f));
	}

	State m_s;
};

} // namespace mitiru_mml
