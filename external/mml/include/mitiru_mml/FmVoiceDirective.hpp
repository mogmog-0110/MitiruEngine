#pragma once
/// @file FmVoiceDirective.hpp
/// @brief `#fmvoice` の 1 行の読み取り (SongText が呼ぶ)
/// @details 書き方 (MML_MODERN.md の「FM 音色を書く」):
///   #fmvoice name=brass chip=opna algo=4 fb=5 pan=center pms=0 ams=0 vel=4 velmod=0 lfo=3
///            op1=ar:31,d1r:5,d2r:2,rr:7,d1l:3,tl:20,ks:1,mul:1,dt1:3,am:on op2=... op3=... op4=...
///   chip は opna、opm、opl、opl2、opl3。OPNA と OPM のオペレーターは op1〜op4、OPL は op1 (変調器) と op2 (搬送波)。
///   名前は #fmvoice の直後の 1 語でもよい (#fmvoice brass chip=opm ...)。MML では @brass と書いて選ぶ。

#include <mitiru_mml/DirectiveText.hpp>
#include <mitiru_mml/FmVoiceDef.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

namespace song_directives
{

// ---------------------------------------------------------------- #fmvoice

/// @brief 行の最初の語が #fmvoice の項目 (項目=値) か。字下げした続きの行かどうかの判定に使う
/// @details 項目に絞るのは、#fmvoice の次の字下げした MML の行 (Xmods=on O4 ...) を続きと取り違えないため。
[[nodiscard]] inline bool startsWithFmVoiceKey(const std::string& text)
{
	const std::size_t eq = text.find('=');
	if (eq == std::string::npos || eq == 0 || text.find_first_of(" \t") < eq)
	{
		return false;
	}
	const std::string key = chip_catalog::lower(text.substr(0, eq));
	static const char* const KEYS[] = {"name", "chip", "algo", "fb", "pan", "pms", "ams", "lfo", "pmd", "amd", "lfowave",
		"deepam", "deepvib", "vel", "velmod"};
	if (std::find_if(std::begin(KEYS), std::end(KEYS), [&](const char* k) { return key == k; }) != std::end(KEYS))
	{
		return true;
	}
	return key.size() >= 3 && key.compare(0, 2, "op") == 0
		&& std::all_of(key.begin() + 2, key.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
}

struct IntRange
{
	int lo;
	int hi;
};

/// @brief 系列ごとのオペレーターの項目の範囲。flag は on/off で書く項目
struct OpKeyInfo
{
	const char* name;
	IntRange range;
	bool flag;
};

[[nodiscard]] inline const OpKeyInfo* opKeys(const FmVoiceDef& def, std::size_t& count)
{
	static const OpKeyInfo OPN[] = {{"ar", {0, 31}, false}, {"d1r", {0, 31}, false}, {"d2r", {0, 31}, false},
		{"rr", {0, 15}, false}, {"d1l", {0, 15}, false}, {"tl", {0, 127}, false}, {"ks", {0, 3}, false},
		{"mul", {0, 15}, false}, {"dt1", {0, 7}, false}, {"am", {0, 1}, true}};
	static const OpKeyInfo OPM[] = {{"ar", {0, 31}, false}, {"d1r", {0, 31}, false}, {"d2r", {0, 31}, false},
		{"rr", {0, 15}, false}, {"d1l", {0, 15}, false}, {"tl", {0, 127}, false}, {"ks", {0, 3}, false},
		{"mul", {0, 15}, false}, {"dt1", {0, 7}, false}, {"dt2", {0, 3}, false}, {"am", {0, 1}, true}};
	static const OpKeyInfo OPL1[] = {{"ar", {0, 15}, false}, {"d1r", {0, 15}, false}, {"rr", {0, 15}, false},
		{"d1l", {0, 15}, false}, {"tl", {0, 63}, false}, {"ksl", {0, 3}, false}, {"mul", {0, 15}, false},
		{"wave", {0, 0}, false}, {"am", {0, 1}, true}, {"vib", {0, 1}, true}, {"egt", {0, 1}, true}, {"ksr", {0, 1}, true}};
	static const OpKeyInfo OPL2[] = {{"ar", {0, 15}, false}, {"d1r", {0, 15}, false}, {"rr", {0, 15}, false},
		{"d1l", {0, 15}, false}, {"tl", {0, 63}, false}, {"ksl", {0, 3}, false}, {"mul", {0, 15}, false},
		{"wave", {0, 3}, false}, {"am", {0, 1}, true}, {"vib", {0, 1}, true}, {"egt", {0, 1}, true}, {"ksr", {0, 1}, true}};
	static const OpKeyInfo OPL3[] = {{"ar", {0, 15}, false}, {"d1r", {0, 15}, false}, {"rr", {0, 15}, false},
		{"d1l", {0, 15}, false}, {"tl", {0, 63}, false}, {"ksl", {0, 3}, false}, {"mul", {0, 15}, false},
		{"wave", {0, 7}, false}, {"am", {0, 1}, true}, {"vib", {0, 1}, true}, {"egt", {0, 1}, true}, {"ksr", {0, 1}, true}};
	switch (def.family)
	{
	case FmFamily::Opn: count = std::size(OPN); return OPN;
	case FmFamily::Opm: count = std::size(OPM); return OPM;
	case FmFamily::Opl:
		count = std::size(OPL1);
		return def.oplVariant == 0 ? OPL1 : (def.oplVariant == 1 ? OPL2 : OPL3);
	}
	count = 0;
	return nullptr;
}

inline void setOpValue(FmOpDef& op, const std::string& key, int value)
{
	if (key == "ar") op.ar = value;
	else if (key == "d1r") op.d1r = value;
	else if (key == "d2r") op.d2r = value;
	else if (key == "rr") op.rr = value;
	else if (key == "d1l") op.d1l = value;
	else if (key == "tl") op.tl = value;
	else if (key == "ks") op.ks = value;
	else if (key == "mul") op.mul = value;
	else if (key == "dt1") op.dt1 = value;
	else if (key == "dt2") op.dt2 = value;
	else if (key == "am") op.am = (value != 0);
	else if (key == "wave") op.wave = value;
	else if (key == "vib") op.vib = (value != 0);
	else if (key == "egt") op.egt = (value != 0);
	else if (key == "ksr") op.ksr = (value != 0);
	else if (key == "ksl") op.ksl = value;
}

[[nodiscard]] inline std::string opKeyList(const OpKeyInfo* keys, std::size_t count)
{
	std::string out;
	for (std::size_t i = 0; i < count; ++i)
	{
		out += (i == 0 ? "" : " ");
		out += keys[i].name;
	}
	return out;
}

/// @brief op1=ar:31,tl:20,... を読む
inline void parseOperator(const KeyValue& kv, int opIndex, FmVoiceDef& def, std::vector<SongProblem>& problems, int line)
{
	std::size_t keyCount = 0;
	const OpKeyInfo* keys = opKeys(def, keyCount);
	FmOpDef& op = def.ops[static_cast<std::size_t>(opIndex)];
	std::size_t begin = 0;
	while (begin <= kv.value.size())
	{
		const std::size_t comma = std::min(kv.value.find(',', begin), kv.value.size());
		const std::string item = kv.value.substr(begin, comma - begin);
		const int column = kv.valueColumn + static_cast<int>(begin);
		begin = comma + 1;
		if (item.empty())
		{
			problems.push_back({line, column, "op" + std::to_string(opIndex + 1) + " に空の項目があります (項目名:値 をコンマで区切ります)"});
			continue;
		}
		const std::size_t colon = item.find(':');
		if (colon == std::string::npos || colon == 0 || colon + 1 >= item.size())
		{
			problems.push_back({line, column, "op" + std::to_string(opIndex + 1) + " の '" + item + "' は 項目名:値 の形で書きます (例: tl:20)"});
			continue;
		}
		const std::string name = chip_catalog::lower(item.substr(0, colon));
		const std::string valueText = item.substr(colon + 1);
		const OpKeyInfo* found = nullptr;
		for (std::size_t i = 0; i < keyCount; ++i)
		{
			if (name == keys[i].name)
			{
				found = &keys[i];
			}
		}
		if (found == nullptr)
		{
			problems.push_back({line, column, "オペレーターの項目 '" + name + "' はこのチップにありません (使えるのは " + opKeyList(keys, keyCount) + ")"});
			continue;
		}
		int value = 0;
		if (found->flag)
		{
			const std::optional<bool> flag = parseOnOff(valueText);
			if (!flag)
			{
				problems.push_back({line, column + static_cast<int>(colon) + 1, "'" + name + "' は on か off で書きます ('" + valueText + "')"});
				continue;
			}
			value = *flag ? 1 : 0;
		}
		else
		{
			const std::optional<int> number = parseInt(valueText);
			if (!number)
			{
				problems.push_back({line, column + static_cast<int>(colon) + 1, "'" + name + "' の値 '" + valueText + "' は整数で書きます"});
				continue;
			}
			if (*number < found->range.lo || *number > found->range.hi)
			{
				problems.push_back({line, column + static_cast<int>(colon) + 1, "'" + name + "' は " + std::to_string(found->range.lo)
					+ "〜" + std::to_string(found->range.hi) + " で書きます (" + std::to_string(*number) + " は範囲の外です)"});
				continue;
			}
			value = *number;
		}
		setOpValue(op, name, value);
	}
}

/// @brief `#fmvoice` の 1 行を読んで、表に足す。問題があれば problems に積んで、足さない
/// @param words 行の語。words[0] は #fmvoice
inline void parseFmVoice(const std::vector<DirectiveWord>& words, int line, FmVoiceTable& table, std::vector<SongProblem>& problems)
{
	const std::size_t before = problems.size();
	FmVoiceDef def;
	def.line = line;
	def.column = words.empty() ? 1 : words[0].column;
	bool haveChip = false;
	bool haveName = false;
	int nameColumn = def.column;
	std::array<bool, 4> haveOp{};
	std::vector<std::pair<std::size_t, KeyValue>> deferred; // 系列が決まってから読む項目 (index は語の添字)

	for (std::size_t i = 1; i < words.size(); ++i)
	{
		KeyValue kv = splitKeyValue(words[i]);
		if (kv.key.empty())
		{
			if (i == 1 && !haveName)
			{
				def.name = kv.value;
				haveName = true;
				nameColumn = kv.column;
				continue;
			}
			problems.push_back({line, kv.column, "'" + kv.value + "' は 項目=値 の形ではありません"});
			continue;
		}
		if (kv.key == "name")
		{
			def.name = kv.value;
			haveName = true;
			nameColumn = kv.valueColumn;
		}
		else if (kv.key == "chip")
		{
			const std::string chip = chip_catalog::lower(kv.value);
			haveChip = true;
			if (chip == "opna" || chip == "opn" || chip == "ym2608" || chip == "opna-fm")
			{
				def.family = FmFamily::Opn;
			}
			else if (chip == "opm" || chip == "ym2151")
			{
				def.family = FmFamily::Opm;
			}
			else if (chip == "opl" || chip == "ym3526")
			{
				def.family = FmFamily::Opl;
				def.oplVariant = 0;
			}
			else if (chip == "opl2" || chip == "ym3812")
			{
				def.family = FmFamily::Opl;
				def.oplVariant = 1;
			}
			else if (chip == "opl3" || chip == "ymf262")
			{
				def.family = FmFamily::Opl;
				def.oplVariant = 2;
			}
			else
			{
				haveChip = false;
				problems.push_back({line, kv.valueColumn, "chip '" + kv.value + "' の FM 音色は書けません (opna、opm、opl、opl2、opl3)"});
			}
		}
		else
		{
			deferred.emplace_back(i, std::move(kv));
		}
	}

	if (!haveName || def.name.empty())
	{
		problems.push_back({line, def.column, "#fmvoice には名前が要ります (name=brass)"});
	}
	else
	{
		const bool identifier = (std::isalpha(static_cast<unsigned char>(def.name[0])) != 0) &&
			std::all_of(def.name.begin(), def.name.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; });
		const std::string lowered = chip_catalog::lower(def.name);
		if (!identifier)
		{
			problems.push_back({line, nameColumn, "音色の名前 '" + def.name + "' は、英字で始まり英数字と _ が続く形で書きます"});
		}
		else if (lowered.compare(0, 2, "fm") == 0)
		{
			problems.push_back({line, nameColumn, "音色の名前 '" + def.name + "' は fm で始められません (@FM0 の記法と区別が付かないため)"});
		}
		else if (lowered == "ssg" || lowered == "rhythm")
		{
			problems.push_back({line, nameColumn, "音色の名前 '" + def.name + "' は使えません (@SSG と @RHYTHM の記法と区別が付かないため)"});
		}
	}
	if (!haveChip)
	{
		if (std::none_of(problems.begin() + static_cast<std::ptrdiff_t>(before), problems.end(),
			[](const SongProblem& p) { return p.message.rfind("chip '", 0) == 0; }))
		{
			problems.push_back({line, def.column, "#fmvoice には chip= が要ります (opna、opm、opl、opl2、opl3)"});
		}
		return;
	}

	const bool isOpl = (def.family == FmFamily::Opl);
	def.opCount = isOpl ? 2 : 4;
	const char* const chipName = def.family == FmFamily::Opn ? "OPNA" : (def.family == FmFamily::Opm ? "OPM" : (def.oplVariant == 0 ? "OPL" : (def.oplVariant == 1 ? "OPL2" : "OPL3")));
	const auto notFor = [&](const KeyValue& kv, const char* reason)
	{
		problems.push_back({line, kv.column, "'" + kv.key + "' は " + chipName + " の音色にはありません (" + reason + ")"});
	};

	for (const auto& entry : deferred)
	{
		const KeyValue& kv = entry.second;
		if (kv.key == "algo")
		{
			if (isOpl)
			{
				const std::optional<int> a = parseInt(kv.value);
				if (a && *a >= 2 && *a <= 7)
				{
					problems.push_back({line, kv.valueColumn, "OPL の algo は 0 (変調器が搬送波を変調する) か 1 (2 つを足す) です。4 オペレーターの結合は使えません"});
				}
				else
				{
					readRanged(kv, 0, 1, def.algo, problems, line);
				}
			}
			else
			{
				readRanged(kv, 0, 7, def.algo, problems, line);
			}
		}
		else if (kv.key == "fb")
		{
			readRanged(kv, 0, 7, def.fb, problems, line);
		}
		else if (kv.key == "pan")
		{
			const std::string v = chip_catalog::lower(kv.value);
			if (isOpl && def.oplVariant != 2)
			{
				notFor(kv, "定位があるのは OPL3 だけ");
			}
			else if (v == "left" || v == "0") def.extras.pan = 0;
			else if (v == "center" || v == "1") def.extras.pan = 1;
			else if (v == "right" || v == "2") def.extras.pan = 2;
			else problems.push_back({line, kv.valueColumn, "pan は left、center、right のどれかです"});
		}
		else if (kv.key == "pms" || kv.key == "ams")
		{
			if (isOpl)
			{
				notFor(kv, "OPL の振幅と音程の揺れはオペレーターの am と vib で書く");
			}
			else if (kv.key == "pms")
			{
				readRanged(kv, 0, 7, def.pms, problems, line);
			}
			else
			{
				readRanged(kv, 0, 3, def.ams, problems, line);
			}
		}
		else if (kv.key == "lfo")
		{
			if (isOpl)
			{
				notFor(kv, "OPL の LFO の深さは deepam と deepvib");
			}
			else
			{
				readRanged(kv, 0, def.family == FmFamily::Opm ? 255 : 7, def.extras.lfoRate, problems, line);
			}
		}
		else if (kv.key == "pmd" || kv.key == "amd" || kv.key == "lfowave")
		{
			if (def.family != FmFamily::Opm)
			{
				notFor(kv, "あるのは OPM だけ");
			}
			else if (kv.key == "pmd")
			{
				readRanged(kv, 0, 127, def.extras.lfoPmd, problems, line);
			}
			else if (kv.key == "amd")
			{
				readRanged(kv, 0, 127, def.extras.lfoAmd, problems, line);
			}
			else
			{
				const std::string v = chip_catalog::lower(kv.value);
				if (v == "saw") def.extras.lfoWave = 0;
				else if (v == "square") def.extras.lfoWave = 1;
				else if (v == "tri") def.extras.lfoWave = 2;
				else if (v == "noise") def.extras.lfoWave = 3;
				else readRanged(kv, 0, 3, def.extras.lfoWave, problems, line);
			}
		}
		else if (kv.key == "deepam" || kv.key == "deepvib")
		{
			const std::optional<bool> flag = parseOnOff(kv.value);
			if (!isOpl)
			{
				notFor(kv, "あるのは OPL だけ");
			}
			else if (!flag)
			{
				problems.push_back({line, kv.valueColumn, "'" + kv.key + "' は on か off で書きます"});
			}
			else if (kv.key == "deepam")
			{
				def.extras.deepAm = *flag;
			}
			else
			{
				def.extras.deepVib = *flag;
			}
		}
		else if (kv.key == "vel")
		{
			readRanged(kv, 0, 16, def.extras.velCarrier, problems, line);
		}
		else if (kv.key == "velmod")
		{
			readRanged(kv, 0, 16, def.extras.velModulator, problems, line);
		}
		else if (kv.key.size() == 3 && kv.key[0] == 'o' && kv.key[1] == 'p' && kv.key[2] >= '1' && kv.key[2] <= '9')
		{
			const int op = kv.key[2] - '1';
			if (op >= def.opCount)
			{
				problems.push_back({line, kv.column, std::string(chipName) + " のオペレーターは op1〜op" + std::to_string(def.opCount) + " です"
					+ (isOpl ? " (op1 が変調器、op2 が搬送波)" : "")});
				continue;
			}
			if (haveOp[static_cast<std::size_t>(op)])
			{
				problems.push_back({line, kv.column, "op" + std::to_string(op + 1) + " が 2 回書かれています"});
				continue;
			}
			haveOp[static_cast<std::size_t>(op)] = true;
			parseOperator(kv, op, def, problems, line);
		}
		else
		{
			problems.push_back({line, kv.column, "知らない項目 '" + kv.key + "' です (name chip algo fb pan pms ams lfo pmd amd lfowave deepam deepvib vel velmod op1〜op4)"});
		}
	}

	for (int op = 0; op < def.opCount; ++op)
	{
		if (!haveOp[static_cast<std::size_t>(op)])
		{
			problems.push_back({line, def.column, "op" + std::to_string(op + 1) + " がありません (" + chipName + " の音色は op1〜op" + std::to_string(def.opCount) + " を全部書きます)"});
		}
	}
	if (problems.size() != before)
	{
		return;
	}
	for (const FmVoiceDef& other : table.defs())
	{
		if (other.name == def.name && other.family == def.family && (other.family != FmFamily::Opl || other.oplVariant == def.oplVariant))
		{
			problems.push_back({line, nameColumn, "音色 '" + def.name + "' は " + std::to_string(other.line) + " 行目ですでに定義されています"});
			return;
		}
	}
	table.add(std::move(def));
}

} // namespace song_directives

} // namespace mitiru_mml
