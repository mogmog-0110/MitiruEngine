#pragma once
/// @file GroupLofi.hpp
/// @brief #group の質を落とす処理とテープの揺れの指定 (sat= os= wow= flutter= wander= bits= srate= revsend= など) と、その読み取り
/// @details ModernSongScript は args を 1 語ずつ、SongLint は列つきで 1 語ずつ、同じ applyGroupLofiWord に渡す。
///          どちらも同じ文言になり、値の範囲の食い違いが起きない。何も書かなければ全項目が既定のままで、GroupFx は新しい段を作らない。

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief サチュレーションの型。Tanh は従来の drive= の曲線
enum class SaturationType
{
	Tanh,
	Tape,
	Tube,
	Hard,
	Fold,
};

/// @brief 指定できる範囲。範囲の外は、指定どおりに鳴らないので読み取りでエラーにする
namespace group_lofi_limit
{
inline constexpr float MAX_WOW_CENTS = 100.0f;
inline constexpr float MAX_FLUTTER_CENTS = 50.0f;
inline constexpr float MAX_WANDER_CENTS = 50.0f;
inline constexpr float MIN_WOW_HZ = 0.1f;
inline constexpr float MAX_WOW_HZ = 3.0f;
inline constexpr float MIN_FLUTTER_HZ = 3.0f;
inline constexpr float MAX_FLUTTER_HZ = 20.0f;
inline constexpr float MIN_WANDER_HZ = 0.2f;
inline constexpr float MAX_WANDER_HZ = 10.0f;
inline constexpr float MIN_BITS = 1.0f;
inline constexpr float MAX_BITS = 16.0f;
inline constexpr float MIN_SRATE_HZ = 100.0f;
inline constexpr float MAX_SRATE_HZ = 96000.0f;
inline constexpr float MIN_REV_SECONDS = 0.2f;
inline constexpr float MAX_REV_SECONDS = 2.0f;
inline constexpr float MAX_REV_PERCENT = 100.0f;
/// @brief sat= だけで drive= が無いときの drive (dB)
inline constexpr float DEFAULT_SAT_DRIVE_DB = 6.0f;
} // namespace group_lofi_limit

/// @brief #group の質を落とす処理と逆再生リバーブの指定
struct GroupLofi
{
	SaturationType sat = SaturationType::Tanh;
	/// @brief 0 は既定 (Tanh なら従来の 4 倍の Saturator)。1、2、4 を書いたときだけ ShapedSaturator を通す
	int oversample = 0;

	float wowCents = 0.0f;
	float wowHz = 0.8f;
	float flutterCents = 0.0f;
	float flutterHz = 9.0f;
	float wanderCents = 0.0f;
	float wanderHz = 2.0f;

	std::optional<float> bits;      ///< 量子化のビット数。1〜16 の小数も可
	std::optional<float> srate;     ///< ゼロ次ホールドの Hz
	bool crushDither = false;

	float revSend = 0.0f;           ///< 0〜1。0 なら逆再生リバーブを通さない
	float revTime = 1.0f;           ///< 秒。尾が音の頭に向かって膨らむ長さで、先読みの長さでもある
	float revDamp = 0.4f;           ///< 0〜1。高域の減衰

	[[nodiscard]] bool hasTape() const noexcept
	{
		return wowCents > 0.0f || flutterCents > 0.0f || wanderCents > 0.0f;
	}

	[[nodiscard]] bool hasCrush() const noexcept
	{
		return bits.has_value() || srate.has_value();
	}

	[[nodiscard]] bool hasReverse() const noexcept
	{
		return revSend > 0.0f;
	}

	/// @brief 従来の Saturator ではなく、型かオーバーサンプリングを選んだ ShapedSaturator を通すか
	[[nodiscard]] bool usesShapedSaturator() const noexcept
	{
		return sat != SaturationType::Tanh || (oversample != 0 && oversample != 4);
	}

	/// @brief sat= か os= を書いたか (drive= が無くても、サチュレーションの段を作る合図)
	[[nodiscard]] bool wantsSaturation() const noexcept
	{
		return sat != SaturationType::Tanh || oversample != 0;
	}

	/// @brief GroupFx に新しく足す段 (ハイパスと幅のあいだ) があるか
	[[nodiscard]] bool hasInlineFx() const noexcept
	{
		return hasTape() || hasCrush() || usesShapedSaturator();
	}
};

namespace group_lofi_detail
{

[[nodiscard]] inline bool readNumber(const std::string& s, float& out)
{
	char* end = nullptr;
	const float v = std::strtof(s.c_str(), &end);
	if (s.empty() || end == s.c_str() || *end != '\0' || !std::isfinite(v))
	{
		return false;
	}
	out = v;
	return true;
}

[[nodiscard]] inline std::string lowerOf(std::string s)
{
	for (char& c : s)
	{
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

/// @brief key の値を [low, high] の数として読む。読めないか範囲の外なら message を作る
[[nodiscard]] inline bool readRanged(const std::string& key, const std::string& value, float low, float high,
	const char* unit, float& out, std::string& message)
{
	float v = 0.0f;
	if (!readNumber(value, v))
	{
		message = "'" + key + "' は数で書きます ('" + value + "' は読めません)";
		return false;
	}
	if (!(v >= low && v <= high))
	{
		auto text = [](float x)
		{
			std::string t = std::to_string(x);
			t.erase(t.find_last_not_of('0') + 1);
			if (!t.empty() && t.back() == '.') t.pop_back();
			return t;
		};
		message = "'" + key + "' は " + text(low) + " 以上 " + text(high) + " 以下" + unit + "で書きます";
		return false;
	}
	out = v;
	return true;
}

} // namespace group_lofi_detail

/// @brief #group で使う、この処理の項目名か
[[nodiscard]] inline bool isGroupLofiKey(const std::string& lowerKey)
{
	for (const char* k : {"sat", "os", "wow", "wowrate", "flutter", "flutterrate", "wander", "wanderrate", "bits", "srate",
			 "crushdither", "revsend", "revtime", "revdamp"})
	{
		if (lowerKey == k)
		{
			return true;
		}
	}
	return false;
}

/// @brief #group の項目を 1 つ読む
/// @param lowerKey 小文字にした項目名 (isGroupLofiKey が真のもの)
/// @param message 読めなかったときの説明が入る。読めたときは空のまま
/// @details 読めなかった項目は out を変えない。何行かに分けて書いた #group で、あとの行が書いた項目だけを変える決まりのため、書かなかった項目は触らない。
inline void applyGroupLofiWord(const std::string& lowerKey, const std::string& value, GroupLofi& out, std::string& message)
{
	using namespace group_lofi_detail;
	using namespace group_lofi_limit;
	const std::string v = lowerOf(value);
	float number = 0.0f;
	if (lowerKey == "sat")
	{
		if (v == "tanh") out.sat = SaturationType::Tanh;
		else if (v == "tape") out.sat = SaturationType::Tape;
		else if (v == "tube") out.sat = SaturationType::Tube;
		else if (v == "hard") out.sat = SaturationType::Hard;
		else if (v == "fold") out.sat = SaturationType::Fold;
		else message = "'sat' は tanh、tape、tube、hard、fold のどれかで書きます ('" + value + "' は読めません)";
	}
	else if (lowerKey == "os")
	{
		if (v == "1") out.oversample = 1;
		else if (v == "2") out.oversample = 2;
		else if (v == "4") out.oversample = 4;
		else message = "'os' は 1、2、4 のどれかで書きます ('" + value + "' は読めません)";
	}
	else if (lowerKey == "wow")
	{
		if (readRanged(lowerKey, value, 0.0f, MAX_WOW_CENTS, " (cent) ", number, message)) out.wowCents = number;
	}
	else if (lowerKey == "wowrate")
	{
		if (readRanged(lowerKey, value, MIN_WOW_HZ, MAX_WOW_HZ, " (Hz) ", number, message)) out.wowHz = number;
	}
	else if (lowerKey == "flutter")
	{
		if (readRanged(lowerKey, value, 0.0f, MAX_FLUTTER_CENTS, " (cent) ", number, message)) out.flutterCents = number;
	}
	else if (lowerKey == "flutterrate")
	{
		if (readRanged(lowerKey, value, MIN_FLUTTER_HZ, MAX_FLUTTER_HZ, " (Hz) ", number, message)) out.flutterHz = number;
	}
	else if (lowerKey == "wander")
	{
		if (readRanged(lowerKey, value, 0.0f, MAX_WANDER_CENTS, " (cent) ", number, message)) out.wanderCents = number;
	}
	else if (lowerKey == "wanderrate")
	{
		if (readRanged(lowerKey, value, MIN_WANDER_HZ, MAX_WANDER_HZ, " (Hz) ", number, message)) out.wanderHz = number;
	}
	else if (lowerKey == "bits")
	{
		if (v == "off") out.bits.reset();
		else if (readRanged(lowerKey, value, MIN_BITS, MAX_BITS, " (off で切る) ", number, message)) out.bits = number;
	}
	else if (lowerKey == "srate")
	{
		if (v == "off") out.srate.reset();
		else if (readRanged(lowerKey, value, MIN_SRATE_HZ, MAX_SRATE_HZ, " (Hz。off で切る) ", number, message)) out.srate = number;
	}
	else if (lowerKey == "crushdither")
	{
		if (v == "on") out.crushDither = true;
		else if (v == "off") out.crushDither = false;
		else message = "'crushdither' は on か off で書きます ('" + value + "' は読めません)";
	}
	else if (lowerKey == "revsend")
	{
		if (readRanged(lowerKey, value, 0.0f, MAX_REV_PERCENT, " (%) ", number, message)) out.revSend = number / 100.0f;
	}
	else if (lowerKey == "revtime")
	{
		if (readRanged(lowerKey, value, MIN_REV_SECONDS, MAX_REV_SECONDS, " (秒) ", number, message)) out.revTime = number;
	}
	else if (lowerKey == "revdamp")
	{
		if (readRanged(lowerKey, value, 0.0f, 1.0f, " ", number, message)) out.revDamp = number;
	}
}

/// @brief 1 行の項目を読み終えたあとの、項目どうしの食い違い
/// @param hasDrive その #group に drive= があるか (今の行より前の行で書いたものも数える)
[[nodiscard]] inline std::vector<std::string> checkGroupLofi(const GroupLofi& lofi, bool hasDrive)
{
	std::vector<std::string> messages;
	if (lofi.oversample != 0 && !hasDrive && lofi.sat == SaturationType::Tanh)
	{
		messages.push_back("'os' は drive= か sat= と一緒に書きます (サチュレーションが無いと効きません)");
	}
	return messages;
}

} // namespace mitiru_mml
