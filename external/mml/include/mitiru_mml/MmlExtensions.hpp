#pragma once
/// @file MmlExtensions.hpp
/// @brief 現代的な音源のための MML 文法の拡張 (X パラメーターと ' 和音 ')
/// @details パーサー本体にはフック 2 つだけを置き、解釈はこのファイルに集める。
///          パラメーターの名前と id の表 (modern_param) は、シンセ、ドラムシンセ、サンプラーの
///          Driver が同じ表を使う。チップが知らない id は無視される。
///
/// 文法
///   Xcutoff=2000          値を設定する
///   Xcutoff=500>4000/8    500 から 4000 まで 8 分音符の長さで動かす (時間は進まない)
///   Xcutoff=>4000/8       直前の値 (無ければ既定値) から動かす
///   Xwave=saw             名前で選べる項目は名前でも書ける
///   'CEG'4                和音。音は上へ向かって並べ、1 つの音符として扱う

#include <mitiru_mml/MmlTypes.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

namespace mitiru_mml
{

/// @brief ChipDriver::setParam の id (複数のチップで共通。1000 番台)
namespace modern_param
{
inline constexpr int CUTOFF = 1000;   ///< フィルターのカットオフ (Hz)
inline constexpr int RESONANCE = 1001; ///< レゾナンス 0〜100
inline constexpr int FENV = 1002;     ///< フィルターエンベロープの量 (半音)
inline constexpr int FKEY = 1003;     ///< キートラッキング (%)
inline constexpr int FTYPE = 1004;    ///< 0 = LP、1 = HP、2 = BP、3 = ladder、4 = diode
inline constexpr int DETUNE = 1005;   ///< 2 つ目のオシレーターの離調 (セント)
inline constexpr int UDETUNE = 1006;  ///< ユニゾンの離調の幅 (セント)
inline constexpr int SPREAD = 1007;   ///< ユニゾンの左右の広がり (%)
inline constexpr int UNISON = 1008;   ///< ユニゾンの本数 1〜7
inline constexpr int PW = 1009;       ///< 矩形波のパルス幅 (%)
inline constexpr int WAVE = 1010;     ///< オシレーター 1 の波形
inline constexpr int WAVE2 = 1011;    ///< オシレーター 2 の波形
inline constexpr int MIX2 = 1012;     ///< オシレーター 2 の量 (%)
inline constexpr int SUB = 1013;      ///< サブオシレーター (1 オクターブ下の正弦波) の量 (%)
inline constexpr int NOISE = 1014;    ///< ノイズの量 (%)
inline constexpr int TUNE2 = 1015;    ///< オシレーター 2 の移調 (半音)
inline constexpr int ATK = 1016;      ///< アンプのアタック (ミリ秒)
inline constexpr int DEC = 1017;      ///< アンプのディケイ (ミリ秒)
inline constexpr int SUS = 1018;      ///< アンプのサステイン (%)
inline constexpr int REL = 1019;      ///< アンプのリリース (ミリ秒)
inline constexpr int FATK = 1020;     ///< フィルターエンベロープのアタック (ミリ秒)
inline constexpr int FDEC = 1021;     ///< フィルターエンベロープのディケイ (ミリ秒)
inline constexpr int FSUS = 1022;     ///< フィルターエンベロープのサステイン (%)
inline constexpr int FREL = 1023;     ///< フィルターエンベロープのリリース (ミリ秒)
inline constexpr int LFOR = 1024;     ///< LFO の速さ (0.1 Hz 単位)
inline constexpr int LFOWAVE = 1025;  ///< LFO の波形
inline constexpr int LFOP = 1026;     ///< LFO のピッチへの深さ (セント)
inline constexpr int LFOF = 1027;     ///< LFO のカットオフへの深さ (半音)
inline constexpr int LFOA = 1028;     ///< LFO の音量への深さ (%)
inline constexpr int LFOPW = 1029;    ///< LFO のパルス幅への深さ (%)
inline constexpr int LFODELAY = 1030; ///< LFO が効き始めるまでの時間 (ミリ秒)
inline constexpr int GAIN = 1031;     ///< 音色の音量 (%)
inline constexpr int VOL = 1032;      ///< チャンネルの音量 0〜127 (V より細かい)
inline constexpr int PAN = 1033;      ///< 定位 0〜127 (64 が中央)
inline constexpr int TUNE = 1034;     ///< 全体の音程 (セント)
inline constexpr int TONE = 1035;     ///< ドラムの音色 (明るさ、%)
inline constexpr int SNAP = 1036;     ///< ドラムのアタックの鋭さ (%)
inline constexpr int ARP = 1040;      ///< アルペジエーターの向き (0 = 切、1 = 上、2 = 下、3 = 上下、4 = 乱数)
inline constexpr int ARPRATE = 1041;  ///< アルペジエーターの 1 音の長さ (音長の値)
inline constexpr int ARPOCT = 1042;   ///< アルペジエーターが使うオクターブ数
inline constexpr int ARPGATE = 1043;  ///< アルペジエーターの 1 音の長さに対する鳴らす割合 (%)
inline constexpr int WTTABLE = 1050;  ///< ウェーブテーブルの表 (Wavetable.hpp の組み込みの番号)
inline constexpr int WTPOS = 1051;    ///< ウェーブテーブルの位置 (%)
inline constexpr int WTLFO = 1052;    ///< LFO が位置を動かす深さ (%)
inline constexpr int WTENV = 1053;    ///< フィルターエンベロープが位置を動かす深さ (%)
inline constexpr int WTVEL = 1054;    ///< ベロシティが位置を動かす深さ (%)
inline constexpr int MODS = 1060;     ///< sampler の SF2 モジュレーターと LFO (0 = 切、1 = 入)
inline constexpr int BEND = 1061;     ///< sampler のピッチベンド (-8192〜8191)
inline constexpr int BENDRANGE = 1062; ///< sampler のピッチベンド感度 (半音)
inline constexpr int VARY = 1070;    ///< 発音ごとの変化の大きさ (%)。synth は音程のずれとゆっくりした揺れ、drums は音色、sampler は音程と開始位置
inline constexpr int MODENV = 1074;   ///< sampler のモジュレーションエンベロープ (0 = 切、1 = 入)。mods=on のチャンネルだけ
inline constexpr int PEDAL = 1072;    ///< sampler のサステインペダル (0 = 離す、1 = 踏む)
inline constexpr int VELCUT = 1073;   ///< sampler のベロシティによるカットオフの下げ幅 (セント。2400 が SF2 の仕様の既定のモジュレーター)
inline constexpr int HPF = 1071;      ///< 高域通過フィルターのカットオフ (Hz)。0 は掛けない。synth と sampler。double= が複製の低域を切るのに使う
inline constexpr int RATE = 1080;     ///< トラックの時間の進む速さ (百万分の 1 単位。1000000 が等速)。チップには届かず、ModernSong がイベントの時刻に使う
inline constexpr int VELAMP = 1075;  ///< synth: ベロシティが音量を動かす曲線の指数 (%。100 で直線、0 は掛けない)
inline constexpr int LFOSMOOTH = 1076; ///< synth: LFO の出力をならす時定数 (ミリ秒。0 はならさない)
inline constexpr int GLIDE = 1098;    ///< synth: レガートのグライドの時間 (ミリ秒。0 はグライドしない)
inline constexpr int GLIDECURVE = 1081; ///< synth: グライドの曲線 (0 = lin、1 = exp)
inline constexpr int RETRIG = 1082;   ///< synth: レガートでエンベロープを鳴らし直すか (0 = off、1 = on)
inline constexpr int PENV = 1083;     ///< synth: 発音の瞬間の音程のずれ (セント。0 は掛けない)
inline constexpr int PENVTIME = 1084; ///< synth: ずれが 0 に戻るまでの時間 (ミリ秒)
inline constexpr int PENVCURVE = 1085; ///< synth: ずれが戻る曲線 (0 = lin、1 = exp)
inline constexpr int LFO2R = 1086;    ///< synth: 2 つ目の LFO の速さ (0.1 Hz 単位)
inline constexpr int LFO2WAVE = 1087; ///< synth: 2 つ目の LFO の波形
inline constexpr int LFO2SYNC = 1088; ///< synth: 2 つ目の LFO を 1 周する音長 (音長の値。0 は lfo2r の Hz)
inline constexpr int LFO2DELAY = 1089; ///< synth: 2 つ目の LFO が動き出すまでの時間 (ミリ秒)
inline constexpr int LFO2FADE = 1090; ///< synth: 2 つ目の LFO が全開になるまでの時間 (ミリ秒)
inline constexpr int LFO2SMOOTH = 1091; ///< synth: 2 つ目の LFO の出力をならす時定数 (ミリ秒)
inline constexpr int LFO2P = 1092;    ///< synth: 2 つ目の LFO がピッチを揺らす深さ (セント)
inline constexpr int LFO2F = 1093;    ///< synth: 2 つ目の LFO がカットオフを揺らす深さ (半音)
inline constexpr int LFO2A = 1094;    ///< synth: 2 つ目の LFO が音量を揺らす深さ (%)
inline constexpr int LFO2PAN = 1095;  ///< synth: 2 つ目の LFO が定位を揺らす深さ (%)
inline constexpr int LFO2WT = 1096;   ///< synth: 2 つ目の LFO がウェーブテーブルの位置を動かす深さ (%)
inline constexpr int VELCUTSEMI = 1099;  ///< synth: 弱いベロシティがカットオフを下げる半音数 (満タンのときは 0。負なら逆向き)
inline constexpr int TEMPO = 1097;    ///< 曲のテンポ (BPM)。LFO のテンポ同期のため、ModernSong が内部で送る。MML の X では書けない
inline constexpr int VEL = 1300;      ///< drums: ベロシティを音色にも効かせる (0 = 切、1 = 入)。スネアのスナッピーとキックのクリックの量が、弱いほど減る
inline constexpr int HPCUT = 1301;    ///< drums: ハイハットとシンバルのノイズと金属音に通す高域通過のカットオフ (Hz)。0 は標準の配合のまま
inline constexpr int LPCUT = 1302;    ///< drums: 1 発ぶんの音に掛ける低域通過のカットオフ (Hz)。0 は掛けない。ハイハットとシンバルの周波数の重心を下げるのに使う
inline constexpr int FDRIVE = 1400;   ///< synth: ladder と diode のフィルターへの入力の利得 (dB)
inline constexpr int ACCENT = 1401;   ///< synth: この V 以上の音をアクセントにする (0 は使わない)
inline constexpr int ACCDEC = 1402;   ///< synth: アクセントの音のフィルターエンベロープのディケイ (ミリ秒)
inline constexpr int ACCAMT = 1403;   ///< synth: アクセントの掃き上げがカットオフを上げる量 (半音)
inline constexpr int ACCAMP = 1404;   ///< synth: アクセントの音の音量の上乗せ (%)
inline constexpr int ACCTAU = 1405;   ///< synth: 掃き上げのコンデンサの時定数 (ミリ秒)
inline constexpr int CC_BASE = 1100;  ///< sampler の CC n は CC_BASE + n (n は 0〜127)

/// @brief 範囲の外の値のマーカー。「直前の値から動かす」を表す
inline constexpr int FROM_CURRENT = std::numeric_limits<int>::min();
} // namespace modern_param

/// @brief パラメーター 1 つの定義
struct ModernParamInfo
{
	const char* name;    ///< MML での名前 (小文字)
	int id;              ///< setParam の id
	int defaultValue;    ///< 既定値 (ランプの起点が分からないときに使う)
	int minValue;
	int maxValue;
	bool logScale;       ///< ランプを対数で補間する (カットオフなど)
	const char* choices; ///< 名前で値を書ける項目の、コンマ区切りの名前 (先頭が 0)。無ければ nullptr
};

/// @brief パラメーターの表
[[nodiscard]] inline const std::array<ModernParamInfo, 38>& modernParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 38> TABLE = {{
		{"cutoff", CUTOFF, 2000, 20, 20000, true, nullptr},
		{"res", RESONANCE, 10, 0, 100, false, nullptr},
		{"fenv", FENV, 0, -96, 96, false, nullptr},
		{"fkey", FKEY, 50, 0, 100, false, nullptr},
		{"ftype", FTYPE, 0, 0, 4, false, "lp,hp,bp,ladder,diode"},
		{"detune", DETUNE, 0, -100, 100, false, nullptr},
		{"udetune", UDETUNE, 20, 0, 100, false, nullptr},
		{"spread", SPREAD, 80, 0, 100, false, nullptr},
		{"unison", UNISON, 1, 1, 7, false, nullptr},
		{"pw", PW, 50, 1, 99, false, nullptr},
		{"wave", WAVE, 0, 0, 5, false, "saw,square,tri,sine,noise,wt"},
		{"wave2", WAVE2, 0, 0, 5, false, "saw,square,tri,sine,noise,wt"},
		{"mix2", MIX2, 0, 0, 100, false, nullptr},
		{"sub", SUB, 0, 0, 100, false, nullptr},
		{"noise", NOISE, 0, 0, 100, false, nullptr},
		{"tune2", TUNE2, 0, -24, 24, false, nullptr},
		{"atk", ATK, 5, 0, 10000, false, nullptr},
		{"dec", DEC, 200, 0, 10000, false, nullptr},
		{"sus", SUS, 70, 0, 100, false, nullptr},
		{"rel", REL, 100, 0, 10000, false, nullptr},
		{"fatk", FATK, 0, 0, 10000, false, nullptr},
		{"fdec", FDEC, 200, 0, 10000, false, nullptr},
		{"fsus", FSUS, 0, 0, 100, false, nullptr},
		{"frel", FREL, 100, 0, 10000, false, nullptr},
		{"lfor", LFOR, 50, 0, 300, false, nullptr},
		{"lfowave", LFOWAVE, 0, 0, 4, false, "sine,tri,saw,square,sh"},
		{"lfop", LFOP, 0, 0, 1200, false, nullptr},
		{"lfof", LFOF, 0, 0, 96, false, nullptr},
		{"lfoa", LFOA, 0, 0, 100, false, nullptr},
		{"lfopw", LFOPW, 0, 0, 49, false, nullptr},
		{"lfodelay", LFODELAY, 0, 0, 5000, false, nullptr},
		{"gain", GAIN, 100, 0, 200, false, nullptr},
		{"vol", VOL, 127, 0, 127, false, nullptr},
		{"pan", PAN, 64, 0, 127, false, nullptr},
		{"tune", TUNE, 0, -2400, 2400, false, nullptr},
		{"tone", TONE, 50, 0, 100, false, nullptr},
		{"snap", SNAP, 50, 0, 100, false, nullptr},
		{"arp", ARP, 0, 0, 4, false, "off,up,down,updown,random"},
	}};
	return TABLE;
}

/// @brief アルペジエーターの追加分 (表の要素数を増やさないよう別に持つ)
[[nodiscard]] inline const std::array<ModernParamInfo, 3>& modernArpParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 3> TABLE = {{
		{"arprate", ARPRATE, 16, 1, 64, false, nullptr},
		{"arpoct", ARPOCT, 1, 1, 4, false, nullptr},
		{"arpgate", ARPGATE, 70, 5, 100, false, nullptr},
	}};
	return TABLE;
}

/// @brief ウェーブテーブルのシンセの追加分
[[nodiscard]] inline const std::array<ModernParamInfo, 5>& modernWavetableParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 5> TABLE_OF_PARAMS = {{
		{"table", WTTABLE, 0, 0, 5, false, "basic,vowel,pwm,organ,digital,fold"},
		{"wtpos", WTPOS, 0, 0, 100, false, nullptr},
		{"wtlfo", WTLFO, 0, -100, 100, false, nullptr},
		{"wtenv", WTENV, 0, -100, 100, false, nullptr},
		{"wtvel", WTVEL, 0, -100, 100, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief sampler の SF2 モジュレーターの入力 (モジュレーションホイールは cc1)
[[nodiscard]] inline const std::array<ModernParamInfo, 3>& modernSamplerParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 3> TABLE_OF_PARAMS = {{
		{"mods", MODS, 0, 0, 1, false, "off,on"},
		{"bend", BEND, 0, -8192, 8191, false, nullptr},
		{"bendrange", BENDRANGE, 2, 0, 24, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief sampler のサステインペダルと、ベロシティによるカットオフ、モジュレーションエンベロープ
[[nodiscard]] inline const std::array<ModernParamInfo, 3>& modernSamplerPlayParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 3> TABLE_OF_PARAMS = {{
		{"modenv", MODENV, 0, 0, 1, false, "off,on"},
		{"pedal", PEDAL, 0, 0, 1, false, "off,on"},
		{"velcut", VELCUT, 0, 0, 4800, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief 人間らしい演奏のための追加分 (発音ごとの変化と、複製の低域を切る高域通過フィルター)
[[nodiscard]] inline const std::array<ModernParamInfo, 2>& modernHumanParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 2> TABLE_OF_PARAMS = {{
		{"vary", VARY, 0, 0, 100, false, nullptr},
		{"hpf", HPF, 0, 0, 8000, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief synth の表現 (グライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先)
[[nodiscard]] inline const std::array<ModernParamInfo, 26>& modernSynthExprParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 26> TABLE_OF_PARAMS = {{
		{"glide", GLIDE, 0, 0, 5000, false, nullptr},
		{"glidecurve", GLIDECURVE, 0, 0, 1, false, "lin,exp"},
		{"retrig", RETRIG, 0, 0, 1, false, "off,on"},
		{"penv", PENV, 0, -4800, 4800, false, nullptr},
		{"penvtime", PENVTIME, 100, 1, 10000, false, nullptr},
		{"penvcurve", PENVCURVE, 1, 0, 1, false, "lin,exp"},
		{"lfo2r", LFO2R, 50, 0, 2000, false, nullptr},
		{"lfo2wave", LFO2WAVE, 0, 0, 4, false, "sine,tri,saw,square,sh"},
		{"lfo2sync", LFO2SYNC, 0, 0, 96, false, nullptr},
		{"lfo2delay", LFO2DELAY, 0, 0, 5000, false, nullptr},
		{"lfo2fade", LFO2FADE, 0, 0, 5000, false, nullptr},
		{"lfo2smooth", LFO2SMOOTH, 0, 0, 2000, false, nullptr},
		{"lfo2p", LFO2P, 0, -1200, 1200, false, nullptr},
		{"lfo2f", LFO2F, 0, -96, 96, false, nullptr},
		{"lfo2a", LFO2A, 0, 0, 100, false, nullptr},
		{"lfo2pan", LFO2PAN, 0, -100, 100, false, nullptr},
		{"lfo2wt", LFO2WT, 0, -100, 100, false, nullptr},
		{"lfosmooth", LFOSMOOTH, 0, 0, 2000, false, nullptr},
		{"velcutsemi", VELCUTSEMI, 0, -96, 96, false, nullptr},
		{"velamp", VELAMP, 0, 0, 300, false, nullptr},
		{"fdrive", FDRIVE, 0, 0, 36, false, nullptr},
		{"accent", ACCENT, 0, 0, 15, false, nullptr},
		{"accdec", ACCDEC, 200, 1, 5000, false, nullptr},
		{"accamt", ACCAMT, 0, 0, 48, false, nullptr},
		{"accamp", ACCAMP, 0, 0, 200, false, nullptr},
		{"acctau", ACCTAU, 30, 1, 2000, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief drums の追加分 (ベロシティの効き方と、ハイハットとシンバルの周波数の帯域)
[[nodiscard]] inline const std::array<ModernParamInfo, 3>& modernDrumParamTable() noexcept
{
	using namespace modern_param;
	static const std::array<ModernParamInfo, 3> TABLE_OF_PARAMS = {{
		{"vel", VEL, 0, 0, 1, false, "off,on"},
		{"hpcut", HPCUT, 0, 0, 16000, false, nullptr},
		{"lpcut", LPCUT, 0, 0, 20000, false, nullptr},
	}};
	return TABLE_OF_PARAMS;
}

/// @brief CC 0〜127 を cc0〜cc127 の名前で書けるようにする表 (名前の文字列を自分で持つ)
struct ModernCcParams
{
	std::array<std::array<char, 6>, 128> names{};
	std::array<ModernParamInfo, 128> infos{};

	ModernCcParams()
	{
		for (int n = 0; n < 128; ++n)
		{
			const auto i = static_cast<std::size_t>(n);
			std::snprintf(names[i].data(), names[i].size(), "cc%d", n);
			const int initial = (n == 7) ? 100 : (n == 10) ? 64 : (n == 11) ? 127 : 0;
			infos[i] = {names[i].data(), modern_param::CC_BASE + n, initial, 0, 127, false, nullptr};
		}
	}
};

[[nodiscard]] inline const ModernCcParams& modernCcParams() noexcept
{
	static const ModernCcParams PARAMS;
	return PARAMS;
}

/// @brief 名前からパラメーターを探す (無ければ nullptr)
[[nodiscard]] inline const ModernParamInfo* findModernParam(std::string_view name) noexcept
{
	for (const auto& p : modernParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernArpParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernWavetableParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernSamplerParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernSamplerPlayParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernHumanParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernSynthExprParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernDrumParamTable())
	{
		if (name == p.name) return &p;
	}
	for (const auto& p : modernCcParams().infos)
	{
		if (name == p.name) return &p;
	}
	return nullptr;
}

/// @brief id からパラメーターを探す (無ければ nullptr)
[[nodiscard]] inline const ModernParamInfo* findModernParam(int id) noexcept
{
	for (const auto& p : modernParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernArpParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernWavetableParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernSamplerParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernSamplerPlayParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernHumanParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernSynthExprParamTable())
	{
		if (id == p.id) return &p;
	}
	for (const auto& p : modernDrumParamTable())
	{
		if (id == p.id) return &p;
	}
	if (id >= modern_param::CC_BASE && id < modern_param::CC_BASE + 128)
	{
		return &modernCcParams().infos[static_cast<std::size_t>(id - modern_param::CC_BASE)];
	}
	return nullptr;
}

/// @brief 拡張文法の読み取り (MmlParser から呼ばれる)
class MmlExtensionSyntax
{
public:
	/// @brief X コマンドを読む。pos は X の位置。必ず X のコマンド全体を読み進める
	/// @return コマンドが作れたら true。名前が不明、値が読めないときは false (警告して捨てる)
	/// @details 結果は type = Param、value = id、extra = 目標の値、extra2 = 起点の値 (FROM_CURRENT なら直前の値)、
	///          duration と dotted = ランプの音長 (duration が 0 なら即座に設定)
	/// @param problem 渡すと、読めなかったときに stderr へ警告を出さず、理由を入れる (SongLint が行と列つきの報告にするため)
	[[nodiscard]] static bool parseParam(std::string_view s, std::size_t& pos, MmlCommand& out, std::string* problem = nullptr)
	{
		++pos; // X
		const std::size_t nameStart = pos;
		while (pos < s.size() && (std::isalnum(static_cast<unsigned char>(s[pos])) != 0))
		{
			++pos;
		}
		std::string name(s.substr(nameStart, pos - nameStart));
		for (char& ch : name)
		{
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		}

		if (name == "rate")
		{
			return parseRate(s, pos, out, problem);
		}
		const ModernParamInfo* info = findModernParam(name);
		const bool hasEquals = (pos < s.size() && s[pos] == '=');
		if (hasEquals)
		{
			++pos;
		}
		int from = modern_param::FROM_CURRENT;
		int to = 0;
		int lenValue = 0;
		bool dotted = false;
		const bool ok = hasEquals && info != nullptr && readValue(s, pos, *info, from, to, lenValue, dotted);
		if (!ok)
		{
			// 値の残りを音符として読み直させないよう、値に使う文字を読み捨てる
			skipValueChars(s, pos);
			if (problem != nullptr)
			{
				*problem = explain(name, info, hasEquals);
			}
			else
			{
				warn(name);
			}
			return false;
		}
		out = MmlCommand{};
		out.type = CommandType::Param;
		out.value = info->id;
		out.extra = to;
		out.extra2 = from;
		out.duration = lenValue;
		out.dotted = dotted;
		return true;
	}

	/// @brief 和音 'CEG' の音を読む。pos は開きの ' の位置。閉じの ' の次まで読み進める
	/// @param[out] rootOffset 最初の音の半音位置 (C = 0。シャープとフラットを含む)
	/// @param[out] toneMask 最初の音より何半音上かを、ビットの位置で表した集合 (1〜30)
	/// @return 音が 1 つ以上あれば true
	[[nodiscard]] static bool parseChord(std::string_view s, std::size_t& pos, int& rootOffset, int& toneMask)
	{
		++pos; // 開きの '
		bool haveRoot = false;
		int rootAbs = 0;
		int prevAbs = 0;
		int octaveShift = 0;
		unsigned mask = 0;
		while (pos < s.size() && s[pos] != '\'')
		{
			const char c = s[pos];
			++pos;
			if (c == '>')
			{
				octaveShift += 12;
				continue;
			}
			if (c == '<')
			{
				octaveShift -= 12;
				continue;
			}
			const int base = noteOffset(c);
			if (base < 0)
			{
				continue;
			}
			int n = base;
			if (pos < s.size() && (s[pos] == '+' || s[pos] == '#'))
			{
				++n;
				++pos;
			}
			else if (pos < s.size() && s[pos] == '-')
			{
				--n;
				++pos;
			}
			if (!haveRoot)
			{
				haveRoot = true;
				rootAbs = n;
				rootOffset = n;
				octaveShift = 0;
				continue;
			}
			// オクターブ記号を含めた位置。直前の音以下になるときは、近い上の音へ上げる ('CEG' は上へ並ぶ)
			int abs = n + octaveShift - rootAbs;
			while (abs <= prevAbs)
			{
				abs += 12;
			}
			if (abs <= 30)
			{
				mask |= (1u << abs);
				prevAbs = abs;
			}
		}
		if (pos < s.size())
		{
			++pos; // 閉じの '
		}
		toneMask = static_cast<int>(mask);
		return haveRoot;
	}

	/// @brief 速さの下限と上限 (百万分の 1 単位。0.1 倍から 10 倍)
	static constexpr long long RATE_MIN_MICRO = 100000;
	static constexpr long long RATE_MAX_MICRO = 10000000;

private:
	/// @brief Xrate=1.0143 を読む。pos は = の位置。値は小数で、ランプ (a>b) と長さ (/n) は書けない
	/// @details 結果は type = Param、value = modern_param::RATE、extra = 百万分の 1 単位の速さ
	[[nodiscard]] static bool parseRate(std::string_view s, std::size_t& pos, MmlCommand& out, std::string* problem)
	{
		long long micro = 0;
		const bool ok = pos < s.size() && s[pos] == '=' && readDecimalMicro(s, ++pos, micro)
			&& !(pos < s.size() && (s[pos] == '>' || s[pos] == '/'))
			&& micro >= RATE_MIN_MICRO && micro <= RATE_MAX_MICRO;
		if (!ok)
		{
			skipValueChars(s, pos);
			if (problem != nullptr)
			{
				*problem = "Xrate の値を読めません (読み捨てられます)。0.1 から 10 の小数で書きます";
			}
			else
			{
				warn("rate");
			}
			return false;
		}
		out = MmlCommand{};
		out.type = CommandType::Param;
		out.value = modern_param::RATE;
		out.extra = static_cast<int>(micro);
		return true;
	}

	/// @brief 整数と小数 (小数点以下は 6 桁まで) を、百万分の 1 単位の整数で読む。符号は付けない
	[[nodiscard]] static bool readDecimalMicro(std::string_view s, std::size_t& pos, long long& micro)
	{
		std::size_t p = pos;
		if (p >= s.size() || std::isdigit(static_cast<unsigned char>(s[p])) == 0)
		{
			return false;
		}
		long long whole = 0;
		while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p])) != 0)
		{
			whole = std::min(whole * 10 + (s[p] - '0'), 1000000LL);
			++p;
		}
		long long fraction = 0;
		if (p + 1 < s.size() && s[p] == '.' && std::isdigit(static_cast<unsigned char>(s[p + 1])) != 0)
		{
			++p;
			long long unit = 100000;
			while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p])) != 0)
			{
				fraction += (s[p] - '0') * unit;
				unit /= 10;
				++p;
			}
		}
		micro = whole * 1000000 + fraction;
		pos = p;
		return true;
	}

	static void skipValueChars(std::string_view s, std::size_t& pos) noexcept
	{
		while (pos < s.size() && (std::isalnum(static_cast<unsigned char>(s[pos])) != 0
			|| s[pos] == '-' || s[pos] == '+' || s[pos] == '.' || s[pos] == '/' || s[pos] == '>'))
		{
			++pos;
		}
	}

	static int noteOffset(char c) noexcept
	{
		switch (c)
		{
		case 'C': case 'c': return 0;
		case 'D': case 'd': return 2;
		case 'E': case 'e': return 4;
		case 'F': case 'f': return 5;
		case 'G': case 'g': return 7;
		case 'A': case 'a': return 9;
		case 'B': case 'b': return 11;
		default: return -1;
		}
	}

	/// @brief X が読めなかった理由。名前の打ち間違いか、= が無いか、値が読めないか
	static std::string explain(const std::string& name, const ModernParamInfo* info, bool hasEquals)
	{
		if (info == nullptr)
		{
			return "X" + name + " という名前のパラメーターはありません (読み捨てられます)";
		}
		if (!hasEquals)
		{
			return std::string("X") + info->name + " に値がありません。X" + info->name + "=値 の形で書きます (読み捨てられます)";
		}
		std::string text = std::string("X") + info->name + " の値を読めません (読み捨てられます)。";
		if (info->choices != nullptr)
		{
			text += "数か、名前 " + std::string(info->choices) + " のどれかで書きます";
		}
		else
		{
			text += "整数で書きます。ランプは a>b/音長 の形です";
		}
		return text;
	}

	static void warn(const std::string& name)
	{
		if (std::getenv("MITIRU_MML_QUIET") == nullptr)
		{
			std::fprintf(stderr, "mitiru_mml: parameter command 'X%s' is not understood and was skipped\n", name.c_str());
		}
	}

	static bool readInt(std::string_view s, std::size_t& pos, int& value)
	{
		std::size_t p = pos;
		bool negative = false;
		if (p < s.size() && (s[p] == '-' || s[p] == '+'))
		{
			negative = (s[p] == '-');
			++p;
		}
		if (p >= s.size() || std::isdigit(static_cast<unsigned char>(s[p])) == 0)
		{
			return false;
		}
		long long v = 0;
		while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p])) != 0)
		{
			v = v * 10 + (s[p] - '0');
			if (v > 1000000000LL) v = 1000000000LL;
			++p;
		}
		value = static_cast<int>(negative ? -v : v);
		pos = p;
		return true;
	}

	static bool readChoice(std::string_view s, std::size_t& pos, const char* choices, int& value)
	{
		if (choices == nullptr)
		{
			return false;
		}
		std::size_t p = pos;
		while (p < s.size() && (std::isalnum(static_cast<unsigned char>(s[p])) != 0))
		{
			++p;
		}
		std::string word(s.substr(pos, p - pos));
		for (char& ch : word)
		{
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		}
		if (word.empty())
		{
			return false;
		}
		int index = 0;
		std::string_view rest(choices);
		while (!rest.empty())
		{
			const std::size_t comma = rest.find(',');
			const std::string_view item = rest.substr(0, comma);
			if (item == word)
			{
				value = index;
				pos = p;
				return true;
			}
			if (comma == std::string_view::npos) break;
			rest.remove_prefix(comma + 1);
			++index;
		}
		return false;
	}

	static bool readOperand(std::string_view s, std::size_t& pos, const ModernParamInfo& info, int& value)
	{
		return readInt(s, pos, value) || readChoice(s, pos, info.choices, value);
	}

	static bool readValue(std::string_view s, std::size_t& pos, const ModernParamInfo& info,
		int& from, int& to, int& lenValue, bool& dotted)
	{
		int first = 0;
		const bool hasFirst = readOperand(s, pos, info, first);
		bool isRamp = false;
		if (pos < s.size() && s[pos] == '>')
		{
			// '>' の次が値のときだけランプ。そうでなければオクターブ上げとして残す
			std::size_t p = pos + 1;
			int second = 0;
			if (readOperand(s, p, info, second))
			{
				pos = p;
				from = hasFirst ? first : modern_param::FROM_CURRENT;
				to = second;
				isRamp = true;
			}
		}
		if (!isRamp)
		{
			if (!hasFirst)
			{
				return false;
			}
			to = first;
			from = modern_param::FROM_CURRENT;
		}
		if (pos < s.size() && s[pos] == '/')
		{
			++pos;
			int len = 0;
			if (!readInt(s, pos, len) || len <= 0)
			{
				return false;
			}
			lenValue = len;
			if (pos < s.size() && s[pos] == '.')
			{
				dotted = true;
				++pos;
			}
		}
		else if (isRamp)
		{
			lenValue = 1; // 長さを書かないランプは全音符
		}
		return true;
	}
};

} // namespace mitiru_mml
