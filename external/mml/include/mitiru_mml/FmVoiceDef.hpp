#pragma once
/// @file FmVoiceDef.hpp
/// @brief `#fmvoice` で書く FM 音色の定義と、各チップのレジスタの型への変換
/// @details オペレーターは op1〜op4 を、FM のアルゴリズムの図と同じ番号 (op1 がフィードバックのかかる側、
///          アルゴリズム 0 では op4 が出力) で書く。OPL は op1 が変調器、op2 が搬送波。
///          定義の読み取りは SongDirectives.hpp、鳴らすのは各 Driver の setCustomVoices と setVoice (番号 FM_CUSTOM_VOICE_BASE + n)。

#include <mitiru_mml/OplPresets.hpp>
#include <mitiru_mml/OpmPresets.hpp>
#include <mitiru_mml/OpnaVoice.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief Voice イベントの音色番号のうち、#fmvoice で定義した音色 (n 番目は FM_CUSTOM_VOICE_BASE + n) の始まり
inline constexpr int FM_CUSTOM_VOICE_BASE = 1000;

/// @brief FM 音色の系列。同じ系列のチップは同じ定義を共有する
enum class FmFamily : std::uint8_t
{
	Opn,  ///< YM2608 (OPNA) の FM
	Opm,  ///< YM2151
	Opl,  ///< YM3526、YM3812、YMF262
};

/// @brief 音色ごとの、レジスタの型に入らない設定
struct FmVoiceExtras
{
	int pan = -1;          ///< 0 左、1 中央、2 右。-1 は音色で決めない
	int velCarrier = 4;    ///< 音量 V が 1 段下がるごとに、キャリアの TL を足す段数 (TL 1 段は約 0.75 dB。既定の 4 は従来の音色と同じ)
	int velModulator = 0;  ///< 同じく、モジュレーターの TL を足す段数 (0 なら音量で動かさない)
	int lfoRate = -1;      ///< OPM は LFRQ (0〜255)、OPNA は LFO の速さ (0〜7)。-1 は LFO を触らない
	int lfoPmd = 0;        ///< OPM の PMD (0〜127)
	int lfoAmd = 0;        ///< OPM の AMD (0〜127)
	int lfoWave = 0;       ///< OPM の LFO の波形 (0 のこぎり、1 矩形、2 三角、3 ノイズ)
	bool deepAm = false;   ///< OPL のトレモロの深さを深くする
	bool deepVib = false;  ///< OPL のビブラートの深さを深くする
};

struct OpmCustomVoice
{
	OpmVoice voice;
	FmVoiceExtras extras;
};

struct OpnaCustomVoice
{
	OpnaFmVoice voice;   ///< ops はレジスタのスロット順 (op1、op3、op2、op4)
	FmVoiceExtras extras;
	int pmSensitivity = 0;
	int amSensitivity = 0;
};

struct OplCustomVoice
{
	OplVoice voice;
	FmVoiceExtras extras;
	int minVariant = 0;  ///< 0 OPL、1 OPL2、2 OPL3。この音色を鳴らせる最も古いチップ
};

/// @brief 曲が定義した FM 音色の全部 (Driver が参照する)
struct FmVoiceLibrary
{
	std::vector<OpnaCustomVoice> opn;
	std::vector<OpmCustomVoice> opm;
	std::vector<OplCustomVoice> opl;

	[[nodiscard]] bool empty() const noexcept
	{
		return opn.empty() && opm.empty() && opl.empty();
	}
};

/// @brief 書かれたオペレーター 1 つ
struct FmOpDef
{
	int ar = 31;
	int d1r = 0;
	int d2r = 0;
	int rr = 7;
	int d1l = 0;
	int tl = 0;
	int ks = 0;
	int mul = 1;
	int dt1 = 0;
	int dt2 = 0;
	bool am = false;
	int wave = 0;      ///< OPL
	bool vib = false;  ///< OPL
	bool egt = true;   ///< OPL
	bool ksr = false;  ///< OPL
	int ksl = 0;       ///< OPL
};

/// @brief 書かれた FM 音色 1 つ
struct FmVoiceDef
{
	std::string name;
	FmFamily family = FmFamily::Opn;
	int oplVariant = 1;       ///< Opl のとき 0 OPL、1 OPL2、2 OPL3
	int algo = 4;
	int fb = 0;
	int pms = 0;
	int ams = 0;
	FmVoiceExtras extras;
	std::array<FmOpDef, 4> ops{};
	int opCount = 4;
	int line = 0;
	int column = 0;

	/// @brief OPM のレジスタの型へ
	[[nodiscard]] OpmCustomVoice toOpm() const
	{
		OpmCustomVoice out;
		out.voice.algorithm = static_cast<std::uint8_t>(algo);
		out.voice.feedback = static_cast<std::uint8_t>(fb);
		out.voice.pmSensitivity = static_cast<std::uint8_t>(pms);
		out.voice.amSensitivity = static_cast<std::uint8_t>(ams);
		for (std::size_t i = 0; i < 4; ++i)
		{
			const FmOpDef& d = ops[i];
			OpmOpParams& p = out.voice.ops[i];
			p.detune1 = static_cast<std::uint8_t>(d.dt1);
			p.multiple = static_cast<std::uint8_t>(d.mul);
			p.totalLevel = static_cast<std::uint8_t>(d.tl);
			p.keyScale = static_cast<std::uint8_t>(d.ks);
			p.attackRate = static_cast<std::uint8_t>(d.ar);
			p.amEnable = d.am;
			p.decay1Rate = static_cast<std::uint8_t>(d.d1r);
			p.detune2 = static_cast<std::uint8_t>(d.dt2);
			p.decay2Rate = static_cast<std::uint8_t>(d.d2r);
			p.sustainLevel = static_cast<std::uint8_t>(d.d1l);
			p.releaseRate = static_cast<std::uint8_t>(d.rr);
		}
		out.extras = extras;
		return out;
	}

	/// @brief OPNA のレジスタの型へ (オペレーターは op1、op3、op2、op4 のレジスタ順に並べ替える)
	[[nodiscard]] OpnaCustomVoice toOpna() const
	{
		static constexpr std::array<std::size_t, 4> SLOT_OF_OP = {0, 2, 1, 3};
		OpnaCustomVoice out;
		out.voice.algorithm = static_cast<std::uint8_t>(algo);
		out.voice.feedback = static_cast<std::uint8_t>(fb);
		for (std::size_t i = 0; i < 4; ++i)
		{
			const FmOpDef& d = ops[i];
			OpnaOpParams& p = out.voice.ops[SLOT_OF_OP[i]];
			p.detune = static_cast<std::uint8_t>(d.dt1);
			p.multiple = static_cast<std::uint8_t>(d.mul);
			p.totalLevel = static_cast<std::uint8_t>(d.tl);
			p.keyScale = static_cast<std::uint8_t>(d.ks);
			p.attackRate = static_cast<std::uint8_t>(d.ar);
			p.decayRate = static_cast<std::uint8_t>(d.d1r | (d.am ? 0x80 : 0));
			p.sustainRate = static_cast<std::uint8_t>(d.d2r);
			p.sustainLevel = static_cast<std::uint8_t>(d.d1l);
			p.releaseRate = static_cast<std::uint8_t>(d.rr);
		}
		out.extras = extras;
		out.pmSensitivity = pms;
		out.amSensitivity = ams;
		return out;
	}

	/// @brief OPL のレジスタの型へ (op1 が変調器、op2 が搬送波)
	[[nodiscard]] OplCustomVoice toOpl() const
	{
		OplCustomVoice out;
		out.voice.additive = (algo == 1);
		out.voice.feedback = static_cast<std::uint8_t>(fb);
		const auto convert = [](const FmOpDef& d)
		{
			OplOpParams p;
			p.tremolo = d.am;
			p.vibrato = d.vib;
			p.sustain = d.egt;
			p.keyScaleRate = d.ksr;
			p.multiple = static_cast<std::uint8_t>(d.mul);
			p.keyScaleLevel = static_cast<std::uint8_t>(d.ksl);
			p.totalLevel = static_cast<std::uint8_t>(d.tl);
			p.attackRate = static_cast<std::uint8_t>(d.ar);
			p.decayRate = static_cast<std::uint8_t>(d.d1r);
			p.sustainLevel = static_cast<std::uint8_t>(d.d1l);
			p.releaseRate = static_cast<std::uint8_t>(d.rr);
			p.waveform = static_cast<std::uint8_t>(d.wave);
			return p;
		};
		out.voice.modulator = convert(ops[0]);
		out.voice.carrier = convert(ops[1]);
		out.extras = extras;
		out.minVariant = oplVariant;
		return out;
	}
};

/// @brief 曲の中の #fmvoice の定義の表
class FmVoiceTable
{
public:
	/// @brief 同じ名前と系列の音色があれば添字、無ければ -1
	[[nodiscard]] int find(const std::string& name, FmFamily family) const
	{
		for (std::size_t i = 0; i < m_defs.size(); ++i)
		{
			if (m_defs[i].name == name && m_defs[i].family == family)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	/// @brief どの系列にも、その名前の音色があるか
	[[nodiscard]] bool hasName(const std::string& name) const
	{
		for (const FmVoiceDef& d : m_defs)
		{
			if (d.name == name)
			{
				return true;
			}
		}
		return false;
	}

	void add(FmVoiceDef def)
	{
		m_defs.push_back(std::move(def));
	}

	[[nodiscard]] const std::vector<FmVoiceDef>& defs() const noexcept
	{
		return m_defs;
	}

	[[nodiscard]] bool empty() const noexcept
	{
		return m_defs.empty();
	}

	/// @brief 名前の音色の、系列の中の番号 (@@n の n)。無ければ -1
	/// @param variant Opl のとき、トラックのチップ (0 OPL、1 OPL2、2 OPL3)。それより新しいチップ用の音色は鳴らせない
	[[nodiscard]] int slotOf(const std::string& name, FmFamily family, int variant) const
	{
		int slot = 0;
		for (const FmVoiceDef& d : m_defs)
		{
			if (d.family != family)
			{
				continue;
			}
			if (d.name == name && (family != FmFamily::Opl || d.oplVariant <= variant))
			{
				return slot;
			}
			++slot;
		}
		return -1;
	}

	/// @brief Driver に渡す形にする (番号は系列ごとに、定義した順の 0 から)
	[[nodiscard]] std::shared_ptr<const FmVoiceLibrary> library() const
	{
		auto lib = std::make_shared<FmVoiceLibrary>();
		for (const FmVoiceDef& d : m_defs)
		{
			switch (d.family)
			{
			case FmFamily::Opn: lib->opn.push_back(d.toOpna()); break;
			case FmFamily::Opm: lib->opm.push_back(d.toOpm()); break;
			case FmFamily::Opl: lib->opl.push_back(d.toOpl()); break;
			}
		}
		return lib;
	}

private:
	std::vector<FmVoiceDef> m_defs;
};

} // namespace mitiru_mml
