#pragma once
/// @file SyntheticSf2Mods.hpp
/// @brief SF2 のモジュレーターと LFO の検査用に、小さな SF2 をコードで作る
/// @details サンプルは 441 Hz の正弦波とノコギリ波のループ (原音 A4)。プリセットのプログラム番号と中身は ModSf2Program。
///          SyntheticSf2.hpp とは別の SF2 で、既存の記録 (ハッシュ) には関わらない。

#include "SyntheticSf2.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace mitiru_mml_test
{

/// @brief buildModSf2 が作るプリセットのプログラム番号
namespace ModSf2Program
{
inline constexpr int PLAIN = 0;          ///< 正弦波。モジュレーターなし (既定のモジュレーターだけ)
inline constexpr int VIBRATO = 1;        ///< vibLfoToPitch = 100 セント
inline constexpr int VIBRATO_DELAY = 2;  ///< 同じで、LFO の待ちが 0.5 秒
inline constexpr int CONSTANT = 3;       ///< ソースなしのモジュレーターで減衰 240 cB
inline constexpr int PRESET_ADD = 4;     ///< インストゥルメントが 240 cB、プリセットのモジュレーターが 120 cB を足す
inline constexpr int NO_VELOCITY = 5;    ///< 既定のベロシティ→減衰を、量 0 のモジュレーターで打ち消す
inline constexpr int BRIGHT = 6;         ///< ノコギリ波。カットオフ 6000 セントに、CC74 が最大 +7200 セント
inline constexpr int VELOCITY_PAN = 7;   ///< ベロシティが定位を右へ最大 +500 (0.1%) 動かす
inline constexpr int ABSOLUTE_BEND = 8;  ///< ピッチベンド (両極) の絶対値で、減衰 100 cB
inline constexpr int LINK_SOURCE = 9;    ///< 別のモジュレーターへのリンクのソース (読み飛ばす。音は変わらない)
inline constexpr int SWITCH = 10;        ///< CC64 のスイッチで減衰 200 cB
} // namespace ModSf2Program

namespace sf2mod_detail
{

struct Mod
{
	std::uint16_t src = 0;
	std::uint16_t dest = 0;
	std::int16_t amount = 0;
	std::uint16_t amtSrc = 0;
	std::uint16_t trans = 0;
};

struct Gen
{
	int oper;
	int amount;
};

struct Inst
{
	std::string name;
	int sample = 0;
	std::vector<Gen> gens;
	std::vector<Mod> mods;
};

struct Preset
{
	std::string name;
	int program = 0;
	int instrument = 0;
	std::vector<Mod> mods;
};

inline void putMod(std::vector<std::uint8_t>& b, const Mod& m)
{
	sf2_detail::put16(b, m.src);
	sf2_detail::put16(b, m.dest);
	sf2_detail::put16(b, static_cast<std::uint16_t>(m.amount));
	sf2_detail::put16(b, m.amtSrc);
	sf2_detail::put16(b, m.trans);
}

} // namespace sf2mod_detail

[[nodiscard]] inline std::vector<std::uint8_t> buildModSf2()
{
	using namespace sf2_detail;
	using namespace sf2mod_detail;
	constexpr double PI = 3.14159265358979323846;

	std::vector<SampleDef> samples(2);
	samples[0].name = "Sine441";
	samples[1].name = "Saw441";
	for (int i = 0; i < 4400; ++i)
	{
		samples[0].pcm.push_back(static_cast<std::int16_t>(std::lround(20000.0 * std::sin(2.0 * PI * static_cast<double>(i) / 100.0))));
		samples[1].pcm.push_back(static_cast<std::int16_t>(std::lround(16000.0 * (2.0 * static_cast<double>(i % 100) / 100.0 - 1.0))));
	}
	for (auto& s : samples)
	{
		s.loopStart = 0;
		s.loopEnd = 4400;
		s.pitch = 69;
		s.correction = -4;
	}

	const Mod constant{0, 48, 240, 0, 0};
	std::vector<Inst> insts;
	insts.push_back({"Plain", 0, {}, {}});
	insts.push_back({"Vibrato", 0, {{6, 100}}, {}});
	insts.push_back({"VibratoDelay", 0, {{6, 100}, {23, -1200}}, {}});
	insts.push_back({"Constant", 0, {}, {constant}});
	insts.push_back({"PresetAdd", 0, {}, {constant}});
	insts.push_back({"NoVelocity", 0, {}, {{0x0502, 48, 0, 0, 0}}});
	insts.push_back({"Bright", 1, {{8, 6000}}, {{0x00CA, 8, 7200, 0, 0}}});
	insts.push_back({"VelocityPan", 0, {}, {{0x0002, 17, 500, 0, 0}}});
	insts.push_back({"AbsoluteBend", 0, {}, {{0x020E, 48, 100, 0, 2}}});
	insts.push_back({"LinkSource", 0, {}, {{0x007F, 48, 960, 0, 0}}});
	insts.push_back({"Switch", 0, {}, {{0x0CC0, 48, 200, 0, 0}}});

	std::vector<Preset> presets;
	for (std::size_t i = 0; i < insts.size(); ++i)
	{
		Preset p;
		p.name = insts[i].name;
		p.program = static_cast<int>(i);
		p.instrument = static_cast<int>(i);
		if (static_cast<int>(i) == ModSf2Program::PRESET_ADD)
		{
			p.mods.push_back({0, 48, 120, 0, 0});
		}
		presets.push_back(p);
	}

	std::vector<std::uint8_t> smpl;
	struct Placed
	{
		std::uint32_t start;
		std::uint32_t end;
	};
	std::vector<Placed> placed;
	std::uint32_t cursor = 0;
	for (const auto& s : samples)
	{
		placed.push_back({cursor, cursor + static_cast<std::uint32_t>(s.pcm.size())});
		for (const auto v : s.pcm)
		{
			put16(smpl, static_cast<std::uint16_t>(v));
		}
		for (int i = 0; i < 46; ++i)
		{
			put16(smpl, 0);
		}
		cursor += static_cast<std::uint32_t>(s.pcm.size()) + 46;
	}
	std::vector<std::uint8_t> sdtaInner;
	putChunk(sdtaInner, "smpl", smpl);

	std::vector<std::uint8_t> phdr;
	std::vector<std::uint8_t> pbag;
	std::vector<std::uint8_t> pmod;
	std::vector<std::uint8_t> pgen;
	std::uint32_t pmodCount = 0;
	for (std::size_t i = 0; i < presets.size(); ++i)
	{
		putName(phdr, presets[i].name);
		put16(phdr, static_cast<std::uint32_t>(presets[i].program));
		put16(phdr, 0);
		put16(phdr, static_cast<std::uint32_t>(i));
		put32(phdr, 0);
		put32(phdr, 0);
		put32(phdr, 0);
		put16(pbag, static_cast<std::uint32_t>(pgen.size() / 4));
		put16(pbag, pmodCount);
		for (const Mod& m : presets[i].mods)
		{
			putMod(pmod, m);
			++pmodCount;
		}
		put16(pgen, 41);
		put16(pgen, static_cast<std::uint32_t>(presets[i].instrument));
	}
	putName(phdr, "EOP");
	put16(phdr, 0);
	put16(phdr, 0);
	put16(phdr, static_cast<std::uint32_t>(presets.size()));
	put32(phdr, 0);
	put32(phdr, 0);
	put32(phdr, 0);
	put16(pbag, static_cast<std::uint32_t>(pgen.size() / 4));
	put16(pbag, pmodCount);
	put16(pgen, 0);
	put16(pgen, 0);
	putMod(pmod, Mod{});

	std::vector<std::uint8_t> inst;
	std::vector<std::uint8_t> ibag;
	std::vector<std::uint8_t> imod;
	std::vector<std::uint8_t> igen;
	std::uint32_t imodCount = 0;
	for (std::size_t i = 0; i < insts.size(); ++i)
	{
		putName(inst, insts[i].name);
		put16(inst, static_cast<std::uint32_t>(i));
		put16(ibag, static_cast<std::uint32_t>(igen.size() / 4));
		put16(ibag, imodCount);
		for (const Mod& m : insts[i].mods)
		{
			putMod(imod, m);
			++imodCount;
		}
		put16(igen, 34); // attackVolEnv
		put16(igen, static_cast<std::uint16_t>(static_cast<std::int16_t>(-7973)));
		put16(igen, 38); // releaseVolEnv
		put16(igen, static_cast<std::uint16_t>(static_cast<std::int16_t>(-2400)));
		put16(igen, 54); // sampleModes
		put16(igen, 1);
		for (const Gen& g : insts[i].gens)
		{
			put16(igen, static_cast<std::uint32_t>(g.oper));
			put16(igen, static_cast<std::uint16_t>(static_cast<std::int16_t>(g.amount)));
		}
		put16(igen, 53); // sampleID は最後
		put16(igen, static_cast<std::uint32_t>(insts[i].sample));
	}
	putName(inst, "EOI");
	put16(inst, static_cast<std::uint32_t>(insts.size()));
	put16(ibag, static_cast<std::uint32_t>(igen.size() / 4));
	put16(ibag, imodCount);
	put16(igen, 0);
	put16(igen, 0);
	putMod(imod, Mod{});

	std::vector<std::uint8_t> shdr;
	for (std::size_t i = 0; i < samples.size(); ++i)
	{
		const auto& s = samples[i];
		putName(shdr, s.name);
		put32(shdr, placed[i].start);
		put32(shdr, placed[i].end);
		put32(shdr, placed[i].start + s.loopStart);
		put32(shdr, placed[i].start + s.loopEnd);
		put32(shdr, 44100);
		shdr.push_back(static_cast<std::uint8_t>(s.pitch));
		shdr.push_back(static_cast<std::uint8_t>(static_cast<std::int8_t>(s.correction)));
		put16(shdr, 0);
		put16(shdr, 1);
	}
	putName(shdr, "EOS");
	for (int i = 0; i < 26; ++i)
	{
		shdr.push_back(0);
	}

	std::vector<std::uint8_t> pdtaInner;
	putChunk(pdtaInner, "phdr", phdr);
	putChunk(pdtaInner, "pbag", pbag);
	putChunk(pdtaInner, "pmod", pmod);
	putChunk(pdtaInner, "pgen", pgen);
	putChunk(pdtaInner, "inst", inst);
	putChunk(pdtaInner, "ibag", ibag);
	putChunk(pdtaInner, "imod", imod);
	putChunk(pdtaInner, "igen", igen);
	putChunk(pdtaInner, "shdr", shdr);

	std::vector<std::uint8_t> infoInner;
	{
		std::vector<std::uint8_t> ifil;
		put16(ifil, 2);
		put16(ifil, 1);
		putChunk(infoInner, "ifil", ifil);
		std::vector<std::uint8_t> name = {'m', 'o', 'd', 's', 0, 0, 0, 0};
		putChunk(infoInner, "INAM", name);
	}

	std::vector<std::uint8_t> body;
	putTag(body, "sfbk");
	const auto info = listChunk("INFO", infoInner);
	const auto sdta = listChunk("sdta", sdtaInner);
	const auto pdta = listChunk("pdta", pdtaInner);
	body.insert(body.end(), info.begin(), info.end());
	body.insert(body.end(), sdta.begin(), sdta.end());
	body.insert(body.end(), pdta.begin(), pdta.end());

	std::vector<std::uint8_t> file;
	putTag(file, "RIFF");
	put32(file, static_cast<std::uint32_t>(body.size()));
	file.insert(file.end(), body.begin(), body.end());
	return file;
}

} // namespace mitiru_mml_test
