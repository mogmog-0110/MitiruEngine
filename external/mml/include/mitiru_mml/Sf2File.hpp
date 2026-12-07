#pragma once
/// @file Sf2File.hpp
/// @brief SoundFont 2 (.sf2) ローダ — 再生サブセット。
/// @details RIFF('sfbk') を解析し、preset→instrument→sample のジェネレータ階層から
///          鍵域 / ベロシティゾーン・ルートキー・ループ・アンプ ADSR・チューニング・減衰を
///          抽出して MultiSampleInstrument を構築する(#9)。modulator と LFO は Zone に読むだけで、
///          鳴らすのは SamplerDevice の mods=on のとき。
///          24bit サンプル (sdta の sm24) があれば 24bit のまま float に直す。SF3 (サンプルが Ogg Vorbis の SF2。
///          shdr の種類の 0x10 が立つサンプル) は、ロード時に 16bit へ展開してメモリに置く。展開後の大きさに上限がある。
///
/// @code
/// mitiru_mml::Sf2File sf;
/// if (sf.loadFile("piano.sf2")) {
///     auto inst = sf.buildInstrument(0, 44100);   // 先頭プリセット → マルチサンプル楽器
///     auto note = inst.renderNote(60, 100, 18000, 22050, 1.0f); // C4
/// }
/// @endcode

#include <mitiru_mml/MmlTypes.hpp>
#include <mitiru_mml/MultiSampleInstrument.hpp>
#include <mitiru_mml/Sf3Decoder.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief SoundFont 2 ローダ（再生サブセット）
class Sf2File
{
public:
	/// @brief プリセットの識別情報。
	struct PresetInfo { std::string name; int bank = 0; int program = 0; };

	[[nodiscard]] bool loadFile(const std::string& path)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) { m_error = "cannot open file"; return false; }
		std::vector<std::uint8_t> buf((std::istreambuf_iterator<char>(ifs)), {});
		return loadFromMemory(buf.data(), buf.size());
	}

	/// @brief メモリ上の SF2 バイト列を解析する。
	[[nodiscard]] bool loadFromMemory(const std::uint8_t* data, std::size_t size)
	{
		reset();
		if (!data || size < 12) { m_error = "too small"; return false; }
		if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "sfbk", 4) != 0)
		{ m_error = "not a RIFF/sfbk"; return false; }

		const std::uint32_t riffSize = rd32(data + 4);
		const std::uint8_t* end = data + std::min<std::size_t>(size, 8 + riffSize);
		const std::uint8_t* p = data + 12;
		while (p + 8 <= end)
		{
			const std::uint32_t csize = rd32(p + 4);
			const std::uint8_t* body = p + 8;
			if (body + csize > end) break;
			if (std::memcmp(p, "LIST", 4) == 0 && csize >= 4)
			{
				if (std::memcmp(body, "sdta", 4) == 0) parseSdta(body + 4, body + csize);
				else if (std::memcmp(body, "pdta", 4) == 0) parsePdta(body + 4, body + csize);
			}
			p = body + csize + (csize & 1); // 奇数サイズは 1 バイトパディング
		}
		if (m_presetHeaders.size() < 2 || m_insts.size() < 2 || m_shdr.empty())
		{ m_error = "incomplete pdta"; return false; }
		const bool ok = finishSamples();
		m_smplSrc = nullptr;
		m_sm24Src = nullptr;
		return ok;
	}

	/// @brief SF3 を展開したあとの PCM の上限 (バイト)。既定は 1 GiB。loadFile より前に決める
	void setMaxDecodedBytes(std::size_t bytes) noexcept { m_maxDecodedBytes = bytes; }

	/// @brief サンプルが 24bit (sm24 がある) か
	[[nodiscard]] bool has24bit() const noexcept { return !m_sm24.empty(); }

	/// @brief SF3 として Ogg Vorbis を展開したサンプルの数
	[[nodiscard]] int decodedVorbisCount() const noexcept { return m_vorbisCount; }

	/// @brief 展開後の PCM のバイト数 (16bit の smpl の分。sm24 は含めない)
	[[nodiscard]] std::size_t sampleBytes() const noexcept { return m_smpl.size() * sizeof(std::int16_t); }

	[[nodiscard]] bool valid() const noexcept { return m_presetHeaders.size() >= 2; }
	[[nodiscard]] const std::string& error() const noexcept { return m_error; }

	/// @brief 実プリセット数（終端 EOP レコードを除く）。
	[[nodiscard]] int presetCount() const noexcept
	{
		return m_presetHeaders.empty() ? 0 : static_cast<int>(m_presetHeaders.size()) - 1;
	}

	[[nodiscard]] PresetInfo presetInfo(int index) const
	{
		if (index < 0 || index >= presetCount()) return {};
		const auto& h = m_presetHeaders[static_cast<std::size_t>(index)];
		return {h.name, h.bank, h.program};
	}

	/// @brief バンクとプログラム番号からプリセットを探す
	/// @return 実プリセット番号。無ければ -1
	[[nodiscard]] int findPreset(int bank, int program) const noexcept
	{
		for (int i = 0; i < presetCount(); ++i)
		{
			const auto& h = m_presetHeaders[static_cast<std::size_t>(i)];
			if (h.bank == bank && h.program == program) return i;
		}
		return -1;
	}

	/// @brief プリセットからマルチサンプル楽器を構築する。
	/// @param presetIndex 実プリセット番号（0..presetCount()-1）
	/// @param outputRate 出力サンプルレート
	[[nodiscard]] MultiSampleInstrument buildInstrument(int presetIndex, std::uint32_t outputRate) const
	{
		MultiSampleInstrument out;
		if (presetIndex < 0 || presetIndex >= presetCount()) return out;

		const auto& ph = m_presetHeaders[static_cast<std::size_t>(presetIndex)];
		const auto& phNext = m_presetHeaders[static_cast<std::size_t>(presetIndex) + 1];
		Gens presetGlobal = presetOffsets(); // プリセットのグローバルゾーン（既定値）

		for (std::size_t b = ph.bagNdx; b + 1 < m_pbag.size() && b < phNext.bagNdx; ++b)
		{
			Gens pg = presetGlobal;
			const bool hasInst = parseGens(m_pgen, m_pbag[b].genNdx, m_pbag[b + 1].genNdx, pg);
			applyBagMods(m_pmod, m_pbag[b].modNdx, m_pbag[b + 1].modNdx, pg.mods);
			if (!hasInst)
			{
				if (b == ph.bagNdx) presetGlobal = pg; // グローバルゾーン
				continue;
			}
			resolveInstrument(pg.instrument, pg, outputRate, out);
		}
		return out;
	}

private:
	// ── 生レコード ───────────────────────────────────────────
	struct PHdr { std::string name; std::uint16_t program = 0, bank = 0, bagNdx = 0; };
	struct Bag  { std::uint16_t genNdx = 0, modNdx = 0; };
	struct Gen  { std::uint16_t oper = 0; std::uint16_t amount = 0; };
	struct Inst { std::string name; std::uint16_t bagNdx = 0; };
	struct Shdr { std::string name; std::uint32_t start = 0, end = 0, startloop = 0, endloop = 0, rate = 0;
	              std::uint8_t pitch = 60; std::int8_t corr = 0; std::uint16_t link = 0, type = 1; };

	// ── 解決済みジェネレータ集合 ─────────────────────────────
	struct Gens
	{
		int keyLo = 0, keyHi = 127, velLo = 0, velHi = 127;
		int sampleID = -1, instrument = -1, rootOverride = -1;
		int coarseTune = 0, fineTune = 0, sampleModes = 0, initialAtten = 0;
		int attackTc = -12000, decayTc = -12000, releaseTc = -12000, sustainCb = 0;
		int startOff = 0, endOff = 0, loopStartOff = 0, loopEndOff = 0;
		int pan = 0, filterFc = 13500, filterQ = 0, delayTc = -12000, holdTc = -12000;
		int exclusive = 0, scaleTune = 100;
		int vibToPitch = 0, modToPitch = 0, modToFc = 0, modToVolCb = 0;
		int delayModLfo = -12000, freqModLfo = 0, delayVibLfo = -12000, freqVibLfo = 0;
		int modEnvToPitch = 0, modEnvToFc = 0;
		int modEnvDelay = -12000, modEnvAttack = -12000, modEnvHold = -12000, modEnvDecay = -12000, modEnvSustain = 0, modEnvRelease = -12000;
		int keyToModEnvHold = 0, keyToModEnvDecay = 0;
		std::vector<Sf2Modulator> mods;
	};

	/// @brief プリセット側のジェネレータは、インストゥルメント側の値に足す差分なので、時間などの既定値は 0
	/// SamplerDevice 用の音量は、initialAttenuation を仕様の値の 0.4 倍だけ下げる (実機 (E-mu) の音量に合わせる扱い)。SampleSequencer の経路の gain は仕様どおり
	static constexpr float ATTENUATION_SCALE = 0.4f;

	static Gens presetOffsets()
	{
		Gens g;
		g.attackTc = g.decayTc = g.releaseTc = 0;
		g.filterFc = g.delayTc = g.holdTc = 0;
		g.scaleTune = 0;
		g.delayModLfo = g.delayVibLfo = 0;
		g.modEnvDelay = g.modEnvAttack = g.modEnvHold = g.modEnvDecay = g.modEnvRelease = 0;
		return g;
	}

	void reset()
	{
		m_error.clear(); m_smpl.clear(); m_sm24.clear(); m_vorbisCount = 0;
		m_smplSrc = nullptr; m_smplBytes = 0; m_sm24Src = nullptr; m_sm24Bytes = 0;
		m_presetHeaders.clear(); m_pbag.clear(); m_pgen.clear();
		m_insts.clear(); m_ibag.clear(); m_igen.clear(); m_shdr.clear();
		m_pmod.clear(); m_imod.clear();
	}

	// ── リトルエンディアン読み出し ──────────────────────────
	static std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
	static std::uint32_t rd32(const std::uint8_t* p)
	{ return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
	         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }
	static std::int16_t rds16(const std::uint8_t* p) { return static_cast<std::int16_t>(rd16(p)); }
	static std::string rdName(const std::uint8_t* p, std::size_t n)
	{
		std::size_t len = 0; while (len < n && p[len] != 0) ++len;
		return std::string(reinterpret_cast<const char*>(p), len);
	}

	/// @brief smpl と sm24 は場所だけ覚える (SF3 かどうかは shdr を読むまで分からないので、finishSamples で解く)
	void parseSdta(const std::uint8_t* begin, const std::uint8_t* end)
	{
		const std::uint8_t* p = begin;
		while (p + 8 <= end)
		{
			const std::uint32_t csize = rd32(p + 4);
			const std::uint8_t* body = p + 8;
			if (body + csize > end) break;
			if (std::memcmp(p, "smpl", 4) == 0) { m_smplSrc = body; m_smplBytes = csize; }
			else if (std::memcmp(p, "sm24", 4) == 0) { m_sm24Src = body; m_sm24Bytes = csize; }
			p = body + csize + (csize & 1);
		}
	}

	static constexpr std::uint16_t SAMPLE_TYPE_VORBIS = 0x10;

	/// @brief 覚えた smpl と sm24 を m_smpl と m_sm24 にする。圧縮したサンプルがあれば、全部を 16bit の 1 本にまとめて shdr の位置を付け替える
	[[nodiscard]] bool finishSamples()
	{
		const bool compressed = std::any_of(m_shdr.begin(), m_shdr.end(),
			[](const Shdr& h) { return (h.type & SAMPLE_TYPE_VORBIS) != 0; });
		if (!compressed)
		{
			const std::size_t n = m_smplBytes / 2;
			m_smpl.resize(n);
			for (std::size_t i = 0; i < n; ++i) m_smpl[i] = rds16(m_smplSrc + i * 2);
			// 仕様では sm24 は smpl と同じ数のバイト。足りなければ 16bit のまま読む
			if (n > 0 && m_sm24Src != nullptr && m_sm24Bytes >= n) m_sm24.assign(m_sm24Src, m_sm24Src + n);
			return true;
		}
		return expandCompressed();
	}

	/// @brief SF3: 圧縮したサンプルを展開して並べ直す。圧縮した物の start と end はバイト位置、ループは展開後のサンプルの先頭からの位置
	[[nodiscard]] bool expandCompressed()
	{
		std::vector<Shdr> headers = m_shdr;
		std::vector<std::int16_t> pcm;
		std::vector<std::int16_t> piece;
		for (std::size_t i = 0; i < headers.size(); ++i)
		{
			Shdr& h = headers[i];
			if (h.end <= h.start) continue;
			const bool vorbis = (h.type & SAMPLE_TYPE_VORBIS) != 0;
			const std::size_t unit = vorbis ? 1 : 2;
			if (m_smplSrc == nullptr || static_cast<std::uint64_t>(h.end) * unit > m_smplBytes)
			{
				h.start = h.end = 0;
				continue;
			}
			piece.clear();
			if (vorbis)
			{
				if (!sf3::decodeVorbis(m_smplSrc + h.start, h.end - h.start, piece))
				{
					m_error = "SF3 sample " + std::to_string(i) + " (" + h.name + "): cannot decode Vorbis";
					return false;
				}
				++m_vorbisCount;
			}
			else
			{
				for (std::uint32_t k = h.start; k < h.end; ++k) piece.push_back(rds16(m_smplSrc + static_cast<std::size_t>(k) * 2));
			}
			if ((pcm.size() + piece.size()) * sizeof(std::int16_t) > m_maxDecodedBytes)
			{
				m_error = "SF3 decoded size exceeds limit (" + std::to_string(m_maxDecodedBytes / (1024 * 1024)) + " MiB)";
				return false;
			}
			const auto newStart = static_cast<long long>(pcm.size());
			pcm.insert(pcm.end(), piece.begin(), piece.end());
			const auto newEnd = static_cast<long long>(pcm.size());
			// 圧縮したサンプルのループは先頭からの位置。圧縮していない物は、元の smpl の中の絶対位置から先頭を引く
			const auto relocate = [&](std::uint32_t loop) -> std::uint32_t
			{
				const long long rel = vorbis ? static_cast<long long>(loop) : static_cast<long long>(loop) - static_cast<long long>(h.start);
				return static_cast<std::uint32_t>(std::clamp(newStart + rel, newStart, newEnd));
			};
			h.startloop = relocate(h.startloop);
			h.endloop = relocate(h.endloop);
			h.start = static_cast<std::uint32_t>(newStart);
			h.end = static_cast<std::uint32_t>(newEnd);
			h.type = static_cast<std::uint16_t>(h.type & ~SAMPLE_TYPE_VORBIS);
		}
		m_shdr = std::move(headers);
		m_smpl = std::move(pcm);
		return true;
	}

	void parsePdta(const std::uint8_t* begin, const std::uint8_t* end)
	{
		const std::uint8_t* p = begin;
		while (p + 8 <= end)
		{
			const std::uint32_t csize = rd32(p + 4);
			const std::uint8_t* body = p + 8;
			if (body + csize > end) break;
			if (std::memcmp(p, "phdr", 4) == 0) parsePhdr(body, csize);
			else if (std::memcmp(p, "pbag", 4) == 0) parseBags(body, csize, m_pbag);
			else if (std::memcmp(p, "pgen", 4) == 0) parseGenChunk(body, csize, m_pgen);
			else if (std::memcmp(p, "pmod", 4) == 0) parseModChunk(body, csize, m_pmod);
			else if (std::memcmp(p, "imod", 4) == 0) parseModChunk(body, csize, m_imod);
			else if (std::memcmp(p, "inst", 4) == 0) parseInst(body, csize);
			else if (std::memcmp(p, "ibag", 4) == 0) parseBags(body, csize, m_ibag);
			else if (std::memcmp(p, "igen", 4) == 0) parseGenChunk(body, csize, m_igen);
			else if (std::memcmp(p, "shdr", 4) == 0) parseShdr(body, csize);
			p = body + csize + (csize & 1);
		}
	}

	void parsePhdr(const std::uint8_t* p, std::uint32_t size)
	{
		for (std::uint32_t o = 0; o + 38 <= size; o += 38)
		{
			const std::uint8_t* r = p + o;
			m_presetHeaders.push_back({rdName(r, 20), rd16(r + 20), rd16(r + 22), rd16(r + 24)});
		}
	}

	static void parseBags(const std::uint8_t* p, std::uint32_t size, std::vector<Bag>& out)
	{
		for (std::uint32_t o = 0; o + 4 <= size; o += 4)
			out.push_back({rd16(p + o), rd16(p + o + 2)});
	}

	static void parseGenChunk(const std::uint8_t* p, std::uint32_t size, std::vector<Gen>& out)
	{
		for (std::uint32_t o = 0; o + 4 <= size; o += 4)
			out.push_back({rd16(p + o), rd16(p + o + 2)});
	}

	static void parseModChunk(const std::uint8_t* p, std::uint32_t size, std::vector<Sf2Modulator>& out)
	{
		for (std::uint32_t o = 0; o + 10 <= size; o += 10)
			out.push_back({rd16(p + o), rd16(p + o + 2), rds16(p + o + 4), rd16(p + o + 6), rd16(p + o + 8)});
	}

	/// @brief バッグのモジュレーターを足す。同じ識別のものは置き換える
	static void applyBagMods(const std::vector<Sf2Modulator>& table, std::uint16_t begin, std::uint16_t end,
	                         std::vector<Sf2Modulator>& out)
	{
		for (std::size_t i = begin; i < end && i < table.size(); ++i)
			sf2_mod::overrideModulator(out, table[i]);
	}

	void parseInst(const std::uint8_t* p, std::uint32_t size)
	{
		for (std::uint32_t o = 0; o + 22 <= size; o += 22)
			m_insts.push_back({rdName(p + o, 20), rd16(p + o + 20)});
	}

	void parseShdr(const std::uint8_t* p, std::uint32_t size)
	{
		for (std::uint32_t o = 0; o + 46 <= size; o += 46)
		{
			const std::uint8_t* r = p + o;
			Shdr s;
			s.name = rdName(r, 20);
			s.start = rd32(r + 20); s.end = rd32(r + 24);
			s.startloop = rd32(r + 28); s.endloop = rd32(r + 32);
			s.rate = rd32(r + 36); s.pitch = r[40];
			s.corr = static_cast<std::int8_t>(r[41]); s.link = rd16(r + 42); s.type = rd16(r + 44);
			m_shdr.push_back(s);
		}
	}

	/// @brief ジェネレータ列を base に適用する。'instrument' か 'sampleID' があれば true。
	static bool parseGens(const std::vector<Gen>& gens, std::uint16_t begin, std::uint16_t end, Gens& g)
	{
		bool terminal = false;
		for (std::size_t i = begin; i < end && i < gens.size(); ++i)
			terminal |= applyGen(gens[i].oper, gens[i].amount, g);
		return terminal;
	}

	/// @brief 1 ジェネレータを適用。'instrument'(41) / 'sampleID'(53) なら true を返す。
	static bool applyGen(std::uint16_t oper, std::uint16_t amount, Gens& g)
	{
		const int lo = amount & 0xFF, hi = (amount >> 8) & 0xFF;
		const int s = static_cast<int>(static_cast<std::int16_t>(amount));
		switch (oper)
		{
		case 0:  g.startOff += s; break;          // startAddrsOffset
		case 1:  g.endOff += s; break;            // endAddrsOffset
		case 2:  g.loopStartOff += s; break;      // startloopAddrsOffset
		case 3:  g.loopEndOff += s; break;        // endloopAddrsOffset
		case 4:  g.startOff += s * 32768; break;  // startAddrsCoarseOffset
		case 5:  g.modToPitch = s; break;         // modLfoToPitch
		case 6:  g.vibToPitch = s; break;         // vibLfoToPitch
		case 7:  g.modEnvToPitch = s; break;      // modEnvToPitch
		case 8:  g.filterFc = s; break;           // initialFilterFc (絶対セント)
		case 9:  g.filterQ = s; break;            // initialFilterQ (センチベル)
		case 10: g.modToFc = s; break;            // modLfoToFilterFc
		case 11: g.modEnvToFc = s; break;         // modEnvToFilterFc
		case 13: g.modToVolCb = s; break;         // modLfoToVolume
		case 17: g.pan = s; break;                // pan (0.1% 単位。-500 が左端)
		case 21: g.delayModLfo = s; break;        // delayModLFO
		case 22: g.freqModLfo = s; break;         // freqModLFO
		case 23: g.delayVibLfo = s; break;        // delayVibLFO
		case 24: g.freqVibLfo = s; break;         // freqVibLFO
		case 25: g.modEnvDelay = s; break;        // delayModEnv
		case 26: g.modEnvAttack = s; break;       // attackModEnv
		case 27: g.modEnvHold = s; break;         // holdModEnv
		case 28: g.modEnvDecay = s; break;        // decayModEnv
		case 29: g.modEnvSustain = s; break;      // sustainModEnv (0.1% の下がり幅)
		case 30: g.modEnvRelease = s; break;      // releaseModEnv
		case 31: g.keyToModEnvHold = s; break;    // keynumToModEnvHold
		case 32: g.keyToModEnvDecay = s; break;   // keynumToModEnvDecay
		case 33: g.delayTc = s; break;            // delayVolEnv
		case 34: g.attackTc = s; break;           // attackVolEnv (timecents)
		case 35: g.holdTc = s; break;             // holdVolEnv
		case 36: g.decayTc = s; break;            // decayVolEnv
		case 37: g.sustainCb = s; break;          // sustainVolEnv (centibels of attenuation)
		case 38: g.releaseTc = s; break;          // releaseVolEnv
		case 41: g.instrument = amount; return true;  // instrument index
		case 43: g.keyLo = lo; g.keyHi = hi; break;   // keyRange
		case 44: g.velLo = lo; g.velHi = hi; break;   // velRange
		case 45: g.loopStartOff += s * 32768; break;  // startloopAddrsCoarseOffset
		case 48: g.initialAtten = s; break;           // initialAttenuation (centibels)
		case 50: g.loopEndOff += s * 32768; break;    // endloopAddrsCoarseOffset
		case 51: g.coarseTune = s; break;             // coarseTune (semitones)
		case 52: g.fineTune = s; break;               // fineTune (cents)
		case 53: g.sampleID = amount; return true;    // sampleID
		case 54: g.sampleModes = amount; break;       // sampleModes (0=none,1/3=loop)
		case 56: g.scaleTune = s; break;              // scaleTuning (セント/鍵)
		case 57: g.exclusive = amount; break;         // exclusiveClass
		case 58: g.rootOverride = amount; break;      // overridingRootKey
		default: break;
		}
		return false;
	}

	void resolveInstrument(int instIndex, const Gens& presetFilter,
	                       std::uint32_t outputRate, MultiSampleInstrument& out) const
	{
		if (instIndex < 0 || instIndex + 1 >= static_cast<int>(m_insts.size())) return;
		const auto& inst = m_insts[static_cast<std::size_t>(instIndex)];
		const auto& instNext = m_insts[static_cast<std::size_t>(instIndex) + 1];
		Gens instGlobal;

		for (std::size_t b = inst.bagNdx; b + 1 < m_ibag.size() && b < instNext.bagNdx; ++b)
		{
			Gens zg = instGlobal;
			const bool hasSample = parseGens(m_igen, m_ibag[b].genNdx, m_ibag[b + 1].genNdx, zg);
			applyBagMods(m_imod, m_ibag[b].modNdx, m_ibag[b + 1].modNdx, zg.mods);
			if (!hasSample)
			{
				if (b == inst.bagNdx) instGlobal = zg; // インストグローバルゾーン
				continue;
			}
			addZoneFromGens(zg, presetFilter, outputRate, out);
		}
	}

	void addZoneFromGens(const Gens& zg, const Gens& presetFilter,
	                     std::uint32_t outputRate, MultiSampleInstrument& out) const
	{
		if (zg.sampleID < 0 || zg.sampleID >= static_cast<int>(m_shdr.size())) return;
		const Shdr& sh = m_shdr[static_cast<std::size_t>(zg.sampleID)];
		if (sh.end <= sh.start || sh.end > m_smpl.size()) return;

		// 鍵域・ベロシティ範囲はプリセットフィルタと積集合をとる。
		const int keyLo = std::max(zg.keyLo, presetFilter.keyLo);
		const int keyHi = std::min(zg.keyHi, presetFilter.keyHi);
		const int velLo = std::max(zg.velLo, presetFilter.velLo);
		const int velHi = std::min(zg.velHi, presetFilter.velHi);
		if (keyLo > keyHi || velLo > velHi) return;

		// サンプル抽出（オフセットジェネレータを反映）。
		const std::size_t start = clampIdx(static_cast<long long>(sh.start) + zg.startOff, m_smpl.size());
		const std::size_t fin   = clampIdx(static_cast<long long>(sh.end)   + zg.endOff, m_smpl.size());
		if (fin <= start) return;
		const bool deep = !m_sm24.empty();
		PcmBuffer pcm;
		if (!deep)
		{
			pcm.assign(m_smpl.begin() + static_cast<std::ptrdiff_t>(start), m_smpl.begin() + static_cast<std::ptrdiff_t>(fin));
		}

		// チューニング: coarse(半音) + fine(cents) + サンプル補正、プリセット側を加算。
		const int root = (zg.rootOverride >= 0 ? zg.rootOverride : static_cast<int>(sh.pitch));
		const int coarse = zg.coarseTune + presetFilter.coarseTune;
		const float cents = static_cast<float>(zg.fineTune + presetFilter.fineTune + sh.corr);
		// 音程を cents 分「上げる」= 再生を速める = baseFreq を下げる（符号は負）。
		const float rootFreq = MultiSampleInstrument::midiToFreq(root - coarse)
		                       * std::pow(2.0f, -cents / 1200.0f);
		const float sr = sh.rate > 0 ? static_cast<float>(sh.rate) : static_cast<float>(outputRate);
		const float baseFreq = rootFreq * static_cast<float>(outputRate) / sr;

		// アンプ ADSR（timecents→秒、sustain は centibels 減衰）。
		SampleInstrument::Adsr adsr;
		adsr.attack  = timecentsToSec(zg.attackTc + presetFilter.attackTc);
		adsr.decay   = timecentsToSec(zg.decayTc + presetFilter.decayTc);
		adsr.release = timecentsToSec(zg.releaseTc + presetFilter.releaseTc);
		adsr.sustain = std::clamp(std::pow(10.0f, -static_cast<float>(zg.sustainCb + presetFilter.sustainCb) / 200.0f), 0.0f, 1.0f);

		const bool looped = (zg.sampleModes == 1 || zg.sampleModes == 3);
		std::size_t ls = clampIdx(static_cast<long long>(sh.startloop) + zg.loopStartOff, fin);
		std::size_t le = clampIdx(static_cast<long long>(sh.endloop) + zg.loopEndOff, fin);
		if (ls >= start) ls -= start; else ls = 0;   // 抽出バッファ相対へ
		if (le >= start) le -= start; else le = 0;

		SampleInstrument voice;
		if (deep)
		{
			// 16bit の上に下位 8 ビットを足した 24bit。float の仮数 24 bit に収まるので丸めない
			std::vector<float> samples(fin - start);
			for (std::size_t i = 0; i < samples.size(); ++i)
			{
				const int v24 = static_cast<int>(m_smpl[start + i]) * 256 + static_cast<int>(m_sm24[start + i]);
				samples[i] = static_cast<float>(v24) / 8388608.0f;
			}
			voice.setSampleFloat(std::move(samples), baseFreq, outputRate);
		}
		else
		{
			voice.setSample(pcm, baseFreq, outputRate);
		}
		if (looped && le > ls + 1) voice.setLoop(ls, le);
		voice.setAdsr(adsr);

		const float gain = std::clamp(std::pow(10.0f,
			-static_cast<float>(zg.initialAtten + presetFilter.initialAtten) / 200.0f), 0.0f, 1.0f);
		const float samplerGain = std::clamp(std::pow(10.0f,
			-ATTENUATION_SCALE * static_cast<float>(zg.initialAtten + presetFilter.initialAtten) / 200.0f), 0.0f, 1.0f);
		MultiSampleInstrument::Zone zone{keyLo, keyHi, velLo, velHi, std::move(voice), gain};
		zone.samplerGain = samplerGain;
		zone.pan = std::clamp(static_cast<float>(zg.pan + presetFilter.pan) / 500.0f, -1.0f, 1.0f);
		const int cutoff = zg.filterFc + presetFilter.filterFc;
		if (cutoff < 13000)
		{
			zone.filterHz = 8.176f * std::pow(2.0f, static_cast<float>(cutoff) / 1200.0f);
			zone.filterQ = static_cast<float>(zg.filterQ + presetFilter.filterQ) / 10.0f;
		}
		const int delay = zg.delayTc + presetFilter.delayTc;
		const int hold = zg.holdTc + presetFilter.holdTc;
		zone.delaySec = (delay > -12000) ? timecentsToSec(delay) : 0.0f;
		zone.holdSec = (hold > -12000) ? timecentsToSec(hold) : 0.0f;
		zone.exclusiveClass = zg.exclusive;
		zone.filterFcCents = cutoff;
		zone.filterQCb = zg.filterQ + presetFilter.filterQ;
		zone.vibLfoToPitchCents = zg.vibToPitch + presetFilter.vibToPitch;
		zone.vibLfoDelayTc = zg.delayVibLfo + presetFilter.delayVibLfo;
		zone.vibLfoFreqCents = zg.freqVibLfo + presetFilter.freqVibLfo;
		zone.modLfoToPitchCents = zg.modToPitch + presetFilter.modToPitch;
		zone.modLfoToFcCents = zg.modToFc + presetFilter.modToFc;
		zone.modLfoToVolumeCb = zg.modToVolCb + presetFilter.modToVolCb;
		zone.modLfoDelayTc = zg.delayModLfo + presetFilter.delayModLfo;
		zone.modLfoFreqCents = zg.freqModLfo + presetFilter.freqModLfo;
		zone.modEnvToPitchCents = zg.modEnvToPitch + presetFilter.modEnvToPitch;
		zone.modEnvToFcCents = zg.modEnvToFc + presetFilter.modEnvToFc;
		zone.modEnvDelayTc = zg.modEnvDelay + presetFilter.modEnvDelay;
		zone.modEnvAttackTc = zg.modEnvAttack + presetFilter.modEnvAttack;
		zone.modEnvHoldTc = zg.modEnvHold + presetFilter.modEnvHold;
		zone.modEnvDecayTc = zg.modEnvDecay + presetFilter.modEnvDecay;
		zone.modEnvSustainPermille = zg.modEnvSustain + presetFilter.modEnvSustain;
		zone.modEnvReleaseTc = zg.modEnvRelease + presetFilter.modEnvRelease;
		zone.keyToModEnvHoldTc = zg.keyToModEnvHold + presetFilter.keyToModEnvHold;
		zone.keyToModEnvDecayTc = zg.keyToModEnvDecay + presetFilter.keyToModEnvDecay;
		zone.modulators = sf2_mod::defaultModulators();
		for (const Sf2Modulator& m : zg.mods) sf2_mod::overrideModulator(zone.modulators, m);
		for (const Sf2Modulator& m : presetFilter.mods) sf2_mod::addModulator(zone.modulators, m);
		zone.rootKey = root;
		zone.scaleTuning = static_cast<float>(zg.scaleTune + presetFilter.scaleTune) / 100.0f;
		out.addZone(std::move(zone));
	}

	static std::size_t clampIdx(long long v, std::size_t hi)
	{
		if (v < 0) return 0;
		const auto u = static_cast<std::size_t>(v);
		return u > hi ? hi : u;
	}

	static float timecentsToSec(int tc)
	{
		if (tc <= -32000) return 0.0f; // 実質ゼロ
		return std::pow(2.0f, static_cast<float>(tc) / 1200.0f);
	}

	std::string m_error;
	std::vector<std::int16_t> m_smpl;
	std::vector<std::uint8_t> m_sm24;  ///< 24bit の下位 8 ビット。smpl と同じ数。無ければ空
	const std::uint8_t* m_smplSrc = nullptr;   ///< 読み込み中だけ有効 (呼び出し元のバッファ)
	std::size_t m_smplBytes = 0;
	const std::uint8_t* m_sm24Src = nullptr;
	std::size_t m_sm24Bytes = 0;
	int m_vorbisCount = 0;
	std::size_t m_maxDecodedBytes = std::size_t{1} << 30;
	std::vector<PHdr> m_presetHeaders;
	std::vector<Bag> m_pbag;
	std::vector<Gen> m_pgen;
	std::vector<Inst> m_insts;
	std::vector<Bag> m_ibag;
	std::vector<Gen> m_igen;
	std::vector<Sf2Modulator> m_pmod;
	std::vector<Sf2Modulator> m_imod;
	std::vector<Shdr> m_shdr;
};

} // namespace mitiru_mml
