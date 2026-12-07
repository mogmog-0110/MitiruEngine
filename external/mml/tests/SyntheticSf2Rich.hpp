#pragma once
/// @file SyntheticSf2Rich.hpp
/// @brief サンプラーの 24bit (sm24)、SF3 (Ogg Vorbis) と、ベロシティごとの検査に使う、1 プリセットだけの SF2 をコードで作る
/// @details プリセットはバンク 0 プログラム 0 の 1 つ。ゾーンごとに、サンプル、鍵域、ベロシティ域、追加のジェネレーターを指定できる。
///          サンプルは 16bit の PCM、PCM に sm24 の下位 8 ビットを足した 24bit、Ogg Vorbis (shdr の種類に 0x10) のどれか。
///          SyntheticSf2.hpp の道具を使うので、既存の SF2 の記録 (ハッシュ) には関わらない。

#include "SyntheticSf2.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace mitiru_mml_test
{

struct RichSample
{
	std::string name = "S";
	std::vector<std::int16_t> pcm;      ///< 16bit。ogg を指定したときは使わない
	std::vector<std::uint8_t> low8;     ///< 空でなければ、sm24 の下位 8 ビット (pcm と同じ数)
	std::vector<std::uint8_t> ogg;      ///< 空でなければ Ogg Vorbis (SF3)。ループは展開後の先頭からの位置
	std::uint32_t loopStart = 0;        ///< サンプルの先頭からの位置
	std::uint32_t loopEnd = 0;
	int pitch = 69;
	std::uint32_t rate = 44100;
};

struct RichZone
{
	int sample = 0;
	int keyLo = 0;
	int keyHi = 127;
	int velLo = 0;
	int velHi = 127;
	bool looped = true;
	std::vector<std::pair<int, int>> gens;   ///< (ジェネレーターの番号, 値)。sampleModes の前に書く
};

/// @brief 1 プリセットの SF2 (SF3) のバイト列を作る
/// @param withSm24 true なら、low8 を持つサンプルがあるとき sdta に sm24 を書く
[[nodiscard]] inline std::vector<std::uint8_t> buildRichSf2(const std::vector<RichSample>& samples, const std::vector<RichZone>& zones,
	bool withSm24 = true, int ifilMajor = 2)
{
	using namespace sf2_detail;
	std::vector<std::uint8_t> smpl;
	std::vector<std::uint8_t> sm24;
	bool any24 = false;
	struct Header
	{
		std::uint32_t start, end, loopStart, loopEnd;
		std::uint16_t type;
	};
	std::vector<Header> headers;
	for (const RichSample& s : samples)
	{
		Header h{};
		if (!s.ogg.empty())
		{
			h.start = static_cast<std::uint32_t>(smpl.size());
			smpl.insert(smpl.end(), s.ogg.begin(), s.ogg.end());
			h.end = static_cast<std::uint32_t>(smpl.size());
			if ((smpl.size() & 1) != 0)
			{
				smpl.push_back(0);
			}
			h.loopStart = s.loopStart;
			h.loopEnd = s.loopEnd;
			h.type = 1 | 0x10;
		}
		else
		{
			const auto index = static_cast<std::uint32_t>(smpl.size() / 2);
			for (const std::int16_t v : s.pcm)
			{
				put16(smpl, static_cast<std::uint16_t>(v));
			}
			h.start = index;
			h.end = index + static_cast<std::uint32_t>(s.pcm.size());
			h.loopStart = index + s.loopStart;
			h.loopEnd = index + s.loopEnd;
			h.type = 1;
			for (int i = 0; i < 46; ++i)
			{
				put16(smpl, 0);
			}
		}
		headers.push_back(h);
	}
	if (withSm24)
	{
		// sm24 は smpl の 16bit のサンプル 1 つにつき 1 バイト。Ogg のサンプルの位置は飛ばす
		sm24.assign(smpl.size() / 2, 0);
		std::size_t at = 0;
		for (std::size_t i = 0; i < samples.size(); ++i)
		{
			if (!samples[i].low8.empty())
			{
				any24 = true;
				for (std::size_t k = 0; k < samples[i].low8.size(); ++k)
				{
					sm24[headers[i].start + k] = samples[i].low8[k];
				}
			}
			at += 1;
		}
		static_cast<void>(at);
	}

	std::vector<std::uint8_t> info;
	{
		std::vector<std::uint8_t> ifil;
		put16(ifil, static_cast<std::uint32_t>(ifilMajor));
		put16(ifil, 4);
		putChunk(info, "ifil", ifil);
		std::vector<std::uint8_t> name = {'T', 'e', 's', 't', 0, 0};
		putChunk(info, "INAM", name);
	}

	std::vector<std::uint8_t> sdta;
	putChunk(sdta, "smpl", smpl);
	if (withSm24 && any24)
	{
		putChunk(sdta, "sm24", sm24);
	}

	std::vector<std::uint8_t> phdr;
	putName(phdr, "Rich");
	put16(phdr, 0); put16(phdr, 0); put16(phdr, 0); put32(phdr, 0); put32(phdr, 0); put32(phdr, 0);
	putName(phdr, "EOP");
	put16(phdr, 0); put16(phdr, 0); put16(phdr, 1); put32(phdr, 0); put32(phdr, 0); put32(phdr, 0);

	std::vector<std::uint8_t> pbag;
	put16(pbag, 0); put16(pbag, 0);
	put16(pbag, 1); put16(pbag, 0);
	std::vector<std::uint8_t> pgen;
	put16(pgen, 41); put16(pgen, 0);
	put16(pgen, 0); put16(pgen, 0);
	std::vector<std::uint8_t> pmod(10, 0);

	std::vector<std::uint8_t> inst;
	putName(inst, "RichInst");
	put16(inst, 0);
	putName(inst, "EOI");
	put16(inst, static_cast<std::uint32_t>(zones.size()));

	std::vector<std::uint8_t> ibag;
	std::vector<std::uint8_t> igen;
	std::uint32_t genCount = 0;
	for (const RichZone& z : zones)
	{
		put16(ibag, genCount); put16(ibag, 0);
		const auto gen = [&](int oper, int amount)
		{
			put16(igen, static_cast<std::uint32_t>(oper));
			put16(igen, static_cast<std::uint32_t>(amount) & 0xFFFFu);
			++genCount;
		};
		gen(43, z.keyLo | (z.keyHi << 8));
		gen(44, z.velLo | (z.velHi << 8));
		for (const auto& [oper, amount] : z.gens)
		{
			gen(oper, amount);
		}
		if (z.looped)
		{
			gen(54, 1);
		}
		gen(53, z.sample);
	}
	put16(ibag, genCount); put16(ibag, 0);
	put16(igen, 0); put16(igen, 0);
	std::vector<std::uint8_t> imod(10, 0);

	std::vector<std::uint8_t> shdr;
	for (std::size_t i = 0; i < samples.size(); ++i)
	{
		putName(shdr, samples[i].name);
		put32(shdr, headers[i].start);
		put32(shdr, headers[i].end);
		put32(shdr, headers[i].loopStart);
		put32(shdr, headers[i].loopEnd);
		put32(shdr, samples[i].rate);
		shdr.push_back(static_cast<std::uint8_t>(samples[i].pitch));
		shdr.push_back(0);
		put16(shdr, 0);
		put16(shdr, headers[i].type);
	}
	putName(shdr, "EOS");
	for (int i = 0; i < 5; ++i) put32(shdr, 0);
	shdr.push_back(0); shdr.push_back(0); put16(shdr, 0); put16(shdr, 0);

	std::vector<std::uint8_t> pdta;
	putChunk(pdta, "phdr", phdr);
	putChunk(pdta, "pbag", pbag);
	putChunk(pdta, "pmod", pmod);
	putChunk(pdta, "pgen", pgen);
	putChunk(pdta, "inst", inst);
	putChunk(pdta, "ibag", ibag);
	putChunk(pdta, "imod", imod);
	putChunk(pdta, "igen", igen);
	putChunk(pdta, "shdr", shdr);

	std::vector<std::uint8_t> body;
	putTag(body, "sfbk");
	const auto infoList = listChunk("INFO", info);
	const auto sdtaList = listChunk("sdta", sdta);
	const auto pdtaList = listChunk("pdta", pdta);
	body.insert(body.end(), infoList.begin(), infoList.end());
	body.insert(body.end(), sdtaList.begin(), sdtaList.end());
	body.insert(body.end(), pdtaList.begin(), pdtaList.end());
	std::vector<std::uint8_t> out;
	putChunk(out, "RIFF", body);
	return out;
}

/// @brief 周期 period サンプルの正弦波 (振幅 amplitude、-1 から 1 の倍率) を float の理想値で返す
[[nodiscard]] inline double idealSine(int i, int period, double amplitude)
{
	return amplitude * std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(period));
}

} // namespace mitiru_mml_test
