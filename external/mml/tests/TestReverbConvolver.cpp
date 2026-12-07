/// @file TestReverbConvolver.cpp
/// @brief 畳み込みリバーブの部品の検査: FFT、パーティション分割の畳み込み (直接の畳み込みとの一致、レイテンシ 0)、
///        WAV の読み込み、サンプルレートの変換

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "ReverbMetrics.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <complex>
#include <iostream>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

std::vector<float> noise(std::size_t n, std::uint32_t seed, float scale)
{
	std::mt19937 gen(seed);
	std::normal_distribution<float> dist(0.0f, scale);
	std::vector<float> v(n);
	for (float& x : v)
	{
		x = dist(gen);
	}
	return v;
}

/// @brief 誤差の rms を基準の rms で割った値 (dB)
double relativeErrorDb(const std::vector<double>& reference, const std::vector<float>& actual)
{
	double err = 0.0;
	double ref = 0.0;
	for (std::size_t i = 0; i < reference.size(); ++i)
	{
		const double d = reference[i] - static_cast<double>(actual[i]);
		err += d * d;
		ref += reference[i] * reference[i];
	}
	return 10.0 * std::log10(std::max(err, 1.0e-300) / std::max(ref, 1.0e-300));
}

const std::pair<std::uint32_t, std::uint32_t> RATE_PAIRS[] = {{48000, 44100}, {44100, 48000}, {96000, 44100}, {22050, 44100}};
const std::pair<std::uint32_t, std::uint32_t> TONE_PAIRS[] = {{48000, 44100}, {44100, 48000}, {88200, 44100}};

} // namespace

TEST_CASE("RealFft matches a naive DFT and inverts exactly enough", "[reverb][fft]")
{
	for (const std::size_t n : {8u, 16u, 64u, 256u, 1024u})
	{
		RealFft fft(n);
		const std::vector<float> x = noise(n, static_cast<std::uint32_t>(n), 1.0f);
		std::vector<float> spectrum(fft.bins() * 2);
		fft.forward(x.data(), spectrum.data());
		double worst = 0.0;
		for (std::size_t k = 0; k < fft.bins(); ++k)
		{
			std::complex<double> sum = 0.0;
			for (std::size_t i = 0; i < n; ++i)
			{
				const double a = -TWO_PI * static_cast<double>(k * i) / static_cast<double>(n);
				sum += static_cast<double>(x[i]) * std::complex<double>(std::cos(a), std::sin(a));
			}
			worst = std::max(worst, std::abs(sum - std::complex<double>(spectrum[k * 2], spectrum[k * 2 + 1])));
		}
		INFO("n = " << n);
		CHECK(worst < 1.0e-3);
		// 直流とナイキストの虚部は 0 (float の丸めの範囲で)
		CHECK(std::fabs(spectrum[1]) < 1.0e-5f);
		CHECK(std::fabs(spectrum[fft.bins() * 2 - 1]) < 1.0e-4f);
		std::vector<float> back(n);
		fft.inverse(spectrum.data(), back.data());
		double roundTrip = 0.0;
		for (std::size_t i = 0; i < n; ++i)
		{
			roundTrip = std::max(roundTrip, static_cast<double>(std::fabs(back[i] - x[i])));
		}
		CHECK(roundTrip < 1.0e-5);
	}
	CHECK_THROWS_AS(RealFft(100), std::invalid_argument);
	CHECK_THROWS_AS(RealFft(4), std::invalid_argument);
}

TEST_CASE("PartitionedConvolver agrees with a direct convolution to better than -100 dB", "[reverb][conv]")
{
	struct Case
	{
		std::size_t length;
		std::size_t head;
	};
	for (const Case c : {Case{1, 64}, Case{30, 64}, Case{64, 64}, Case{65, 64}, Case{200, 16}, Case{1000, 64}, Case{5000, 32}, Case{12000, 64}})
	{
		const std::vector<float> hl = noise(c.length, 11, 0.1f);
		const std::vector<float> hr = noise(c.length, 12, 0.1f);
		const std::vector<float> x = noise(c.length * 2 + 3000, 13, 1.0f);
		PartitionedConvolver conv(hl, hr, {c.head, 8192});
		std::vector<float> yl(x.size());
		std::vector<float> yr(x.size());
		for (std::size_t n = 0; n < x.size(); ++n)
		{
			conv.process(x[n], yl[n], yr[n]);
		}
		INFO("length " << c.length << " head " << c.head << " stages " << conv.stageCount());
		const double left = relativeErrorDb(directConvolve(hl, x), yl);
		const double right = relativeErrorDb(directConvolve(hr, x), yr);
		CHECK(left < -100.0);
		CHECK(right < -100.0);
		std::cout << "conv vs direct: length " << c.length << " head " << c.head << " stages " << conv.stageCount() << ": rms error " << left << " dB (L), " << right << " dB (R)" << std::endl;
	}
}

TEST_CASE("PartitionedConvolver with a 4 second stereo impulse response stays under -100 dB", "[reverb][conv]")
{
	const std::size_t length = 44100 * 4;
	std::vector<float> hl = noise(length, 21, 1.0f);
	std::vector<float> hr = noise(length, 22, 1.0f);
	for (std::size_t i = 0; i < length; ++i)
	{
		const auto decay = static_cast<float>(std::exp(-6.9 * static_cast<double>(i) / static_cast<double>(length)));
		hl[i] *= decay;
		hr[i] *= decay;
	}
	const std::vector<float> x = noise(length + 20000, 23, 1.0f);
	PartitionedConvolver conv(hl, hr, PartitionedConvolver::Config{});
	std::vector<float> yl(x.size());
	std::vector<float> yr(x.size());
	for (std::size_t n = 0; n < x.size(); ++n)
	{
		conv.process(x[n], yl[n], yr[n]);
	}
	// 全点の直接の畳み込みは重いので、一定の間隔の点だけを double の直接の和と比べる
	double err = 0.0;
	double ref = 0.0;
	double worst = 0.0;
	for (std::size_t n = 0; n < x.size(); n += 1999)
	{
		const double a = directPoint(hl, x, n);
		const double b = directPoint(hr, x, n);
		err += (a - yl[n]) * (a - yl[n]) + (b - yr[n]) * (b - yr[n]);
		ref += a * a + b * b;
		worst = std::max({worst, std::fabs(a - yl[n]), std::fabs(b - yr[n])});
	}
	const double db = 10.0 * std::log10(err / ref);
	std::cout << "conv vs direct: 4 s stereo IR, stages " << conv.stageCount() << ": rms error " << db << " dB, worst absolute error " << worst << std::endl;
	CHECK(db < -100.0);
	CHECK(conv.stageCount() >= 4);
}

TEST_CASE("PartitionedConvolver has no latency: the impulse comes out the same sample", "[reverb][conv]")
{
	std::vector<float> h = noise(20000, 31, 0.5f);
	h[0] = 0.75f;
	PartitionedConvolver conv(h, {}, PartitionedConvolver::Config{});
	CHECK(conv.channels() == 1);
	std::vector<float> out(h.size() + 100);
	for (std::size_t n = 0; n < out.size(); ++n)
	{
		float l = 0.0f;
		float r = 0.0f;
		conv.process(n == 0 ? 1.0f : 0.0f, l, r);
		out[n] = l;
		REQUIRE(l == r);
	}
	CHECK(out[0] == 0.75f);
	double worst = 0.0;
	for (std::size_t n = 0; n < h.size(); ++n)
	{
		worst = std::max(worst, static_cast<double>(std::fabs(out[n] - h[n])));
	}
	CHECK(worst < 1.0e-5);
	CHECK(std::fabs(out[h.size() + 50]) < 1.0e-6f);
}

TEST_CASE("PartitionedConvolver is the same whatever the stage layout, within the float error", "[reverb][conv]")
{
	const std::vector<float> h = noise(9000, 41, 0.2f);
	const std::vector<float> x = noise(15000, 42, 1.0f);
	std::vector<std::vector<float>> results;
	for (const std::size_t head : {16u, 64u, 256u})
	{
		PartitionedConvolver conv(h, {}, {head, 4096});
		std::vector<float> y(x.size());
		float r = 0.0f;
		for (std::size_t n = 0; n < x.size(); ++n)
		{
			conv.process(x[n], y[n], r);
		}
		results.push_back(y);
	}
	const std::vector<double> reference = directConvolve(h, x);
	for (const auto& y : results)
	{
		CHECK(relativeErrorDb(reference, y) < -100.0);
	}
}

TEST_CASE("PartitionedConvolver is deterministic and reset() returns it to the start", "[reverb][conv]")
{
	const std::vector<float> h = noise(6000, 51, 0.2f);
	const std::vector<float> x = noise(9000, 52, 1.0f);
	PartitionedConvolver conv(h, h, PartitionedConvolver::Config{});
	const auto run = [&](PartitionedConvolver& c)
	{
		std::vector<float> y(x.size());
		float r = 0.0f;
		for (std::size_t n = 0; n < x.size(); ++n)
		{
			c.process(x[n], y[n], r);
		}
		return y;
	};
	const std::vector<float> first = run(conv);
	conv.reset();
	const std::vector<float> second = run(conv);
	PartitionedConvolver other(h, h, PartitionedConvolver::Config{});
	const std::vector<float> third = run(other);
	CHECK(first == second);
	CHECK(first == third);
}

TEST_CASE("PartitionedConvolver rejects an empty or mismatched impulse response", "[reverb][conv]")
{
	CHECK_THROWS_AS(PartitionedConvolver({}, {}, PartitionedConvolver::Config{}), std::invalid_argument);
	CHECK_THROWS_AS(PartitionedConvolver(std::vector<float>(10, 1.0f), std::vector<float>(9, 1.0f), PartitionedConvolver::Config{}), std::invalid_argument);
	CHECK_THROWS_AS(PartitionedConvolver(std::vector<float>(10, 1.0f), {}, PartitionedConvolver::Config{4, 8192}), std::invalid_argument);
}

TEST_CASE("IrFile reads 16 bit, 24 bit and float WAV files, mono and stereo", "[reverb][wav]")
{
	ImpulseResponse stereo;
	stereo.sampleRate = 48000;
	stereo.left = noise(500, 61, 0.2f);
	stereo.right = noise(500, 62, 0.2f);
	ImpulseResponse mono = stereo;
	mono.right.clear();
	mono.sampleRate = 22050;

	struct Format
	{
		unsigned bits;
		bool real;
		double tolerance;
	};
	for (const Format f : {Format{16, false, 1.0 / 32000.0}, Format{24, false, 1.0 / 8000000.0}, Format{32, true, 0.0}})
	{
		for (const ImpulseResponse* source : {&stereo, &mono})
		{
			const std::vector<std::uint8_t> bytes = IrFile::writeWav(*source, f.bits, f.real);
			ImpulseResponse read;
			std::string error;
			INFO("bits " << f.bits << (f.real ? " float" : " pcm") << (source->stereo() ? " stereo" : " mono"));
			REQUIRE(IrFile::readWav(bytes.data(), bytes.size(), read, error));
			CHECK(read.sampleRate == source->sampleRate);
			CHECK(read.stereo() == source->stereo());
			REQUIRE(read.left.size() == source->left.size());
			for (std::size_t i = 0; i < read.left.size(); ++i)
			{
				REQUIRE(std::fabs(read.left[i] - source->left[i]) <= f.tolerance);
				if (source->stereo())
				{
					REQUIRE(std::fabs(read.right[i] - source->right[i]) <= f.tolerance);
				}
			}
		}
	}
}

TEST_CASE("IrFile keeps the first two channels of a multichannel WAV and refuses bad input", "[reverb][wav]")
{
	// 3 チャンネルの 16 bit PCM を手で作る
	std::vector<std::uint8_t> bytes;
	const auto put16 = [&](int v) { bytes.push_back(static_cast<std::uint8_t>(v & 0xFF)); bytes.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF)); };
	const auto put32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
	const auto tag = [&](const char* t) { for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(t[i])); };
	tag("RIFF"); put32(36 + 12); tag("WAVE"); tag("fmt "); put32(16); put16(1); put16(3); put32(44100); put32(44100 * 6); put16(6); put16(16);
	tag("data"); put32(12);
	for (const int v : {1000, 2000, 3000, -1000, -2000, -3000})
	{
		put16(v);
	}
	ImpulseResponse read;
	std::string error;
	REQUIRE(IrFile::readWav(bytes.data(), bytes.size(), read, error));
	REQUIRE(read.frames() == 2);
	CHECK(read.stereo());
	CHECK(read.left[0] == 1000.0f / 32768.0f);
	CHECK(read.right[0] == 2000.0f / 32768.0f);
	CHECK(read.left[1] == -1000.0f / 32768.0f);

	CHECK_FALSE(IrFile::readWav(bytes.data(), 8, read, error));
	CHECK_FALSE(error.empty());
	std::vector<std::uint8_t> twelveBit = bytes;
	twelveBit[34] = 12;
	CHECK_FALSE(IrFile::readWav(twelveBit.data(), twelveBit.size(), read, error));
	CHECK(error.find("12 bit") != std::string::npos);
	CHECK_FALSE(IrFile::readWavFile("E:/user/_tmp_mml_space/does_not_exist.wav", read, error));

	// data の前のチャンクが、ファイルの残りよりずっと大きな大きさを宣言している (切れたファイル、壊れたヘッダー) 場合も、範囲の外を読まずに断る
	std::vector<std::uint8_t> huge(bytes.begin(), bytes.begin() + 36);
	const std::uint8_t junk[] = {'J', 'U', 'N', 'K', 0xF0, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
	for (const std::uint8_t b : junk)
	{
		huge.push_back(b);
	}
	CHECK_FALSE(IrFile::readWav(huge.data(), huge.size(), read, error));
	CHECK(error.find("data") != std::string::npos);
}

TEST_CASE("Resampling an impulse response moves an impulse by the ratio and keeps its height", "[reverb][resample]")
{
	for (const auto& [from, to] : RATE_PAIRS)
	{
		std::vector<float> in(4800, 0.0f);
		in[1200] = 1.0f;
		const std::vector<float> out = IrFile::resample(in, from, to);
		INFO(from << " to " << to);
		CHECK(out.size() == (in.size() * to + from - 1) / from);
		std::size_t peak = 0;
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			if (std::fabs(out[i]) > std::fabs(out[peak])) peak = i;
		}
		const double expected = 1200.0 * static_cast<double>(to) / static_cast<double>(from);
		CHECK(std::fabs(static_cast<double>(peak) - expected) <= 0.5);
		// 位置が整数なら、高さは 1 のまま (遮断が入るので、ダウンサンプルでは少し下がる)
		if ((1200ull * to) % from == 0 && to >= from)
		{
			CHECK(std::fabs(out[peak]) > 0.99f);
		}
	}
}

TEST_CASE("Resampling keeps the frequency and the amplitude of a tone", "[reverb][resample]")
{
	for (const auto& [from, to] : TONE_PAIRS)
	{
		std::vector<float> in(from);
		for (std::size_t i = 0; i < in.size(); ++i)
		{
			in[i] = static_cast<float>(0.5 * std::sin(TWO_PI * 1000.0 * static_cast<double>(i) / static_cast<double>(from)));
		}
		const std::vector<float> out = IrFile::resample(in, from, to);
		INFO(from << " to " << to);
		REQUIRE(out.size() > to / 2);
		// 両端の切れ目の影響を避けて、真ん中で測る
		const std::size_t start = to / 4;
		const std::size_t count = to / 2;
		CHECK(std::fabs(toneAmplitude(out, start, count, 1000.0, to) - 0.5) < 0.005);
		// 周波数がずれていれば、1000 Hz の成分は落ちる。隣の 1010 Hz の成分は、ウィンドウの漏れ程度に小さい
		CHECK(toneAmplitude(out, start, count, 1010.0, to) < 0.02);
		// 出力の波形そのものが 1000 Hz の正弦波に位相まで合う (位置がずれていないこと)
		double worst = 0.0;
		for (std::size_t i = start; i < start + count; ++i)
		{
			const double expected = 0.5 * std::sin(TWO_PI * 1000.0 * static_cast<double>(i) / static_cast<double>(to));
			worst = std::max(worst, std::fabs(expected - static_cast<double>(out[i])));
		}
		CHECK(worst < 0.002);
	}
}

TEST_CASE("Resampling down removes a tone above the new Nyquist frequency", "[reverb][resample]")
{
	std::vector<float> in(48000);
	for (std::size_t i = 0; i < in.size(); ++i)
	{
		in[i] = static_cast<float>(0.5 * std::sin(TWO_PI * 20000.0 * static_cast<double>(i) / 48000.0));
	}
	const std::vector<float> out = IrFile::resample(in, 48000, 32000);
	double peak = 0.0;
	for (std::size_t i = 4000; i + 4000 < out.size(); ++i)
	{
		peak = std::max(peak, static_cast<double>(std::fabs(out[i])));
	}
	CHECK(toDb(peak / 0.5) < -60.0);
}

TEST_CASE("Resampling an impulse response keeps its reverberation time", "[reverb][resample]")
{
	const SynthIrSettings settings = SynthIrSettings::forPreset(IrPreset::Room);
	const ImpulseResponse at48 = ReverbIr::synthesize(settings, 48000, false);
	const std::vector<float> at441 = IrFile::resample(at48.left, 48000, 44100);
	const double a = reverbTime30(at48.left, 48000.0);
	const double b = reverbTime30(at441, 44100.0);
	INFO("48 kHz " << a << " s, 44.1 kHz " << b << " s");
	REQUIRE(a > 0.0);
	CHECK(std::fabs(b - a) / a < 0.02);
	CHECK(std::fabs(static_cast<double>(at441.size()) / 44100.0 - static_cast<double>(at48.left.size()) / 48000.0) < 1.0 / 44100.0 + 1.0e-9);
}

TEST_CASE("IR files at another sample rate are converted when the reverb is built", "[reverb][resample][modern]")
{
	NamedReverbSettings settings;
	settings.engine = ReverbEngine::Convolution;
	settings.normalize = false;
	auto ir = std::make_shared<ImpulseResponse>();
	ir->sampleRate = 48000;
	ir->left.assign(9600, 0.0f);
	ir->left[4800] = 1.0f;
	settings.ir = ir;
	const ImpulseResponse prepared = prepareIr(settings, 44100);
	CHECK(prepared.sampleRate == 44100);
	CHECK(prepared.frames() == 8820);
	std::size_t peak = 0;
	for (std::size_t i = 0; i < prepared.left.size(); ++i)
	{
		if (std::fabs(prepared.left[i]) > std::fabs(prepared.left[peak])) peak = i;
	}
	CHECK(peak == 4410);
}
