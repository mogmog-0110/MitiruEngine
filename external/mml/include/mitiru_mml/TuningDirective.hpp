#pragma once
/// @file TuningDirective.hpp
/// @brief `#tuning` の 1 行の読み取り (SongText が呼ぶ)
/// @details 書き方 (MML_MODERN.md の「微分音」):
///   #tuning 0 204 386 551 702 841 969 1200   度数の cent の表 (比は 3/2 の形)。先頭の 0 は度数 0、最後が周期 (省くと 1200)
///   #tuning edo=19                           1 オクターブを 19 等分
///   #tuning scl=file.scl kbm=file.kbm        Scala の音階と鍵盤の対応
///   #tuning ... tonic=69 ref=69:440 period=1200 first=0 last=127   度数 0 の鍵、基準の鍵と周波数、周期 (cent)、鳴らす鍵の範囲
///   #tuning off                              音律を使わない (12 平均律)

#include <mitiru_mml/DirectiveText.hpp>
#include <mitiru_mml/Tuning.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mitiru_mml
{

namespace song_directives
{

// ---------------------------------------------------------------- #tuning

[[nodiscard]] inline bool readTextFile(const std::string& path, std::string& out)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
	{
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	return true;
}

/// @brief 相対パスのファイルを、作業ディレクトリから、読めなければ曲のファイルの置き場から探して読む
/// @details 作業ディレクトリを先にするのは、曲の置き場を渡す前から動いていた書き方の意味を変えないため。絶対パスは置き場と組み合わせない。
[[nodiscard]] inline bool readTextFileNear(const std::string& path, std::string_view songDirectory, std::string& out)
{
	if (readTextFile(path, out))
	{
		return true;
	}
	const std::filesystem::path given(path);
	if (songDirectory.empty() || given.has_root_path())
	{
		return false;
	}
	return readTextFile((std::filesystem::path(songDirectory) / given).string(), out);
}

/// @brief `#tuning` の 1 行を読む
/// @param songDirectory scl= と kbm= の相対パスを、作業ディレクトリのあとに探す、曲のファイルの置き場 (空なら作業ディレクトリだけ)
/// @return off と書かれたときは空 (音律を使わない)。問題があれば problems に積んで空
inline std::shared_ptr<const Tuning> parseTuning(const std::vector<DirectiveWord>& words, int line, std::vector<SongProblem>& problems,
	std::string_view songDirectory = {})
{
	const std::size_t before = problems.size();
	std::vector<DirectiveWord> numbers;
	std::vector<KeyValue> options;
	for (std::size_t i = 1; i < words.size(); ++i)
	{
		KeyValue kv = splitKeyValue(words[i]);
		if (kv.key.empty())
		{
			if (chip_catalog::lower(words[i].text) == "off" && words.size() == 2)
			{
				return nullptr;
			}
			numbers.push_back(words[i]);
		}
		else
		{
			options.push_back(std::move(kv));
		}
	}
	const int headColumn = words.empty() ? 1 : words[0].column;
	std::string scl;
	std::string kbm;
	int sclColumn = headColumn;
	int kbmColumn = headColumn;
	int edo = 0;
	int edoColumn = headColumn;
	std::optional<double> period;
	std::optional<int> tonic;
	std::optional<std::pair<int, double>> reference;
	std::optional<int> firstKey;
	std::optional<int> lastKey;
	for (const KeyValue& kv : options)
	{
		if (kv.key == "scl")
		{
			scl = kv.value;
			sclColumn = kv.valueColumn;
		}
		else if (kv.key == "kbm")
		{
			kbm = kv.value;
			kbmColumn = kv.valueColumn;
		}
		else if (kv.key == "edo")
		{
			edoColumn = kv.valueColumn;
			readRanged(kv, 1, 1024, edo, problems, line);
		}
		else if (kv.key == "period")
		{
			const std::optional<double> v = parseDouble(kv.value);
			if (!v || !(*v > 0.0) || *v > 100000.0)
			{
				problems.push_back({line, kv.valueColumn, "period は cent で、0 より大きく書きます ('" + kv.value + "')"});
			}
			else
			{
				period = *v;
			}
		}
		else if (kv.key == "tonic" || kv.key == "first" || kv.key == "last")
		{
			int key = 0;
			if (readRanged(kv, 0, 127, key, problems, line))
			{
				(kv.key == "tonic" ? tonic : (kv.key == "first" ? firstKey : lastKey)) = key;
			}
		}
		else if (kv.key == "ref")
		{
			const std::size_t colon = kv.value.find(':');
			const std::optional<int> key = parseInt(colon == std::string::npos ? kv.value : kv.value.substr(0, colon));
			const std::optional<double> hz = colon == std::string::npos ? std::optional<double>(440.0) : parseDouble(kv.value.substr(colon + 1));
			if (!key || *key < 0 || *key > 127 || !hz || !(*hz > 0.0))
			{
				problems.push_back({line, kv.valueColumn, "ref は 鍵:周波数 の形で書きます (例: ref=69:440。鍵は 0〜127、周波数は Hz)"});
			}
			else
			{
				reference = std::make_pair(*key, *hz);
			}
		}
		else
		{
			problems.push_back({line, kv.column, "#tuning の知らない項目 '" + kv.key + "' です (scl kbm edo period tonic ref first last)"});
		}
	}

	const int sources = (scl.empty() ? 0 : 1) + (edo > 0 ? 1 : 0) + (numbers.empty() ? 0 : 1);
	if (problems.size() != before)
	{
		return nullptr;
	}
	if (sources != 1)
	{
		problems.push_back({line, headColumn, sources == 0
			? "#tuning には、cent の表 (#tuning 0 204 386 ... 1200)、edo=、scl= のどれかが要ります"
			: "#tuning の cent の表、edo=、scl= は、どれか 1 つだけ書きます"});
		return nullptr;
	}

	Tuning::Parsed parsed;
	if (!scl.empty())
	{
		std::string text;
		if (!readTextFileNear(scl, songDirectory, text))
		{
			problems.push_back({line, sclColumn, ".scl '" + scl + "' を読めません"});
			return nullptr;
		}
		parsed = Tuning::fromScl(text);
		if (!parsed.tuning)
		{
			problems.push_back({line, sclColumn, parsed.error});
			return nullptr;
		}
	}
	else if (edo > 0)
	{
		parsed.tuning = std::make_shared<const Tuning>(Tuning::equalDivision(edo, period.value_or(1200.0)));
	}
	else
	{
		std::vector<double> values;
		for (const DirectiveWord& w : numbers)
		{
			const std::optional<double> v = Tuning::inlineValue(w.text);
			if (!v)
			{
				problems.push_back({line, w.column, "'" + w.text + "' は cent (数) か比 (3/2 の形) で書きます"});
				continue;
			}
			values.push_back(*v);
		}
		if (problems.size() != before)
		{
			return nullptr;
		}
		const bool leadingZero = !values.empty() && values.front() == 0.0;
		if (leadingZero)
		{
			values.erase(values.begin());
			// 先頭が 0 の書き方では、period= があればそれが周期で、最後がそれと同じなら周期の書き直しとして外す。
			// period= が無ければ、最後が 1200 cent 以上のときそれが周期 (度数は周期より小さいので、1200 以上の値は周期の書き方)
			const double expected = period ? *period : (!values.empty() && values.back() >= 1200.0 ? values.back() : 1200.0);
			const bool lastIsPeriod = !values.empty() && std::fabs(values.back() - expected) < 1.0e-9;
			if (lastIsPeriod)
			{
				values.pop_back();
			}
			parsed = Tuning::fromScaleEntries(values, false, expected);
		}
		else
		{
			parsed = Tuning::fromScaleEntries(values, !period.has_value(), period.value_or(1200.0));
		}
		if (!parsed.tuning)
		{
			problems.push_back({line, numbers.front().column, parsed.error});
			return nullptr;
		}
	}

	Tuning tuning = *parsed.tuning;
	if (!kbm.empty())
	{
		std::string text;
		if (!readTextFileNear(kbm, songDirectory, text))
		{
			problems.push_back({line, kbmColumn, ".kbm '" + kbm + "' を読めません"});
			return nullptr;
		}
		const std::string error = Tuning::applyKbm(tuning, text);
		if (!error.empty())
		{
			problems.push_back({line, kbmColumn, error});
			return nullptr;
		}
	}
	if (tonic)
	{
		tuning.middleKey = *tonic;
	}
	if (reference)
	{
		tuning.referenceKey = reference->first;
		tuning.referenceHz = reference->second;
	}
	if (firstKey)
	{
		tuning.firstKey = *firstKey;
	}
	if (lastKey)
	{
		tuning.lastKey = *lastKey;
	}
	if (tuning.firstKey > tuning.lastKey)
	{
		problems.push_back({line, headColumn, "first は last 以下で書きます"});
		return nullptr;
	}
	double cents = 0.0;
	if (!tuning.pitchCents(tuning.referenceKey, cents))
	{
		problems.push_back({line, headColumn, "基準の鍵 " + std::to_string(tuning.referenceKey) + " が、鍵盤の対応で鳴らさない鍵 (範囲の外か x) になっています"});
		return nullptr;
	}
	return std::make_shared<const Tuning>(std::move(tuning));
}

} // namespace song_directives

} // namespace mitiru_mml
