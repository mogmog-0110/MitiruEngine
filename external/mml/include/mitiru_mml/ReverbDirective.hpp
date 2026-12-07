#pragma once
/// @file ReverbDirective.hpp
/// @brief `#reverb` の指示の語を読み、名前付きリバーブの設定にする
/// @details ModernSongScript (行を報告) と SongLint (語の列を報告)、SongText (send= の名前の照合) が同じ読み取りを使う。
///          名前 (name=) と、新しい項目 (ir、preset、lpf、duck など、type=conv) のどれも書かない行は Legacy で、
///          従来の `#reverb` (曲に 1 つ、send=reverb: の戻りを変える) の読み取りに任せる。
///          ファイルは読まない (ir= のパスを irPath に残すだけ)。読むのは呼び出し側。

#include <mitiru_mml/NamedReverb.hpp>
#include <mitiru_mml/SendNames.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

namespace mitiru_mml
{

struct ReverbDirective
{
	enum class Kind
	{
		Legacy,   ///< 従来の読み取りに任せる
		Off,      ///< `#reverb off`
		Named,    ///< 名前付き (settings に設定が入る)
	};

	struct Message
	{
		std::size_t word = 0;   ///< 指示の語の番号 (0 が `#reverb`)。0 は行全体
		std::string text;
	};

	Kind kind = Kind::Legacy;
	NamedReverbSettings settings;
	std::vector<Message> messages;
};

class ReverbDirectiveParser
{
public:
	/// @param words 指示を空白で分けた語。words[0] が `#reverb`
	[[nodiscard]] static ReverbDirective parse(const std::vector<std::string>& words)
	{
		ReverbDirective out;
		if (words.size() < 2 || lower(words[0]) != "#reverb")
		{
			return out;
		}
		if (words.size() == 2 && lower(words[1]) == "off")
		{
			out.kind = ReverbDirective::Kind::Off;
			return out;
		}

		struct Item
		{
			std::size_t word;
			std::string key;
			std::string value;
		};
		std::vector<Item> items;
		for (std::size_t i = 1; i < words.size(); ++i)
		{
			const std::size_t eq = words[i].find('=');
			if (eq == std::string::npos || eq == 0)
			{
				// 従来の読み取りが受ける形 (#reverb off、位置で書いた語) は、新しい項目が無いときだけ従来に任せる
				items.push_back({i, "", words[i]});
				continue;
			}
			items.push_back({i, lower(words[i].substr(0, eq)), words[i].substr(eq + 1)});
		}

		static const std::set<std::string> NEW_KEYS{"name", "ir", "preset", "norm", "lpf", "duck", "duckthresh", "duckattack", "duckrelease",
			"rt60", "rtlow", "rthigh", "diffuse", "early", "length", "seed"};
		bool isNew = false;
		for (const Item& item : items)
		{
			if (NEW_KEYS.count(item.key) != 0 || (item.key == "type" && lower(item.value) == "conv"))
			{
				isNew = true;
			}
		}
		if (!isNew)
		{
			return out;
		}
		out.kind = ReverbDirective::Kind::Named;

		for (std::size_t i = 0; i < items.size(); ++i)
		{
			for (std::size_t j = 0; j < i; ++j)
			{
				if (!items[i].key.empty() && items[i].key == items[j].key)
				{
					error(out, items[i].word, "'" + items[i].key + "' が 2 回書かれています (1 つ目は " + std::to_string(items[j].word + 1) + " 語目)");
					break;
				}
			}
		}

		const Item* name = find(items, "name");
		const Item* type = find(items, "type");
		const Item* ir = find(items, "ir");
		const Item* preset = find(items, "preset");

		bool conv = false;
		ReverbType algoType = ReverbType::Room;
		if (type != nullptr)
		{
			const std::string v = lower(type->value);
			if (v == "conv") conv = true;
			else if (v == "room") algoType = ReverbType::Room;
			else if (v == "hall") algoType = ReverbType::Hall;
			else if (v == "plate") algoType = ReverbType::Plate;
			else error(out, type->word, "'type' は room、hall、plate、conv のどれかで書きます ('" + type->value + "' は読めません)");
		}
		else if (ir != nullptr || preset != nullptr)
		{
			conv = true;
		}

		NamedReverbSettings& s = out.settings;
		if (conv)
		{
			s.engine = ReverbEngine::Convolution;
		}
		else
		{
			const StereoReverbSettings base = StereoReverbSettings::preset(algoType);
			s.engine = ReverbEngine::Algorithmic;
			s.type = algoType;
			s.room = base.room;
			s.damp = base.damp;
			s.predelayMs = base.predelayMs;
			s.hpfHz = base.hpfHz;
			s.wet = base.wet;
			s.width = base.width;
		}

		checkName(out, name, items.empty() ? 1 : items.front().word);
		checkSource(out, conv, type, ir, preset);
		const std::set<std::string> allowed = allowedKeys(conv);
		for (const Item& item : items)
		{
			if (item.key.empty())
			{
				error(out, item.word, "'" + item.value + "' は 項目=値 の形で書きます");
			}
			else if (allowed.count(item.key) == 0)
			{
				const bool known = allowedKeys(true).count(item.key) != 0 || allowedKeys(false).count(item.key) != 0;
				if (known)
				{
					error(out, item.word, "'" + item.key + "' は " + (conv ? "type=conv" : "room、hall、plate") + " の #reverb には使えません" + unknownHint(item.key, conv));
				}
				else
				{
					error(out, item.word, "'" + item.key + "' は #reverb の項目にありません");
				}
			}
		}

		readCommon(out, items);
		if (conv)
		{
			readConv(out, items, ir != nullptr, preset);
		}
		else
		{
			number(out, find(items, "room"), s.room, 0.0f, 1.0f);
			number(out, find(items, "damp"), s.damp, 0.0f, 1.0f);
		}
		return out;
	}

private:
	template <class Item>
	static const Item* find(const std::vector<Item>& items, const char* key)
	{
		for (const Item& item : items)
		{
			if (item.key == key)
			{
				return &item;
			}
		}
		return nullptr;
	}

	static std::string lower(std::string s)
	{
		for (char& c : s)
		{
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return s;
	}

	static void error(ReverbDirective& out, std::size_t word, std::string text)
	{
		out.messages.push_back({word, std::move(text)});
	}

	static std::set<std::string> allowedKeys(bool conv)
	{
		std::set<std::string> keys{"name", "type", "predelay", "hpf", "lpf", "wet", "width", "duck", "duckthresh", "duckattack", "duckrelease"};
		if (conv)
		{
			for (const char* k : {"ir", "preset", "norm", "rt60", "rtlow", "rthigh", "diffuse", "early", "length", "seed"})
			{
				keys.insert(k);
			}
		}
		else
		{
			keys.insert("room");
			keys.insert("damp");
		}
		return keys;
	}

	static std::string unknownHint(const std::string& key, bool conv)
	{
		static const std::set<std::string> convOnly{"ir", "preset", "norm", "rt60", "rtlow", "rthigh", "diffuse", "early", "length", "seed"};
		if (!conv && convOnly.count(key) != 0)
		{
			return " (type=conv にすると使えます)";
		}
		if (conv && (key == "room" || key == "damp"))
		{
			return " (room と damp は type=room、hall、plate の項目です)";
		}
		return "";
	}

	template <class Item>
	static void checkName(ReverbDirective& out, const Item* name, std::size_t fallbackWord)
	{
		if (name == nullptr)
		{
			error(out, fallbackWord, "名前のない #reverb に新しい項目 (ir、preset、lpf、duck、type=conv など) は書けません。name=<名前> を足してください (send=<名前>:量 で選びます)");
			return;
		}
		const std::string v = lower(name->value);
		if (send_names::isBuiltInEffect(v))
		{
			error(out, name->word, "名前 '" + name->value + "' は send= の reverb、delay、chorus と同じなので使えません");
		}
		else if (!send_names::isValidName(v))
		{
			error(out, name->word, "名前 '" + name->value + "' は、英字で始まり英字、数字、_ だけの 32 文字までで書きます");
		}
		out.settings.name = v;
	}

	template <class Item>
	static void checkSource(ReverbDirective& out, bool conv, const Item* type, const Item* ir, const Item* preset)
	{
		if (!conv)
		{
			if (ir != nullptr || preset != nullptr)
			{
				error(out, (ir != nullptr ? ir : preset)->word, "ir= と preset= は type=conv の項目です (type は " + (type != nullptr ? type->value : std::string("room")) + " になっています)");
			}
			return;
		}
		if (ir != nullptr && preset != nullptr)
		{
			error(out, preset->word, "ir= と preset= は同時に書けません (WAV の IR か、合成の IR かのどちらか)");
		}
		else if (ir == nullptr && preset == nullptr)
		{
			error(out, type != nullptr ? type->word : 1, "type=conv には ir=<WAV のパス> か preset=<hall、plate、room、spring、box> が要ります");
		}
	}

	template <class Item>
	static void number(ReverbDirective& out, const Item* item, float& target, float low, float high)
	{
		if (item == nullptr)
		{
			return;
		}
		char* end = nullptr;
		const float v = std::strtof(item->value.c_str(), &end);
		if (end == item->value.c_str() || *end != '\0')
		{
			error(out, item->word, "'" + item->key + "' は数で書きます ('" + item->value + "' は読めません)");
			return;
		}
		if (!(v >= low && v <= high))
		{
			error(out, item->word, "'" + item->key + "' は " + trimmed(low) + " 以上 " + trimmed(high) + " 以下で書きます (" + item->value + " は範囲の外です)");
			return;
		}
		target = v;
	}

	static std::string trimmed(float v)
	{
		std::string s = std::to_string(v);
		while (s.size() > 1 && s.back() == '0')
		{
			s.pop_back();
		}
		if (!s.empty() && s.back() == '.')
		{
			s.pop_back();
		}
		return s;
	}

	template <class Item>
	static void readCommon(ReverbDirective& out, const std::vector<Item>& items)
	{
		NamedReverbSettings& s = out.settings;
		const bool conv = s.engine == ReverbEngine::Convolution;
		number(out, find(items, "predelay"), s.predelayMs, 0.0f, 500.0f);
		number(out, find(items, "hpf"), s.hpfHz, 0.0f, 2000.0f);
		number(out, find(items, "wet"), s.wet, 0.0f, conv ? 2.0f : 1.0f);
		number(out, find(items, "width"), s.width, 0.0f, 1.0f);
		if (const Item* lpf = find(items, "lpf"))
		{
			float v = 0.0f;
			number(out, lpf, v, 0.0f, 19000.0f);
			if (v != 0.0f && v < 200.0f)
			{
				error(out, lpf->word, "'lpf' は 0 (切る) か 200 以上 19000 以下で書きます (" + lpf->value + " は範囲の外です)");
			}
			else
			{
				s.lpfHz = v;
			}
		}
		number(out, find(items, "duck"), s.duckDb, -48.0f, 0.0f);
		number(out, find(items, "duckthresh"), s.duckThresholdDb, -80.0f, 0.0f);
		number(out, find(items, "duckattack"), s.duckAttackMs, 0.1f, 500.0f);
		number(out, find(items, "duckrelease"), s.duckReleaseMs, 5.0f, 5000.0f);
		if (s.duckDb == 0.0f)
		{
			for (const char* dependent : {"duckthresh", "duckattack", "duckrelease"})
			{
				if (const Item* item = find(items, dependent))
				{
					error(out, item->word, std::string("'") + dependent + "' は duck=<dB> (負の値) を書いたときだけ効きます");
				}
			}
		}
	}

	template <class Item>
	static void readConv(ReverbDirective& out, const std::vector<Item>& items, bool fromFile, const Item* preset)
	{
		NamedReverbSettings& s = out.settings;
		if (preset != nullptr)
		{
			const std::string v = lower(preset->value);
			IrPreset p = IrPreset::Hall;
			bool known = true;
			if (v == "hall") p = IrPreset::Hall;
			else if (v == "plate") p = IrPreset::Plate;
			else if (v == "room") p = IrPreset::Room;
			else if (v == "spring") p = IrPreset::Spring;
			else if (v == "box") p = IrPreset::Box;
			else known = false;
			if (!known)
			{
				error(out, preset->word, "preset は hall、plate、room、spring、box のどれかで書きます ('" + preset->value + "' は読めません)");
			}
			s.synth = SynthIrSettings::forPreset(p);
		}
		if (const Item* ir = find(items, "ir"))
		{
			s.irPath = ir->value;
			if (ir->value.empty())
			{
				error(out, ir->word, "ir= にファイルのパスが要ります (空白を含まないパス)");
			}
		}
		if (const Item* norm = find(items, "norm"))
		{
			const std::string v = lower(norm->value);
			if (v == "on") s.normalize = true;
			else if (v == "off") s.normalize = false;
			else error(out, norm->word, "'norm' は on か off で書きます ('" + norm->value + "' は読めません)");
		}
		const char* const synthKeys[] = {"rt60", "rtlow", "rthigh", "diffuse", "early", "length", "seed"};
		if (fromFile)
		{
			for (const char* key : synthKeys)
			{
				if (const Item* item = find(items, key))
				{
					error(out, item->word, std::string("'") + key + "' は preset= の合成 IR の項目です (ir= の WAV には効きません)");
				}
			}
			return;
		}
		// rtlow と rthigh は、書かなければ rt60 に合わせて動く (rt60 だけ変えても、低域と高域の比が保たれる)
		const SynthIrSettings base = s.synth;
		number(out, find(items, "rt60"), s.synth.rt60, 0.05f, 12.0f);
		if (find(items, "rt60") != nullptr && base.rt60 > 0.0f)
		{
			const float ratio = s.synth.rt60 / base.rt60;
			s.synth.rtLow = base.rtLow * ratio;
			s.synth.rtHigh = base.rtHigh * ratio;
		}
		number(out, find(items, "rtlow"), s.synth.rtLow, 0.05f, 12.0f);
		number(out, find(items, "rthigh"), s.synth.rtHigh, 0.05f, 12.0f);
		number(out, find(items, "diffuse"), s.synth.mixMs, 0.0f, 500.0f);
		number(out, find(items, "length"), s.synth.lengthSeconds, 0.02f, SynthIrSettings::MAX_SECONDS);
		if (const Item* early = find(items, "early"))
		{
			if (lower(early->value) == "off")
			{
				s.synth.earlyCount = 0;
			}
			else
			{
				number(out, early, s.synth.earlyDb, -40.0f, 12.0f);
				if (s.synth.earlyCount == 0)
				{
					s.synth.earlyCount = 12;
				}
			}
		}
		if (const Item* seed = find(items, "seed"))
		{
			float v = 0.0f;
			number(out, seed, v, 0.0f, 2147483647.0f);
			if (v == std::floor(v))
			{
				s.synth.seed = static_cast<std::uint32_t>(v);
			}
			else
			{
				error(out, seed->word, "'seed' は整数で書きます (" + seed->value + ")");
			}
		}
	}
};

} // namespace mitiru_mml
