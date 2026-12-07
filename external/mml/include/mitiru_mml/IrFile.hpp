#pragma once
/// @file IrFile.hpp
/// @brief インパルスレスポンスの WAV の読み込みと、サンプルレートの変換
/// @details WavReader (SFZ 用) は 16 bit のモノラルだけなので、ステレオを保つ別の読み手にした。
///          読める形式は、PCM の 8、16、24、32 bit、float の 32、64 bit (WAVE_FORMAT_EXTENSIBLE を含む)。
///          3 チャンネル以上は、最初の 2 本 (L、R) だけを使う。
///          サンプルレートの変換は、カイザーウィンドウの sinc (片側 32 のゼロ交差、β = 9)。下げるときは、変換先のナイキストに合わせて遮断する。
///          1 つ 1 つのサンプルの振幅は保つ (周波数特性の大きさは変わらない)。

#include <mitiru_mml/ReverbIr.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numeric>
#include <string>
#include <vector>

namespace mitiru_mml
{

class IrFile
{
public:
	static constexpr std::size_t MAX_FRAMES = 30u * 192000u;

	/// @brief WAV のバイト列を読む。失敗したら false を返し、error に理由を入れる
	[[nodiscard]] static bool readWav(const std::uint8_t* data, std::size_t size, ImpulseResponse& out, std::string& error)
	{
		if (data == nullptr || size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
		{
			error = "RIFF/WAVE ではありません";
			return false;
		}
		unsigned format = 0;
		unsigned channels = 0;
		unsigned bits = 0;
		std::uint32_t rate = 0;
		const std::uint8_t* body = nullptr;
		std::size_t bodySize = 0;
		std::size_t pos = 12;
		while (pos + 8 <= size)
		{
			const std::size_t chunk = rd32(data + pos + 4);
			const std::uint8_t* p = data + pos + 8;
			const std::size_t available = std::min(chunk, size - pos - 8);
			if (std::memcmp(data + pos, "fmt ", 4) == 0 && available >= 16)
			{
				format = rd16(p);
				channels = rd16(p + 2);
				rate = rd32(p + 4);
				bits = rd16(p + 14);
				if (format == 0xFFFEu && available >= 26)
				{
					format = rd16(p + 24); // 拡張形式の SubFormat の先頭 2 バイトが、元の形式の番号
				}
			}
			else if (std::memcmp(data + pos, "data", 4) == 0)
			{
				body = p;
				bodySize = available;
			}
			if (chunk > size - pos - 8)
			{
				break;   // 宣言の大きさが残りより大きい (切れたファイル、壊れたヘッダー)。ここまでに読めたものだけを使う
			}
			pos += 8 + chunk + (chunk & 1u);
		}
		if (body == nullptr || channels == 0 || rate == 0)
		{
			error = "fmt か data のチャンクがありません";
			return false;
		}
		const bool pcm = format == 1u && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
		const bool real = format == 3u && (bits == 32 || bits == 64);
		if (!pcm && !real)
		{
			error = "形式 " + std::to_string(format) + "、" + std::to_string(bits) + " bit は読めません (PCM の 8、16、24、32 bit と float の 32、64 bit)";
			return false;
		}
		const std::size_t bytes = bits / 8;
		const std::size_t frames = bodySize / (bytes * channels);
		if (frames == 0)
		{
			error = "音声のデータが空です";
			return false;
		}
		if (frames > MAX_FRAMES)
		{
			error = "長すぎます (" + std::to_string(frames) + " フレーム。上限は " + std::to_string(MAX_FRAMES) + ")";
			return false;
		}
		const std::size_t used = std::min<std::size_t>(channels, 2);
		out.sampleRate = rate;
		out.left.assign(frames, 0.0f);
		out.right.clear();
		if (used == 2)
		{
			out.right.assign(frames, 0.0f);
		}
		for (std::size_t f = 0; f < frames; ++f)
		{
			for (std::size_t c = 0; c < used; ++c)
			{
				const std::uint8_t* s = body + (f * channels + c) * bytes;
				const float v = sample(s, bits, real);
				(c == 0 ? out.left : out.right)[f] = v;
			}
		}
		return true;
	}

	[[nodiscard]] static bool readWavFile(const std::string& path, ImpulseResponse& out, std::string& error)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs)
		{
			error = "ファイルを開けません";
			return false;
		}
		const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
		return readWav(bytes.data(), bytes.size(), out, error);
	}

	/// @brief 16 bit か 24 bit か float の WAV のバイト列を作る (試験と道具用)
	[[nodiscard]] static std::vector<std::uint8_t> writeWav(const ImpulseResponse& ir, unsigned bits, bool floatFormat)
	{
		const unsigned channels = ir.stereo() ? 2u : 1u;
		const unsigned bytes = bits / 8;
		const std::uint32_t dataSize = static_cast<std::uint32_t>(ir.frames() * channels * bytes);
		std::vector<std::uint8_t> out;
		const auto put32 = [&](std::uint32_t v)
		{
			for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
		};
		const auto put16 = [&](std::uint16_t v)
		{
			out.push_back(static_cast<std::uint8_t>(v));
			out.push_back(static_cast<std::uint8_t>(v >> 8));
		};
		const auto tag = [&](const char* t)
		{
			for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(t[i]));
		};
		tag("RIFF");
		put32(36 + dataSize);
		tag("WAVE");
		tag("fmt ");
		put32(16);
		put16(floatFormat ? 3 : 1);
		put16(static_cast<std::uint16_t>(channels));
		put32(ir.sampleRate);
		put32(ir.sampleRate * channels * bytes);
		put16(static_cast<std::uint16_t>(channels * bytes));
		put16(static_cast<std::uint16_t>(bits));
		tag("data");
		put32(dataSize);
		for (std::size_t f = 0; f < ir.frames(); ++f)
		{
			for (unsigned c = 0; c < channels; ++c)
			{
				const float v = (c == 0 ? ir.left : ir.right)[f];
				if (floatFormat)
				{
					std::uint32_t raw;
					std::memcpy(&raw, &v, 4);
					put32(raw);
				}
				else if (bits == 16)
				{
					put16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f))));
				}
				else
				{
					const auto q = static_cast<std::int32_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 8388607.0f));
					out.push_back(static_cast<std::uint8_t>(q));
					out.push_back(static_cast<std::uint8_t>(q >> 8));
					out.push_back(static_cast<std::uint8_t>(q >> 16));
				}
			}
		}
		return out;
	}

	/// @brief サンプルレートを from から to に変える。長さは ceil(n * to / from)
	[[nodiscard]] static std::vector<float> resample(const std::vector<float>& in, std::uint32_t from, std::uint32_t to)
	{
		if (from == to || in.empty() || from == 0 || to == 0)
		{
			return in;
		}
		constexpr int ZERO_CROSSINGS = 32;
		const double cutoff = std::min(1.0, static_cast<double>(to) / static_cast<double>(from));
		const double halfWidth = static_cast<double>(ZERO_CROSSINGS) / cutoff;
		const int reach = static_cast<int>(std::ceil(halfWidth));
		const auto outFrames = static_cast<std::size_t>((static_cast<std::uint64_t>(in.size()) * to + from - 1) / from);
		const std::uint32_t divisor = std::gcd(from, to);
		const std::uint32_t denominator = to / divisor; // 小数の位相の種類
		const std::uint64_t step = from / divisor;
		const double beta = 9.0;
		const double besselBeta = bessel0(beta);

		// 位相ごとの係数を、初めて使うときに作る
		std::vector<std::vector<float>> table(denominator);
		std::vector<float> out(outFrames, 0.0f);
		for (std::size_t m = 0; m < outFrames; ++m)
		{
			const std::uint64_t numerator = static_cast<std::uint64_t>(m) * step;
			const std::int64_t base = static_cast<std::int64_t>(numerator / denominator);
			const auto phase = static_cast<std::uint32_t>(numerator % denominator);
			std::vector<float>& taps = table[phase];
			if (taps.empty())
			{
				taps.resize(static_cast<std::size_t>(reach) * 2 + 2);
				const double frac = static_cast<double>(phase) / static_cast<double>(denominator);
				double sum = 0.0;
				for (int j = -reach; j <= reach + 1; ++j)
				{
					const double x = static_cast<double>(j) - frac; // 入力のサンプル base + j から出力の位置までの距離 (負)
					const double d = -x;
					const double w = d / halfWidth;
					double k = 0.0;
					if (std::fabs(w) < 1.0)
					{
						const double arg = 3.14159265358979323846 * cutoff * d;
						const double sinc = std::fabs(arg) < 1e-12 ? 1.0 : std::sin(arg) / arg;
						k = cutoff * sinc * bessel0(beta * std::sqrt(1.0 - w * w)) / besselBeta;
					}
					taps[static_cast<std::size_t>(j + reach)] = static_cast<float>(k);
					sum += k;
				}
				for (float& t : taps)
				{
					t = static_cast<float>(static_cast<double>(t) / sum);
				}
			}
			double acc = 0.0;
			for (int j = -reach; j <= reach + 1; ++j)
			{
				const std::int64_t k = base + j;
				if (k >= 0 && k < static_cast<std::int64_t>(in.size()))
				{
					acc += static_cast<double>(taps[static_cast<std::size_t>(j + reach)]) * static_cast<double>(in[static_cast<std::size_t>(k)]);
				}
			}
			out[m] = static_cast<float>(acc);
		}
		return out;
	}

private:
	static std::uint16_t rd16(const std::uint8_t* p) noexcept
	{
		return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
	}

	static std::uint32_t rd32(const std::uint8_t* p) noexcept
	{
		return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
			(static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
	}

	static float sample(const std::uint8_t* s, unsigned bits, bool real) noexcept
	{
		if (real)
		{
			if (bits == 32)
			{
				const std::uint32_t raw = rd32(s);
				float v;
				std::memcpy(&v, &raw, 4);
				return v;
			}
			std::uint64_t raw = static_cast<std::uint64_t>(rd32(s)) | (static_cast<std::uint64_t>(rd32(s + 4)) << 32);
			double v;
			std::memcpy(&v, &raw, 8);
			return static_cast<float>(v);
		}
		switch (bits)
		{
		case 8: return (static_cast<int>(s[0]) - 128) / 128.0f;
		case 16: return static_cast<std::int16_t>(rd16(s)) / 32768.0f;
		case 24:
		{
			std::int32_t v = static_cast<std::int32_t>(s[0] | (s[1] << 8) | (s[2] << 16));
			if ((v & 0x800000) != 0)
			{
				v -= 0x1000000;
			}
			return static_cast<float>(v) / 8388608.0f;
		}
		default: return static_cast<float>(static_cast<std::int32_t>(rd32(s)) / 2147483648.0);
		}
	}

	static double bessel0(double x) noexcept
	{
		double sum = 1.0;
		double term = 1.0;
		const double q = x * x / 4.0;
		for (int k = 1; k < 60; ++k)
		{
			term *= q / (static_cast<double>(k) * static_cast<double>(k));
			sum += term;
			if (term < 1e-17 * sum)
			{
				break;
			}
		}
		return sum;
	}
};

} // namespace mitiru_mml
