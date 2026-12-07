#pragma once
/// @file SfzFile.hpp
/// @brief SFZ サウンドフォントローダ (再生サブセット)。
/// @details SFZ テキスト（`<global>`/`<master>`/`<group>`/`<region>` 階層 + opcode カスケード）を解析し、
///          参照する外部の WAV (PCM 16/24/32 bit、float) と OGG を読み込んで MultiSampleInstrument を構築する(#9)。
///          SF2 と同じ基盤に乗り、曲のテキストからは `#sfz` と `#track ... sfz=` で選ぶ (ModernSongScript)。
///          対応 opcode: sample / default_path / lokey / hikey / key / pitch_keycenter / pitch_keytrack / lovel / hivel /
///          loop_mode (no_loop、one_shot、loop_continuous、loop_sustain) / loop_start / loop_end /
///          ampeg_delay / ampeg_attack / ampeg_hold / ampeg_decay / ampeg_sustain / ampeg_release /
///          cutoff / resonance / fil_type (lpf_1p、lpf_2p) / seq_length / seq_position / group / off_by /
///          tune / transpose / volume / pan / offset / end / trigger (attack だけ)。
///          #define と #include も読む。対応しない opcode は無視して、warnings() に名前を残す。
///
/// @code
/// mitiru_mml::SfzFile sfz;
/// if (sfz.loadFile("piano.sfz")) {
///     auto inst = sfz.buildInstrument(44100);
///     auto note = inst.renderNote(60, 100, 18000, 22050, 1.0f);
/// }
/// @endcode

#include <mitiru_mml/MmlTypes.hpp>
#include <mitiru_mml/MultiSampleInstrument.hpp>
#include <mitiru_mml/Sf3Decoder.hpp>
#include <mitiru_mml/WavReader.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief SFZ ローダ（再生サブセット）
class SfzFile
{
public:
	[[nodiscard]] bool loadFile(const std::string& path)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) { m_error = "cannot open file"; return false; }
		std::stringstream ss; ss << ifs.rdbuf();
		const std::string baseDir = std::filesystem::path(path).parent_path().string();
		return loadFromString(ss.str(), baseDir);
	}

	/// @brief SFZ テキストを解析し、参照サンプルを baseDir 起点で読み込む。
	[[nodiscard]] bool loadFromString(const std::string& text, const std::string& baseDir)
	{
		m_error.clear(); m_zones.clear(); m_warnings.clear(); m_unsupported.clear(); m_samples.clear(); m_defines.clear();
		m_baseDir = baseDir;
		const std::string source = preprocess(stripComments(text), baseDir, 0);
		const auto tokens = tokenize(source);

		Map global, master, group, region, control;
		Map* cur = nullptr;
		std::string lastKey; Map* lastMap = nullptr;
		bool inRegion = false;

		auto flush = [&]() {
			if (inRegion) buildZone(merge({&global, &master, &group, &region}), control);
			inRegion = false;
		};

		for (const auto& tok : tokens)
		{
			if (tok.size() >= 2 && tok.front() == '<' && tok.back() == '>')
			{
				const std::string h = tok.substr(1, tok.size() - 2);
				if (h == "region")      { flush(); region.clear(); cur = &region; inRegion = true; }
				else if (h == "group")  { flush(); group.clear(); region.clear(); cur = &group; }
				else if (h == "master") { flush(); master.clear(); group.clear(); region.clear(); cur = &master; }
				else if (h == "global") { flush(); global.clear(); master.clear(); group.clear(); region.clear(); cur = &global; }
				else if (h == "control"){ flush(); cur = &control; }
				else
				{
					flush();
					noteUnsupported("<" + h + ">");
					cur = nullptr;
				}
				lastKey.clear(); lastMap = nullptr;
				continue;
			}
			const auto eq = tok.find('=');
			if (eq != std::string::npos && cur)
			{
				lastKey = tok.substr(0, eq);
				(*cur)[lastKey] = tok.substr(eq + 1);
				lastMap = cur;
			}
			else if (!lastKey.empty() && lastMap)
			{
				(*lastMap)[lastKey] += " " + tok; // スペースを含むパスの継続
			}
		}
		flush();
		for (const auto& [name, count] : m_unsupported)
		{
			m_warnings.push_back("opcode '" + name + "' は対応していないので無視します (" + std::to_string(count) + " か所)");
		}
		return !m_zones.empty();
	}

	[[nodiscard]] bool valid() const noexcept { return !m_zones.empty(); }
	[[nodiscard]] int zoneCount() const noexcept { return static_cast<int>(m_zones.size()); }
	[[nodiscard]] const std::string& error() const noexcept { return m_error; }

	/// @brief 読めたが一部を無視した物 (対応しない opcode、読めなかったサンプル、鳴らさない region) の説明
	[[nodiscard]] const std::vector<std::string>& warnings() const noexcept { return m_warnings; }

	/// @brief 読み込んだゾーンからマルチサンプル楽器を構築する。
	[[nodiscard]] MultiSampleInstrument buildInstrument(std::uint32_t outputRate) const
	{
		MultiSampleInstrument out;
		for (const auto& z : m_zones)
		{
			const auto& data = z.sample->samples;
			const std::size_t from = std::min(z.offset, data.size());
			const std::size_t to = (z.end > from) ? std::min(z.end, data.size()) : data.size();
			const float sr = z.sample->rate > 0 ? static_cast<float>(z.sample->rate) : static_cast<float>(outputRate);
			const float rootFreq = MultiSampleInstrument::midiToFreq(z.root - z.transpose)
			                       * std::pow(2.0f, -z.tuneCents / 1200.0f);
			const float baseFreq = rootFreq * static_cast<float>(outputRate) / sr;

			SampleInstrument voice;
			voice.setSampleFloat(std::vector<float>(data.begin() + static_cast<std::ptrdiff_t>(from),
				data.begin() + static_cast<std::ptrdiff_t>(to)), baseFreq, outputRate);
			if (z.looped && z.loopEnd > z.loopStart + 1) voice.setLoop(z.loopStart, z.loopEnd);
			voice.setAdsr(z.adsr);

			MultiSampleInstrument::Zone zone;
			zone.keyLo = z.keyLo; zone.keyHi = z.keyHi; zone.velLo = z.velLo; zone.velHi = z.velHi;
			zone.voice = std::move(voice);
			zone.gain = z.gain;
			zone.pan = z.pan;
			zone.delaySec = z.delaySec;
			zone.holdSec = z.holdSec;
			zone.rootKey = z.root;
			zone.scaleTuning = z.keytrack;
			if (z.cutoffHz > 0.0f && z.cutoffHz < 20000.0f)
			{
				zone.filterHz = z.cutoffHz;
				zone.filterQ = z.resonanceDb;
				zone.filterFcCents = static_cast<int>(std::lround(1200.0 * std::log2(static_cast<double>(z.cutoffHz) / 8.176)));
				zone.filterQCb = static_cast<int>(std::lround(z.resonanceDb * 10.0f));
			}
			zone.seqLength = z.seqLength;
			zone.seqPosition = z.seqPosition;
			zone.group = z.group;
			zone.offBy = z.offBy;
			zone.oneShot = z.oneShot;
			zone.modulators = {{0x020E, sf2_mod::GEN_FINE_TUNE, 12700, 0x0010, 0}};
			out.addZone(std::move(zone));
		}
		return out;
	}

private:
	struct SampleData { std::vector<float> samples; std::uint32_t rate = 44100; };

	struct RawZone
	{
		std::shared_ptr<const SampleData> sample;
		std::size_t offset = 0, end = 0;   ///< 使う範囲 (end が 0 なら最後まで)
		int keyLo = 0, keyHi = 127, velLo = 0, velHi = 127;
		int root = 60, transpose = 0; float tuneCents = 0.0f;
		float keytrack = 1.0f;
		bool looped = false, oneShot = false; std::size_t loopStart = 0, loopEnd = 0;
		SampleInstrument::Adsr adsr; float gain = 1.0f; float pan = 0.0f;
		float delaySec = 0.0f, holdSec = 0.0f;
		float cutoffHz = 0.0f, resonanceDb = 0.0f;
		int seqLength = 1, seqPosition = 1, group = 0, offBy = 0;
	};
	using Map = std::map<std::string, std::string>;

	/// @brief 読んで鳴らす opcode。これ以外は warnings に残す
	[[nodiscard]] static const std::set<std::string>& supported()
	{
		static const std::set<std::string> S = {
			"sample", "default_path", "lokey", "hikey", "key", "pitch_keycenter", "pitch_keytrack", "lovel", "hivel",
			"loop_mode", "loopmode", "loop_start", "loopstart", "loop_end", "loopend",
			"ampeg_delay", "ampeg_attack", "ampeg_hold", "ampeg_decay", "ampeg_sustain", "ampeg_release",
			"cutoff", "resonance", "fil_type", "filtype", "seq_length", "seq_position", "group", "off_by", "offby",
			"tune", "transpose", "volume", "pan", "offset", "end", "trigger",
		};
		return S;
	}

	/// @brief 意味を持たない付属情報 (警告しない)
	[[nodiscard]] static bool isInformational(const std::string& key)
	{
		return key.rfind("label_", 0) == 0 || key.rfind("set_cc", 0) == 0 || key.rfind("hint_", 0) == 0
			|| key == "region_label" || key == "group_label" || key == "master_label" || key == "global_label"
			|| key == "sw_label" || key == "sw_note" || key == "note_offset" || key == "octave_offset";
	}

	void noteUnsupported(const std::string& name)
	{
		++m_unsupported[name];
	}

	static std::string stripComments(const std::string& text)
	{
		std::string out; out.reserve(text.size());
		for (std::size_t i = 0; i < text.size(); ++i)
		{
			if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')
			{ while (i < text.size() && text[i] != '\n') ++i; out.push_back('\n'); }
			else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*')
			{ i += 2; while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) ++i; ++i; }
			else out.push_back(text[i]);
		}
		return out;
	}

	/// @brief #define $名前 値 と #include "ファイル" を展開する (include は深さ 8 まで)
	std::string preprocess(const std::string& text, const std::string& baseDir, int depth)
	{
		std::string body;
		std::istringstream in(text);
		std::string line;
		while (std::getline(in, line))
		{
			const std::size_t at = line.find_first_not_of(" \t\r");
			if (at != std::string::npos && line[at] == '#')
			{
				std::istringstream ls(line.substr(at + 1));
				std::string directive; ls >> directive;
				if (directive == "define")
				{
					std::string name, value; ls >> name; std::getline(ls, value);
					const auto b = value.find_first_not_of(" \t\r");
					const auto e = value.find_last_not_of(" \t\r");
					m_defines[name] = (b == std::string::npos) ? "" : value.substr(b, e - b + 1);
					continue;
				}
				if (directive == "include")
				{
					const auto q1 = line.find('"');
					const auto q2 = (q1 == std::string::npos) ? q1 : line.find('"', q1 + 1);
					if (q2 == std::string::npos || depth >= 8)
					{
						m_warnings.push_back("#include を読めません: " + line);
						continue;
					}
					std::string rel = line.substr(q1 + 1, q2 - q1 - 1);
					std::replace(rel.begin(), rel.end(), '\\', '/');
					std::ifstream ifs((std::filesystem::path(baseDir) / rel).string(), std::ios::binary);
					if (!ifs)
					{
						m_warnings.push_back("#include '" + rel + "' を開けません");
						continue;
					}
					std::stringstream ss; ss << ifs.rdbuf();
					body += preprocess(stripComments(ss.str()), baseDir, depth + 1) + "\n";
					continue;
				}
			}
			body += line + "\n";
		}
		if (depth == 0 && !m_defines.empty())
		{
			// 長い名前から置き換える ($A と $AB が混ざらないように)
			std::vector<std::pair<std::string, std::string>> list(m_defines.begin(), m_defines.end());
			std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
			for (const auto& [name, value] : list)
			{
				for (std::size_t p = body.find(name); p != std::string::npos; p = body.find(name, p + value.size()))
				{
					body.replace(p, name.size(), value);
				}
			}
		}
		return body;
	}

	static std::vector<std::string> tokenize(const std::string& text)
	{
		std::vector<std::string> toks;
		std::string cur;
		for (char c : text)
		{
			if (std::isspace(static_cast<unsigned char>(c)))
			{ if (!cur.empty()) { toks.push_back(cur); cur.clear(); } }
			else cur.push_back(c);
		}
		if (!cur.empty()) toks.push_back(cur);
		return toks;
	}

	// global→master→group→region の順に上書きしたマージ済みマップを返す。
	static Map merge(const std::vector<const Map*>& levels)
	{
		Map m;
		for (const Map* level : levels)
		{
			for (const auto& [k, v] : *level) m[k] = v;
		}
		return m;
	}

	static std::string get(const Map& m, const std::string& key, const std::string& def = "")
	{
		const auto it = m.find(key);
		return it == m.end() ? def : it->second;
	}

	/// @brief 別名のどちらかの値を探す
	static std::string get2(const Map& m, const std::string& a, const std::string& b, const std::string& def = "")
	{
		const auto it = m.find(a);
		return it != m.end() ? it->second : get(m, b, def);
	}

	// SFZ のキー指定（ノート名 c4=60 / 整数）を MIDI ノート番号へ。
	static int parseKey(const std::string& s, int def)
	{
		if (s.empty()) return def;
		if (std::isdigit(static_cast<unsigned char>(s[0])) || s[0] == '-' || s[0] == '+')
		{ try { return std::stoi(s); } catch (...) { return def; } }
		static const std::map<char, int> kBase = {{'c',0},{'d',2},{'e',4},{'f',5},{'g',7},{'a',9},{'b',11}};
		const auto it = kBase.find(static_cast<char>(std::tolower(static_cast<unsigned char>(s[0]))));
		if (it == kBase.end()) return def;
		int note = it->second, i = 1, acc = 0;
		while (i < static_cast<int>(s.size()) && (s[i] == '#' || s[i] == '+')) { ++acc; ++i; }
		while (i < static_cast<int>(s.size()) && (s[i] == 'b' || s[i] == '-')) { --acc; ++i; }
		int octave = def / 12 - 1;
		try { octave = std::stoi(s.substr(i)); } catch (...) {}
		return note + acc + (octave + 1) * 12;
	}

	static float getFloat(const Map& m, const std::string& key, float def)
	{
		const auto it = m.find(key);
		if (it == m.end()) return def;
		try { return std::stof(it->second); } catch (...) { return def; }
	}

	static int getInt(const Map& m, const std::string& key, int def)
	{
		const auto it = m.find(key);
		if (it == m.end()) return def;
		try { return std::stoi(it->second); } catch (...) { return def; }
	}

	static std::string lowerCase(std::string s)
	{
		for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}

	/// @brief サンプルのファイルを読む (同じファイルは 1 回だけ)。.ogg は Vorbis、それ以外は WAV
	std::shared_ptr<const SampleData> loadSample(const std::string& full)
	{
		const auto cached = m_samples.find(full);
		if (cached != m_samples.end()) return cached->second;
		auto data = std::make_shared<SampleData>();
		bool ok = false;
		const std::string ext = lowerCase(std::filesystem::path(full).extension().string());
		if (ext == ".ogg")
		{
			std::ifstream ifs(full, std::ios::binary);
			std::vector<std::uint8_t> buf((std::istreambuf_iterator<char>(ifs)), {});
			std::vector<std::int16_t> pcm;
			int rate = 0;
			ok = !buf.empty() && sf3::decodeVorbis(buf.data(), buf.size(), pcm, &rate);
			if (ok)
			{
				data->samples.resize(pcm.size());
				for (std::size_t i = 0; i < pcm.size(); ++i) data->samples[i] = static_cast<float>(pcm[i]) / 32768.0f;
				data->rate = static_cast<std::uint32_t>(rate);
			}
		}
		else
		{
			auto wav = WavReader::floatFromFile(full);
			ok = wav.ok;
			if (ok) { data->samples = std::move(wav.samples); data->rate = wav.sampleRate; }
		}
		std::shared_ptr<const SampleData> result = ok ? data : nullptr;
		m_samples[full] = result;
		return result;
	}

	void buildZone(const Map& z, const Map& control)
	{
		const std::string sample = get(z, "sample");
		if (sample.empty()) return;

		for (const auto& [key, value] : z)
		{
			static_cast<void>(value);
			if (supported().count(key) == 0 && !isInformational(key)) noteUnsupported(key);
		}
		const std::string trigger = get(z, "trigger", "attack");
		if (trigger != "attack")
		{
			m_warnings.push_back("trigger=" + trigger + " の region ('" + sample + "') は鳴らしません (attack だけ対応)");
			return;
		}

		// パス解決: baseDir / default_path / sample（区切りは正規化）。
		std::string rel = get(control, "default_path") + sample;
		std::replace(rel.begin(), rel.end(), '\\', '/');
		std::filesystem::path full = m_baseDir.empty() ? std::filesystem::path(rel)
		                                               : std::filesystem::path(m_baseDir) / rel;
		const auto loaded = loadSample(full.string());
		if (!loaded)
		{
			if (m_error.empty()) m_error = "cannot read sample: " + full.string();
			m_warnings.push_back("サンプル '" + full.string() + "' を読めないので、その region は鳴らしません");
			return;
		}

		RawZone rz;
		rz.sample = loaded;

		const bool hasKey = z.count("key") != 0;
		const int key = parseKey(get(z, "key"), 60);
		rz.root = parseKey(get(z, "pitch_keycenter"), hasKey ? key : 60);
		rz.keyLo = parseKey(get(z, "lokey"), hasKey ? key : 0);
		rz.keyHi = parseKey(get(z, "hikey"), hasKey ? key : 127);
		rz.velLo = getInt(z, "lovel", 0);
		rz.velHi = getInt(z, "hivel", 127);
		rz.transpose = getInt(z, "transpose", 0);
		rz.tuneCents = getFloat(z, "tune", 0.0f);
		rz.keytrack = getFloat(z, "pitch_keytrack", 100.0f) / 100.0f;
		rz.offset = static_cast<std::size_t>(std::max(0, getInt(z, "offset", 0)));
		rz.end = static_cast<std::size_t>(std::max(0, getInt(z, "end", 0)));

		const std::string mode = get2(z, "loop_mode", "loopmode");
		rz.looped = (mode == "loop_continuous" || mode == "loop_sustain");
		rz.oneShot = (mode == "one_shot");
		rz.loopStart = static_cast<std::size_t>(std::max(0, getInt(z, "loop_start", getInt(z, "loopstart", 0))));
		rz.loopEnd = static_cast<std::size_t>(std::max(0, getInt(z, "loop_end", getInt(z, "loopend",
			static_cast<int>(loaded->samples.size() > 0 ? loaded->samples.size() - 1 : 0)))));

		// ampeg_*（秒。クリック回避のため最小値を確保）。sustain は % → 0..1。
		rz.delaySec = std::max(0.0f, getFloat(z, "ampeg_delay", 0.0f));
		rz.holdSec = std::max(0.0f, getFloat(z, "ampeg_hold", 0.0f));
		rz.adsr.attack  = std::max(0.0005f, getFloat(z, "ampeg_attack", 0.001f));
		rz.adsr.decay   = std::max(0.0f, getFloat(z, "ampeg_decay", 0.0f));
		rz.adsr.sustain = std::clamp(getFloat(z, "ampeg_sustain", 100.0f) / 100.0f, 0.0f, 1.0f);
		rz.adsr.release = std::max(0.005f, getFloat(z, "ampeg_release", 0.05f));

		const float volDb = getFloat(z, "volume", 0.0f);
		rz.gain = std::clamp(std::pow(10.0f, volDb / 20.0f), 0.0f, 1.0f);
		rz.pan = std::clamp(getFloat(z, "pan", 0.0f) / 100.0f, -1.0f, 1.0f);

		// フィルターは低域通過だけ (fil_type の既定は lpf_2p)。別の種類なら掛けない
		const std::string filter = get2(z, "fil_type", "filtype", "lpf_2p");
		if (z.count("cutoff") != 0)
		{
			if (filter == "lpf_2p" || filter == "lpf_1p")
			{
				rz.cutoffHz = getFloat(z, "cutoff", 0.0f);
				rz.resonanceDb = std::clamp(getFloat(z, "resonance", 0.0f), 0.0f, 40.0f);
			}
			else
			{
				m_warnings.push_back("fil_type=" + filter + " は対応していないので、cutoff を掛けません (lpf_1p と lpf_2p だけ)");
			}
		}

		rz.seqLength = std::max(1, getInt(z, "seq_length", 1));
		rz.seqPosition = std::clamp(getInt(z, "seq_position", 1), 1, rz.seqLength);
		rz.group = std::max(0, getInt(z, "group", 0));
		rz.offBy = std::max(0, getInt(z, "off_by", getInt(z, "offby", 0)));

		m_zones.push_back(std::move(rz));
	}

	std::string m_error;
	std::string m_baseDir;
	std::vector<RawZone> m_zones;
	std::vector<std::string> m_warnings;
	std::map<std::string, int> m_unsupported;
	std::map<std::string, std::shared_ptr<const SampleData>> m_samples;
	std::map<std::string, std::string> m_defines;
};

} // namespace mitiru_mml
