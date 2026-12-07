#pragma once

/// @file SfxClipLoad.hpp
/// @brief mitiru_sfx の録音を読み込む宣言。レシピの clip 名を録音の置き場からの相対パスとして miniaudio で復号し、モノラルにする
/// @details wav、flac、mp3 を直接読めるため、freesound からダウンロードした形式のまま置ける。

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <mitiru/audio/detail/MiniaudioInclude.hpp>
#include <mitiru/audio/synth/SfxRecipe.hpp>

namespace mitiru::sfxtool
{

[[nodiscard]] inline bool decodeClip(const std::filesystem::path& path, audio::synth::SfxClip& out, std::string& error)
{
	auto decoder = std::make_unique<ma_decoder>();
	const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
	const std::string p = path.string();
	if (ma_decoder_init_file(p.c_str(), &config, decoder.get()) != MA_SUCCESS)
	{
		error = "録音 " + p + " を開けない (wav、flac、mp3 のどれかか、置き場の場所を確かめる)";
		return false;
	}
	const ma_uint32 channels = decoder->outputChannels;
	out.sampleRate = decoder->outputSampleRate;
	std::vector<float> block(4096 * channels);
	out.mono.clear();
	for (;;)
	{
		ma_uint64 got = 0;
		const ma_result r = ma_decoder_read_pcm_frames(decoder.get(), block.data(), 4096, &got);
		for (ma_uint64 f = 0; f < got; ++f)
		{
			float sum = 0.0f;
			for (ma_uint32 c = 0; c < channels; ++c) { sum += block[f * channels + c]; }
			out.mono.push_back(sum / static_cast<float>(channels));
		}
		if (r == MA_AT_END || got == 0) { break; }
		if (r != MA_SUCCESS)
		{
			ma_decoder_uninit(decoder.get());
			error = "録音 " + p + " の途中で復号に失敗した (ファイルが壊れているか途中で切れている)";
			return false;
		}
	}
	ma_decoder_uninit(decoder.get());
	if (out.mono.empty()) { error = "録音 " + p + " に音が無い"; return false; }
	return true;
}

[[nodiscard]] inline bool loadClips(const audio::synth::SfxRecipe& r, const std::filesystem::path& dir, audio::synth::SfxClipSet& clips,
                                    std::string& error)
{
	for (const audio::synth::SfxLayer& l : r.layers)
	{
		if (l.clip.empty() || clips.contains(l.clip)) { continue; }
		audio::synth::SfxClip clip;
		const std::filesystem::path rel(std::u8string(l.clip.begin(), l.clip.end()));
		if (!decodeClip(dir / rel, clip, error)) { return false; }
		clips.emplace(l.clip, std::move(clip));
	}
	return true;
}

} // namespace mitiru::sfxtool
