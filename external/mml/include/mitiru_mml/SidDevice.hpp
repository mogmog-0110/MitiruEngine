#pragma once
/// @file SidDevice.hpp
/// @brief MOS 6581 / 8580 (SID) 相当の Device (層 1): 公開されているデータシートの仕様から自前で書いたエミュレーター
/// @details 3 声、声ごとに 24bit の位相、三角波、ノコギリ波、パルス波 (12bit の幅)、ノイズ (23bit の LFSR)、
///          ADSR、リングモジュレーション、ハードシンク。フィルターは 11bit のカットオフ、4bit のレゾナンス、
///          ローパス、バンドパス、ハイパス (の組み合わせ)、声ごとの入り口の選択。
///          レジスタの並びと ADSR の時間はデータシートの記述。ADSR の周期の表、指数の減衰の区切り、ノイズの LFSR のタップ
///          のようなカウンターの細部は、ハードウェアの動作を公開している資料の記述による。この作業では、どのエミュレーターの
///          ソース (reSID など GPL の物を含む) も読んでおらず、使ってもいない。write() の port は無視し、reg は
///          実機の 0x00〜0x18 (声 1 = 0x00〜0x06、声 2 = 0x07〜0x0D、声 3 = 0x0E〜0x14、0x15 = FC 下位 3bit、0x16 = FC 上位、
///          0x17 = レゾナンスとフィルターの入り口、0x18 = モードと全体の音量)。
///          実機との違い。(1) 波形を組み合わせたときは、実機の複雑な値でなく各波形の AND にした。(2) フィルターは
///          理想の状態変数フィルターで、6581 と 8580 の違いはカットオフの曲線だけ (どちらもデータシートの範囲の近似で、実機の測定ではない)。
///          (3) 声ごとの音量は実機に無いので、拡張のレジスタ 0x20〜0x22 (0〜15、既定 15) を足した。
///          (4) 6581 のエンベロープの ADSR 遅延の不具合と、アナログの直流のずれは作らない。
///          (5) ネイティブレートはクロックの 1/4。位相と ADSR の数え方は 4 クロックぶんをまとめて進めるが、平均の速さは同じ。

#include <mitiru_mml/ChipDevice.hpp>
#include <mitiru_mml/DcBlocker.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mitiru_mml
{

/// @brief SID の種類 (フィルターのカットオフの曲線だけが違う)
enum class SidModel
{
	Mos6581,
	Mos8580,
};

/// @brief SID のエミュレーター
class SidDevice final : public ChipDevice
{
public:
	/// @brief PAL の C64 のクロック
	static constexpr std::uint32_t CLOCK_PAL = 985248;
	static constexpr std::uint32_t CLOCK_NTSC = 1022727;
	static constexpr std::uint32_t CYCLES_PER_TICK = 4;
	/// @brief 声 1 つぶんのレジスタの数と、各レジスタの位置 (声の先頭からのオフセット)
	static constexpr std::uint32_t VOICE_SPAN = 7;
	static constexpr std::uint32_t FREQ_LO = 0;
	static constexpr std::uint32_t FREQ_HI = 1;
	static constexpr std::uint32_t PULSE_LO = 2;
	static constexpr std::uint32_t PULSE_HI = 3;
	static constexpr std::uint32_t CONTROL = 4;
	static constexpr std::uint32_t ATTACK_DECAY = 5;
	static constexpr std::uint32_t SUSTAIN_RELEASE = 6;
	static constexpr std::uint32_t FILTER_LO = 0x15;
	static constexpr std::uint32_t FILTER_HI = 0x16;
	static constexpr std::uint32_t FILTER_ROUTE = 0x17;
	static constexpr std::uint32_t MODE_VOLUME = 0x18;
	/// @brief 声ごとの音量の拡張のレジスタ (0x20 + 声の番号、0〜15)
	static constexpr std::uint32_t VOICE_GAIN = 0x20;
	/// @brief コントロールレジスタのビット
	static constexpr std::uint32_t GATE = 0x01;
	static constexpr std::uint32_t SYNC = 0x02;
	static constexpr std::uint32_t RING = 0x04;
	static constexpr std::uint32_t TEST = 0x08;
	static constexpr std::uint32_t TRIANGLE = 0x10;
	static constexpr std::uint32_t SAWTOOTH = 0x20;
	static constexpr std::uint32_t PULSE = 0x40;
	static constexpr std::uint32_t NOISE = 0x80;
	/// @brief 出力にかける係数 (1 声が最大音量で振幅 0.25 になる)
	static constexpr float OUTPUT_GAIN = 0.25f;

	explicit SidDevice(SidModel model = SidModel::Mos6581, std::uint32_t clock = CLOCK_PAL)
		: m_model(model)
		, m_clock(clock)
		, m_dc(clock / CYCLES_PER_TICK)
	{
		reset();
	}

	[[nodiscard]] std::string_view name() const noexcept override
	{
		return m_model == SidModel::Mos6581 ? "MOS 6581" : "MOS 8580";
	}

	[[nodiscard]] std::uint32_t nativeRate() const noexcept override
	{
		return m_clock / CYCLES_PER_TICK;
	}

	[[nodiscard]] std::uint32_t clock() const noexcept
	{
		return m_clock;
	}

	void reset() override
	{
		m_s = State{};
		for (Voice& voice : m_s.voice)
		{
			voice.lfsr = LFSR_INITIAL;
			voice.gain = 15;
		}
		updateFilterCoefficients();
		m_dc.reset();
	}

	void write(std::uint32_t port, std::uint32_t reg, std::uint32_t value) override
	{
		static_cast<void>(port);
		const auto v = static_cast<std::uint8_t>(value);
		if (reg >= VOICE_GAIN && reg < VOICE_GAIN + 3)
		{
			m_s.voice[reg - VOICE_GAIN].gain = v & 0x0F;
			return;
		}
		if (reg < VOICE_SPAN * 3)
		{
			writeVoice(m_s.voice[reg / VOICE_SPAN], reg % VOICE_SPAN, v);
			return;
		}
		switch (reg)
		{
		case FILTER_LO:
			m_s.cutoff = (m_s.cutoff & 0x7F8) | (v & 7);
			updateFilterCoefficients();
			break;
		case FILTER_HI:
			m_s.cutoff = (m_s.cutoff & 7) | (static_cast<int>(v) << 3);
			updateFilterCoefficients();
			break;
		case FILTER_ROUTE:
			m_s.route = v & 7;
			m_s.resonance = v >> 4;
			updateFilterCoefficients();
			break;
		case MODE_VOLUME:
			m_s.mode = v >> 4;
			m_s.volume = v & 0x0F;
			break;
		default:
			break;
		}
	}

	void generate(float* out, std::uint32_t frames) override
	{
		for (std::uint32_t i = 0; i < frames; ++i)
		{
			const float sample = m_dc.process(0, step());
			out[i * 2] = sample;
			out[i * 2 + 1] = sample;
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

	/// @brief 声の今のエンベロープの値 (0〜255)。テスト用
	[[nodiscard]] int envelopeLevel(int voice) const noexcept
	{
		return m_s.voice[static_cast<std::size_t>(voice)].level;
	}

	/// @brief フィルターのカットオフ (Hz)。テスト用
	[[nodiscard]] double cutoffHz() const noexcept
	{
		return cutoffToHz(m_model, m_s.cutoff);
	}

	/// @brief 11bit のカットオフのレジスタ値から Hz を求める (データシートの 30 Hz〜12 kHz の近似)
	[[nodiscard]] static double cutoffToHz(SidModel model, int cutoff) noexcept
	{
		const double x = static_cast<double>(cutoff) / 2047.0;
		const double shaped = (model == SidModel::Mos8580) ? x : x * x * (0.35 + 0.65 * x);
		return 30.0 + 11970.0 * shaped;
	}

private:
	static constexpr std::uint32_t LFSR_INITIAL = 0x7FFFF8;
	static constexpr int RELEASE = 2;
	static constexpr int ATTACK = 0;
	static constexpr int DECAY = 1;

	struct Voice
	{
		std::uint32_t accumulator = 0;
		std::uint32_t frequency = 0;
		std::uint32_t pulseWidth = 0;
		std::uint32_t control = 0;
		std::uint32_t lfsr = LFSR_INITIAL;
		int attack = 0;
		int decay = 0;
		int sustain = 0;
		int release = 0;
		int gain = 15;
		int phase = RELEASE;
		int level = 0;
		int rateCounter = 0;
		int exponentialCounter = 0;
	};

	struct State
	{
		Voice voice[3];
		int cutoff = 0;
		int resonance = 0;
		int route = 0;
		int mode = 0;
		int volume = 0;
		float filterW = 0.0f;
		float filterQInverse = 1.0f;
		float low = 0.0f;
		float band = 0.0f;
	};
	static_assert(std::is_trivially_copyable_v<State>);

	void writeVoice(Voice& v, std::uint32_t offset, std::uint8_t value)
	{
		switch (offset)
		{
		case FREQ_LO: v.frequency = (v.frequency & 0xFF00u) | value; break;
		case FREQ_HI: v.frequency = (v.frequency & 0x00FFu) | (static_cast<std::uint32_t>(value) << 8); break;
		case PULSE_LO: v.pulseWidth = (v.pulseWidth & 0xF00u) | value; break;
		case PULSE_HI: v.pulseWidth = (v.pulseWidth & 0x0FFu) | (static_cast<std::uint32_t>(value & 0x0F) << 8); break;
		case CONTROL:
		{
			const bool wasGate = (v.control & GATE) != 0;
			const bool gate = (value & GATE) != 0;
			v.control = value;
			if (gate && !wasGate)
			{
				v.phase = ATTACK;
			}
			else if (!gate && wasGate)
			{
				v.phase = RELEASE;
			}
			if ((value & TEST) != 0)
			{
				v.accumulator = 0;
				v.lfsr = LFSR_INITIAL;
			}
			break;
		}
		case ATTACK_DECAY:
			v.attack = value >> 4;
			v.decay = value & 0x0F;
			break;
		default:
			v.sustain = value >> 4;
			v.release = value & 0x0F;
			break;
		}
	}

	void updateFilterCoefficients()
	{
		const double hz = cutoffToHz(m_model, m_s.cutoff);
		m_s.filterW = static_cast<float>(2.0 * 3.14159265358979323846 * hz / static_cast<double>(nativeRate()));
		// 1/Q: レゾナンス 0 で 1.4 (なだらか)、15 で 0.25 (鋭い)
		m_s.filterQInverse = 1.4f - static_cast<float>(m_s.resonance) * (1.15f / 15.0f);
	}

	/// @brief エンベロープの 1 段の長さ (クロック数)。アタックの 2 ms〜8 s に対応する値で、デケイとリリースは同じ表の値にさらに
	///        指数の係数が掛かる
	[[nodiscard]] static int rateCycles(int index) noexcept
	{
		static constexpr int TABLE[16] = {9, 32, 63, 95, 149, 220, 267, 313, 392, 977, 1954, 3126, 3907, 11720, 19532, 31251};
		return TABLE[index & 15];
	}

	/// @brief 下がるときの指数の近似。レベルが低いほど 1 段が長くなる
	[[nodiscard]] static int exponentialPeriod(int level) noexcept
	{
		if (level > 93) return 1;
		if (level > 54) return 2;
		if (level > 26) return 4;
		if (level > 14) return 8;
		if (level > 6) return 16;
		if (level > 0) return 30;
		return 1;
	}

	static void stepEnvelope(Voice& v) noexcept
	{
		const int index = v.phase == ATTACK ? v.attack : v.phase == DECAY ? v.decay : v.release;
		v.rateCounter += static_cast<int>(CYCLES_PER_TICK);
		const int period = rateCycles(index);
		if (v.rateCounter < period)
		{
			return;
		}
		v.rateCounter -= period;
		if (v.phase == ATTACK)
		{
			if (v.level < 255)
			{
				++v.level;
			}
			if (v.level == 255)
			{
				v.phase = DECAY;
			}
			return;
		}
		if (++v.exponentialCounter < exponentialPeriod(v.level))
		{
			return;
		}
		v.exponentialCounter = 0;
		const bool holdsAtSustain = (v.phase == DECAY) && (v.level <= v.sustain * 17);
		if (!holdsAtSustain && v.level > 0)
		{
			--v.level;
		}
	}

	/// @brief 位相と、三角波のリングモジュレーションに使う最上位ビットの変化を求める
	void advanceOscillators() noexcept
	{
		bool carry[3];
		for (int n = 0; n < 3; ++n)
		{
			Voice& v = m_s.voice[n];
			const std::uint32_t before = v.accumulator;
			if ((v.control & TEST) != 0)
			{
				v.accumulator = 0;
			}
			else
			{
				v.accumulator = (v.accumulator + v.frequency * CYCLES_PER_TICK) & 0xFFFFFFu;
			}
			carry[n] = ((before & 0x800000u) == 0) && ((v.accumulator & 0x800000u) != 0);
			if (((v.accumulator & 0x80000u) != 0) && ((before & 0x80000u) == 0))
			{
				const std::uint32_t feedback = ((v.lfsr >> 22) ^ (v.lfsr >> 17)) & 1u;
				v.lfsr = ((v.lfsr << 1) | feedback) & 0x7FFFFFu;
			}
		}
		for (int n = 0; n < 3; ++n)
		{
			const int source = (n + 2) % 3; // 声 1 は声 3 に、声 2 は声 1 に、声 3 は声 2 に同期する
			if ((m_s.voice[n].control & SYNC) != 0 && carry[source])
			{
				m_s.voice[n].accumulator = 0;
			}
		}
	}

	/// @brief 声 1 つの波形 (12bit)。選ばれた波形が無ければ -1
	[[nodiscard]] int waveform(int n) const noexcept
	{
		const Voice& v = m_s.voice[n];
		const std::uint32_t select = v.control & (TRIANGLE | SAWTOOTH | PULSE | NOISE);
		if (select == 0)
		{
			return -1;
		}
		std::uint32_t out = 0xFFF;
		if ((select & TRIANGLE) != 0)
		{
			std::uint32_t msb = (v.accumulator >> 23) & 1u;
			if ((v.control & RING) != 0)
			{
				msb ^= (m_s.voice[(n + 2) % 3].accumulator >> 23) & 1u;
			}
			const std::uint32_t t = (v.accumulator >> 11) & 0xFFFu;
			out &= msb != 0 ? (t ^ 0xFFFu) : t;
		}
		if ((select & SAWTOOTH) != 0)
		{
			out &= v.accumulator >> 12;
		}
		if ((select & PULSE) != 0)
		{
			out &= ((v.accumulator >> 12) >= v.pulseWidth) ? 0xFFFu : 0u;
		}
		if ((select & NOISE) != 0)
		{
			const std::uint32_t l = v.lfsr;
			const std::uint32_t bits = ((l >> 20) & 1u) << 7 | ((l >> 18) & 1u) << 6 | ((l >> 14) & 1u) << 5
				| ((l >> 11) & 1u) << 4 | ((l >> 9) & 1u) << 3 | ((l >> 5) & 1u) << 2 | ((l >> 2) & 1u) << 1 | (l & 1u);
			out &= bits << 4;
		}
		return static_cast<int>(out);
	}

	/// @brief 1 ティック進めて、モノラルの出力 (±1 前後) を返す
	[[nodiscard]] float step() noexcept
	{
		advanceOscillators();
		float direct = 0.0f;
		float filtered = 0.0f;
		for (int n = 0; n < 3; ++n)
		{
			Voice& v = m_s.voice[n];
			stepEnvelope(v);
			const int wave = waveform(n);
			if (wave < 0)
			{
				continue;
			}
			// 12bit の波形の中心 (2048) を 0 にして、エンベロープ (0〜255) と声ごとの音量 (0〜15) を掛ける
			const float s = static_cast<float>((wave - 2048) * v.level) * (static_cast<float>(v.gain) / (15.0f * 2048.0f * 255.0f));
			const bool routed = (m_s.route & (1 << n)) != 0;
			if (routed)
			{
				filtered += s;
			}
			else if (n != 2 || (m_s.mode & 0x8) == 0)
			{
				direct += s; // 声 3 は、モードの bit7 (mode の bit3) が立っていてフィルターに通していないときだけ消える
			}
		}
		const float high = filtered - m_s.low - m_s.filterQInverse * m_s.band;
		m_s.band += m_s.filterW * high;
		m_s.low += m_s.filterW * m_s.band;
		float mixed = direct;
		if ((m_s.mode & 1) != 0) mixed += m_s.low;
		if ((m_s.mode & 2) != 0) mixed += m_s.band;
		if ((m_s.mode & 4) != 0) mixed += high;
		return mixed * (static_cast<float>(m_s.volume) / 15.0f) * OUTPUT_GAIN;
	}

	SidModel m_model;
	std::uint32_t m_clock;
	State m_s;
	DcBlocker m_dc;
};

} // namespace mitiru_mml
