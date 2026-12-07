#pragma once
/// @file SamplerRigTools.hpp
/// @brief サンプラーの検査と測定で共有する道具: Device を直接鳴らす台、波形の測り方、WAV と SFZ の一時ファイル

#include <mitiru_mml/Sf2File.hpp>
#include <mitiru_mml/SamplerDevice.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace mitiru_mml_test
{

/// @brief SamplerDevice を直接鳴らして、左右の和 (モノラル) を溜める台
class SamplerRig
{
public:
	static constexpr double RATE = 44100.0;

	explicit SamplerRig(std::shared_ptr<const mitiru_mml::Sf2File> soundFont = nullptr, std::uint32_t rate = 44100)
		: device(rate)
	{
		if (soundFont)
		{
			device.setSoundFont(std::move(soundFont));
		}
	}

	void write(std::uint32_t reg, std::uint32_t value, std::uint32_t channel = 0)
	{
		device.write(channel, reg, value);
	}

	void noteOn(int key, int velocity, std::uint32_t channel = 0)
	{
		device.write(channel, mitiru_mml::SamplerDevice::REG_NOTE_ON, static_cast<std::uint32_t>(key) | (static_cast<std::uint32_t>(velocity) << 8));
	}

	void noteOff(std::uint32_t channel = 0)
	{
		device.write(channel, mitiru_mml::SamplerDevice::REG_NOTE_OFF, 0);
	}

	/// @brief frames だけ進めて、左右の和を mono に足す
	void run(std::size_t frames)
	{
		std::vector<float> buffer(frames * 2);
		device.generate(buffer.data(), static_cast<std::uint32_t>(frames));
		for (std::size_t i = 0; i < frames; ++i)
		{
			mono.push_back(buffer[i * 2] + buffer[i * 2 + 1]);
		}
	}

	/// @brief 秒数で進める (今の位置から数えて、その時刻まで)
	void runUntil(double seconds)
	{
		const auto target = static_cast<std::size_t>(std::lround(seconds * RATE));
		if (target > mono.size())
		{
			run(target - mono.size());
		}
	}

	mitiru_mml::SamplerDevice device;
	std::vector<float> mono;
};

[[nodiscard]] inline double rmsOf(const std::vector<float>& x, std::size_t from, std::size_t count)
{
	double sum = 0.0;
	const std::size_t end = std::min(x.size(), from + count);
	for (std::size_t i = from; i < end; ++i)
	{
		sum += static_cast<double>(x[i]) * static_cast<double>(x[i]);
	}
	return end > from ? std::sqrt(sum / static_cast<double>(end - from)) : 0.0;
}

[[nodiscard]] inline double peakOf(const std::vector<float>& x, std::size_t from, std::size_t count)
{
	double peak = 0.0;
	const std::size_t end = std::min(x.size(), from + count);
	for (std::size_t i = from; i < end; ++i)
	{
		peak = std::max(peak, std::fabs(static_cast<double>(x[i])));
	}
	return peak;
}

[[nodiscard]] inline std::size_t frameOf(double seconds)
{
	return static_cast<std::size_t>(std::lround(seconds * SamplerRig::RATE));
}

/// @brief 周期 period サンプルの繰り返しの波形が、fromHarmonic 次以上の倍音に持つエネルギーの割合 (0〜1)
/// @details count は period の整数倍にする (倍音を漏れなく分ける)。441 Hz (period 100) の 5 次は 2205 Hz
[[nodiscard]] inline double harmonicShare(const std::vector<float>& x, std::size_t from, std::size_t count, int period, int fromHarmonic)
{
	double total = 0.0;
	double high = 0.0;
	const double two_pi = 2.0 * 3.14159265358979323846;
	for (int k = 1; k < period / 2; ++k)
	{
		double re = 0.0;
		double im = 0.0;
		for (std::size_t n = 0; n < count && from + n < x.size(); ++n)
		{
			const double angle = two_pi * static_cast<double>(k) * static_cast<double>(n % static_cast<std::size_t>(period)) / static_cast<double>(period);
			re += static_cast<double>(x[from + n]) * std::cos(angle);
			im -= static_cast<double>(x[from + n]) * std::sin(angle);
		}
		const double power = re * re + im * im;
		total += power;
		if (k >= fromHarmonic)
		{
			high += power;
		}
	}
	return total > 0.0 ? high / total : 0.0;
}

[[nodiscard]] inline double toDb(double ratio)
{
	return 10.0 * std::log10(std::max(ratio, 1.0e-30));
}

/// @brief PCM 16 か 24 bit のモノラル WAV のバイト列 (samples は -1〜1)
[[nodiscard]] inline std::vector<std::uint8_t> makeWav(const std::vector<float>& samples, int bits, std::uint32_t rate = 44100)
{
	std::vector<std::uint8_t> out;
	const auto put16 = [&out](std::uint32_t v) { out.push_back(static_cast<std::uint8_t>(v)); out.push_back(static_cast<std::uint8_t>(v >> 8)); };
	const auto put32 = [&](std::uint32_t v) { put16(v & 0xFFFFu); put16(v >> 16); };
	const auto tag = [&out](const char* t) { out.insert(out.end(), t, t + 4); };
	const std::uint32_t bytes = static_cast<std::uint32_t>(bits / 8);
	const std::uint32_t dataSize = static_cast<std::uint32_t>(samples.size()) * bytes;
	tag("RIFF"); put32(36 + dataSize); tag("WAVE");
	tag("fmt "); put32(16); put16(1); put16(1); put32(rate); put32(rate * bytes); put16(bytes); put16(static_cast<std::uint32_t>(bits));
	tag("data"); put32(dataSize);
	for (const float s : samples)
	{
		if (bits == 16)
		{
			put16(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(s * 32768.0f))) & 0xFFFFu);
		}
		else
		{
			const auto v = static_cast<std::int32_t>(std::lround(static_cast<double>(s) * 8388608.0));
			out.push_back(static_cast<std::uint8_t>(v));
			out.push_back(static_cast<std::uint8_t>(v >> 8));
			out.push_back(static_cast<std::uint8_t>(v >> 16));
		}
	}
	return out;
}

/// @brief テストごとの一時フォルダー (TEMP の下)。使い終わると消す
class TempDir
{
public:
	explicit TempDir(const std::string& name)
		: m_path(std::filesystem::temp_directory_path() / ("mml_sampler_" + name))
	{
		std::filesystem::remove_all(m_path);
		std::filesystem::create_directories(m_path);
	}

	~TempDir()
	{
		std::error_code ignored;
		std::filesystem::remove_all(m_path, ignored);
	}

	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;

	[[nodiscard]] std::string path(const std::string& file) const
	{
		return (m_path / file).generic_string();
	}

	void write(const std::string& file, const std::vector<std::uint8_t>& bytes) const
	{
		std::filesystem::create_directories((m_path / file).parent_path());
		std::ofstream out(m_path / file, std::ios::binary);
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}

	void write(const std::string& file, const std::string& text) const
	{
		write(file, std::vector<std::uint8_t>(text.begin(), text.end()));
	}

private:
	std::filesystem::path m_path;
};

/// @brief 振幅 amplitude、周期 period サンプルの正弦波を frames 個
[[nodiscard]] inline std::vector<float> sineWave(std::size_t frames, int period, float amplitude)
{
	std::vector<float> out(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		out[i] = amplitude * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(period)));
	}
	return out;
}

} // namespace mitiru_mml_test
