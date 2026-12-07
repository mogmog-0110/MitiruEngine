#pragma once
/// @file Sf3Decoder.hpp
/// @brief SF3 (Ogg Vorbis で圧縮した SF2) のサンプル 1 つを、16bit モノラルに展開する
/// @details デコーダーは external/stb_vorbis (stb_vorbis v1.25、パブリックドメイン) を、CMake の静的ライブラリ
///          stb_vorbis として別にコンパイルしてある。ヘッダー側は関数 1 つの宣言だけを持つ。

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

extern "C" int stb_vorbis_decode_memory(const unsigned char* mem, int len, int* channels, int* sample_rate, short** output);

namespace mitiru_mml
{

namespace sf3
{

/// @brief Ogg Vorbis のバイト列を、先頭のチャンネルの 16bit PCM に展開する
/// @return 展開できたら true。SF3 のサンプルは 1 つが 1 本のモノラルの Ogg なので、2 チャンネル以上なら先頭だけを使う
[[nodiscard]] inline bool decodeVorbis(const std::uint8_t* data, std::size_t size, std::vector<std::int16_t>& out, int* sampleRate = nullptr)
{
	out.clear();
	if (data == nullptr || size < 4 || size > 0x7FFFFFFFu)
	{
		return false;
	}
	int channels = 0;
	int rate = 0;
	short* decoded = nullptr;
	const int frames = stb_vorbis_decode_memory(data, static_cast<int>(size), &channels, &rate, &decoded);
	if (frames <= 0 || decoded == nullptr || channels < 1)
	{
		std::free(decoded);
		return false;
	}
	if (sampleRate != nullptr)
	{
		*sampleRate = rate;
	}
	out.resize(static_cast<std::size_t>(frames));
	for (int i = 0; i < frames; ++i)
	{
		out[static_cast<std::size_t>(i)] = decoded[static_cast<std::size_t>(i) * static_cast<std::size_t>(channels)];
	}
	std::free(decoded);
	return true;
}

} // namespace sf3

} // namespace mitiru_mml
