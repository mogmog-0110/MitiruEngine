#pragma once
/// @file SynthDevice.hpp
/// @brief 減算シンセ (オシレーター 2 つ + ユニゾン + フィルター + エンベロープ + LFO) の Device
/// @details 16 チャンネルがそれぞれ音色 (SynthPatch) を持ち、チャンネルごとに 8 声の和音を鳴らせる。
///          オシレーターは PolyBLEP で帯域を制限し、フィルターは TPT 形式の状態変数フィルター。
///          パラメーターの変化は 16 サンプルごとに時定数 8 ミリ秒でなめらかにつなぐので、
///          MML のランプ (Xcutoff=500>4000/8) でもクリックが出ない。
///          乱数 (ノイズ、ユニゾンの初期位相、S&H) は、チャンネルと発音の通し番号から作ったシードだけを使う。
///
/// レジスタ (port = チャンネル 0〜15)
///   0x00 発音: value = 鍵 | (ベロシティ 1〜15 << 8) | (音ごとのゲイン << 16。1000 が 1 倍、0 は 1 倍)。ベロシティを 0 にすると 15 として扱う。消音は 0x01 (そのチャンネルの鳴っている音すべて)
///   0x02 組み込みの音色を選ぶ (SynthPatch の番号)
///   0x03 レガート: value = 鍵。そのチャンネルで鳴っていて、まだ離していない最後の音の音程を、グライドの時間で value の鍵へ動かす
///        (音が無ければ、直前の発音と同じベロシティで新しく鳴らす)。エンベロープは、retrig が on のときだけ鳴らし直す
///   0x04〜 は使わない。1000 以上は modern_param の id で、value はその単位の整数 (符号つき 32bit)

#include <mitiru_mml/ChipDevice.hpp>
#include <mitiru_mml/MmlExtensions.hpp>
#include <mitiru_mml/ModernDsp.hpp>
#include <mitiru_mml/ModernRng.hpp>
#include <mitiru_mml/SynthPatch.hpp>
#include <mitiru_mml/VaFilters.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

namespace mitiru_mml
{

/// @brief 減算シンセの Device
class SynthDevice final : public ChipDevice
{
public:
	static constexpr int CHANNELS = 16;
	static constexpr int VOICES_PER_CHANNEL = 8;
	static constexpr int MAX_UNISON = 7;
	static constexpr int VA_STEP = 4;   ///< ladder と diode のカットオフを読み直す間隔 (サンプル)
	static constexpr float ACCENT_DIRECT = 0.5f;   ///< アクセントの音でエンベロープからすぐに足す割合。残りはコンデンサが積み上げる
	static constexpr float HIGH_PASS_RESONANCE = 0.3f;   ///< Butterworth に近い減衰 (k = 1.41)

	static constexpr std::uint32_t REG_NOTE_ON = 0x00;
	static constexpr std::uint32_t REG_NOTE_OFF = 0x01;
	static constexpr std::uint32_t REG_PRESET = 0x02;
	static constexpr std::uint32_t REG_LEGATO = 0x03;
	/// 次の NOTE_ON 1 回だけの音程のずれ (1/100 セント。符号つき)。微分音の音階 (#tuning) が和音の声ごとに別の音程を持たせるのに使う
	static constexpr std::uint32_t REG_NOTE_DETUNE = 0x10;

	explicit SynthDevice(std::uint32_t outputRate = 44100)
		: m_rate(outputRate)
	{
		reset();
	}

	/// @brief チャンネルの音色を設定する (reset() の後も、この音色に戻る)
	void setPatch(int channel, const SynthPatch& patch)
	{
		if (channel < 0 || channel >= CHANNELS)
		{
			return;
		}
		m_configured[static_cast<std::size_t>(channel)] = patch;
		loadPatch(m_channels[static_cast<std::size_t>(channel)], patch);
	}

	[[nodiscard]] std::string_view name() const noexcept override
	{
		return "subtractive synth";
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
			loadPatch(fresh, m_configured[static_cast<std::size_t>(c)]);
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
		const auto channel = static_cast<int>(port);
		Channel& ch = m_channels[port];
		if (reg == REG_NOTE_ON)
		{
			noteOn(channel, ch, static_cast<int>(value & 0xFF), static_cast<int>((value >> 8) & 0xFF),
				static_cast<int>(value >> 16));
		}
		else if (reg == REG_NOTE_OFF)
		{
			noteOff(ch);
		}
		else if (reg == REG_LEGATO)
		{
			legato(channel, ch, static_cast<int>(value & 0x7F));
		}
		else if (reg == REG_NOTE_DETUNE)
		{
			ch.pendingDetuneCents = static_cast<float>(static_cast<std::int32_t>(value)) * 0.01f;
		}
		else if (reg == REG_PRESET)
		{
			// 曲の途中で音色だけを替えても、音量と定位と音程は保つ
			const modern_dsp::Smoothed volume = ch.volume;
			const modern_dsp::Smoothed pan = ch.pan;
			const modern_dsp::Smoothed tune = ch.tuneCents;
			m_configured[port] = synthPreset(static_cast<int>(value));
			loadPatch(ch, m_configured[port]);
			ch.volume = volume;
			ch.pan = pan;
			ch.tuneCents = tune;
		}
		else if (reg >= 1000)
		{
			applyParam(ch, static_cast<int>(reg), static_cast<int>(static_cast<std::int32_t>(value)));
		}
	}

	void generate(float* out, std::uint32_t frames) override
	{
		std::fill(out, out + static_cast<std::size_t>(frames) * 2, 0.0f);
		std::uint32_t done = 0;
		while (done < frames)
		{
			const int len = static_cast<int>(std::min<std::uint32_t>(modern_dsp::CONTROL_BLOCK, frames - done));
			const float coef = modern_dsp::smoothCoef(len, 0.008, static_cast<double>(m_rate));
			for (auto& ch : m_channels)
			{
				stepChannel(ch, coef);
				bool any = false;
				bool owner = false;
				for (const auto& v : ch.voices)
				{
					any = any || v.active;
					owner = owner || (v.active && v.age == ch.accentOwner);
				}
				if (!owner && ch.accentCharge != 0.0f)
				{
					// 音の無い間も、コンデンサは時定数で放電する
					ch.accentCharge *= std::exp(-static_cast<float>(len) / (std::max(ch.patch.accentTau, 0.001f) * static_cast<float>(m_rate)));
				}
				if (!any)
				{
					continue;
				}
				BlockParams bp = blockParams(ch);
				for (auto& v : ch.voices)
				{
					if (v.active)
					{
						renderVoice(v, ch, bp, out + static_cast<std::size_t>(done) * 2, len);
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

private:
	struct Voice
	{
		bool active = false;
		bool released = false;
		int key = 60;
		std::uint64_t age = 0;
		std::array<double, MAX_UNISON> phase1{};
		double phase2 = 0.0;
		double phaseSub = 0.0;
		double lfoPhase = 0.0;
		double elapsedSec = 0.0;
		float lfoHeld = 0.0f;
		float filterLevel = 0.0f;
		ModernRng rng{1};
		modern_dsp::Adsr amp;
		modern_dsp::Adsr filterEnv;
		std::array<modern_dsp::StateVariableFilter, 2> filter;
		std::array<modern_dsp::StateVariableFilter, 2> highPass;   ///< hpf が 0 より大きいチャンネルだけ通す (ダブリングの低域のカット)
		std::array<va_filters::OversampledVaFilter, 2> vaFilter;   ///< ftype が ladder か diode のときだけ通す
		bool accented = false;           ///< Xaccent 以上の V で始めた音
		float accentCharge = 0.0f;       ///< アクセントの掃き上げのコンデンサ (0〜1)。音をまたいでチャンネルから受け継ぐ
		std::uint32_t vaClock = 0;       ///< 鳴らし始めてからのサンプル数。カットオフを VA_STEP ごとに読み直すのに使う (ブロックの区切りによらない)
		SynthPatch::Wave wave1 = SynthPatch::Wave::Saw;
		SynthPatch::Wave wave2 = SynthPatch::Wave::Saw;
		int unison = 1;
		int tune2 = 0;
		float velocity = 1.0f;
		float noteGain = 1.0f;   ///< 音ごとのゲイン (ModernSong の humanize が決める)
		bool varied = false;     ///< Xvary が 0 より大きいチャンネルで始めた音。以下は、その音だけの発音ごとのずれとゆっくりした揺れ
		float varyCents = 0.0f;          ///< 発音ごとの音程のずれ
		float wobbleCents = 0.0f;        ///< 音程のゆっくりした揺れの深さ
		float wobbleSemitones = 0.0f;    ///< カットオフのゆっくりした揺れの深さ
		float detuneCents = 0.0f;        ///< #tuning が決める、この音だけの音程のずれ
		double pitchWobbleHz = 0.0;
		double pitchWobblePhase = 0.0;
		double cutoffWobbleHz = 0.0;
		double cutoffWobblePhase = 0.0;
		const WavetableBank* bank = nullptr;
		std::shared_ptr<const WavetableBank> bankKeep; ///< 自作の表を、鳴っている間だけ生かす
		float wtLfoPrev = 0.0f;
		bool wtLfoStarted = false;
		float lfo1Smoothed = 0.0f;       ///< lfosmooth でならした 1 つ目の LFO
		double lfo2Phase = 0.0;
		float lfo2Held = 0.0f;
		float lfo2Smoothed = 0.0f;
		ModernRng lfo2Rng{1};            ///< 2 つ目の LFO の S&H 専用 (v.rng を使うと、ノイズと 1 つ目の LFO の列が変わる)
		bool penvActive = false;
		double penvCents = 0.0;
		double penvSec = 0.0;
		double penvElapsed = 0.0;
		SynthPatch::Curve penvCurve = SynthPatch::Curve::Exponential;
		bool glideActive = false;
		double glideStartCents = 0.0;    ///< グライドを始めた時点の、目標の音程からのずれ
		double glideSec = 0.0;
		double glideElapsed = 0.0;
		SynthPatch::Curve glideCurve = SynthPatch::Curve::Linear;
	};

	struct Channel
	{
		SynthPatch patch;
		std::array<Voice, VOICES_PER_CHANNEL> voices{};
		mutable float accentCharge = 0.0f;   ///< コンデンサ。最後に鳴らし始めた音だけが書き戻し、次の音が受け継ぐ (303 の 1 本の回路と同じ)
		std::uint64_t accentOwner = 0;       ///< コンデンサを書き戻す音 (最後に鳴らし始めた音の age)
		modern_dsp::Smoothed cutoffLog2;
		modern_dsp::Smoothed resonance;
		modern_dsp::Smoothed filterEnv;
		modern_dsp::Smoothed detune;
		modern_dsp::Smoothed unisonDetune;
		modern_dsp::Smoothed spread;
		modern_dsp::Smoothed pulseWidth;
		modern_dsp::Smoothed mix2;
		modern_dsp::Smoothed sub;
		modern_dsp::Smoothed noise;
		modern_dsp::Smoothed gain;
		modern_dsp::Smoothed lfoPitch;
		modern_dsp::Smoothed lfoFilter;
		modern_dsp::Smoothed lfoAmp;
		modern_dsp::Smoothed lfoPulseWidth;
		modern_dsp::Smoothed wtPos;
		modern_dsp::Smoothed wtLfo;
		modern_dsp::Smoothed wtEnv;
		modern_dsp::Smoothed wtVel;
		modern_dsp::Smoothed lfo2Pitch;
		modern_dsp::Smoothed lfo2Filter;
		modern_dsp::Smoothed lfo2Amp;
		modern_dsp::Smoothed lfo2Pan;
		modern_dsp::Smoothed lfo2Wt;
		modern_dsp::Smoothed velCut;
		modern_dsp::Smoothed tuneCents;
		modern_dsp::Smoothed volume;
		modern_dsp::Smoothed pan;
		float hpfHz = 0.0f;   ///< 高域通過フィルターのカットオフ。0 は掛けない
		float vary = 0.0f;    ///< 発音ごとの変化の大きさ 0〜1
		float pendingDetuneCents = 0.0f; ///< REG_NOTE_DETUNE の値。次の発音が受け取って 0 に戻る
		std::uint32_t noteCounter = 0;
		float bpm = 120.0f;       ///< LFO のテンポ同期に使う曲のテンポ (ModernSong が Param で送る)
		int lastVelocityField = 0;
		int lastGainMilli = 0;
	};

	/// @brief 1 ブロックの間に使う、チャンネルのパラメーターの値
	struct BlockParams
	{
		float cutoffLog2 = 0.0f;
		float resonance = 0.0f;
		float filterEnv = 0.0f;
		float detune = 0.0f;
		float unisonDetune = 0.0f;
		float spread = 0.0f;
		float pulseWidth = 0.5f;
		float mix2 = 0.0f;
		float sub = 0.0f;
		float noise = 0.0f;
		float lfoPitch = 0.0f;
		float lfoFilter = 0.0f;
		float lfoAmp = 0.0f;
		float lfoPulseWidth = 0.0f;
		float wtPos = 0.0f;
		float wtLfo = 0.0f;
		float wtEnv = 0.0f;
		float wtVel = 0.0f;
		float lfo2Pitch = 0.0f;
		float lfo2Filter = 0.0f;
		float lfo2Amp = 0.0f;
		float lfo2Pan = 0.0f;
		float lfo2Wt = 0.0f;
		float velCut = 0.0f;
		bool lfo2Active = false;
		float tune = 0.0f;
		float level = 0.0f;   ///< 音色の gain と音量の積
		float pan = 64.0f;
		float hpf = 0.0f;
	};

	static void loadPatch(Channel& ch, const SynthPatch& p)
	{
		ch.patch = p;
		ch.cutoffLog2.snap(std::log2(std::max(p.cutoffHz, 10.0f)));
		ch.resonance.snap(p.resonance);
		ch.filterEnv.snap(p.filterEnvSemitones);
		ch.detune.snap(p.detuneCents);
		ch.unisonDetune.snap(p.unisonDetune);
		ch.spread.snap(p.spread);
		ch.pulseWidth.snap(p.pulseWidth);
		ch.mix2.snap(p.mix2);
		ch.sub.snap(p.sub);
		ch.noise.snap(p.noise);
		ch.gain.snap(p.gain);
		ch.lfoPitch.snap(p.lfoPitchCents);
		ch.lfoFilter.snap(p.lfoFilterSemitones);
		ch.lfoAmp.snap(p.lfoAmp);
		ch.lfoPulseWidth.snap(p.lfoPulseWidth);
		ch.wtPos.snap(p.wtPos);
		ch.wtLfo.snap(p.wtLfo);
		ch.wtEnv.snap(p.wtEnv);
		ch.wtVel.snap(p.wtVel);
		ch.lfo2Pitch.snap(p.lfo2PitchCents);
		ch.lfo2Filter.snap(p.lfo2FilterSemitones);
		ch.lfo2Amp.snap(p.lfo2Amp);
		ch.lfo2Pan.snap(p.lfo2Pan);
		ch.lfo2Wt.snap(p.lfo2Wt);
		ch.velCut.snap(p.velCutoffSemitones);
		ch.tuneCents.snap(0.0f);
		ch.volume.snap(102.0f); // V12 の既定
		ch.pan.snap(64.0f);
	}

	static void stepChannel(Channel& ch, float coef) noexcept
	{
		ch.cutoffLog2.step(coef);
		ch.resonance.step(coef);
		ch.filterEnv.step(coef);
		ch.detune.step(coef);
		ch.unisonDetune.step(coef);
		ch.spread.step(coef);
		ch.pulseWidth.step(coef);
		ch.mix2.step(coef);
		ch.sub.step(coef);
		ch.noise.step(coef);
		ch.gain.step(coef);
		ch.lfoPitch.step(coef);
		ch.lfoFilter.step(coef);
		ch.lfoAmp.step(coef);
		ch.lfoPulseWidth.step(coef);
		ch.wtPos.step(coef);
		ch.wtLfo.step(coef);
		ch.wtEnv.step(coef);
		ch.wtVel.step(coef);
		ch.lfo2Pitch.step(coef);
		ch.lfo2Filter.step(coef);
		ch.lfo2Amp.step(coef);
		ch.lfo2Pan.step(coef);
		ch.lfo2Wt.step(coef);
		ch.velCut.step(coef);
		ch.tuneCents.step(coef);
		ch.volume.step(coef);
		ch.pan.step(coef);
	}

	static BlockParams blockParams(const Channel& ch) noexcept
	{
		BlockParams b;
		b.cutoffLog2 = ch.cutoffLog2.current;
		b.resonance = ch.resonance.current;
		b.filterEnv = ch.filterEnv.current;
		b.detune = ch.detune.current;
		b.unisonDetune = ch.unisonDetune.current;
		b.spread = ch.spread.current;
		b.pulseWidth = ch.pulseWidth.current;
		b.mix2 = ch.mix2.current;
		b.sub = ch.sub.current;
		b.noise = ch.noise.current;
		b.lfoPitch = ch.lfoPitch.current;
		b.lfoFilter = ch.lfoFilter.current;
		b.lfoAmp = ch.lfoAmp.current;
		b.lfoPulseWidth = ch.lfoPulseWidth.current;
		b.wtPos = ch.wtPos.current;
		b.wtLfo = ch.wtLfo.current;
		b.wtEnv = ch.wtEnv.current;
		b.wtVel = ch.wtVel.current;
		b.lfo2Pitch = ch.lfo2Pitch.current;
		b.lfo2Filter = ch.lfo2Filter.current;
		b.lfo2Amp = ch.lfo2Amp.current;
		b.lfo2Pan = ch.lfo2Pan.current;
		b.lfo2Wt = ch.lfo2Wt.current;
		b.velCut = ch.velCut.current;
		b.lfo2Active = b.lfo2Pitch != 0.0f || b.lfo2Filter != 0.0f || b.lfo2Amp != 0.0f || b.lfo2Pan != 0.0f || b.lfo2Wt != 0.0f;
		b.tune = ch.tuneCents.current;
		b.level = ch.gain.current * modern_dsp::volumeCurve127(static_cast<int>(std::lround(ch.volume.current)));
		b.pan = ch.pan.current;
		b.hpf = ch.hpfHz;
		return b;
	}

	/// @brief パラメーターを設定する。声が鳴っていないチャンネルは、なめらかにつながずすぐ切り替える
	void applyParam(Channel& ch, int id, int value)
	{
		bool idle = true;
		for (const auto& v : ch.voices)
		{
			idle = idle && !v.active;
		}
		const auto set = [idle](modern_dsp::Smoothed& s, float target)
		{
			s.target = target;
			if (idle)
			{
				s.current = target;
			}
		};
		const auto f = static_cast<float>(value);
		SynthPatch& p = ch.patch;
		switch (id)
		{
		case modern_param::CUTOFF: set(ch.cutoffLog2, std::log2(std::max(f, 10.0f))); break;
		case modern_param::RESONANCE: set(ch.resonance, f * 0.01f); break;
		case modern_param::FENV: set(ch.filterEnv, f); break;
		case modern_param::FKEY: p.keyTrack = f * 0.01f; break;
		case modern_param::FTYPE: p.filterType = static_cast<SynthPatch::FilterType>(std::clamp(value, 0, 4)); break;
		case modern_param::FDRIVE: p.filterDriveDb = f; break;
		case modern_param::ACCENT: p.accentThreshold = std::clamp(value, 0, 15); break;
		case modern_param::ACCDEC: p.accentDecay = f * 0.001f; break;
		case modern_param::ACCAMT: p.accentSemitones = f; break;
		case modern_param::ACCAMP: p.accentAmp = f * 0.01f; break;
		case modern_param::ACCTAU: p.accentTau = f * 0.001f; break;
		case modern_param::DETUNE: set(ch.detune, f); break;
		case modern_param::UDETUNE: set(ch.unisonDetune, f); break;
		case modern_param::SPREAD: set(ch.spread, f * 0.01f); break;
		case modern_param::UNISON: p.unison = std::clamp(value, 1, MAX_UNISON); break;
		case modern_param::PW: set(ch.pulseWidth, f * 0.01f); break;
		case modern_param::WAVE: p.wave1 = static_cast<SynthPatch::Wave>(std::clamp(value, 0, 5)); break;
		case modern_param::WAVE2: p.wave2 = static_cast<SynthPatch::Wave>(std::clamp(value, 0, 5)); break;
		case modern_param::MIX2: set(ch.mix2, f * 0.01f); break;
		case modern_param::SUB: set(ch.sub, f * 0.01f); break;
		case modern_param::NOISE: set(ch.noise, f * 0.01f); break;
		case modern_param::TUNE2: p.tune2Semitones = value; break;
		case modern_param::ATK: p.ampAttack = f * 0.001f; break;
		case modern_param::DEC: p.ampDecay = f * 0.001f; break;
		case modern_param::SUS: p.ampSustain = f * 0.01f; break;
		case modern_param::REL: p.ampRelease = f * 0.001f; break;
		case modern_param::FATK: p.filterAttack = f * 0.001f; break;
		case modern_param::FDEC: p.filterDecay = f * 0.001f; break;
		case modern_param::FSUS: p.filterSustain = f * 0.01f; break;
		case modern_param::FREL: p.filterRelease = f * 0.001f; break;
		case modern_param::LFOR: p.lfoRateHz = f * 0.1f; break;
		case modern_param::LFOWAVE: p.lfoWave = static_cast<SynthPatch::LfoWave>(std::clamp(value, 0, 4)); break;
		case modern_param::LFOP: set(ch.lfoPitch, f); break;
		case modern_param::LFOF: set(ch.lfoFilter, f); break;
		case modern_param::LFOA: set(ch.lfoAmp, f * 0.01f); break;
		case modern_param::LFOPW: set(ch.lfoPulseWidth, f * 0.01f); break;
		case modern_param::LFODELAY: p.lfoDelaySec = f * 0.001f; break;
		case modern_param::GAIN: set(ch.gain, p.gain * f * 0.01f); break;
		case modern_param::VOL: set(ch.volume, f); break;
		case modern_param::PAN: set(ch.pan, f); break;
		case modern_param::TUNE: set(ch.tuneCents, f); break;
		case modern_param::VARY: ch.vary = static_cast<float>(std::clamp(value, 0, 100)) * 0.01f; break;
		case modern_param::HPF: ch.hpfHz = (value <= 0) ? 0.0f : std::clamp(f, 20.0f, 8000.0f); break;
		case modern_param::WTTABLE:
			p.table = std::clamp(value, 0, WAVETABLE_COUNT - 1);
			p.customTable.reset();
			break;
		case modern_param::WTPOS: set(ch.wtPos, f * 0.01f); break;
		case modern_param::WTLFO: set(ch.wtLfo, f * 0.01f); break;
		case modern_param::WTENV: set(ch.wtEnv, f * 0.01f); break;
		case modern_param::WTVEL: set(ch.wtVel, f * 0.01f); break;
		case modern_param::GLIDE: p.glideSec = f * 0.001f; break;
		case modern_param::GLIDECURVE: p.glideCurve = curveOf(value); break;
		case modern_param::RETRIG: p.legatoRetrigger = value != 0; break;
		case modern_param::PENV: p.pitchEnvCents = f; break;
		case modern_param::PENVTIME: p.pitchEnvSec = f * 0.001f; break;
		case modern_param::PENVCURVE: p.pitchEnvCurve = curveOf(value); break;
		case modern_param::LFO2R: p.lfo2RateHz = f * 0.1f; break;
		case modern_param::LFO2WAVE: p.lfo2Wave = static_cast<SynthPatch::LfoWave>(std::clamp(value, 0, 4)); break;
		case modern_param::LFO2SYNC: p.lfo2SyncLength = std::max(value, 0); break;
		case modern_param::LFO2DELAY: p.lfo2DelaySec = f * 0.001f; break;
		case modern_param::LFO2FADE: p.lfo2FadeSec = f * 0.001f; break;
		case modern_param::LFO2SMOOTH: p.lfo2SmoothSec = f * 0.001f; break;
		case modern_param::LFO2P: set(ch.lfo2Pitch, f); break;
		case modern_param::LFO2F: set(ch.lfo2Filter, f); break;
		case modern_param::LFO2A: set(ch.lfo2Amp, f * 0.01f); break;
		case modern_param::LFO2PAN: set(ch.lfo2Pan, f * 0.01f); break;
		case modern_param::LFO2WT: set(ch.lfo2Wt, f * 0.01f); break;
		case modern_param::LFOSMOOTH: p.lfoSmoothSec = f * 0.001f; break;
		case modern_param::VELCUTSEMI: set(ch.velCut, f); break;
		case modern_param::VELAMP: p.velAmpCurve = f * 0.01f; break;
		case modern_param::TEMPO: ch.bpm = static_cast<float>(std::clamp(value, 1, 999)); break;
		default: break;
		}
	}

	void configureEnvelopes(Voice& v, const SynthPatch& p) const
	{
		const double rate = static_cast<double>(m_rate);
		v.amp.configure(std::max(static_cast<double>(p.ampAttack), 0.001), static_cast<double>(p.ampDecay),
			p.ampSustain, static_cast<double>(p.ampRelease), rate);
		const float decay = v.accented ? p.accentDecay : p.filterDecay;
		v.filterEnv.configure(static_cast<double>(p.filterAttack), static_cast<double>(decay),
			p.filterSustain, static_cast<double>(p.filterRelease), rate);
	}

	void noteOn(int channel, Channel& ch, int key, int velocityField, int gainMilli)
	{
		Voice* slot = &ch.voices[0];
		for (auto& v : ch.voices)
		{
			if (!v.active)
			{
				slot = &v;
				break;
			}
			if (v.age < slot->age)
			{
				slot = &v;
			}
		}
		Voice& v = *slot;
		const SynthPatch& p = ch.patch;
		ch.lastVelocityField = velocityField;
		ch.lastGainMilli = gainMilli;
		v = Voice{};
		v.active = true;
		v.key = std::clamp(key, 0, 127);
		v.detuneCents = ch.pendingDetuneCents;
		ch.pendingDetuneCents = 0.0f;
		v.age = ++m_age;
		const std::uint32_t serial = ch.noteCounter++;
		v.rng = ModernRng(mixSeed(static_cast<std::uint32_t>(channel), serial, 0x51u));
		if (ch.vary > 0.0f)
		{
			// 音ごとのシードは別の乱数に取る。v.rng (ノイズとユニゾンの位相) を使うと、Xvary を付けた音の色が変わってしまう
			ModernRng vr(mixSeed(static_cast<std::uint32_t>(channel), serial, 0xA7u));
			v.varied = true;
			v.varyCents = vr.nextSigned() * 10.0f * ch.vary;
			v.wobbleCents = 4.0f * ch.vary;
			v.wobbleSemitones = 3.0f * ch.vary;
			v.pitchWobbleHz = 0.08 + 0.2 * static_cast<double>(vr.nextUnit());
			v.pitchWobblePhase = static_cast<double>(vr.nextUnit());
			v.cutoffWobbleHz = 0.1 + 0.35 * static_cast<double>(vr.nextUnit());
			v.cutoffWobblePhase = static_cast<double>(vr.nextUnit());
		}
		v.wave1 = p.wave1;
		v.wave2 = p.wave2;
		v.unison = std::clamp(p.unison, 1, MAX_UNISON);
		v.tune2 = p.tune2Semitones;
		v.velocity = (velocityField == 0) ? 1.0f : static_cast<float>(std::min(velocityField, 15)) / 15.0f;
		v.noteGain = (gainMilli > 0) ? static_cast<float>(gainMilli) * 0.001f : 1.0f;
		if (p.velAmpCurve > 0.0f)
		{
			v.noteGain *= std::pow(v.velocity, p.velAmpCurve);
		}
		v.lfo2Rng = ModernRng(mixSeed(static_cast<std::uint32_t>(channel), serial, 0x2Fu));
		startPitchEnvelope(v, p);
		if (v.wave1 == SynthPatch::Wave::Wavetable || v.wave2 == SynthPatch::Wave::Wavetable)
		{
			v.bankKeep = p.customTable;
			v.bank = v.bankKeep ? v.bankKeep.get() : &builtinWavetable(p.table);
			if (!v.bank->valid())
			{
				v.bank = nullptr;
			}
		}
		if (v.unison > 1)
		{
			for (int i = 0; i < v.unison; ++i)
			{
				v.phase1[static_cast<std::size_t>(i)] = static_cast<double>(v.rng.nextUnit());
			}
		}
		v.accented = p.accentThreshold > 0 && (velocityField == 0 ? 15 : velocityField) >= p.accentThreshold;
		v.accentCharge = ch.accentCharge;
		ch.accentOwner = v.age;
		if (v.accented)
		{
			v.noteGain *= 1.0f + p.accentAmp;
		}
		configureEnvelopes(v, p);
		v.amp.trigger();
		v.filterEnv.trigger();
		v.filter[0].reset();
		v.filter[1].reset();
	}

	static void startPitchEnvelope(Voice& v, const SynthPatch& p) noexcept
	{
		v.penvActive = p.pitchEnvCents != 0.0f;
		v.penvCents = static_cast<double>(p.pitchEnvCents);
		v.penvSec = std::max(static_cast<double>(p.pitchEnvSec), 0.001);
		v.penvElapsed = 0.0;
		v.penvCurve = p.pitchEnvCurve;
	}

	[[nodiscard]] static SynthPatch::Curve curveOf(int value) noexcept
	{
		return value == 0 ? SynthPatch::Curve::Linear : SynthPatch::Curve::Exponential;
	}

	/// @brief 0 から 1 へ進む時間の割合 x での、ずれの残り (1 から 0 へ。x = 1 でちょうど 0)
	[[nodiscard]] static double curveRemain(SynthPatch::Curve curve, double x) noexcept
	{
		x = std::clamp(x, 0.0, 1.0);
		if (curve == SynthPatch::Curve::Linear)
		{
			return 1.0 - x;
		}
		// e^-5 (0.7%) まで指数で落とし、終点が 0 になるよう端を引き伸ばす。時定数は時間の 1/5
		constexpr double FLOOR = 0.006737946999085467;
		return (std::exp(-5.0 * x) - FLOOR) / (1.0 - FLOOR);
	}

	[[nodiscard]] static double glideOffsetCents(const Voice& v) noexcept
	{
		return v.glideActive ? v.glideStartCents * curveRemain(v.glideCurve, v.glideElapsed / v.glideSec) : 0.0;
	}

	/// @brief 鳴っている音 (離していない中で最後の音) の音程を動かす。音が無ければ新しく鳴らす
	void legato(int channel, Channel& ch, int key)
	{
		Voice* held = nullptr;
		for (auto& v : ch.voices)
		{
			if (v.active && !v.released && (held == nullptr || v.age > held->age))
			{
				held = &v;
			}
		}
		if (held == nullptr)
		{
			noteOn(channel, ch, key, ch.lastVelocityField, ch.lastGainMilli);
			return;
		}
		Voice& v = *held;
		const SynthPatch& p = ch.patch;
		const int newKey = std::clamp(key, 0, 127);
		// 動いている途中で次の音へ移るときは、いまの音程から続けて動かす
		const double current = glideOffsetCents(v);
		if (p.glideSec > 0.0f)
		{
			v.glideActive = true;
			v.glideStartCents = current + static_cast<double>(v.key - newKey) * 100.0;
			v.glideSec = static_cast<double>(p.glideSec);
			v.glideElapsed = 0.0;
			v.glideCurve = p.glideCurve;
		}
		else
		{
			v.glideActive = false;
			v.glideStartCents = 0.0;
		}
		v.key = newKey;
		if (p.legatoRetrigger)
		{
			configureEnvelopes(v, p);
			v.amp.trigger();
			v.filterEnv.trigger();
			startPitchEnvelope(v, p);
		}
	}

	void noteOff(Channel& ch)
	{
		for (auto& v : ch.voices)
		{
			if (v.active && !v.released)
			{
				v.released = true;
				configureEnvelopes(v, ch.patch);
				v.amp.release();
				v.filterEnv.release();
			}
		}
	}

	[[nodiscard]] static float lfoValue(SynthPatch::LfoWave wave, double phase, Voice& v, bool wrapped) noexcept
	{
		switch (wave)
		{
		case SynthPatch::LfoWave::Triangle: return modern_dsp::triangleNaive(phase);
		case SynthPatch::LfoWave::Saw: return static_cast<float>(1.0 - 2.0 * phase);
		case SynthPatch::LfoWave::Square: return phase < 0.5 ? 1.0f : -1.0f;
		case SynthPatch::LfoWave::SampleAndHold:
			if (wrapped)
			{
				v.lfoHeld = v.rng.nextSigned();
			}
			return v.lfoHeld;
		case SynthPatch::LfoWave::Sine:
		default: return static_cast<float>(std::sin(2.0 * modern_dsp::PI * phase));
		}
	}

	/// @brief 2 つ目の LFO を 1 ブロックぶん進め、波形の値と、delay と fade を掛けた全開の割合を返す
	/// @details delay の間は位相を進めない (動き出す瞬間が位相 0)。S&H は周期の頭で値を取り直す
	void stepLfo2(Voice& v, const SynthPatch& p, const Channel& ch, int len, double blockStartSec,
		float& raw, float& gate) const noexcept
	{
		const double rate = static_cast<double>(m_rate);
		const double blockSec = static_cast<double>(len) / rate;
		const double delay = static_cast<double>(p.lfo2DelaySec);
		const double active = blockStartSec + blockSec - delay;
		if (active <= 0.0)
		{
			return;
		}
		// 動き出してから進んだ時間 (delay をまたぐブロックは、またいだ後の分だけ)
		const double advance = std::min(blockSec, active);
		double rateHz = static_cast<double>(p.lfo2RateHz);
		if (p.lfo2SyncLength > 0)
		{
			const int ticks = std::max(1, (192 / p.lfo2SyncLength));
			rateHz = static_cast<double>(ch.bpm) * 48.0 / (60.0 * static_cast<double>(ticks));
		}
		const double before = v.lfo2Phase;
		v.lfo2Phase += rateHz * advance;
		const bool wrapped = v.lfo2Phase >= 1.0;
		modern_dsp::wrapPhase(v.lfo2Phase);
		float value = 0.0f;
		switch (p.lfo2Wave)
		{
		case SynthPatch::LfoWave::Triangle: value = modern_dsp::triangleNaive(before); break;
		case SynthPatch::LfoWave::Saw: value = static_cast<float>(1.0 - 2.0 * before); break;
		case SynthPatch::LfoWave::Square: value = before < 0.5 ? 1.0f : -1.0f; break;
		case SynthPatch::LfoWave::SampleAndHold:
			if (wrapped)
			{
				v.lfo2Held = v.lfo2Rng.nextSigned();
			}
			value = v.lfo2Held;
			break;
		case SynthPatch::LfoWave::Sine:
		default: value = static_cast<float>(std::sin(2.0 * modern_dsp::PI * before)); break;
		}
		if (p.lfo2SmoothSec > 0.0f)
		{
			v.lfo2Smoothed += (value - v.lfo2Smoothed) * modern_dsp::smoothCoef(len, static_cast<double>(p.lfo2SmoothSec), rate);
			value = v.lfo2Smoothed;
		}
		raw = value;
		gate = (p.lfo2FadeSec <= 0.0f) ? 1.0f : static_cast<float>(std::clamp(active / static_cast<double>(p.lfo2FadeSec), 0.0, 1.0));
	}

	[[nodiscard]] static float oscSample(SynthPatch::Wave wave, double phase, double dt, double pw, ModernRng& rng) noexcept
	{
		switch (wave)
		{
		case SynthPatch::Wave::Saw: return modern_dsp::sawBlep(phase, dt);
		case SynthPatch::Wave::Square: return modern_dsp::squareBlep(phase, dt, pw);
		case SynthPatch::Wave::Triangle: return modern_dsp::triangleNaive(phase);
		case SynthPatch::Wave::Sine: return static_cast<float>(std::sin(2.0 * modern_dsp::PI * phase));
		case SynthPatch::Wave::Noise:
		default: return rng.nextSigned();
		}
	}

	[[nodiscard]] static float wavetableSample(const WavetableBank& bank, int frame0, int frame1, float frac,
		int level, double phase) noexcept
	{
		const float a = WavetableBank::read(bank.table(frame0, level), phase);
		if (frame1 == frame0 || frac <= 0.0f)
		{
			return a;
		}
		const float b = WavetableBank::read(bank.table(frame1, level), phase);
		return a + (b - a) * frac;
	}

	void renderVoice(Voice& v, const Channel& ch, const BlockParams& bp, float* out, int len) const
	{
		const SynthPatch& p = ch.patch;
		const double rate = static_cast<double>(m_rate);

		// LFO は 1 ブロックに 1 回だけ読む。S&H は周期ごとに値を替える
		const double lfoInc = static_cast<double>(p.lfoRateHz) * static_cast<double>(len) / rate;
		const double lfoBefore = v.lfoPhase;
		v.lfoPhase += lfoInc;
		const bool wrapped = v.lfoPhase >= 1.0;
		modern_dsp::wrapPhase(v.lfoPhase);
		float lfo = lfoValue(p.lfoWave, lfoBefore, v, wrapped);
		if (p.lfoSmoothSec > 0.0f)
		{
			v.lfo1Smoothed += (lfo - v.lfo1Smoothed) * modern_dsp::smoothCoef(len, static_cast<double>(p.lfoSmoothSec), rate);
			lfo = v.lfo1Smoothed;
		}
		const float fade = (p.lfoDelaySec <= 0.0f) ? 1.0f
			: std::clamp(static_cast<float>(v.elapsedSec) / p.lfoDelaySec, 0.0f, 1.0f);
		const double blockStartSec = v.elapsedSec;
		v.elapsedSec += static_cast<double>(len) / rate;

		// 2 つ目の LFO。raw は -1〜1、gate は delay と fade を掛けた 0〜1
		float lfo2Raw = 0.0f;
		float lfo2Gate = 0.0f;
		if (bp.lfo2Active)
		{
			stepLfo2(v, p, ch, len, blockStartSec, lfo2Raw, lfo2Gate);
		}

		// 発音ごとのピッチエンベロープとレガートのグライドは、ブロックの真ん中の時刻で測る (どちらもセントの足し算)
		const double blockSec = static_cast<double>(len) / rate;
		double envCents = 0.0;
		if (v.penvActive)
		{
			const double t = v.penvElapsed + 0.5 * blockSec;
			if (t >= v.penvSec)
			{
				v.penvActive = false;
			}
			else
			{
				envCents += v.penvCents * curveRemain(v.penvCurve, t / v.penvSec);
			}
			v.penvElapsed += blockSec;
		}
		double glideCents = 0.0;
		if (v.glideActive)
		{
			const double t = v.glideElapsed + 0.5 * blockSec;
			if (t >= v.glideSec)
			{
				v.glideActive = false;
			}
			else
			{
				glideCents = v.glideStartCents * curveRemain(v.glideCurve, t / v.glideSec);
			}
			v.glideElapsed += blockSec;
		}

		double centsMod = static_cast<double>(bp.tune + bp.lfoPitch * lfo * fade);
		if (envCents != 0.0 || glideCents != 0.0)
		{
			centsMod += envCents + glideCents;
		}
		if (bp.lfo2Active)
		{
			centsMod += static_cast<double>(bp.lfo2Pitch * lfo2Raw * lfo2Gate);
		}
		if (v.detuneCents != 0.0f)
		{
			centsMod += static_cast<double>(v.detuneCents);
		}
		double wobbleSemis = 0.0;
		if (v.varied)
		{
			// アナログ機材のような、発音ごとの音程のずれと、ゆっくりした音程とカットオフの揺れ
			const double t = v.elapsedSec;
			centsMod += static_cast<double>(v.varyCents)
				+ static_cast<double>(v.wobbleCents) * std::sin(2.0 * modern_dsp::PI * (t * v.pitchWobbleHz + v.pitchWobblePhase));
			wobbleSemis = static_cast<double>(v.wobbleSemitones)
				* std::sin(2.0 * modern_dsp::PI * (t * v.cutoffWobbleHz + v.cutoffWobblePhase));
		}
		const double f0 = modern_dsp::midiToHz(static_cast<double>(v.key)) * modern_dsp::centsToRatio(centsMod);
		const double pw = std::clamp(static_cast<double>(bp.pulseWidth + bp.lfoPulseWidth * lfo * fade), 0.02, 0.98);
		float panBase = bp.pan;
		if (bp.lfo2Active && bp.lfo2Pan != 0.0f)
		{
			panBase += bp.lfo2Pan * lfo2Raw * lfo2Gate * 63.5f;
		}

		// フィルターの係数。エンベロープは直前のサンプルの値を使う
		double semis = static_cast<double>(bp.filterEnv * v.filterLevel + bp.lfoFilter * lfo * fade)
			+ static_cast<double>(p.keyTrack) * static_cast<double>(v.key - 60);
		if (v.varied)
		{
			semis += wobbleSemis;
		}
		if (glideCents != 0.0)
		{
			semis += static_cast<double>(p.keyTrack) * glideCents / 100.0;
		}
		if (bp.lfo2Active)
		{
			semis += static_cast<double>(bp.lfo2Filter * lfo2Raw * lfo2Gate);
		}
		if (bp.velCut != 0.0f)
		{
			semis += static_cast<double>(bp.velCut * (v.velocity - 1.0f));
		}
		const double cutoff = std::exp2(static_cast<double>(bp.cutoffLog2) + semis / 12.0);
		const bool va = p.filterType == SynthPatch::FilterType::Ladder || p.filterType == SynthPatch::FilterType::Diode;
		const auto vaKind = p.filterType == SynthPatch::FilterType::Diode ? va_filters::OversampledVaFilter::Kind::Diode
			: va_filters::OversampledVaFilter::Kind::Ladder;
		// 非線形のフィルターは、エンベロープとアクセントの掃き上げを VA_STEP サンプルごとに読み直す (ブロックの頭の値だと速い減衰が階段になる)
		const double vaSemis = semis - static_cast<double>(bp.filterEnv * v.filterLevel);
		const float vaDrive = std::pow(10.0f, p.filterDriveDb / 20.0f);
		const float accentCoef = 1.0f - std::exp(-1.0f / (std::max(p.accentTau, 0.001f) * static_cast<float>(rate)));
		if (!va)
		{
			v.filter[0].setup(cutoff, bp.resonance, rate);
			v.filter[1].setup(cutoff, bp.resonance, rate);
		}
		if (bp.hpf > 0.0f)
		{
			v.highPass[0].setup(static_cast<double>(bp.hpf), HIGH_PASS_RESONANCE, rate);
			v.highPass[1].setup(static_cast<double>(bp.hpf), HIGH_PASS_RESONANCE, rate);
		}
		const auto ftype = static_cast<modern_dsp::StateVariableFilter::Type>(static_cast<int>(p.filterType));

		// ユニゾンの各声の周波数と定位
		std::array<double, MAX_UNISON> inc1{};
		std::array<float, MAX_UNISON> gl{};
		std::array<float, MAX_UNISON> gr{};
		const int n = v.unison;
		for (int i = 0; i < n; ++i)
		{
			const double pos = (n == 1) ? 0.0 : (static_cast<double>(i) / static_cast<double>(n - 1)) * 2.0 - 1.0;
			const double ratio = modern_dsp::centsToRatio(pos * static_cast<double>(bp.unisonDetune));
			inc1[static_cast<std::size_t>(i)] = std::min(f0 * ratio / rate, 0.45);
			const float pan = panBase + static_cast<float>(pos) * bp.spread * 63.5f;
			modern_dsp::panGains(pan, gl[static_cast<std::size_t>(i)], gr[static_cast<std::size_t>(i)]);
		}
		const double inc2 = std::min(f0 * modern_dsp::centsToRatio(static_cast<double>(bp.detune))
			* modern_dsp::centsToRatio(static_cast<double>(v.tune2) * 100.0) / rate, 0.45);
		const double incSub = std::min(f0 * 0.5 / rate, 0.45);
		float panL = 0.0f;
		float panR = 0.0f;
		modern_dsp::panGains(panBase, panL, panR);
		const float unisonScale = 1.0f / std::sqrt(static_cast<float>(n));
		const float mixNorm = 1.0f / (1.0f + bp.mix2);
		const float tremolo = bp.lfoAmp * fade;
		const float tremolo2 = bp.lfo2Active ? bp.lfo2Amp * lfo2Gate : 0.0f;
		const float trem2 = 1.0f - tremolo2 * (0.5f - 0.5f * lfo2Raw);
		const float voiceLevel = bp.level * v.noteGain;

		// ウェーブテーブルの位置。LFO の分だけは、ブロックの境目でとぶので前のブロックの値から直線でつなぐ
		float wtBase = 0.0f;
		float wtLfoNow = 0.0f;
		float wtLfoFrom = 0.0f;
		std::array<int, MAX_UNISON> level1{};
		int level2 = 0;
		if (v.bank != nullptr)
		{
			wtBase = bp.wtPos + bp.wtVel * v.velocity;
			wtLfoNow = bp.wtLfo * lfo * fade;
			if (bp.lfo2Active)
			{
				wtLfoNow += bp.lfo2Wt * lfo2Raw * lfo2Gate;
			}
			wtLfoFrom = v.wtLfoStarted ? v.wtLfoPrev : wtLfoNow;
			v.wtLfoPrev = wtLfoNow;
			v.wtLfoStarted = true;
			for (int k = 0; k < n; ++k)
			{
				level1[static_cast<std::size_t>(k)] = WavetableBank::levelFor(0.5 / inc1[static_cast<std::size_t>(k)]);
			}
			level2 = WavetableBank::levelFor(0.5 / inc2);
		}
		int wtFrame0 = 0;
		int wtFrame1 = 0;
		float wtFrac = 0.0f;
		const auto osc = [&](SynthPatch::Wave wave, double phase, double dt, int level) -> float
		{
			if (wave == SynthPatch::Wave::Wavetable)
			{
				return v.bank != nullptr ? wavetableSample(*v.bank, wtFrame0, wtFrame1, wtFrac, level, phase) : 0.0f;
			}
			return oscSample(wave, phase, dt, pw, v.rng);
		};

		for (int i = 0; i < len; ++i)
		{
			const float ampLevel = v.amp.next();
			v.filterLevel = v.filterEnv.next();
			if (!v.amp.active())
			{
				v.active = false;
				if (va && v.age == ch.accentOwner)
				{
					ch.accentCharge = v.accentCharge;
				}
				return;
			}

			if (v.bank != nullptr)
			{
				const float lfoMod = wtLfoFrom + (wtLfoNow - wtLfoFrom) * (static_cast<float>(i + 1) / static_cast<float>(len));
				v.bank->locate(wtBase + lfoMod + bp.wtEnv * v.filterLevel, wtFrame0, wtFrame1, wtFrac);
			}

			float left = 0.0f;
			float right = 0.0f;
			if (n == 1)
			{
				float s = osc(v.wave1, v.phase1[0], inc1[0], level1[0]);
				if (bp.mix2 > 0.0f)
				{
					s = (s + bp.mix2 * osc(v.wave2, v.phase2, inc2, level2)) * mixNorm;
				}
				left = s;
				right = s;
			}
			else
			{
				for (int k = 0; k < n; ++k)
				{
					const auto ki = static_cast<std::size_t>(k);
					float s = osc(v.wave1, v.phase1[ki], inc1[ki], level1[ki]) * unisonScale;
					if (bp.mix2 > 0.0f && k == n / 2)
					{
						s = (s + bp.mix2 * osc(v.wave2, v.phase2, inc2, level2)) * mixNorm;
					}
					// 等パワーの定位。中央のとき 1/√2 になるので √2 倍して、モノラルの声と音量をそろえる
					left += s * gl[ki] * 1.41421356f;
					right += s * gr[ki] * 1.41421356f;
				}
			}
			if (bp.sub > 0.0f)
			{
				const float sub = bp.sub * static_cast<float>(std::sin(2.0 * modern_dsp::PI * v.phaseSub));
				left += sub;
				right += sub;
			}
			if (bp.noise > 0.0f)
			{
				const float nz = bp.noise * v.rng.nextSigned();
				left += nz;
				right += nz;
			}

			if (va)
			{
				if (v.vaClock++ % VA_STEP == 0)
				{
					const float accent = (v.accented ? ACCENT_DIRECT * v.filterLevel : 0.0f) + v.accentCharge;
					const double s = vaSemis + static_cast<double>(bp.filterEnv * v.filterLevel + p.accentSemitones * accent);
					const double fc = std::exp2(static_cast<double>(bp.cutoffLog2) + s / 12.0);
					v.vaFilter[0].setup(vaKind, fc, bp.resonance, rate, vaDrive);
					v.vaFilter[1].setup(vaKind, fc, bp.resonance, rate, vaDrive);
				}
				left = v.vaFilter[0].process(left);
				right = v.vaFilter[1].process(right);
				v.accentCharge += ((v.accented ? v.filterLevel : 0.0f) - v.accentCharge) * accentCoef;
			}
			else
			{
				left = v.filter[0].process(left, ftype);
				right = v.filter[1].process(right, ftype);
			}
			if (bp.hpf > 0.0f)
			{
				left = v.highPass[0].process(left, modern_dsp::StateVariableFilter::Type::HighPass);
				right = v.highPass[1].process(right, modern_dsp::StateVariableFilter::Type::HighPass);
			}

			const float trem = 1.0f - tremolo * (0.5f - 0.5f * lfo);
			float a = ampLevel * trem * voiceLevel;
			if (tremolo2 != 0.0f)
			{
				a *= trem2;
			}
			if (n == 1)
			{
				out[i * 2] += left * a * panL * 1.41421356f;
				out[i * 2 + 1] += right * a * panR * 1.41421356f;
			}
			else
			{
				out[i * 2] += left * a;
				out[i * 2 + 1] += right * a;
			}

			for (int k = 0; k < n; ++k)
			{
				auto& ph = v.phase1[static_cast<std::size_t>(k)];
				ph += inc1[static_cast<std::size_t>(k)];
				ph -= std::floor(ph);
			}
			v.phase2 += inc2;
			v.phase2 -= std::floor(v.phase2);
			v.phaseSub += incSub;
			v.phaseSub -= std::floor(v.phaseSub);
		}
		if (va && v.age == ch.accentOwner)
		{
			ch.accentCharge = v.accentCharge;
		}
	}

	std::uint32_t m_rate;
	std::array<SynthPatch, CHANNELS> m_configured{};
	std::array<Channel, CHANNELS> m_channels{};
	std::uint64_t m_age = 0;
};

} // namespace mitiru_mml
