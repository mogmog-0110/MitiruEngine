#pragma once

/// @file SfxWav.hpp
/// @brief 生成した音を 16 bit PCM WAV のバイト列にする。ファイルには書き込まない。
/// @details 同じレシピから同じバイト列を作るため、乱数のシードが必要なディザリングは加えない。
/// -18 dBFS 前後にそろえる効果音では、丸めによる歪みは聞こえる大きさにならない。

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <mitiru/audio/synth/SfxRender.hpp>

namespace mitiru::audio::synth
{

[[nodiscard]] inline std::vector<std::uint8_t> encodeSfxWav16(const SfxRendered& s)
{
	const auto channels = static_cast<std::uint16_t>(s.channels.size());
	const auto frames = static_cast<std::uint32_t>(s.frames());
	const std::uint32_t dataBytes = frames * channels * 2u;
	std::vector<std::uint8_t> out;
	out.reserve(44 + dataBytes);
	auto put = [&](std::uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) { out.push_back(static_cast<std::uint8_t>(v >> (8 * i))); } };
	auto tag = [&](const char* t) { out.insert(out.end(), t, t + 4); };
	tag("RIFF");
	put(36 + dataBytes, 4);
	tag("WAVE");
	tag("fmt ");
	put(16, 4);
	put(1, 2);
	put(channels, 2);
	put(s.sampleRate, 4);
	put(s.sampleRate * channels * 2u, 4);
	put(channels * 2u, 2);
	put(16, 2);
	tag("data");
	put(dataBytes, 4);
	for (std::uint32_t i = 0; i < frames; ++i)
	{
		for (const auto& c : s.channels)
		{
			const float v = std::clamp(c[i], -1.0f, 1.0f);
			const auto q = static_cast<std::int16_t>(std::lround(v * (v < 0.0f ? 32768.0f : 32767.0f)));
			put(static_cast<std::uint16_t>(q), 2);
		}
	}
	return out;
}

} // namespace mitiru::audio::synth
