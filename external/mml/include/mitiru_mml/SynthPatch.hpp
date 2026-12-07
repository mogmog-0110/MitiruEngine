#pragma once
/// @file SynthPatch.hpp
/// @brief 減算シンセ (ノコギリ、矩形、三角のオシレーター、ユニゾン、フィルター、エンベロープ、LFO) の音色データと、組み込みの音色
/// @details 時間は秒、周波数は Hz、離調はセント、量は 0〜1 で持つ。MML の X パラメーター (modern_param) は
///          ここの値を書き換える。supersaw は、ユニゾン 7 本のノコギリ波にした音色のこと。

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include <mitiru_mml/Wavetable.hpp>

namespace mitiru_mml
{

/// @brief シンセの音色
struct SynthPatch
{
	/// @brief オシレーターの波形 (MML の Xwave の 0〜4 と同じ並び)
	enum class Wave : std::uint8_t
	{
		Saw = 0,
		Square = 1,
		Triangle = 2,
		Sine = 3,
		Noise = 4,
		Wavetable = 5,
	};

	/// @brief フィルターの種類 (Xftype の 0〜4 と同じ並び)。Ladder と Diode は非線形 (VaFilters.hpp)
	enum class FilterType : std::uint8_t
	{
		LowPass = 0,
		HighPass = 1,
		BandPass = 2,
		Ladder = 3,
		Diode = 4,
	};

	/// @brief LFO の波形 (Xlfowave の 0〜4 と同じ並び)
	enum class LfoWave : std::uint8_t
	{
		Sine = 0,
		Triangle = 1,
		Saw = 2,
		Square = 3,
		SampleAndHold = 4,
	};

	/// @brief グライドとピッチエンベロープの曲線 (Xglidecurve、Xpenvcurve の 0〜1 と同じ並び)
	enum class Curve : std::uint8_t
	{
		Linear = 0,       ///< セントで直線
		Exponential = 1,  ///< 初めに速く、あとでゆっくり目標に近づく
	};

	const char* name = "init";

	Wave wave1 = Wave::Saw;
	Wave wave2 = Wave::Saw;
	float mix2 = 0.0f;           ///< オシレーター 2 の量
	float detuneCents = 0.0f;    ///< オシレーター 2 の離調
	int tune2Semitones = 0;      ///< オシレーター 2 の移調
	float pulseWidth = 0.5f;     ///< 矩形波のパルス幅
	int unison = 1;              ///< オシレーター 1 の重ねる本数 (1〜7)
	float unisonDetune = 20.0f;  ///< 重ねた本数の両端の離調 (セント)
	float spread = 0.8f;         ///< 重ねた本数の左右の広がり (0〜1)
	float sub = 0.0f;            ///< 1 オクターブ下の正弦波の量
	float noise = 0.0f;          ///< 白色雑音の量

	int table = 0;               ///< Wavetable の波形に使う組み込みの表の番号 (customTable が無いとき)
	std::shared_ptr<const WavetableBank> customTable; ///< 自分で作った表。あれば table より優先する
	float wtPos = 0.0f;          ///< 表の位置 0〜1
	float wtLfo = 0.0f;          ///< LFO が位置を動かす深さ (-1〜1)
	float wtEnv = 0.0f;          ///< フィルターエンベロープが位置を動かす深さ (-1〜1)
	float wtVel = 0.0f;          ///< ベロシティ (V / 15) が位置を動かす深さ (-1〜1)

	FilterType filterType = FilterType::LowPass;
	float cutoffHz = 2000.0f;
	float resonance = 0.1f;      ///< 0〜1
	float filterEnvSemitones = 0.0f; ///< フィルターエンベロープ 1.0 のときにカットオフを上げる半音数
	float keyTrack = 0.5f;       ///< 0 = 鍵によらず一定、1 = 鍵に完全に追従

	float ampAttack = 0.005f;
	float ampDecay = 0.2f;
	float ampSustain = 0.7f;
	float ampRelease = 0.1f;
	float filterAttack = 0.0f;
	float filterDecay = 0.2f;
	float filterSustain = 0.0f;
	float filterRelease = 0.1f;

	float lfoRateHz = 5.0f;
	LfoWave lfoWave = LfoWave::Sine;
	float lfoPitchCents = 0.0f;
	float lfoFilterSemitones = 0.0f;
	float lfoAmp = 0.0f;         ///< トレモロの深さ 0〜1
	float lfoPulseWidth = 0.0f;  ///< パルス幅を揺らす深さ
	float lfoDelaySec = 0.0f;    ///< LFO が全開になるまでの時間

	float gain = 0.5f;

	// --- 表現の追加分。既定の値は、どれも「掛けない」 ---
	float glideSec = 0.0f;                    ///< レガートで音程が次の音へ動く時間。0 は即座に切り替える
	Curve glideCurve = Curve::Linear;
	bool legatoRetrigger = false;             ///< レガートでエンベロープを鳴らし直す
	float pitchEnvCents = 0.0f;               ///< 発音の瞬間の音程のずれ。pitchEnvSec をかけて 0 に戻る
	float pitchEnvSec = 0.1f;
	Curve pitchEnvCurve = Curve::Exponential;

	float lfo2RateHz = 5.0f;
	LfoWave lfo2Wave = LfoWave::Sine;
	int lfo2SyncLength = 0;                   ///< 0 より大きいとテンポに合わせ、この音長 (4 = 四分音符) で 1 周する
	float lfo2DelaySec = 0.0f;                ///< 動き出すまでの時間 (この間は 0 のまま)
	float lfo2FadeSec = 0.0f;                 ///< 動き出してから全開になるまでの時間
	float lfo2SmoothSec = 0.0f;               ///< 出力をならす時定数。S&H や矩形波のクリックを避ける
	float lfo2PitchCents = 0.0f;
	float lfo2FilterSemitones = 0.0f;
	float lfo2Amp = 0.0f;                     ///< 音量を揺らす深さ 0〜1
	float lfo2Pan = 0.0f;                     ///< 定位を揺らす深さ -1〜1
	float lfo2Wt = 0.0f;                      ///< ウェーブテーブルの位置を動かす深さ -1〜1
	float lfoSmoothSec = 0.0f;                ///< 1 つ目の LFO の出力をならす時定数

	float velCutoffSemitones = 0.0f;          ///< ベロシティが 0 に近いほどカットオフを下げる半音数
	float velAmpCurve = 0.0f;                 ///< 発音の音量に (V / 15) の velAmpCurve 乗を掛ける。0 は掛けない
	float filterDriveDb = 0.0f;               ///< ladder と diode の入力の利得 (dB)。tanh の前に掛け、出力で戻す
	int accentThreshold = 0;                  ///< この V 以上の音をアクセントにする (1〜15)。0 はアクセントを使わない
	float accentDecay = 0.2f;                 ///< アクセントの音のフィルターエンベロープのディケイ (秒)
	float accentSemitones = 0.0f;             ///< アクセントの掃き上げがカットオフを上げる量 (半音)。ladder と diode だけ
	float accentAmp = 0.0f;                   ///< アクセントの音の音量の上乗せ (割合。0.5 で 1.5 倍)
	float accentTau = 0.03f;                  ///< 掃き上げのコンデンサの時定数 (秒)。長いほど続くアクセントで積み上がる
};

/// @brief 減算シンセの組み込みの音色の数 (0〜9)
inline constexpr int SYNTH_PRESET_COUNT = 10;
/// @brief ウェーブテーブルの組み込みの音色の数 (10〜15)
inline constexpr int SYNTH_WAVETABLE_PRESET_COUNT = 6;
inline constexpr int SYNTH_ALL_PRESET_COUNT = SYNTH_PRESET_COUNT + SYNTH_WAVETABLE_PRESET_COUNT;

/// @brief ウェーブテーブルの音色。index は 0〜SYNTH_WAVETABLE_PRESET_COUNT - 1
[[nodiscard]] inline SynthPatch wavetablePreset(int index)
{
	SynthPatch p;
	p.wave1 = SynthPatch::Wave::Wavetable;
	switch (index)
	{
	case 0: // wt-pad: 母音のテーブルをゆっくり LFO で動かす、動くパッド
		p.name = "wt-pad";
		p.table = 1;
		p.wtPos = 0.5f;
		p.wtLfo = 0.4f;
		p.unison = 3;
		p.unisonDetune = 14.0f;
		p.spread = 0.8f;
		p.cutoffHz = 6000.0f;
		p.keyTrack = 0.6f;
		p.ampAttack = 0.6f;
		p.ampDecay = 0.8f;
		p.ampSustain = 0.9f;
		p.ampRelease = 1.0f;
		p.lfoRateHz = 0.2f;
		p.gain = 0.32f;
		break;
	case 1: // wt-bass: 波の折り返しがエンベロープで閉じていくベース
		p.name = "wt-bass";
		p.table = 5;
		p.wtPos = 0.05f;
		p.wtEnv = 0.7f;
		p.sub = 0.5f;
		p.cutoffHz = 2500.0f;
		p.keyTrack = 0.2f;
		p.filterDecay = 0.25f;
		p.filterSustain = 0.15f;
		p.ampAttack = 0.002f;
		p.ampDecay = 0.3f;
		p.ampSustain = 0.85f;
		p.ampRelease = 0.08f;
		p.gain = 0.22f;
		break;
	case 2: // wt-lead: 強く弾くほど明るいリード (ベロシティが位置を動かす)
		p.name = "wt-lead";
		p.table = 0;
		p.wtPos = 0.45f;
		p.wtVel = 0.5f;
		p.wtLfo = 0.08f;
		p.unison = 2;
		p.unisonDetune = 10.0f;
		p.cutoffHz = 7000.0f;
		p.keyTrack = 0.8f;
		p.ampAttack = 0.006f;
		p.ampSustain = 0.85f;
		p.ampRelease = 0.15f;
		p.lfoRateHz = 5.5f;
		p.lfoPitchCents = 12.0f;
		p.lfoDelaySec = 0.3f;
		p.gain = 0.45f;
		break;
	case 3: // wt-pluck: 発音の直後だけ明るい短い音
		p.name = "wt-pluck";
		p.table = 4;
		p.wtPos = 0.1f;
		p.wtEnv = 0.7f;
		p.cutoffHz = 6000.0f;
		p.keyTrack = 0.6f;
		p.filterDecay = 0.3f;
		p.filterSustain = 0.0f;
		p.ampAttack = 0.001f;
		p.ampDecay = 0.5f;
		p.ampSustain = 0.0f;
		p.ampRelease = 0.1f;
		p.gain = 0.45f;
		break;
	case 4: // wt-organ: ドローバーの混ぜ方がゆっくり変わるオルガン
		p.name = "wt-organ";
		p.table = 3;
		p.wtPos = 0.3f;
		p.wtLfo = 0.2f;
		p.cutoffHz = 8000.0f;
		p.keyTrack = 0.7f;
		p.ampAttack = 0.01f;
		p.ampSustain = 1.0f;
		p.ampRelease = 0.08f;
		p.lfoRateHz = 0.7f;
		p.gain = 0.32f;
		break;
	case 5: // wt-sweep: パルス幅が動き続けるストリングス風の音
	default:
		p.name = "wt-sweep";
		p.table = 2;
		p.wtPos = 0.5f;
		p.wtLfo = 0.5f;
		p.unison = 5;
		p.unisonDetune = 18.0f;
		p.spread = 1.0f;
		p.cutoffHz = 3500.0f;
		p.keyTrack = 0.6f;
		p.ampAttack = 0.35f;
		p.ampDecay = 0.6f;
		p.ampSustain = 0.9f;
		p.ampRelease = 0.8f;
		p.lfoRateHz = 0.35f;
		p.gain = 0.22f;
		break;
	}
	return p;
}

/// @brief 組み込みの音色。index は MML の @n に当たる (0〜9 が減算シンセ、10〜15 がウェーブテーブル)
[[nodiscard]] inline SynthPatch synthPreset(int index)
{
	if (index >= SYNTH_PRESET_COUNT && index < SYNTH_ALL_PRESET_COUNT)
	{
		return wavetablePreset(index - SYNTH_PRESET_COUNT);
	}
	SynthPatch p;
	switch (index)
	{
	case 0: // saw-bass: サブ付きのノコギリのベース。フィルターが閉じながら鳴る
		p.name = "saw-bass";
		p.wave1 = SynthPatch::Wave::Saw;
		p.sub = 0.6f;
		p.cutoffHz = 260.0f;
		p.resonance = 0.3f;
		p.filterEnvSemitones = 36.0f;
		p.keyTrack = 0.3f;
		p.filterDecay = 0.22f;
		p.filterSustain = 0.1f;
		p.ampAttack = 0.002f;
		p.ampDecay = 0.4f;
		p.ampSustain = 0.8f;
		p.ampRelease = 0.08f;
		p.gain = 0.5f;
		break;
	case 1: // square-lead: 離調した 2 本の矩形波とビブラート
		p.name = "square-lead";
		p.wave1 = SynthPatch::Wave::Square;
		p.wave2 = SynthPatch::Wave::Square;
		p.mix2 = 0.8f;
		p.detuneCents = 9.0f;
		p.cutoffHz = 5200.0f;
		p.resonance = 0.15f;
		p.keyTrack = 0.8f;
		p.ampAttack = 0.006f;
		p.ampSustain = 0.85f;
		p.ampRelease = 0.12f;
		p.lfoRateHz = 5.5f;
		p.lfoPitchCents = 14.0f;
		p.lfoDelaySec = 0.25f;
		p.gain = 0.4f;
		break;
	case 2: // supersaw: ノコギリ 7 本を重ねて左右に広げる
		p.name = "supersaw";
		p.wave1 = SynthPatch::Wave::Saw;
		p.unison = 7;
		p.unisonDetune = 24.0f;
		p.spread = 0.9f;
		p.cutoffHz = 7000.0f;
		p.resonance = 0.08f;
		p.keyTrack = 0.7f;
		p.ampAttack = 0.01f;
		p.ampDecay = 0.5f;
		p.ampSustain = 0.75f;
		p.ampRelease = 0.3f;
		p.gain = 0.45f;
		break;
	case 3: // pad: ゆっくり立ち上がり、フィルターがゆっくり揺れる
		p.name = "pad";
		p.wave1 = SynthPatch::Wave::Saw;
		p.wave2 = SynthPatch::Wave::Saw;
		p.mix2 = 0.9f;
		p.detuneCents = 11.0f;
		p.unison = 3;
		p.unisonDetune = 12.0f;
		p.spread = 0.7f;
		p.cutoffHz = 1500.0f;
		p.resonance = 0.12f;
		p.keyTrack = 0.6f;
		p.ampAttack = 0.5f;
		p.ampDecay = 0.8f;
		p.ampSustain = 0.9f;
		p.ampRelease = 0.9f;
		p.lfoRateHz = 0.25f;
		p.lfoFilterSemitones = 8.0f;
		p.gain = 0.35f;
		break;
	case 4: // pluck: フィルターが一瞬で閉じる短い音
		p.name = "pluck";
		p.wave1 = SynthPatch::Wave::Saw;
		p.wave2 = SynthPatch::Wave::Square;
		p.mix2 = 0.4f;
		p.detuneCents = 6.0f;
		p.cutoffHz = 500.0f;
		p.resonance = 0.2f;
		p.filterEnvSemitones = 48.0f;
		p.keyTrack = 0.6f;
		p.filterDecay = 0.12f;
		p.filterSustain = 0.0f;
		p.ampAttack = 0.001f;
		p.ampDecay = 0.25f;
		p.ampSustain = 0.0f;
		p.ampRelease = 0.06f;
		p.gain = 0.5f;
		break;
	case 5: // sub-bass: 正弦波のサブベース
		p.name = "sub-bass";
		p.wave1 = SynthPatch::Wave::Sine;
		p.sub = 0.0f;
		p.cutoffHz = 900.0f;
		p.resonance = 0.0f;
		p.keyTrack = 0.0f;
		p.ampAttack = 0.004f;
		p.ampSustain = 1.0f;
		p.ampRelease = 0.07f;
		p.gain = 0.7f;
		break;
	case 6: // tri-lead: 三角波の柔らかいリード
		p.name = "tri-lead";
		p.wave1 = SynthPatch::Wave::Triangle;
		p.cutoffHz = 6000.0f;
		p.keyTrack = 0.8f;
		p.ampAttack = 0.012f;
		p.ampSustain = 0.9f;
		p.ampRelease = 0.15f;
		p.lfoRateHz = 5.0f;
		p.lfoPitchCents = 10.0f;
		p.lfoDelaySec = 0.3f;
		p.gain = 0.55f;
		break;
	case 7: // wobble: LFO がフィルターを大きく動かすベース
		p.name = "wobble";
		p.wave1 = SynthPatch::Wave::Saw;
		p.wave2 = SynthPatch::Wave::Square;
		p.mix2 = 0.5f;
		p.detuneCents = 7.0f;
		p.sub = 0.4f;
		p.cutoffHz = 420.0f;
		p.resonance = 0.55f;
		p.keyTrack = 0.2f;
		p.ampSustain = 1.0f;
		p.ampRelease = 0.06f;
		p.lfoRateHz = 3.0f;
		p.lfoFilterSemitones = 30.0f;
		p.gain = 0.45f;
		break;
	case 8: // riser: ノイズのバンドパスを動かして盛り上げる
		p.name = "riser";
		p.wave1 = SynthPatch::Wave::Noise;
		p.filterType = SynthPatch::FilterType::BandPass;
		p.cutoffHz = 400.0f;
		p.resonance = 0.5f;
		p.keyTrack = 0.0f;
		p.ampAttack = 0.05f;
		p.ampSustain = 1.0f;
		p.ampRelease = 0.4f;
		p.gain = 0.5f;
		break;
	case 9: // acid: 共鳴の強いノコギリ
	default:
		p.name = "acid";
		p.wave1 = SynthPatch::Wave::Saw;
		p.cutoffHz = 300.0f;
		p.resonance = 0.75f;
		p.filterEnvSemitones = 40.0f;
		p.keyTrack = 0.4f;
		p.filterDecay = 0.18f;
		p.filterSustain = 0.0f;
		p.ampAttack = 0.002f;
		p.ampDecay = 0.3f;
		p.ampSustain = 0.7f;
		p.ampRelease = 0.05f;
		p.gain = 0.45f;
		break;
	}
	return p;
}

/// @brief 名前から組み込みの音色番号を探す (無ければ -1)
[[nodiscard]] inline int synthPresetIndex(std::string_view name)
{
	for (int i = 0; i < SYNTH_ALL_PRESET_COUNT; ++i)
	{
		if (name == synthPreset(i).name)
		{
			return i;
		}
	}
	return -1;
}

} // namespace mitiru_mml
