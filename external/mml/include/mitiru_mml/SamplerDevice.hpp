#pragma once
/// @file SamplerDevice.hpp
/// @brief SF2 (SoundFont) のサンプルを、ストリーミングで鳴らす Device
/// @details 既存の MultiSampleInstrument::renderNote は 1 音を丸ごと先に描く作りで、発音の長さが
///          先に分からないと使えない。Device は発音と消音を別々のレジスタ書き込みで受けるので、
///          ゾーンのサンプル、ループ、エンベロープを読み出して、1 ブロックずつ鳴らす。
///          ネイティブレートは出力レートと同じ (レート変換は要らない)。
///
/// レジスタ (port = チャンネル 0〜15)
///   0x00 発音: value = 鍵 | (ベロシティ 0〜127 << 8) | (音ごとのゲイン << 16。1000 が 1 倍、0 は 1 倍)
///   0x01 消音: パーカッションのチャンネルは無視する (サンプルを最後まで鳴らす)
///   0x02 プログラム選択: value = プログラム | (バンク << 8)
///   0x03 音量 0〜127、0x04 定位 0〜127 (64 が中央)、0x05 音程 (セント。符号つき 32bit)
///   0x06 リリースの長さ (ミリ秒。0 なら SF2 の値)
///   0x07 モジュレーターと LFO (0 = 切、1 = 入)。入れたチャンネルだけ、SF2 のモジュレーター、ビブラートと
///        モジュレーションの LFO、カットオフの変化を効かせる。切っていれば音は従来と 1 ビットも変わらない
///   0x0B 高域通過フィルターのカットオフ (Hz)。0 は掛けない。次の発音から効く (double= が複製の低域を切るのに使う)
///   0x0C 発音ごとの変化の大きさ 0〜100 (%)。0 より大きいチャンネルは、同じ鍵の同じ役割のゾーンを順に選び、音程と開始位置を少しずらす
///   0x0D アタック (ミリ秒)、0x0E ディケイ (ミリ秒)、0x0F サステイン (% 0〜100)。書いたチャンネルだけ、次の発音から SF2 (SFZ) の値の代わりに使う
///   0x10 カットオフ (Hz。20000 以上は掛けない)、0x11 レゾナンス 0〜100。チャンネル全体の低域通過フィルターで、鳴っている音にも効く
///   0x12 サステインペダル (0 = 離す、1 = 踏む)。踏んでいる間の消音は、離すまでリリースに入らない。パーカッションのチャンネルは消音を受けないので効かない
///   0x13 ベロシティによるカットオフの下げ幅 (セント 0〜4800)。ベロシティ v の音は、SF2 のカットオフから (1 - v/128) 倍の幅だけ下がる。
///        2400 は SF2 の仕様の既定のモジュレーター (ベロシティ → カットオフ。ソースは負の直線、量 -2400) と同じ。0 は掛けない
///   0x14 モジュレーションエンベロープ (0 = 切、1 = 入)。mods=on のチャンネルだけ。SF2 のジェネレーター 7、11、25〜32 と、宛先がカットオフと音程のモジュレーターを効かせる。
///        MuseScore General のように、ベロシティによる音の明るさをこのエンベロープで作るフォントのためのもの。切っていれば音は従来と 1 ビットも変わらない
///   0x08 ピッチベンド 0〜16383 (8192 が中央)、0x09 ピッチベンド感度 (半音)、0x0A CC: value = CC 番号 | (値 0〜127 << 8)
///        (0x08〜0x0A は、モジュレーターを入れたときだけ音に効く)

#include <mitiru_mml/ChipDevice.hpp>
#include <mitiru_mml/ModernDsp.hpp>
#include <mitiru_mml/ModernRng.hpp>
#include <mitiru_mml/MultiSampleInstrument.hpp>
#include <mitiru_mml/Sf2File.hpp>
#include <mitiru_mml/Sf2Modulators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace mitiru_mml
{

/// @brief SF2 サンプラーの Device
class SamplerDevice final : public ChipDevice
{
public:
	static constexpr int CHANNELS = 16;
	static constexpr int PERCUSSION_CHANNEL = 9;   ///< GM と同じ。バンク 128 を使う
	static constexpr int PERCUSSION_BANK = 128;
	static constexpr int VOICES_PER_CHANNEL = 12;
	static constexpr int MAX_ZONES_PER_NOTE = 4;

	static constexpr std::uint32_t REG_NOTE_ON = 0x00;
	static constexpr std::uint32_t REG_NOTE_OFF = 0x01;
	static constexpr std::uint32_t REG_PROGRAM = 0x02;
	static constexpr std::uint32_t REG_VOLUME = 0x03;
	static constexpr std::uint32_t REG_PAN = 0x04;
	static constexpr std::uint32_t REG_TUNE = 0x05;
	static constexpr std::uint32_t REG_RELEASE = 0x06;
	static constexpr std::uint32_t REG_MODS = 0x07;
	static constexpr std::uint32_t REG_BEND = 0x08;
	static constexpr std::uint32_t REG_BEND_RANGE = 0x09;
	static constexpr std::uint32_t REG_CC = 0x0A;
	static constexpr std::uint32_t REG_HPF = 0x0B;
	static constexpr std::uint32_t REG_VARY = 0x0C;
	static constexpr std::uint32_t REG_ATTACK = 0x0D;
	static constexpr std::uint32_t REG_DECAY = 0x0E;
	static constexpr std::uint32_t REG_SUSTAIN = 0x0F;
	static constexpr std::uint32_t REG_CUTOFF = 0x10;
	static constexpr std::uint32_t REG_RESONANCE = 0x11;
	static constexpr std::uint32_t REG_PEDAL = 0x12;
	static constexpr std::uint32_t REG_VELCUT = 0x13;
	static constexpr std::uint32_t REG_MODENV = 0x14;
	/// 次の NOTE_ON 1 回だけの音程のずれ (1/100 セント。符号つき)。#tuning が和音の声ごとの音程に使う
	static constexpr std::uint32_t REG_NOTE_DETUNE = 0x20;
	/// 鳴っている音を切らず、REG_GLIDE の時間で鍵の音程へ動かす。音が無ければ新しく鳴らす
	static constexpr std::uint32_t REG_LEGATO = 0x21;
	/// レガートで音程を動かす時間 (ミリ秒。0 なら即座に変える)
	static constexpr std::uint32_t REG_GLIDE = 0x22;

	explicit SamplerDevice(std::uint32_t outputRate = 44100)
		: m_rate(outputRate)
	{
		reset();
	}

	/// @brief 使う SoundFont を渡す
	void setSoundFont(std::shared_ptr<const Sf2File> soundFont)
	{
		m_soundFont = std::move(soundFont);
		m_cache.clear();
		reset();
	}

	/// @brief チャンネルに楽器を直接渡す (SFZ や、既存の MultiSampleInstrument をこの時間軸で鳴らすのに使う)
	/// @details reset() の後も、この楽器に戻る。プログラム選択 (REG_PROGRAM) を書くと、SF2 の楽器に戻る
	void setInstrument(int channel, std::shared_ptr<const MultiSampleInstrument> instrument)
	{
		if (channel < 0 || channel >= CHANNELS)
		{
			return;
		}
		m_overrides[static_cast<std::size_t>(channel)] = std::move(instrument);
		m_channels[static_cast<std::size_t>(channel)].instrument = m_overrides[static_cast<std::size_t>(channel)];
		m_channels[static_cast<std::size_t>(channel)].seqCounters.clear();
	}

	[[nodiscard]] std::string_view name() const noexcept override
	{
		return "SF2 sampler";
	}

	[[nodiscard]] std::uint32_t nativeRate() const noexcept override
	{
		return m_rate;
	}

	void reset() override
	{
		for (int c = 0; c < CHANNELS; ++c)
		{
			Channel fresh;
			const auto& forced = m_overrides[static_cast<std::size_t>(c)];
			fresh.instrument = forced ? forced : lookup(c == PERCUSSION_CHANNEL ? PERCUSSION_BANK : 0, 0);
			m_channels[static_cast<std::size_t>(c)] = std::move(fresh);
		}
		m_age = 0;
	}

	void write(std::uint32_t port, std::uint32_t reg, std::uint32_t value) override
	{
		if (port >= static_cast<std::uint32_t>(CHANNELS))
		{
			return;
		}
		const int channel = static_cast<int>(port);
		Channel& ch = m_channels[port];
		switch (reg)
		{
		case REG_NOTE_ON:
			noteOn(channel, static_cast<int>(value & 0xFF), static_cast<int>((value >> 8) & 0x7F),
				static_cast<int>(value >> 16));
			break;
		case REG_NOTE_OFF:
			noteOff(channel);
			break;
		case REG_PROGRAM:
		{
			const int bank = (channel == PERCUSSION_CHANNEL) ? PERCUSSION_BANK : static_cast<int>((value >> 8) & 0xFF);
			m_overrides[port].reset();
			ch.instrument = lookup(bank, static_cast<int>(value & 0x7F));
			ch.seqCounters.clear();
			break;
		}
		case REG_VOLUME:
			ch.volume.target = static_cast<float>(std::min<std::uint32_t>(value, 127));
			break;
		case REG_PAN:
			ch.pan.target = static_cast<float>(std::min<std::uint32_t>(value, 127));
			break;
		case REG_TUNE:
			ch.tuneCents = static_cast<int>(static_cast<std::int32_t>(value));
			break;
		case REG_RELEASE:
			ch.releaseMs = static_cast<int>(value);
			break;
		case REG_MODS:
			ch.mods = (value != 0);
			break;
		case REG_BEND:
			setController(ch, ch.bend, ch.bendTarget, static_cast<float>(std::min<std::uint32_t>(value, 16383)));
			break;
		case REG_BEND_RANGE:
			ch.bendSemitones = static_cast<float>(std::min<std::uint32_t>(value, 127));
			break;
		case REG_CC:
			setController(ch, ch.cc[value & 0x7F], ch.ccTarget[value & 0x7F],
				static_cast<float>(std::min<std::uint32_t>((value >> 8) & 0xFF, 127)));
			break;
		case REG_HPF:
			ch.hpfHz = (value == 0) ? 0.0f : static_cast<float>(std::clamp<std::uint32_t>(value, 20, 8000));
			break;
		case REG_VARY:
			ch.vary = static_cast<float>(std::min<std::uint32_t>(value, 100)) * 0.01f;
			break;
		case REG_ATTACK:
			ch.attackMs = static_cast<int>(std::min<std::uint32_t>(value, 10000));
			break;
		case REG_DECAY:
			ch.decayMs = static_cast<int>(std::min<std::uint32_t>(value, 10000));
			break;
		case REG_SUSTAIN:
			ch.sustainPercent = static_cast<int>(std::min<std::uint32_t>(value, 100));
			break;
		case REG_CUTOFF:
			setChannelCutoff(ch, value);
			break;
		case REG_RESONANCE:
			ch.resonance = static_cast<float>(std::min<std::uint32_t>(value, 100)) * 0.01f;
			break;
		case REG_PEDAL:
			setPedal(ch, value != 0);
			break;
		case REG_VELCUT:
			ch.velocityCutCents = static_cast<int>(std::min<std::uint32_t>(value, 4800));
			break;
		case REG_MODENV:
			ch.modEnv = (value != 0);
			break;
		case REG_NOTE_DETUNE:
			ch.pendingDetuneCents = static_cast<double>(static_cast<std::int32_t>(value)) * 0.01;
			break;
		case REG_LEGATO:
			legato(channel, ch, static_cast<int>(value & 0x7F));
			break;
		case REG_GLIDE:
			ch.glideMs = static_cast<int>(std::min<std::uint32_t>(value, 5000));
			break;
		default:
			break;
		}
	}

	void generate(float* out, std::uint32_t frames) override
	{
		std::fill(out, out + static_cast<std::size_t>(frames) * 2, 0.0f);
		std::uint32_t done = 0;
		while (done < frames)
		{
			const int len = static_cast<int>(std::min<std::uint32_t>(modern_dsp::CONTROL_BLOCK, frames - done));
			const float coef = modern_dsp::smoothCoef(len, 0.004, static_cast<double>(m_rate));
			for (auto& ch : m_channels)
			{
				ch.volume.step(coef);
				ch.pan.step(coef);
				if (ch.cutoffActive)
				{
					stepChannelCutoff(ch, coef);
				}
				float gl = 0.0f;
				float gr = 0.0f;
				modern_dsp::panGains(ch.pan.current, gl, gr);
				const float gain = modern_dsp::volumeCurve127(static_cast<int>(std::lround(ch.volume.current))) * OUTPUT_SCALE;
				if (ch.mods)
				{
					stepControllers(ch, coef);
					sf2_mod::Inputs inputs;
					inputs.bend = ch.bend;
					inputs.bendSemitones = ch.bendSemitones;
					inputs.cc = ch.cc.data();
					for (auto& v : ch.voices)
					{
						if (v.active)
						{
							inputs.velocity = v.velocity;
							inputs.key = v.key;
							const double glide = glideRatio(v, len);
							renderVoiceMods(v, inputs, ch.velocityCutCents, ch.modEnv, out + static_cast<std::size_t>(done) * 2, len, gain * gl, gain * gr, glide);
						}
					}
					continue;
				}
				for (auto& v : ch.voices)
				{
					if (v.active)
					{
						const double glide = glideRatio(v, len);
						renderVoice(v, out + static_cast<std::size_t>(done) * 2, len, gain * gl, gain * gr, glide);
					}
				}
			}
			done += static_cast<std::uint32_t>(len);
		}
	}

	/// @brief 鳴っているボイスの数 (テスト用)
	[[nodiscard]] int activeVoiceCount() const noexcept
	{
		int n = 0;
		for (const auto& ch : m_channels)
		{
			for (const auto& v : ch.voices)
			{
				n += v.active ? 1 : 0;
			}
		}
		return n;
	}

	/// @brief チャンネルの楽器が見つかっているか
	[[nodiscard]] bool hasInstrument(int channel) const noexcept
	{
		return channel >= 0 && channel < CHANNELS && m_channels[static_cast<std::size_t>(channel)].instrument != nullptr;
	}

private:
	static constexpr float OUTPUT_SCALE = 0.7f;
	static constexpr float CUTOFF_OPEN_LOG2 = 14.287712f;   ///< log2(20000)。これ以上のカットオフは掛けない

	struct Voice
	{
		bool active = false;
		bool releasing = false;
		const MultiSampleInstrument::Zone* zone = nullptr;
		std::shared_ptr<const MultiSampleInstrument> keep;
		double pos = 0.0;
		double step = 0.0;
		float gain = 1.0f;
		bool oneShot = false;  ///< パーカッションは消音を受けないので、ループがあっても最後で止める
		std::uint64_t age = 0;
		modern_dsp::Adsr env;
		float panL = 1.0f;
		float panR = 1.0f;
		bool filtered = false;
		modern_dsp::StateVariableFilter filter;
		bool highPassed = false;   ///< チャンネルの hpf が 0 より大きいときに始めた音
		modern_dsp::StateVariableFilter highPass;
		bool held = false;         ///< ペダルを踏んでいる間に消音を受けた音。ペダルを離すとリリースへ入る
		double modReleaseAt = -1.0;       ///< モジュレーションエンベロープのリリースを始めた時刻 (発音からの秒)。負は始めていない
		double modLevelAtRelease = 0.0;
		bool channelFiltered = false;   ///< チャンネルのカットオフ (REG_CUTOFF) を通す音
		modern_dsp::StateVariableFilter channelFilter;
		float lastChannelHz = 0.0f;
		float lastChannelRes = -1.0f;
		std::uint32_t delayLeft = 0;   ///< 音が出るまでの残りのサンプル数
		std::uint32_t holdLeft = 0;    ///< 減衰を始めるまでの残りのサンプル数
		int exclusiveClass = 0;
		// 以下は mods=on のときだけ使う
		int velocity = 100;
		int key = 60;
		std::uint64_t elapsed = 0;     ///< 発音からのサンプル数 (LFO の待ちと位相に使う)
		float lastFilterHz = 0.0f;
		float lastFilterQ = 0.0f;
		bool glideActive = false;
		double glideFromCents = 0.0;   ///< グライドの始まりの、目標の音程からのずれ (セント)。0 へ直線で近づく
		double glideSec = 0.0;
		double glideElapsed = 0.0;
	};

	struct Channel
	{
		std::shared_ptr<const MultiSampleInstrument> instrument;
		std::array<Voice, VOICES_PER_CHANNEL> voices{};
		modern_dsp::Smoothed volume{100.0f, 100.0f};
		modern_dsp::Smoothed pan{64.0f, 64.0f};
		int tuneCents = 0;
		int releaseMs = 0;
		bool mods = false;
		float hpfHz = 0.0f;
		float vary = 0.0f;               ///< 発音ごとの変化の大きさ 0〜1
		int attackMs = -1;               ///< 負は SF2 (SFZ) の値
		int decayMs = -1;
		int sustainPercent = -1;
		bool pedal = false;
		bool modEnv = false;
		int velocityCutCents = 0;
		float resonance = 0.1f;          ///< チャンネルのカットオフのレゾナンス 0〜1 (synth の Xres の既定 10 と同じ)
		bool cutoffActive = false;       ///< チャンネルのカットオフが掛かっている (目標か現在が開ききっていない)
		float cutoffLog2 = CUTOFF_OPEN_LOG2;
		float cutoffTargetLog2 = CUTOFF_OPEN_LOG2;
		std::vector<std::uint32_t> seqCounters;   ///< SFZ のラウンドロビンの数え (ゾーンごとの、条件に合った発音の回数)
		double pendingDetuneCents = 0.0; ///< REG_NOTE_DETUNE の値。次の発音が受け取って 0 に戻る
		std::uint32_t varyCounter = 0;   ///< 発音の通し番号 (変化の乱数と、同じ役割のゾーンを順に選ぶのに使う)
		float bend = 8192.0f;
		float bendTarget = 8192.0f;
		float bendSemitones = 2.0f;
		std::array<float, 128> cc{};
		std::array<float, 128> ccTarget{};
		int glideMs = 0;
		int lastVelocity = 100;
		int lastGainMilli = 0;

		Channel()
		{
			// GM の既定: 音量 100、定位 中央、エクスプレッション 最大
			cc[7] = ccTarget[7] = 100.0f;
			cc[10] = ccTarget[10] = 64.0f;
			cc[11] = ccTarget[11] = 127.0f;
		}
	};

	[[nodiscard]] static bool hasActiveVoice(const Channel& ch) noexcept
	{
		for (const auto& v : ch.voices)
		{
			if (v.active)
			{
				return true;
			}
		}
		return false;
	}

	/// @brief 鳴っている音が無いときはすぐ値を変え、あるときは目標だけ変えて、ブロックごとに近づける
	static void setController(const Channel& ch, float& current, float& target, float value) noexcept
	{
		target = value;
		if (!hasActiveVoice(ch))
		{
			current = value;
		}
	}

	static void stepControllers(Channel& ch, float coef) noexcept
	{
		ch.bend += (ch.bendTarget - ch.bend) * coef;
		for (std::size_t i = 0; i < ch.cc.size(); ++i)
		{
			ch.cc[i] += (ch.ccTarget[i] - ch.cc[i]) * coef;
		}
	}

	/// @brief チャンネルのカットオフを決める。鳴っている音が無ければすぐに、あれば近づけていく (クリックを避ける)
	static void setChannelCutoff(Channel& ch, std::uint32_t hz) noexcept
	{
		const float target = (hz >= 20000u) ? CUTOFF_OPEN_LOG2 : std::log2(static_cast<float>(std::max<std::uint32_t>(hz, 20u)));
		ch.cutoffTargetLog2 = target;
		if (!hasActiveVoice(ch))
		{
			ch.cutoffLog2 = target;
		}
		ch.cutoffActive = target < CUTOFF_OPEN_LOG2 || ch.cutoffLog2 < CUTOFF_OPEN_LOG2;
		if (!ch.cutoffActive)
		{
			for (auto& v : ch.voices)
			{
				v.channelFiltered = false;
			}
		}
	}

	/// @brief 1 ブロック進めて、鳴っている音のフィルターを合わせる。開ききったら、その音をフィルターから外す
	void stepChannelCutoff(Channel& ch, float coef) const noexcept
	{
		ch.cutoffLog2 += (ch.cutoffTargetLog2 - ch.cutoffLog2) * coef;
		if (ch.cutoffTargetLog2 >= CUTOFF_OPEN_LOG2 && ch.cutoffLog2 > CUTOFF_OPEN_LOG2 - 0.01f)
		{
			ch.cutoffLog2 = CUTOFF_OPEN_LOG2;
			ch.cutoffActive = false;
			for (auto& v : ch.voices)
			{
				v.channelFiltered = false;
			}
			return;
		}
		const float hz = std::exp2(ch.cutoffLog2);
		for (auto& v : ch.voices)
		{
			if (!v.active)
			{
				continue;
			}
			if (!v.channelFiltered)
			{
				v.channelFiltered = true;
				v.channelFilter.reset();
				v.lastChannelRes = -1.0f;
			}
			if (hz != v.lastChannelHz || ch.resonance != v.lastChannelRes)
			{
				v.channelFilter.setup(static_cast<double>(hz), ch.resonance, static_cast<double>(m_rate));
				v.lastChannelHz = hz;
				v.lastChannelRes = ch.resonance;
			}
		}
	}

	/// @brief ペダルを踏む / 離す。離したとき、踏んでいる間に消音を受けた音がリリースへ入る
	static void setPedal(Channel& ch, bool down) noexcept
	{
		ch.pedal = down;
		if (down)
		{
			return;
		}
		for (auto& v : ch.voices)
		{
			if (v.active && v.held)
			{
				v.held = false;
				if (!v.releasing)
				{
					v.releasing = true;
					v.env.release();
				}
			}
		}
	}

	/// @brief SFZ のラウンドロビン: 条件に合った発音を数え、このゾーンの順番なら true
	/// @details sfizz などと同じく、ゾーンごとに別の数えを持つ (seq_length が違うゾーンが同じ鍵域にあっても、お互いに影響しない)
	[[nodiscard]] bool sequenceTurn(Channel& ch, const MultiSampleInstrument::Zone& zone) const
	{
		if (zone.seqLength <= 1)
		{
			return true;
		}
		const auto& zones = ch.instrument->zones();
		if (ch.seqCounters.size() != zones.size())
		{
			ch.seqCounters.assign(zones.size(), 0u);
		}
		const auto index = static_cast<std::size_t>(&zone - zones.data());
		const std::uint32_t count = ch.seqCounters[index]++;
		return static_cast<int>(count % static_cast<std::uint32_t>(zone.seqLength)) == std::clamp(zone.seqPosition, 1, zone.seqLength) - 1;
	}

	/// @brief SFZ の group と off_by: 発音するゾーンの group を off_by に持つ音を、短いリリースで止める
	void chokeGroups(Channel& ch, const MultiSampleInstrument::Zone* const* zones, int count) const
	{
		for (int i = 0; i < count; ++i)
		{
			const int group = zones[i]->group;
			if (group == 0)
			{
				continue;
			}
			for (auto& v : ch.voices)
			{
				if (v.active && v.zone != nullptr && v.zone->offBy == group)
				{
					v.releasing = true;
					v.held = false;
					v.env.releaseWithin(0.006, static_cast<double>(m_rate));
				}
			}
		}
	}

	/// @brief バンクとプログラムから楽器を作る (結果は覚えておく)。無ければ近いプリセットで代用する
	std::shared_ptr<const MultiSampleInstrument> lookup(int bank, int program)
	{
		if (!m_soundFont || !m_soundFont->valid())
		{
			return nullptr;
		}
		int index = m_soundFont->findPreset(bank, program);
		if (index < 0 && bank != PERCUSSION_BANK)
		{
			for (int i = 0; i < m_soundFont->presetCount() && index < 0; ++i)
			{
				const auto info = m_soundFont->presetInfo(i);
				if (info.program == program && info.bank != PERCUSSION_BANK)
				{
					index = i;
				}
			}
			if (index < 0)
			{
				index = m_soundFont->findPreset(0, 0);
			}
		}
		if (index < 0 && bank == PERCUSSION_BANK)
		{
			index = m_soundFont->findPreset(PERCUSSION_BANK, 0);
		}
		if (index < 0)
		{
			return nullptr;
		}
		const auto it = m_cache.find(index);
		if (it != m_cache.end())
		{
			return it->second;
		}
		auto built = std::make_shared<const MultiSampleInstrument>(m_soundFont->buildInstrument(index, m_rate));
		m_cache[index] = built;
		return built;
	}

	void noteOn(int channel, int key, int velocity, int gainMilli)
	{
		Channel& ch = m_channels[static_cast<std::size_t>(channel)];
		ch.lastVelocity = velocity;
		ch.lastGainMilli = gainMilli;
		const double detuneCents = ch.pendingDetuneCents;
		ch.pendingDetuneCents = 0.0;
		if (!ch.instrument)
		{
			return;
		}
		if (ch.vary > 0.0f)
		{
			noteOnVaried(channel, ch, key, velocity, gainMilli, detuneCents);
			return;
		}
		std::array<const MultiSampleInstrument::Zone*, MAX_ZONES_PER_NOTE> chosen{};
		int started = 0;
		for (const auto& zone : ch.instrument->zones())
		{
			if (started >= MAX_ZONES_PER_NOTE)
			{
				break;
			}
			if (key < zone.keyLo || key > zone.keyHi || velocity < zone.velLo || velocity > zone.velHi)
			{
				continue;
			}
			if (!sequenceTurn(ch, zone))
			{
				continue;
			}
			chosen[static_cast<std::size_t>(started++)] = &zone;
		}
		chokeGroups(ch, chosen.data(), started);
		// 排他クラスの音を止めるのは、この発音を始める前の音だけ。ステレオのゾーンのように同じクラスが同時に選ばれても、お互いを止めない
		for (int i = 0; i < started; ++i)
		{
			if (chosen[static_cast<std::size_t>(i)]->exclusiveClass != 0)
			{
				chokeClass(ch, chosen[static_cast<std::size_t>(i)]->exclusiveClass);
			}
		}
		for (int i = 0; i < started; ++i)
		{
			startVoice(pickVoice(ch), ch, *chosen[static_cast<std::size_t>(i)], key, velocity, gainMilli, detuneCents);
		}
	}

	/// @brief 2 つのゾーンが、同じ音の代わりになる関係か (鍵域、ベロシティ域、定位、排他クラスが同じ)
	/// @details ステレオの左右 (定位が違う) や、重ねる音 (鍵域やベロシティ域が違う) は、順に選ぶと片方が消えるので、代わりとは見ない。
	[[nodiscard]] static bool alternatives(const MultiSampleInstrument::Zone& a, const MultiSampleInstrument::Zone& b) noexcept
	{
		return a.keyLo == b.keyLo && a.keyHi == b.keyHi && a.velLo == b.velLo && a.velHi == b.velHi && a.pan == b.pan
			&& a.exclusiveClass == b.exclusiveClass;
	}

	/// @brief Xvary のとき: 代わりになるゾーンが複数あれば発音ごとに順に選び、音程と開始位置を発音ごとに少しずらす
	/// @details 同じ発音で鳴らすゾーンには、同じずれを掛ける (左右のゾーンの音程が別々になるのを避ける)。
	void noteOnVaried(int channel, Channel& ch, int key, int velocity, int gainMilli, double detuneCents)
	{
		constexpr int MAX_MATCHES = 32;
		std::array<const MultiSampleInstrument::Zone*, MAX_MATCHES> matches{};
		int count = 0;
		for (const auto& zone : ch.instrument->zones())
		{
			if (count < MAX_MATCHES && key >= zone.keyLo && key <= zone.keyHi && velocity >= zone.velLo && velocity <= zone.velHi
				&& sequenceTurn(ch, zone))
			{
				matches[static_cast<std::size_t>(count++)] = &zone;
			}
		}
		const std::uint32_t serial = ch.varyCounter++;
		ModernRng vr(mixSeed(static_cast<std::uint32_t>(channel), serial, 0x5Au));
		const double cents = static_cast<double>(vr.nextSigned() * 8.0f * ch.vary) + detuneCents;
		const double startSeconds = static_cast<double>(vr.nextUnit() * 0.002f * ch.vary);

		std::array<const MultiSampleInstrument::Zone*, MAX_ZONES_PER_NOTE> chosen{};
		std::array<bool, MAX_MATCHES> taken{};
		int started = 0;
		for (int i = 0; i < count && started < MAX_ZONES_PER_NOTE; ++i)
		{
			if (taken[static_cast<std::size_t>(i)])
			{
				continue;
			}
			std::array<int, MAX_MATCHES> members{};
			int memberCount = 0;
			for (int j = i; j < count; ++j)
			{
				if (!taken[static_cast<std::size_t>(j)] && alternatives(*matches[static_cast<std::size_t>(i)], *matches[static_cast<std::size_t>(j)]))
				{
					taken[static_cast<std::size_t>(j)] = true;
					members[static_cast<std::size_t>(memberCount++)] = j;
				}
			}
			const int pick = members[static_cast<std::size_t>(serial % static_cast<std::uint32_t>(memberCount))];
			chosen[static_cast<std::size_t>(started++)] = matches[static_cast<std::size_t>(pick)];
		}
		chokeGroups(ch, chosen.data(), started);
		for (int i = 0; i < started; ++i)
		{
			if (chosen[static_cast<std::size_t>(i)]->exclusiveClass != 0)
			{
				chokeClass(ch, chosen[static_cast<std::size_t>(i)]->exclusiveClass);
			}
		}
		for (int i = 0; i < started; ++i)
		{
			startVoice(pickVoice(ch), ch, *chosen[static_cast<std::size_t>(i)], key, velocity, gainMilli, cents, startSeconds);
		}
	}

	/// @brief 最後に鳴らしたままの音を、サンプルの読み出しを切らずに key の音程へ動かす
	/// @details ゾーンは選び直さず、同じ録音の音程だけを動かす。音が無いときとパーカッションでは新しく鳴らす。
	void legato(int channel, Channel& ch, int key)
	{
		Voice* held = nullptr;
		for (auto& v : ch.voices)
		{
			if (v.active && !v.releasing && (held == nullptr || v.age > held->age))
			{
				held = &v;
			}
		}
		if (held == nullptr || channel == PERCUSSION_CHANNEL)
		{
			noteOn(channel, key, ch.lastVelocity, ch.lastGainMilli);
			return;
		}
		Voice& v = *held;
		const double detuneCents = ch.pendingDetuneCents;
		ch.pendingDetuneCents = 0.0;
		const double moveCents = static_cast<double>(key - v.key) * 100.0 + detuneCents;
		const double current = glideOffsetCents(v);
		v.step *= std::exp2(moveCents / 1200.0);
		v.key = key;
		v.glideActive = ch.glideMs > 0 && (current - moveCents) != 0.0;
		v.glideFromCents = current - moveCents;
		v.glideSec = static_cast<double>(ch.glideMs) * 0.001;
		v.glideElapsed = 0.0;
	}

	[[nodiscard]] static double glideOffsetCents(const Voice& v) noexcept
	{
		if (!v.glideActive || v.glideSec <= 0.0)
		{
			return 0.0;
		}
		return v.glideFromCents * std::max(0.0, 1.0 - v.glideElapsed / v.glideSec);
	}

	/// @brief このブロックで読み出し速度に掛ける比。グライドが無ければ 1
	[[nodiscard]] double glideRatio(Voice& v, int len) const noexcept
	{
		if (!v.glideActive)
		{
			return 1.0;
		}
		const double ratio = std::exp2(glideOffsetCents(v) / 1200.0);
		v.glideElapsed += static_cast<double>(len) / static_cast<double>(m_rate);
		if (v.glideElapsed >= v.glideSec)
		{
			v.glideActive = false;
		}
		return ratio;
	}

	void noteOff(int channel)
	{
		if (channel == PERCUSSION_CHANNEL)
		{
			return;
		}
		Channel& ch = m_channels[static_cast<std::size_t>(channel)];
		for (auto& v : ch.voices)
		{
			if (v.active && !v.releasing)
			{
				if (v.zone != nullptr && v.zone->oneShot)
				{
					continue;
				}
				if (ch.pedal)
				{
					v.held = true;
					continue;
				}
				v.releasing = true;
				v.env.release();
			}
		}
	}

	/// @brief 同じ排他クラスの音を、短いリリースで止める (開いたハイハットを閉じたハイハットが止める)
	void chokeClass(Channel& ch, int exclusiveClass) const
	{
		for (auto& v : ch.voices)
		{
			if (v.active && v.exclusiveClass == exclusiveClass)
			{
				v.releasing = true;
				v.env.releaseWithin(0.01, static_cast<double>(m_rate));
			}
		}
	}

	/// @brief 空いているボイス、無ければ最も古いボイスを返す (奪うかどうかは発音の通し番号だけで決める)
	static Voice& pickVoice(Channel& ch)
	{
		Voice* oldest = &ch.voices[0];
		for (auto& v : ch.voices)
		{
			if (!v.active)
			{
				return v;
			}
			if (v.age < oldest->age)
			{
				oldest = &v;
			}
		}
		return *oldest;
	}

	void startVoice(Voice& v, const Channel& ch, const MultiSampleInstrument::Zone& zone, int key, int velocity, int gainMilli,
		double extraCents = 0.0, double startSeconds = 0.0)
	{
		const auto& inst = zone.voice;
		const auto& adsr = inst.adsr();
		const double scaled = (zone.rootKey >= 0 && zone.scaleTuning != 1.0f)
			? static_cast<double>(zone.rootKey) + static_cast<double>(key - zone.rootKey) * static_cast<double>(zone.scaleTuning)
			: static_cast<double>(key);
		double freq = modern_dsp::midiToHz(scaled)
			* modern_dsp::centsToRatio(static_cast<double>(ch.tuneCents));
		if (extraCents != 0.0)
		{
			freq *= modern_dsp::centsToRatio(extraCents);
		}
		v.active = true;
		v.releasing = false;
		v.zone = &zone;
		v.keep = ch.instrument;
		v.pos = 0.0;
		v.step = freq / static_cast<double>(inst.baseFreq());
		if (startSeconds > 0.0)
		{
			// 出力の startSeconds ぶんを、その音程で読み飛ばす位置 (サンプルのレートによらない)。
			// ループの始まりより手前で止める。ループの外から始めて、最初のループに入れなくならないように
			const std::size_t limit = (inst.loopStart() > 0) ? inst.loopStart() : inst.samples().size() / 8;
			v.pos = std::min(startSeconds * static_cast<double>(m_rate) * v.step, static_cast<double>(limit > 0 ? limit - 1 : 0));
		}
		v.gain = (zone.samplerGain >= 0.0f) ? zone.samplerGain : zone.gain;
		if (gainMilli > 0)
		{
			v.gain *= static_cast<float>(gainMilli) * 0.001f;
		}
		v.oneShot = (&ch == &m_channels[PERCUSSION_CHANNEL]) || zone.oneShot;
		v.held = false;
		v.modReleaseAt = -1.0;
		v.modLevelAtRelease = 0.0;
		v.channelFiltered = false;
		v.age = ++m_age;
		const double release = (ch.releaseMs > 0) ? static_cast<double>(ch.releaseMs) * 0.001
			: static_cast<double>(adsr.release);
		// SF2 の時間は 100 dB 下がるまで。ADSR の時間は 60 dB 下がるまでなので 0.6 倍にする
		const double attack = (ch.attackMs >= 0) ? static_cast<double>(ch.attackMs) * 0.001 : static_cast<double>(adsr.attack);
		const double decay = (ch.decayMs >= 0) ? static_cast<double>(ch.decayMs) * 0.001 : static_cast<double>(adsr.decay);
		const float sustain = (ch.sustainPercent >= 0) ? static_cast<float>(ch.sustainPercent) * 0.01f : adsr.sustain;
		v.env.configure(attack, decay * 0.6, sustain, release * 0.6, static_cast<double>(m_rate));
		v.env.trigger();
		v.panL = std::min(1.0f, 1.0f - zone.pan);
		v.panR = std::min(1.0f, 1.0f + zone.pan);
		v.exclusiveClass = zone.exclusiveClass;
		v.velocity = velocity;
		v.key = key;
		v.elapsed = 0;
		v.glideActive = false;
		v.delayLeft = static_cast<std::uint32_t>(zone.delaySec * static_cast<float>(m_rate));
		v.holdLeft = static_cast<std::uint32_t>(zone.holdSec * static_cast<float>(m_rate));
		v.highPassed = ch.hpfHz > 0.0f;
		if (v.highPassed)
		{
			v.highPass.reset();
			v.highPass.setup(static_cast<double>(ch.hpfHz), 0.3f, static_cast<double>(m_rate));
		}
		v.filtered = zone.filterHz > 0.0f;
		float velocityCutHz = 0.0f;
		if (ch.velocityCutCents > 0)
		{
			const double cut = static_cast<double>(ch.velocityCutCents) * (1.0 - static_cast<double>(velocity) / 128.0);
			const double fc = static_cast<double>(zone.filterFcCents) - cut;
			if (fc < 13000.0)
			{
				velocityCutHz = static_cast<float>(8.176 * std::exp2(fc / 1200.0));
			}
		}
		if (velocityCutHz > 0.0f)
		{
			const float q = static_cast<float>(zone.filterQCb) / 10.0f;
			const float k = std::clamp(1.4142f * std::pow(10.0f, -q / 20.0f), 0.04f, 2.0f);
			v.filtered = true;
			v.filter.reset();
			v.filter.setup(static_cast<double>(velocityCutHz), (2.0f - k) / 1.96f, static_cast<double>(m_rate));
			v.lastFilterHz = velocityCutHz;
			v.lastFilterQ = q;
		}
		else if (v.filtered)
		{
			// SF2 の Q (dB) を、フィルターの減衰係数 k に直す。0 dB は Butterworth (k = 1.414)
			const float k = std::clamp(1.4142f * std::pow(10.0f, -zone.filterQ / 20.0f), 0.04f, 2.0f);
			v.filter.reset();
			v.filter.setup(static_cast<double>(zone.filterHz), (2.0f - k) / 1.96f, static_cast<double>(m_rate));
			v.lastFilterHz = zone.filterHz;
			v.lastFilterQ = zone.filterQ;
		}
	}

	[[nodiscard]] static double delaySeconds(int timecents) noexcept
	{
		return timecents <= -12000 ? 0.0 : std::exp2(static_cast<double>(timecents) / 1200.0);
	}

	/// @brief モジュレーションエンベロープの値 (0〜1)。SF2 の仕様どおり、アタックもディケイもリリースも直線
	/// @param seconds 発音からの秒
	/// @param releaseAt リリースを始めた時刻 (負なら始めていない)
	/// @param levelAtRelease その時刻の値。リリースはここから 0 まで、リリースの長さの間に直線で下がる
	[[nodiscard]] static double modEnvLevel(const MultiSampleInstrument::Zone& zone, int key, double seconds, double releaseAt, double levelAtRelease) noexcept
	{
		if (releaseAt >= 0.0)
		{
			const double release = delaySeconds(zone.modEnvReleaseTc);
			const double elapsed = seconds - releaseAt;
			return release <= 0.0 ? 0.0 : levelAtRelease * std::max(0.0, 1.0 - elapsed / release);
		}
		const double offset = static_cast<double>(60 - key);
		const double delay = delaySeconds(zone.modEnvDelayTc);
		const double attack = delaySeconds(zone.modEnvAttackTc);
		const double hold = delaySeconds(zone.modEnvHoldTc + static_cast<int>(offset * zone.keyToModEnvHoldTc));
		const double decay = delaySeconds(zone.modEnvDecayTc + static_cast<int>(offset * zone.keyToModEnvDecayTc));
		const double sustain = std::clamp(1.0 - static_cast<double>(zone.modEnvSustainPermille) * 0.001, 0.0, 1.0);
		double t = seconds - delay;
		if (t < 0.0)
		{
			return 0.0;
		}
		if (t < attack)
		{
			return t / attack;
		}
		t -= attack;
		if (t < hold)
		{
			return 1.0;
		}
		t -= hold;
		if (decay <= 0.0)
		{
			return sustain;
		}
		return 1.0 - (1.0 - sustain) * std::min(t / decay, 1.0);
	}

	/// @brief renderVoice の音の読み出しに、モジュレーターと LFO で変えた音程、音量、定位、カットオフを足したもの
	/// @details 変化が無いときの結果が renderVoice と 1 ビットも違わないよう、変化量が 0 のときは式を通さず元の値を使う。
	void renderVoiceMods(Voice& v, const sf2_mod::Inputs& inputs, int velocityCutCents, bool modEnvOn, float* out, int len, float gl, float gr,
		double glide = 1.0) const
	{
		const auto& zone = *v.zone;
		sf2_mod::Sums sums = sf2_mod::evaluate(zone.modulators, inputs);
		if (velocityCutCents > 0)
		{
			// SF2 の仕様の既定のモジュレーター (ベロシティ → カットオフ。負の直線) を、量を変えて足す
			sf2_mod::accumulate({0x0102, sf2_mod::GEN_FILTER_FC, static_cast<std::int16_t>(-velocityCutCents), 0, 0}, inputs, sums);
		}
		const double rate = static_cast<double>(m_rate);
		const double seconds = static_cast<double>(v.elapsed) / rate;
		v.elapsed += static_cast<std::uint64_t>(len);

		const auto lfo = [seconds](int delayTc, int freqCents) -> double
		{
			const double t = seconds - delaySeconds(delayTc);
			if (t < 0.0)
			{
				return 0.0;
			}
			const double phase = t * sf2_mod::lfoHz(freqCents);
			return sf2_mod::lfoTriangle(phase - std::floor(phase));
		};
		const double vib = lfo(zone.vibLfoDelayTc, zone.vibLfoFreqCents);
		const double mod = lfo(zone.modLfoDelayTc, zone.modLfoFreqCents);
		double modEnvPitch = 0.0;
		double modEnvFc = 0.0;
		if (modEnvOn)
		{
			if (v.releasing && v.modReleaseAt < 0.0)
			{
				v.modReleaseAt = seconds;
				v.modLevelAtRelease = modEnvLevel(zone, v.key, seconds, -1.0, 0.0);
			}
			const double level = modEnvLevel(zone, v.key, seconds, v.modReleaseAt, v.modLevelAtRelease);
			modEnvPitch = (static_cast<double>(zone.modEnvToPitchCents) + sums.modEnvPitchCents) * level;
			modEnvFc = (static_cast<double>(zone.modEnvToFcCents) + sums.modEnvFcCents) * level;
		}

		const double cents = sums.pitchCents
			+ (static_cast<double>(zone.vibLfoToPitchCents) + sums.vibLfoCents) * vib
			+ (static_cast<double>(zone.modLfoToPitchCents) + sums.modLfoPitchCents) * mod
			+ modEnvPitch;
		const double base = (glide == 1.0) ? v.step : v.step * glide;
		const double step = (cents == 0.0) ? base : base * std::exp2(cents / 1200.0);

		const double attenuationCb = std::clamp(sums.attenuationCb
			- (static_cast<double>(zone.modLfoToVolumeCb) + sums.modLfoVolumeCb) * mod, -960.0, 1440.0);
		const float modGain = (attenuationCb == 0.0) ? 1.0f : static_cast<float>(std::pow(10.0, -attenuationCb / 200.0));
		const float gain = v.gain * modGain;

		const float pan = std::clamp(zone.pan + static_cast<float>(sums.pan / 500.0), -1.0f, 1.0f);
		const float panL = std::min(1.0f, 1.0f - pan);
		const float panR = std::min(1.0f, 1.0f + pan);

		const double fc = static_cast<double>(zone.filterFcCents) + sums.filterFcCents
			+ (static_cast<double>(zone.modLfoToFcCents) + sums.modLfoFcCents) * mod
			+ modEnvFc;
		if (fc < 13000.0)
		{
			const bool unchanged = sums.filterFcCents == 0.0 && sums.modLfoFcCents == 0.0
				&& zone.modLfoToFcCents == 0 && sums.filterQCb == 0.0 && modEnvFc == 0.0;
			const float hz = unchanged ? zone.filterHz : static_cast<float>(8.176 * std::exp2(fc / 1200.0));
			const float qDb = zone.filterQ + static_cast<float>(sums.filterQCb / 10.0);
			if (!v.filtered)
			{
				v.filter.reset();
				v.filtered = true;
				v.lastFilterHz = 0.0f;
			}
			if (hz != v.lastFilterHz || qDb != v.lastFilterQ)
			{
				const float k = std::clamp(1.4142f * std::pow(10.0f, -qDb / 20.0f), 0.04f, 2.0f);
				v.filter.setup(static_cast<double>(hz), (2.0f - k) / 1.96f, rate);
				v.lastFilterHz = hz;
				v.lastFilterQ = qDb;
			}
		}
		else
		{
			v.filtered = false;
		}

		const auto& inst = zone.voice;
		const std::vector<float>& data = inst.samples();
		const std::size_t last = data.size() - 1;
		const std::size_t loopStart = inst.loopStart();
		const std::size_t loopEnd = std::min(inst.loopEnd(), data.size());
		const bool looped = !v.oneShot && loopEnd > loopStart + 1;
		for (int i = 0; i < len; ++i)
		{
			if (v.delayLeft > 0)
			{
				--v.delayLeft;
				continue;
			}
			if (looped && v.pos >= static_cast<double>(loopEnd))
			{
				v.pos -= static_cast<double>(loopEnd - loopStart);
			}
			if (!looped && v.pos >= static_cast<double>(last))
			{
				v.active = false;
				v.keep.reset();
				return;
			}
			const auto i0 = static_cast<std::size_t>(v.pos);
			std::size_t i1 = i0 + 1;
			if (looped && i1 >= loopEnd)
			{
				i1 = loopStart + (i1 - loopEnd);
			}
			const float frac = static_cast<float>(v.pos - static_cast<double>(i0));
			const float s = data[i0] + frac * (data[std::min(i1, last)] - data[i0]);
			float level;
			if (v.holdLeft > 0 && v.env.stage() == modern_dsp::Adsr::Stage::Decay)
			{
				--v.holdLeft;
				level = v.env.level();
			}
			else
			{
				level = v.env.next();
			}
			if (!v.env.active())
			{
				v.active = false;
				v.keep.reset();
				return;
			}
			float filtered = v.filtered ? v.filter.process(s, modern_dsp::StateVariableFilter::Type::LowPass) : s;
			if (v.channelFiltered)
			{
				filtered = v.channelFilter.process(filtered, modern_dsp::StateVariableFilter::Type::LowPass);
			}
			if (v.highPassed)
			{
				filtered = v.highPass.process(filtered, modern_dsp::StateVariableFilter::Type::HighPass);
			}
			const float x = filtered * level * gain;
			out[i * 2] += x * gl * panL;
			out[i * 2 + 1] += x * gr * panR;
			v.pos += step;
		}
	}

	static void renderVoice(Voice& v, float* out, int len, float gl, float gr, double glide = 1.0)
	{
		const double step = (glide == 1.0) ? v.step : v.step * glide;
		const auto& inst = v.zone->voice;
		const std::vector<float>& data = inst.samples();
		const std::size_t last = data.size() - 1;
		const std::size_t loopStart = inst.loopStart();
		const std::size_t loopEnd = std::min(inst.loopEnd(), data.size());
		const bool looped = !v.oneShot && loopEnd > loopStart + 1;
		for (int i = 0; i < len; ++i)
		{
			if (v.delayLeft > 0)
			{
				--v.delayLeft;
				continue;
			}
			if (looped && v.pos >= static_cast<double>(loopEnd))
			{
				v.pos -= static_cast<double>(loopEnd - loopStart);
			}
			if (!looped && v.pos >= static_cast<double>(last))
			{
				v.active = false;
				v.keep.reset();
				return;
			}
			const auto i0 = static_cast<std::size_t>(v.pos);
			// ループの終わりの次の点は、ループの先頭に戻る (継ぎ目で補間する)
			std::size_t i1 = i0 + 1;
			if (looped && i1 >= loopEnd)
			{
				i1 = loopStart + (i1 - loopEnd);
			}
			const float frac = static_cast<float>(v.pos - static_cast<double>(i0));
			const float s = data[i0] + frac * (data[std::min(i1, last)] - data[i0]);
			float level;
			if (v.holdLeft > 0 && v.env.stage() == modern_dsp::Adsr::Stage::Decay)
			{
				--v.holdLeft;
				level = v.env.level();
			}
			else
			{
				level = v.env.next();
			}
			if (!v.env.active())
			{
				v.active = false;
				v.keep.reset();
				return;
			}
			float filtered = v.filtered ? v.filter.process(s, modern_dsp::StateVariableFilter::Type::LowPass) : s;
			if (v.channelFiltered)
			{
				filtered = v.channelFilter.process(filtered, modern_dsp::StateVariableFilter::Type::LowPass);
			}
			if (v.highPassed)
			{
				filtered = v.highPass.process(filtered, modern_dsp::StateVariableFilter::Type::HighPass);
			}
			const float x = filtered * level * v.gain;
			out[i * 2] += x * gl * v.panL;
			out[i * 2 + 1] += x * gr * v.panR;
			v.pos += step;
		}
	}

	std::uint32_t m_rate;
	std::shared_ptr<const Sf2File> m_soundFont;
	std::map<int, std::shared_ptr<const MultiSampleInstrument>> m_cache;
	std::array<Channel, CHANNELS> m_channels{};
	std::array<std::shared_ptr<const MultiSampleInstrument>, CHANNELS> m_overrides{};
	std::uint64_t m_age = 0;
};

} // namespace mitiru_mml
