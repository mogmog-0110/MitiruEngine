#pragma once
/// @file Tuning.hpp
/// @brief 12 平均律でない音律 (微分音) の定義と、鍵の番号から音高への対応
/// @details Scala の .scl (音階) と .kbm (鍵盤の対応) と同じ意味で持つ。音階はオクターブ (周期) の中の度数の cent の表で、
///          鍵盤の対応が、鍵の番号 (MIDI のノート番号) を度数に結ぶ。対応を書かなければ、中央の鍵 (既定は 60) が度数 0 で、
///          鍵が 1 つ上がるごとに度数が 1 つ上がる。オクターブ内の度数は 12 でなくてよい。
///          結果は「A4 = 440 Hz から何 cent か」の実数。イベントを作る側が、最も近い 12 平均律の鍵と、そこからの差 (1/100 cent) に分ける。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mitiru_mml
{

/// @brief 音律の定義
class Tuning
{
public:
	/// @brief 読み取りの結果 (errors が空でなければ tuning は使えない)
	struct Parsed
	{
		std::shared_ptr<const Tuning> tuning;
		std::string error;
	};

	std::vector<double> degreeCents{0.0}; ///< 度数 0 〜 N-1 の cent (先頭は 0)
	double periodCents = 1200.0;          ///< 周期 (オクターブ) の cent
	int firstKey = 0;                     ///< 鳴らせる最初の鍵
	int lastKey = 127;                    ///< 鳴らせる最後の鍵
	int middleKey = 60;                   ///< 度数 0 にあたる鍵 (対応の先頭)
	int referenceKey = 69;                ///< 周波数を決める鍵
	double referenceHz = 440.0;           ///< referenceKey の周波数
	int formalOctave = 0;                 ///< 対応が 1 周するごとに進む度数。0 なら音階の度数の数
	std::vector<int> keyMap;              ///< 空なら鍵 1 つにつき度数 1 つ。要素は度数で、-1 は鳴らさない鍵

	[[nodiscard]] int degreeCount() const noexcept
	{
		return static_cast<int>(degreeCents.size());
	}

	/// @brief 鍵 key の音高を、A4 = 440 Hz を 0 とした cent で返す。対応の外の鍵 (鳴らさない鍵) は false
	[[nodiscard]] bool pitchCents(int key, double& cents) const noexcept
	{
		double keyCents = 0.0;
		double refCents = 0.0;
		if (!centsOfKey(key, keyCents) || !centsOfKey(referenceKey, refCents))
		{
			return false;
		}
		cents = keyCents - refCents + 1200.0 * std::log2(referenceHz / 440.0);
		return true;
	}

	/// @brief N 平均分割 (period cent を n 等分)
	[[nodiscard]] static Tuning equalDivision(int n, double period = 1200.0)
	{
		Tuning t;
		t.periodCents = period;
		t.degreeCents.assign(static_cast<std::size_t>(std::max(n, 1)), 0.0);
		for (int i = 0; i < n; ++i)
		{
			t.degreeCents[static_cast<std::size_t>(i)] = period * static_cast<double>(i) / static_cast<double>(n);
		}
		return t;
	}

	/// @brief 1 つの値を cent にする。小数点を含めば cent、含まなければ比 (整数か a/b)。cent かどうかを問わない読み方は inlineValue
	[[nodiscard]] static std::optional<double> sclValue(std::string_view token)
	{
		const std::string text(token);
		if (text.empty())
		{
			return std::nullopt;
		}
		if (text.find('.') != std::string::npos)
		{
			return parseNumber(text);
		}
		return ratioCents(text);
	}

	/// @brief 曲の中の数の並び (#tuning 0 204 386 ...) の 1 つの値。スラッシュを含めば比、それ以外は cent
	[[nodiscard]] static std::optional<double> inlineValue(std::string_view token)
	{
		const std::string text(token);
		if (text.find('/') != std::string::npos)
		{
			return ratioCents(text);
		}
		return parseNumber(text);
	}

	/// @brief .scl の本文から音階を作る (最初の行が説明、次が音の数、以降が度数)
	[[nodiscard]] static Parsed fromScl(std::string_view text)
	{
		Parsed out;
		std::vector<std::string> lines;
		bool first = true;
		for (const std::string& raw : splitLines(text))
		{
			if (!raw.empty() && raw[0] == '!')
			{
				continue;
			}
			// 説明の行は空でもよいので、最初の注釈でない行は中身を問わず読み飛ばす
			if (first)
			{
				first = false;
				continue;
			}
			lines.push_back(raw);
		}
		if (lines.empty())
		{
			out.error = ".scl に音の数の行がありません";
			return out;
		}
		const std::optional<double> countValue = parseNumber(firstToken(lines[0]));
		if (!countValue || *countValue < 0.0 || *countValue != std::floor(*countValue) || *countValue > 1024.0)
		{
			out.error = ".scl の音の数 '" + trimmed(lines[0]) + "' は 0 以上 1024 以下の整数で書きます";
			return out;
		}
		const auto count = static_cast<std::size_t>(*countValue);
		std::vector<double> entries;
		for (std::size_t i = 1; i < lines.size() && entries.size() < count; ++i)
		{
			const std::string token = firstToken(lines[i]);
			if (token.empty())
			{
				continue;
			}
			const std::optional<double> value = sclValue(token);
			if (!value)
			{
				out.error = ".scl の度数 '" + token + "' を読めません (小数点があれば cent、なければ整数か 3/2 の形の比)";
				return out;
			}
			entries.push_back(*value);
		}
		if (entries.size() != count)
		{
			out.error = ".scl は音が " + std::to_string(count) + " 個と書いてあるのに、度数が " + std::to_string(entries.size()) + " 個です";
			return out;
		}
		return fromScaleEntries(entries, /*lastIsPeriod=*/true);
	}

	/// @brief 度数の並びから音階を作る。lastIsPeriod が true なら、最後の値が周期 (Scala の書き方。度数 0 は書かない)
	[[nodiscard]] static Parsed fromScaleEntries(const std::vector<double>& entries, bool lastIsPeriod, double period = 1200.0)
	{
		Parsed out;
		Tuning t;
		t.degreeCents.assign(1, 0.0);
		std::vector<double> degrees = entries;
		if (lastIsPeriod)
		{
			if (degrees.empty())
			{
				out.error = "周期の値がありません";
				return out;
			}
			period = degrees.back();
			degrees.pop_back();
		}
		if (!(period > 0.0))
		{
			out.error = "周期 " + std::to_string(period) + " cent は 0 より大きく書きます";
			return out;
		}
		double previous = 0.0;
		for (const double c : degrees)
		{
			if (!(c > previous) || !(c < period))
			{
				out.error = "度数 " + std::to_string(c) + " cent は、前の度数 (" + std::to_string(previous) + ") より大きく周期 ("
					+ std::to_string(period) + ") より小さく書きます";
				return out;
			}
			t.degreeCents.push_back(c);
			previous = c;
		}
		t.periodCents = period;
		out.tuning = std::make_shared<const Tuning>(std::move(t));
		return out;
	}

	/// @brief .kbm の本文を読んで、鍵盤の対応を tuning に入れる
	[[nodiscard]] static std::string applyKbm(Tuning& tuning, std::string_view text)
	{
		std::vector<std::string> lines;
		for (const std::string& raw : splitLines(text))
		{
			if (!raw.empty() && raw[0] == '!')
			{
				continue;
			}
			lines.push_back(firstToken(raw));
		}
		if (lines.size() < 7)
		{
			return ".kbm には、対応の大きさ、最初の鍵、最後の鍵、中央の鍵、基準の鍵、基準の周波数、オクターブの度数の 7 行が要ります";
		}
		const char* const names[7] = {"対応の大きさ", "最初の鍵", "最後の鍵", "中央の鍵", "基準の鍵", "基準の周波数", "オクターブの度数"};
		double v[7] = {};
		for (int i = 0; i < 7; ++i)
		{
			const std::optional<double> value = parseNumber(lines[static_cast<std::size_t>(i)]);
			if (!value)
			{
				return std::string(".kbm の") + names[i] + " '" + lines[static_cast<std::size_t>(i)] + "' は数で書きます";
			}
			v[i] = *value;
		}
		if (v[0] < 0.0 || v[0] > 1024.0 || v[1] < 0.0 || v[2] > 127.0 || v[1] > v[2] || v[3] < 0.0 || v[3] > 127.0
			|| v[4] < 0.0 || v[4] > 127.0 || !(v[5] > 0.0) || v[6] < 0.0)
		{
			return ".kbm の値が範囲の外です (鍵は 0〜127、周波数は 0 より大きく)";
		}
		const auto mapSize = static_cast<std::size_t>(v[0]);
		std::vector<int> map;
		for (std::size_t i = 0; i < mapSize; ++i)
		{
			if (7 + i >= lines.size())
			{
				return ".kbm の対応が " + std::to_string(mapSize) + " 個ないのに、行が足りません";
			}
			const std::string& token = lines[7 + i];
			if (token == "x" || token == "X")
			{
				map.push_back(-1);
				continue;
			}
			const std::optional<double> degree = parseNumber(token);
			if (!degree || *degree < 0.0 || *degree != std::floor(*degree))
			{
				return ".kbm の対応 '" + token + "' は度数 (0 以上の整数) か x で書きます";
			}
			map.push_back(static_cast<int>(*degree));
		}
		tuning.firstKey = static_cast<int>(v[1]);
		tuning.lastKey = static_cast<int>(v[2]);
		tuning.middleKey = static_cast<int>(v[3]);
		tuning.referenceKey = static_cast<int>(v[4]);
		tuning.referenceHz = v[5];
		tuning.formalOctave = static_cast<int>(v[6]);
		tuning.keyMap = std::move(map);
		return {};
	}

private:
	static int floorDiv(int a, int b) noexcept
	{
		int q = a / b;
		if ((a % b != 0) && ((a < 0) != (b < 0)))
		{
			--q;
		}
		return q;
	}

	[[nodiscard]] bool centsOfKey(int key, double& cents) const noexcept
	{
		if (key < firstKey || key > lastKey)
		{
			return false;
		}
		const int n = key - middleKey;
		const int count = degreeCount();
		int degree = n;
		if (!keyMap.empty())
		{
			const int size = static_cast<int>(keyMap.size());
			const int periods = floorDiv(n, size);
			const int index = n - periods * size;
			const int mapped = keyMap[static_cast<std::size_t>(index)];
			if (mapped < 0)
			{
				return false;
			}
			degree = mapped + periods * (formalOctave > 0 ? formalOctave : count);
		}
		const int turns = floorDiv(degree, count);
		const int rest = degree - turns * count;
		cents = static_cast<double>(turns) * periodCents + degreeCents[static_cast<std::size_t>(rest)];
		return true;
	}

	[[nodiscard]] static std::optional<double> parseNumber(const std::string& text)
	{
		if (text.empty())
		{
			return std::nullopt;
		}
		char* end = nullptr;
		const double v = std::strtod(text.c_str(), &end);
		if (end == text.c_str() || *end != '\0' || !std::isfinite(v))
		{
			return std::nullopt;
		}
		return v;
	}

	/// @brief 比 (整数か a/b) を cent にする
	[[nodiscard]] static std::optional<double> ratioCents(const std::string& text)
	{
		const std::size_t slash = text.find('/');
		const std::optional<double> numerator = parseNumber(slash == std::string::npos ? text : text.substr(0, slash));
		const std::optional<double> denominator = slash == std::string::npos ? std::optional<double>(1.0) : parseNumber(text.substr(slash + 1));
		if (!numerator || !denominator || !(*numerator > 0.0) || !(*denominator > 0.0))
		{
			return std::nullopt;
		}
		return 1200.0 * std::log2(*numerator / *denominator);
	}

	[[nodiscard]] static std::vector<std::string> splitLines(std::string_view text)
	{
		std::vector<std::string> lines;
		std::size_t pos = 0;
		while (pos <= text.size())
		{
			std::size_t end = text.find('\n', pos);
			if (end == std::string_view::npos)
			{
				end = text.size();
			}
			std::string line(text.substr(pos, end - pos));
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
			{
				line.pop_back();
			}
			std::size_t begin = 0;
			while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t'))
			{
				++begin;
			}
			lines.push_back(line.substr(begin));
			pos = end + 1;
		}
		return lines;
	}

	[[nodiscard]] static std::string trimmed(const std::string& s)
	{
		return s;
	}

	[[nodiscard]] static std::string firstToken(const std::string& line)
	{
		const std::size_t end = line.find_first_of(" \t");
		return line.substr(0, end);
	}
};

} // namespace mitiru_mml
