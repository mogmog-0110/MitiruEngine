#pragma once
/// @file PartitionedConvolver.hpp
/// @brief レイテンシ 0 の、パーティション分割の FFT 畳み込み (モノラル入力、1 本か 2 本の IR)
/// @details IR の先頭 headTaps 個は時間領域の FIR で、残りは長さが 4 倍ずつ増える段 (ブロック長 headTaps、4 倍、16 倍…)
///          の overlap-save で畳む。どの段も、IR の担当範囲の先頭が自分のブロック長以上なので、入力が揃った時点で
///          次のブロックぶんの出力が決まり、出力を遅らせずに済む。段ごとのブロックの境目は、呼び出し側のフレーム数ではなく
///          1 サンプルずつ進める内部のカウンターで決まる。そのため process() を何サンプルずつ呼んでも結果は同じ float になる
///          (ModernSong::render() の一括描画と ModernSongStream の 1024 フレームずつの描画をビット一致させるため)。
///          各段の出力を足す順は固定で、1 つの段の複素数の積和は決まった順に足す。

#include <mitiru_mml/RealFft.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

namespace mitiru_mml
{

class PartitionedConvolver
{
public:
	struct Config
	{
		std::size_t headTaps = 64;     ///< 時間領域で畳む先頭のタップ数と、最初の段のブロック長。2 のべき乗で 8 以上
		std::size_t maxBlock = 4096;   ///< 段のブロック長がこの値以上になったら、その段が残りの IR を全部持つ。大きいほど平均は軽いが、1 回の山が高くなる (測った数字は MML_MODERN.md)
	};

	/// @param irRight 空なら、出力の左右は同じ (モノラルの IR)
	PartitionedConvolver(const std::vector<float>& irLeft, const std::vector<float>& irRight, const Config& config)
		: m_channels(irRight.empty() ? 1 : 2)
	{
		if (irLeft.empty())
		{
			throw std::invalid_argument("PartitionedConvolver: the impulse response is empty");
		}
		if (!irRight.empty() && irRight.size() != irLeft.size())
		{
			throw std::invalid_argument("PartitionedConvolver: left and right impulse responses differ in length");
		}
		if (config.headTaps < 8 || (config.headTaps & (config.headTaps - 1)) != 0)
		{
			throw std::invalid_argument("PartitionedConvolver: headTaps must be a power of two of at least 8");
		}
		const std::size_t length = irLeft.size();
		m_headTaps = std::min(config.headTaps, length);
		m_head[0].assign(irLeft.begin(), irLeft.begin() + static_cast<std::ptrdiff_t>(m_headTaps));
		if (m_channels == 2)
		{
			m_head[1].assign(irRight.begin(), irRight.begin() + static_cast<std::ptrdiff_t>(m_headTaps));
		}
		// 4 タップずつ回すので、足りない分は 0 で埋める
		const std::size_t padded = (m_headTaps + 3) / 4 * 4;
		for (auto& h : m_head)
		{
			h.resize(padded, 0.0f);
		}
		m_history.assign(padded * 2, 0.0f);
		m_historyPos = 0;
		m_historySpan = padded;

		std::size_t position = m_headTaps;
		std::size_t block = config.headTaps;
		while (position < length)
		{
			const std::size_t remaining = length - position;
			const std::size_t wanted = (remaining + block - 1) / block;
			const bool last = wanted <= 3 || block >= config.maxBlock;
			const std::size_t parts = last ? wanted : 3;
			m_stages.push_back(makeStage(block, parts, position, irLeft, irRight));
			position += parts * block;
			if (last)
			{
				break;
			}
			block *= 4;
		}
	}

	[[nodiscard]] std::size_t channels() const noexcept
	{
		return m_channels;
	}

	[[nodiscard]] std::size_t stageCount() const noexcept
	{
		return m_stages.size();
	}

	/// @brief 1 サンプルを入れて、そのサンプルの時刻の出力 (IR の全部を畳んだ値) を返す
	void process(float x, float& left, float& right)
	{
		m_historyPos = (m_historyPos == 0) ? m_historySpan - 1 : m_historyPos - 1;
		m_history[m_historyPos] = x;
		m_history[m_historyPos + m_historySpan] = x;
		const float* window = m_history.data() + m_historyPos;
		float l = dot(m_head[0].data(), window, m_head[0].size());
		float r = 0.0f;
		if (m_channels == 2)
		{
			r = dot(m_head[1].data(), window, m_head[1].size());
		}
		for (Stage& stage : m_stages)
		{
			l += stage.out[0][stage.fill];
			if (m_channels == 2)
			{
				r += stage.out[1][stage.fill];
			}
			stage.in[stage.block + stage.fill] = x;
			if (++stage.fill == stage.block)
			{
				fire(stage);
			}
		}
		left = l;
		right = (m_channels == 2) ? r : l;
	}

	/// @brief 状態を空にする (IR は残す)
	void reset()
	{
		std::fill(m_history.begin(), m_history.end(), 0.0f);
		m_historyPos = 0;
		for (Stage& stage : m_stages)
		{
			std::fill(stage.in.begin(), stage.in.end(), 0.0f);
			std::fill(stage.fdl.begin(), stage.fdl.end(), 0.0f);
			for (auto& o : stage.out)
			{
				std::fill(o.begin(), o.end(), 0.0f);
			}
			stage.fill = 0;
			stage.newest = 0;
		}
	}

private:
	struct Stage
	{
		std::size_t block = 0;
		std::size_t parts = 0;
		std::unique_ptr<RealFft> fft;
		std::size_t bins = 0;
		std::array<std::vector<float>, 2> filter;   ///< 左右の IR の各パーティションのスペクトル (parts * bins * 2)
		std::vector<float> fdl;                     ///< 直近 parts 個の入力のスペクトル (リング)
		std::size_t newest = 0;
		std::vector<float> in;                      ///< 前のブロックと今のブロックを続けた 2 * block 個
		std::array<std::vector<float>, 2> out;      ///< 次のブロックの間に足す、block 個
		std::vector<float> acc;
		std::vector<float> time;
		std::size_t fill = 0;
	};

	[[nodiscard]] Stage makeStage(std::size_t block, std::size_t parts, std::size_t start,
		const std::vector<float>& irLeft, const std::vector<float>& irRight) const
	{
		Stage stage;
		stage.block = block;
		stage.parts = parts;
		stage.fft = std::make_unique<RealFft>(block * 2);
		stage.bins = stage.fft->bins();
		const std::size_t channels = irRight.empty() ? 1 : 2;
		std::vector<float> padded(block * 2, 0.0f);
		for (std::size_t c = 0; c < channels; ++c)
		{
			const std::vector<float>& ir = (c == 0) ? irLeft : irRight;
			stage.filter[c].assign(parts * stage.bins * 2, 0.0f);
			for (std::size_t p = 0; p < parts; ++p)
			{
				std::fill(padded.begin(), padded.end(), 0.0f);
				const std::size_t from = start + p * block;
				for (std::size_t i = 0; i < block && from + i < ir.size(); ++i)
				{
					padded[i] = ir[from + i];
				}
				stage.fft->forward(padded.data(), stage.filter[c].data() + p * stage.bins * 2);
			}
			stage.out[c].assign(block, 0.0f);
		}
		stage.fdl.assign(parts * stage.bins * 2, 0.0f);
		stage.in.assign(block * 2, 0.0f);
		stage.acc.assign(stage.bins * 2, 0.0f);
		stage.time.assign(block * 2, 0.0f);
		return stage;
	}

	/// @brief 4 本の部分和で足す。足す順を固定して、Debug と Release で同じ値にする
	[[nodiscard]] static float dot(const float* h, const float* x, std::size_t n) noexcept
	{
		float s0 = 0.0f;
		float s1 = 0.0f;
		float s2 = 0.0f;
		float s3 = 0.0f;
		for (std::size_t i = 0; i < n; i += 4)
		{
			s0 += h[i] * x[i];
			s1 += h[i + 1] * x[i + 1];
			s2 += h[i + 2] * x[i + 2];
			s3 += h[i + 3] * x[i + 3];
		}
		return (s0 + s1) + (s2 + s3);
	}

	void fire(Stage& stage)
	{
		const std::size_t width = stage.bins * 2;
		// 新しい入力のスペクトルを、いちばん古い場所へ上書きして newest にする
		stage.newest = (stage.newest == 0) ? stage.parts - 1 : stage.newest - 1;
		stage.fft->forward(stage.in.data(), stage.fdl.data() + stage.newest * width);
		for (std::size_t c = 0; c < m_channels; ++c)
		{
			std::fill(stage.acc.begin(), stage.acc.end(), 0.0f);
			for (std::size_t p = 0; p < stage.parts; ++p)
			{
				const float* x = stage.fdl.data() + ((stage.newest + p) % stage.parts) * width;
				const float* h = stage.filter[c].data() + p * width;
				float* a = stage.acc.data();
				for (std::size_t k = 0; k < width; k += 2)
				{
					a[k] += x[k] * h[k] - x[k + 1] * h[k + 1];
					a[k + 1] += x[k] * h[k + 1] + x[k + 1] * h[k];
				}
			}
			stage.fft->inverse(stage.acc.data(), stage.time.data());
			std::copy(stage.time.begin() + static_cast<std::ptrdiff_t>(stage.block), stage.time.end(), stage.out[c].begin());
		}
		std::copy(stage.in.begin() + static_cast<std::ptrdiff_t>(stage.block), stage.in.end(), stage.in.begin());
		stage.fill = 0;
	}

	std::size_t m_channels;
	std::size_t m_headTaps = 0;
	std::array<std::vector<float>, 2> m_head;
	std::vector<float> m_history;
	std::size_t m_historyPos = 0;
	std::size_t m_historySpan = 0;
	std::vector<Stage> m_stages;
};

} // namespace mitiru_mml
