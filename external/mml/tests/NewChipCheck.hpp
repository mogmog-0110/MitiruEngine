#pragma once
/// @file NewChipCheck.hpp
/// @brief Game Boy、SCC、SID の検査が共有する道具: 曲のテキスト、ストリーミングの一致、Device を直に動かして測る関数

#include <catch2/catch_test_macros.hpp>

#include "ChipHashes.hpp"
#include "ChipPitch.hpp"
#include "ChipSongs.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/ChipSong.hpp>
#include <mitiru_mml/MultiChipSequencer.hpp>
#include <mitiru_mml/MultiChipStream.hpp>

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mitiru_mml_test
{

/// @brief SongTrackDef の並びを、ch= と voice= を明示した #track 形式のテキストにする
template <std::size_t N>
std::string toSongText(const char* chip, const SongTrackDef (&tracks)[N])
{
	std::string text;
	for (const auto& t : tracks)
	{
		text += std::string("#track chip=") + chip + " ch=" + std::to_string(t.channel)
			+ " voice=" + std::to_string(t.voice) + "\n" + t.mml + "\n";
	}
	return text;
}

/// @brief #track のテキストで書いた曲が、Driver に直に載せた曲と同じ PCM になり、記録したハッシュと一致すること
inline void checkTextSongHash(const std::string& text, const char* hashName)
{
	const auto result = mitiru_mml::ChipSong::build(text);
	REQUIRE(result.ok());
	const RenderedHash h = hashRender(*result.sequencer);
	const ChipHashEntry* expected = findChipHash(hashName);
	REQUIRE(expected != nullptr);
	INFO("frames " << h.frames << " sha256 " << h.sha256);
	REQUIRE(h.frames == expected->frames);
	REQUIRE(h.sha256 == expected->sha256);
}

/// @brief 小さな塊で取り出したストリームが、一括の render() とビットまで同じになること
inline void checkStreamEqualsBatch(mitiru_mml::MultiChipSequencer& seq)
{
	const mitiru_mml::StereoBuffer batch = seq.render(1);
	REQUIRE(batch.frames() > 44100);
	for (const auto& plan : {fixedChunk(512), fixedChunk(97), fixedChunk(1), randomChunks(5, 3000)})
	{
		mitiru_mml::MultiChipStream stream(seq, 1);
		std::vector<float> got = drain(stream, plan);
		REQUIRE(sameBits(got, batch.samples));
	}
}

/// @brief Device をネイティブレートで frames フレーム進め、左の実効値 (線形) を返す
[[nodiscard]] inline double deviceRms(mitiru_mml::ChipDevice& device, std::uint32_t frames)
{
	std::vector<float> block(static_cast<std::size_t>(frames) * 2);
	device.generate(block.data(), frames);
	double sum = 0.0;
	for (std::uint32_t i = 0; i < frames; ++i)
	{
		const double v = block[static_cast<std::size_t>(i) * 2];
		sum += v * v;
	}
	return std::sqrt(sum / static_cast<double>(frames));
}

/// @brief 秒数をネイティブレートのフレーム数にする
[[nodiscard]] inline std::uint32_t framesFor(const mitiru_mml::ChipDevice& device, double seconds)
{
	return static_cast<std::uint32_t>(seconds * static_cast<double>(device.nativeRate()));
}

/// @brief Device を seconds 秒進めて、factor 点ごとの平均にしたモノラルの波形を返す (周波数の測定用)
[[nodiscard]] inline std::vector<double> deviceMono(mitiru_mml::ChipDevice& device, double seconds, std::uint32_t factor)
{
	const std::uint32_t total = framesFor(device, seconds) / factor * factor;
	std::vector<float> block(static_cast<std::size_t>(total) * 2);
	device.generate(block.data(), total);
	std::vector<double> mono(total / factor);
	for (std::size_t i = 0; i < mono.size(); ++i)
	{
		double acc = 0.0;
		for (std::uint32_t k = 0; k < factor; ++k)
		{
			acc += block[(i * factor + k) * 2];
		}
		mono[i] = acc / factor;
	}
	return mono;
}

/// @brief ハンウィンドウをかけた DFT の振幅を hz で求める (波形の頭 16384 点)
[[nodiscard]] inline double spectrumAt(std::vector<double> x, double hz, double rate)
{
	constexpr std::size_t POINTS = 16384;
	x.resize(POINTS, 0.0);
	std::vector<double> window(POINTS);
	for (std::size_t i = 0; i < POINTS; ++i)
	{
		window[i] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(POINTS));
	}
	return dftMagnitude(x, window, hz, rate);
}

} // namespace mitiru_mml_test
