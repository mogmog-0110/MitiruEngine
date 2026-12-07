#pragma once
/// @file MiscTestUtil.hpp
/// @brief TestMisc*.cpp が共有する道具: 1 トラックの曲、描画、音高の測定、ストリームとの一致

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"
#include "SyntheticSf2.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml_test
{

inline constexpr std::uint32_t MISC_RATE = 44100;

/// @brief 正弦波だけを鳴らす synth の設定 (音程の測定用)
inline const char* const SINE_SYNTH =
	"Xwave=sine Xwave2=sine Xmix2=0 Xunison=1 Xsub=0 Xnoise=0 Xcutoff=20000 Xres=0 Xfenv=0 Xatk=2 Xdec=2000 Xsus=100 Xrel=20 "
	"Xlfop=0 Xlfof=0 Xlfoa=0 Xvary=0 ";

inline std::shared_ptr<const mitiru_mml::Sf2File> miscSoundFont()
{
	const auto bytes = buildSyntheticSf2();
	auto sf = std::make_shared<mitiru_mml::Sf2File>();
	REQUIRE(sf->loadFromMemory(bytes.data(), bytes.size()));
	return sf;
}

/// @brief 曲の文書を読んで描く。読み取りに問題があれば失敗する
inline mitiru_mml::ModernSong::Result miscRender(const std::string& text, std::shared_ptr<const mitiru_mml::Sf2File> soundFont = nullptr)
{
	auto parsed = mitiru_mml::ModernSongScript::parse(text, std::move(soundFont));
	for (const std::string& error : parsed.errors)
	{
		UNSCOPED_INFO(error);
	}
	REQUIRE(parsed.errors.empty());
	return parsed.song.render();
}

/// @brief 同じ文書を、一括と、いくつかの塊の切り方のストリームで描いて、ビットが一致することを確かめる
inline void requireStreamMatches(const std::string& text, std::shared_ptr<const mitiru_mml::Sf2File> soundFont = nullptr)
{
	auto parsed = mitiru_mml::ModernSongScript::parse(text, std::move(soundFont));
	REQUIRE(parsed.errors.empty());
	const auto batch = parsed.song.render();
	for (const auto& plan : {fixedChunk(511), fixedChunk(WHOLE_SONG), randomChunks(9, 3000)})
	{
		mitiru_mml::ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
	}
	CHECK(sameBits(batch.mix.samples, parsed.song.render().mix.samples));
}

/// @brief 秒 [startSec, startSec + lengthSec) の最大の山の周波数 (Hz)
inline double peakHzAt(const std::vector<float>& mono, double startSec, double lengthSec, double minHz = 40.0)
{
	const auto start = static_cast<std::size_t>(startSec * MISC_RATE);
	const auto count = static_cast<std::size_t>(lengthSec * MISC_RATE);
	return peakHzOf(spectrumOf(mono, start, count, MISC_RATE), minHz);
}

/// @brief 440 Hz の A4 (鍵 69) を 0 としたセントを周波数にする
inline double hzOfCents(double cents)
{
	return 440.0 * std::pow(2.0, cents / 1200.0);
}

/// @brief 秒 [startSec, startSec + lengthSec) の周波数 expectedHz のまわり (±windowHz) にある、いちばん高い山の周波数。山が弱い (全体の最大の minRatio 未満) なら 0
inline double peakNear(const std::vector<float>& mono, double startSec, double lengthSec, double expectedHz, double windowHz,
	double minRatio = 0.15)
{
	const auto start = static_cast<std::size_t>(startSec * MISC_RATE);
	const auto count = static_cast<std::size_t>(lengthSec * MISC_RATE);
	const Spectrum s = spectrumOf(mono, start, count, MISC_RATE);
	if (s.mag.size() < 16)
	{
		return 0.0;
	}
	double globalMax = 0.0;
	for (const double m : s.mag)
	{
		globalMax = std::max(globalMax, m);
	}
	const auto lo = static_cast<std::size_t>(std::max(2.0, (expectedHz - windowHz) / s.binHz));
	const auto hi = std::min(s.mag.size() - 2, static_cast<std::size_t>((expectedHz + windowHz) / s.binHz) + 1);
	std::size_t peak = lo;
	for (std::size_t k = lo; k <= hi; ++k)
	{
		if (s.mag[k] > s.mag[peak]) peak = k;
	}
	if (s.mag[peak] < globalMax * minRatio)
	{
		return 0.0;
	}
	const double a = std::log(s.mag[peak - 1] + 1.0e-30);
	const double b = std::log(s.mag[peak] + 1.0e-30);
	const double c = std::log(s.mag[peak + 1] + 1.0e-30);
	const double denom = a - 2.0 * b + c;
	const double delta = (denom != 0.0) ? 0.5 * (a - c) / denom : 0.0;
	return (static_cast<double>(peak) + delta) * s.binHz;
}

} // namespace mitiru_mml_test
