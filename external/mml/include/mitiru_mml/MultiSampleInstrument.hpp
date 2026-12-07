#pragma once
/// @file MultiSampleInstrument.hpp
/// @brief 鍵域 / ベロシティゾーンごとに異なるサンプルを持つマルチサンプル楽器。
/// @details 1 サンプル = SampleInstrument を「ゾーン（鍵域・ベロシティ範囲）」付きで束ねる。
///          サウンドフォント（SF2 / SFZ）の楽器を表現する共通基盤(#9)。発音時は MIDI ノート番号と
///          ベロシティで該当ゾーンを選び、その SampleInstrument にピッチ付きで委譲する。
///          サンプルのネイティブレートと出力レートの差は実効 baseFreq に畳み込むため、
///          SampleInstrument 側のリサンプラはそのまま使える。
///
/// @code
/// mitiru_mml::MultiSampleInstrument inst;
/// inst.addSampleZone(pcm, 22050, 60, 44100, 0, pcm.size(), true, {}, 48, 72); // C4 中心の鍵域
/// auto note = inst.renderNote(64 /*E4*/, 100, 18000, 22050, 1.0f);
/// @endcode

#include <mitiru_mml/MmlTypes.hpp>
#include <mitiru_mml/Sf2Modulators.hpp>
#include <mitiru_mml/SampleInstrument.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief マルチサンプル楽器（モノラル）
class MultiSampleInstrument
{
public:
	/// @brief 1 ゾーン = 鍵域 / ベロシティ範囲 + 発音ボイス。
	struct Zone
	{
		int keyLo = 0;   ///< 鍵域下限（MIDI ノート番号 0..127）
		int keyHi = 127; ///< 鍵域上限
		int velLo = 0;   ///< ベロシティ下限 0..127
		int velHi = 127; ///< ベロシティ上限
		SampleInstrument voice;
		float gain = 1.0f; ///< ゾーン固有ゲイン（SF2 initialAttenuation 等）
		float samplerGain = -1.0f; ///< SamplerDevice が使う音量。負なら gain を使う (SF2 の initialAttenuation を 0.4 倍に弱めた値)
		float pan = 0.0f;  ///< 定位 -1 (左) 〜 1 (右)。ステレオのサンプルは左右が別のゾーンで、それぞれ端に置く
		float filterHz = 0.0f;   ///< 低域通過フィルターのカットオフ (Hz)。0 は掛けない
		float filterQ = 0.0f;    ///< フィルターの共振のピーク (dB)
		float delaySec = 0.0f;   ///< 発音から音が出るまでの待ち (SF2 の delayVolEnv)
		float holdSec = 0.0f;    ///< アタックの後、減衰を始めるまでの保持 (SF2 の holdVolEnv)
		int exclusiveClass = 0;  ///< 0 以外なら、同じ値のゾーンの音を止める (ハイハットのチョーク)
		int rootKey = -1;        ///< 原音の鍵。scaleTuning が 1 でないときに使う
		float scaleTuning = 1.0f; ///< 鍵 1 つあたりの音程の変化の割合 (0 でどの鍵も同じ高さ)

		// 以下は SamplerDevice が mods=on のときだけ読む。切っていれば、ここの値は音に影響しない
		std::vector<Sf2Modulator> modulators; ///< SF2 の既定のモジュレーターに、インストゥルメントとプリセットの分を重ねたもの
		int filterFcCents = 13500;  ///< カットオフ (絶対セント)。filterHz と違い、開いていても値を持つ
		int filterQCb = 0;          ///< 共振 (センチベル)
		int vibLfoToPitchCents = 0;
		int vibLfoDelayTc = -12000; ///< タイムセント。-12000 以下は待たない
		int vibLfoFreqCents = 0;    ///< 絶対セント (0 が 8.176 Hz)
		int modLfoToPitchCents = 0;
		int modLfoToFcCents = 0;
		int modLfoToVolumeCb = 0;
		int modLfoDelayTc = -12000;
		int modLfoFreqCents = 0;

		// モジュレーションエンベロープ (SF2 のジェネレーター 7、11、25〜32)。SamplerDevice が mods=on で Xmodenv=on のときだけ読む
		int modEnvToPitchCents = 0;
		int modEnvToFcCents = 0;
		int modEnvDelayTc = -12000;
		int modEnvAttackTc = -12000;
		int modEnvHoldTc = -12000;
		int modEnvDecayTc = -12000;
		int modEnvSustainPermille = 0;   ///< 0.1% 単位の下がり幅。1000 でサステインが 0
		int modEnvReleaseTc = -12000;
		int keyToModEnvHoldTc = 0;       ///< 鍵 1 つあたりのタイムセント (60 が基準)
		int keyToModEnvDecayTc = 0;

		// 以下は SFZ の指定。SF2 のゾーンは既定のまま (SamplerDevice の発音の選び方が変わらない)
		int seqLength = 1;       ///< ラウンドロビンの長さ (seq_length)。1 は順番で選ばない
		int seqPosition = 1;     ///< このゾーンが鳴る順番 (seq_position。1 から)
		int group = 0;           ///< group。0 は無し
		int offBy = 0;           ///< off_by。この値の group のゾーンが鳴ると、このゾーンの音を止める。0 は無し
		bool oneShot = false;    ///< loop_mode=one_shot。消音を受けず、ループせずに最後まで鳴る
	};

	/// @brief 既製ゾーンを追加する。
	void addZone(Zone z) { m_zones.push_back(std::move(z)); }

	/// @brief サンプルから 1 ゾーンを構築して追加する。
	/// @param pcm 16bit モノラルサンプル
	/// @param sampleRate サンプルのネイティブレート
	/// @param rootKey そのサンプルが原音で鳴る MIDI ノート番号
	/// @param outputRate 出力レート（再生時のレート）
	/// @param loopStart,loopEnd サステインループ区間（looped=false なら無視）
	/// @param looped サステイン中にループするか
	/// @param adsr アンプ ADSR
	/// @param keyLo,keyHi,velLo,velHi ゾーンの適用範囲
	void addSampleZone(const PcmBuffer& pcm, std::uint32_t sampleRate, int rootKey,
	                   std::uint32_t outputRate, std::size_t loopStart, std::size_t loopEnd,
	                   bool looped, const SampleInstrument::Adsr& adsr,
	                   int keyLo = 0, int keyHi = 127, int velLo = 0, int velHi = 127)
	{
		Zone z;
		z.keyLo = keyLo; z.keyHi = keyHi; z.velLo = velLo; z.velHi = velHi;
		// レート差をネイティブの基準周波数に畳む: step = freq/baseFreq で 22050→44100 を正しく補間する。
		const float sr = sampleRate > 0 ? static_cast<float>(sampleRate) : static_cast<float>(outputRate);
		const float baseFreq = midiToFreq(rootKey) * static_cast<float>(outputRate) / sr;
		z.voice.setSample(pcm, baseFreq, outputRate);
		if (looped) z.voice.setLoop(loopStart, loopEnd);
		z.voice.setAdsr(adsr);
		m_zones.push_back(std::move(z));
	}

	/// @brief すべてのゾーン (ストリーミング再生が、鍵とベロシティの合うゾーンを全部鳴らすのに使う)
	[[nodiscard]] const std::vector<Zone>& zones() const noexcept { return m_zones; }

	void clear() { m_zones.clear(); }
	[[nodiscard]] bool valid() const noexcept { return !m_zones.empty(); }
	[[nodiscard]] int zoneCount() const noexcept { return static_cast<int>(m_zones.size()); }

	/// @brief 1 音を描画する。該当ゾーンが無ければ空を返す。
	/// @param midiKey MIDI ノート番号 0..127
	/// @param velocity 0..127
	[[nodiscard]] PcmBuffer renderNote(int midiKey, int velocity, int gateSamples,
	                                   int totalSamples, float volume) const
	{
		const Zone* z = selectZone(midiKey, velocity);
		if (!z) return {};
		return z->voice.renderNote(midiToFreq(midiKey), gateSamples, totalSamples, volume * z->gain);
	}

	/// @brief 鍵とベロシティに合うゾーンを返す (無ければ nullptr)。ストリーミング再生の発音に使う
	[[nodiscard]] const Zone* findZone(int midiKey, int velocity) const noexcept
	{
		return selectZone(midiKey, velocity);
	}

	/// @brief MIDI ノート番号 → 周波数（A4=69=440Hz）。
	[[nodiscard]] static float midiToFreq(int key) noexcept
	{
		return 440.0f * std::pow(2.0f, (static_cast<float>(key) - 69.0f) / 12.0f);
	}

private:
	/// @brief 鍵域 + ベロシティに合致する最初のゾーンを返す。
	[[nodiscard]] const Zone* selectZone(int key, int vel) const noexcept
	{
		for (const auto& z : m_zones)
			if (key >= z.keyLo && key <= z.keyHi && vel >= z.velLo && vel <= z.velHi)
				return &z;
		return nullptr;
	}

	std::vector<Zone> m_zones;
};

} // namespace mitiru_mml
