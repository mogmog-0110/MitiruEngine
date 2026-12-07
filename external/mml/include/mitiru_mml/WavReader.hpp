#pragma once
/// @file WavReader.hpp
/// @brief WAV (RIFF/WAVE) を読み込み 16bit モノラル PCM にする。
/// @details SFZ サウンドフォントが参照する外部 WAV サンプルの読み込み用(#9)。
///          PCM 16bit のみ対応（ステレオはモノにダウンミックス）。float/24bit 等は非対応。
///          ネイティブサンプルレートは保持し、リサンプルは MultiSampleInstrument 側に委ねる。
///
/// @code
/// auto r = mitiru_mml::WavReader::fromFile("kick.wav");
/// if (r.ok) { /* r.pcm, r.sampleRate */ }
/// @endcode

#include <mitiru_mml/MmlTypes.hpp>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief WAV 読み込み（16bit PCM / モノ化）
class WavReader
{
public:
	struct Result { PcmBuffer pcm; std::uint32_t sampleRate = 44100; bool ok = false; };

	[[nodiscard]] static Result fromFile(const std::string& path)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) return {};
		std::vector<std::uint8_t> buf((std::istreambuf_iterator<char>(ifs)), {});
		return fromMemory(buf.data(), buf.size());
	}

	[[nodiscard]] static Result fromMemory(const std::uint8_t* data, std::size_t size)
	{
		Result r;
		if (!data || size < 12) return r;
		if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) return r;

		std::uint16_t channels = 1, bits = 16, fmt = 1;
		std::uint32_t rate = 44100;
		const std::uint8_t* dataChunk = nullptr;
		std::uint32_t dataSize = 0;

		const std::uint8_t* p = data + 12;
		const std::uint8_t* end = data + size;
		while (p + 8 <= end)
		{
			const std::uint32_t csize = rd32(p + 4);
			const std::uint8_t* body = p + 8;
			if (body + csize > end) break;
			if (std::memcmp(p, "fmt ", 4) == 0 && csize >= 16)
			{
				fmt = rd16(body); channels = rd16(body + 2); rate = rd32(body + 4);
				bits = rd16(body + 14);
			}
			else if (std::memcmp(p, "data", 4) == 0) { dataChunk = body; dataSize = csize; }
			p = body + csize + (csize & 1);
		}
		if (!dataChunk || fmt != 1 || bits != 16 || channels < 1) return r; // PCM16 のみ

		const std::uint32_t frames = dataSize / (2u * channels);
		r.pcm.resize(frames);
		for (std::uint32_t f = 0; f < frames; ++f)
		{
			int acc = 0;
			for (std::uint16_t c = 0; c < channels; ++c)
				acc += static_cast<std::int16_t>(rd16(dataChunk + (f * channels + c) * 2));
			r.pcm[f] = static_cast<std::int16_t>(acc / channels); // モノダウンミックス
		}
		r.sampleRate = rate;
		r.ok = true;
		return r;
	}

	/// @brief float で読んだ結果 (モノにダウンミックス済み)
	struct FloatResult { std::vector<float> samples; std::uint32_t sampleRate = 44100; int bits = 16; int channels = 1; bool ok = false; };

	/// @brief PCM 16、24、32 bit と float 32、64 bit (WAVE_FORMAT_EXTENSIBLE を含む) を float で読む。ステレオ以上は平均してモノにする
	/// @details 16bit の PCM は fromMemory と同じ値 (int16 / 32768) になる。SFZ の 24bit のサンプルを丸めずに持つのに使う
	[[nodiscard]] static FloatResult floatFromMemory(const std::uint8_t* data, std::size_t size)
	{
		FloatResult r;
		if (!data || size < 12) return r;
		if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) return r;

		std::uint16_t channels = 1, bits = 16, fmt = 1;
		std::uint32_t rate = 44100;
		const std::uint8_t* dataChunk = nullptr;
		std::uint32_t dataSize = 0;
		const std::uint8_t* p = data + 12;
		const std::uint8_t* end = data + size;
		while (p + 8 <= end)
		{
			const std::uint32_t csize = rd32(p + 4);
			const std::uint8_t* body = p + 8;
			if (body + csize > end) break;
			if (std::memcmp(p, "fmt ", 4) == 0 && csize >= 16)
			{
				fmt = rd16(body); channels = rd16(body + 2); rate = rd32(body + 4);
				bits = rd16(body + 14);
				if (fmt == 0xFFFE && csize >= 26) fmt = rd16(body + 24); // 拡張形式のサブ形式の先頭 2 バイトが、元の形式の番号
			}
			else if (std::memcmp(p, "data", 4) == 0) { dataChunk = body; dataSize = csize; }
			p = body + csize + (csize & 1);
		}
		const bool pcm = (fmt == 1 && (bits == 16 || bits == 24 || bits == 32));
		const bool real = (fmt == 3 && (bits == 32 || bits == 64));
		if (!dataChunk || channels < 1 || !(pcm || real)) return r;

		const std::size_t bytes = bits / 8;
		const std::size_t frames = dataSize / (bytes * channels);
		r.samples.resize(frames);
		for (std::size_t f = 0; f < frames; ++f)
		{
			float acc = 0.0f;
			for (std::uint16_t c = 0; c < channels; ++c)
			{
				acc += readSample(dataChunk + (f * channels + c) * bytes, bits, real);
			}
			r.samples[f] = (channels == 1) ? acc : acc / static_cast<float>(channels);
		}
		r.sampleRate = rate;
		r.bits = bits;
		r.channels = channels;
		r.ok = true;
		return r;
	}

	[[nodiscard]] static FloatResult floatFromFile(const std::string& path)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) return {};
		std::vector<std::uint8_t> buf((std::istreambuf_iterator<char>(ifs)), {});
		return floatFromMemory(buf.data(), buf.size());
	}

private:
	static float readSample(const std::uint8_t* q, int bits, bool real)
	{
		if (real)
		{
			if (bits == 32) { std::uint32_t u = rd32(q); float f; std::memcpy(&f, &u, 4); return f; }
			std::uint64_t u = static_cast<std::uint64_t>(rd32(q)) | (static_cast<std::uint64_t>(rd32(q + 4)) << 32);
			double d; std::memcpy(&d, &u, 8); return static_cast<float>(d);
		}
		if (bits == 16) return static_cast<float>(static_cast<std::int16_t>(rd16(q))) / 32768.0f;
		if (bits == 24)
		{
			const int v = (static_cast<int>(static_cast<std::int8_t>(q[2])) * 65536) + (q[1] * 256) + q[0];
			return static_cast<float>(v) / 8388608.0f;
		}
		return static_cast<float>(static_cast<double>(static_cast<std::int32_t>(rd32(q))) / 2147483648.0);
	}

	static std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
	static std::uint32_t rd32(const std::uint8_t* p)
	{ return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
	         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }
};

} // namespace mitiru_mml
