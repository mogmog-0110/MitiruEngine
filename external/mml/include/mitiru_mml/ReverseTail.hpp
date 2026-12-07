#pragma once
/// @file ReverseTail.hpp
/// @brief 逆再生リバーブ。音の前に、残響の尾を逆向きにした膨らみを置く
/// @details 時間を逆向きに流したリバーブの応答 w[t] = sum_k h[k] x[t + k] (k は 0 以上の先の入力) を作る。
///          x の音の頭 t0 の手前で尾が膨らみ、t0 でピークになる。t0 より後ろには、その音から出る wet が無い。
///          未来の入力が要るので、出力フレーム i を出すには入力が i + hop + window フレーム目まで揃っている必要がある (先読み)。
///          実装は、入力を hop フレームずつの区間に切り、各区間を (hop + window) フレームぶん先まで取って逆順にし、
///          状態を空にしたリバーブの核に通して、逆順に戻して hop フレームを取る。区間の位置は曲の頭からの絶対フレームで決まるので、
///          入力をどう細切れに渡しても、出力は 1 ビットも変わらない。
///          window は尾が 60 dB 下がるまでの長さ (revtime) で、核の RT60 と同じにして、区間の手前で切れる尾が聞こえない大きさにしてある。
///          曲の頭から window 未満に音が来ると、膨らみは曲の頭で切れる。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mitiru_mml
{

/// @brief 逆再生の対象にするリバーブの核。Freeverb 系の並列コムと直列オールパスを、左右で長さをずらして作る
class ReverseKernel
{
public:
	ReverseKernel(float rt60Seconds, float damp, std::uint32_t sampleRate)
		: m_damp(damp)
	{
		static constexpr std::array<int, COMBS> TUNING = {1116, 1188, 1277, 1356, 1422, 1491};
		static constexpr std::array<int, ALLPASSES> ALLPASS_TUNING = {556, 225};
		const double scale = static_cast<double>(sampleRate) / 44100.0;
		for (std::size_t side = 0; side < 2; ++side)
		{
			const int spread = side == 0 ? 0 : 23;
			for (std::size_t i = 0; i < COMBS; ++i)
			{
				const std::size_t length = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround((TUNING[i] + spread) * scale)));
				Comb& comb = m_combs[side][i];
				comb.buffer.assign(length, 0.0f);
				// 1 周して length / rate 秒で g 倍になる comb が RT60 秒で 60 dB 下がる
				comb.feedback = static_cast<float>(std::pow(10.0, -3.0 * static_cast<double>(length) / (static_cast<double>(sampleRate) * static_cast<double>(rt60Seconds))));
			}
			for (std::size_t i = 0; i < ALLPASSES; ++i)
			{
				const std::size_t length = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround((ALLPASS_TUNING[i] + spread) * scale)));
				m_allpasses[side][i].buffer.assign(length, 0.0f);
			}
		}
	}

	void reset()
	{
		for (auto& side : m_combs)
		{
			for (Comb& comb : side)
			{
				std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0f);
				comb.index = 0;
				comb.filter = 0.0f;
			}
		}
		for (auto& side : m_allpasses)
		{
			for (Allpass& allpass : side)
			{
				std::fill(allpass.buffer.begin(), allpass.buffer.end(), 0.0f);
				allpass.index = 0;
			}
		}
	}

	void process(float x, float& left, float& right)
	{
		left = run(0, x);
		right = run(1, x);
	}

private:
	static constexpr std::size_t COMBS = 6;
	static constexpr std::size_t ALLPASSES = 2;
	/// @brief 6 本のコムの和が大きくなりすぎないようにする
	static constexpr float OUTPUT_GAIN = 0.2f;

	struct Comb
	{
		std::vector<float> buffer;
		std::size_t index = 0;
		float filter = 0.0f;
		float feedback = 0.0f;
	};

	struct Allpass
	{
		std::vector<float> buffer;
		std::size_t index = 0;
	};

	[[nodiscard]] float run(std::size_t side, float x)
	{
		float sum = 0.0f;
		for (Comb& comb : m_combs[side])
		{
			const float delayed = comb.buffer[comb.index];
			comb.filter = delayed * (1.0f - m_damp) + comb.filter * m_damp;
			comb.buffer[comb.index] = x + comb.filter * comb.feedback;
			if (++comb.index == comb.buffer.size())
			{
				comb.index = 0;
			}
			sum += delayed;
		}
		float y = sum * OUTPUT_GAIN;
		for (Allpass& allpass : m_allpasses[side])
		{
			const float delayed = allpass.buffer[allpass.index];
			allpass.buffer[allpass.index] = y + delayed * 0.5f;
			if (++allpass.index == allpass.buffer.size())
			{
				allpass.index = 0;
			}
			y = delayed - y;
		}
		return y;
	}

	float m_damp;
	std::array<std::array<Comb, COMBS>, 2> m_combs;
	std::array<std::array<Allpass, ALLPASSES>, 2> m_allpasses;
};

/// @brief モノラルの入力を受け、膨らむ尾 (ステレオ) を、入力より先読みの分だけ遅れて取り出す
class ReverseTail
{
public:
	/// @param timeSeconds 尾の長さ (RT60)。先読みの window になる
	ReverseTail(float timeSeconds, float damp, std::uint32_t sampleRate)
		: m_window(std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(static_cast<double>(timeSeconds) * sampleRate))))
		, m_hop(std::max<std::size_t>(256, m_window / 4))
		, m_kernel(timeSeconds, damp, sampleRate)
	{
		m_scratchLeft.resize(m_hop + m_window);
		m_scratchRight.resize(m_hop + m_window);
	}

	/// @brief 出力フレーム i が出るのに必要な入力の長さは、最悪で i + latencyFrames()
	[[nodiscard]] std::size_t latencyFrames() const noexcept
	{
		return m_hop + m_window;
	}

	void push(const float* mono, std::size_t frames)
	{
		m_input.insert(m_input.end(), mono, mono + frames);
		m_pushed += frames;
		produce();
	}

	/// @brief 入力が終わったことを知らせる。以降、入力の外は無音として、残りの尾を出せるところまで出す
	void finish()
	{
		m_finished = true;
		produce();
	}

	/// @brief まだ取り出していない、出せる wet のフレーム数。入力の長さまで
	[[nodiscard]] std::size_t available() const noexcept
	{
		const std::uint64_t ready = std::min(m_emitted, m_pushed);
		return static_cast<std::size_t>(ready - m_consumed);
	}

	[[nodiscard]] const float* peekLeft() const noexcept
	{
		return m_outLeft.data() + m_outHead;
	}

	[[nodiscard]] const float* peekRight() const noexcept
	{
		return m_outRight.data() + m_outHead;
	}

	void consume(std::size_t frames) noexcept
	{
		m_outHead += frames;
		m_consumed += frames;
		if (m_outHead >= 65536 && m_outHead * 2 >= m_outLeft.size())
		{
			m_outLeft.erase(m_outLeft.begin(), m_outLeft.begin() + static_cast<std::ptrdiff_t>(m_outHead));
			m_outRight.erase(m_outRight.begin(), m_outRight.begin() + static_cast<std::ptrdiff_t>(m_outHead));
			m_outHead = 0;
		}
	}

private:
	void produce()
	{
		for (;;)
		{
			const std::uint64_t need = m_blockStart + m_hop + m_window;
			const bool enough = m_finished ? m_blockStart < m_pushed : m_pushed >= need;
			if (!enough)
			{
				break;
			}
			computeBlock();
			m_blockStart += m_hop;
			m_emitted += m_hop;
		}
		// 次の区間より前の入力は、もう使わない
		const std::uint64_t keepFrom = m_blockStart;
		if (keepFrom > m_inputStart)
		{
			const std::size_t drop = static_cast<std::size_t>(std::min<std::uint64_t>(keepFrom - m_inputStart, m_input.size()));
			if (drop >= 65536 || drop * 2 >= m_input.size())
			{
				m_input.erase(m_input.begin(), m_input.begin() + static_cast<std::ptrdiff_t>(drop));
				m_inputStart += drop;
			}
		}
	}

	void computeBlock()
	{
		const std::size_t length = m_hop + m_window;
		m_kernel.reset();
		for (std::size_t i = 0; i < length; ++i)
		{
			// 逆向きに流す。i 番目に入れるのは、区間の中の length - 1 - i フレーム目
			const std::uint64_t absolute = m_blockStart + (length - 1 - i);
			float x = 0.0f;
			if (absolute < m_pushed)
			{
				x = m_input[static_cast<std::size_t>(absolute - m_inputStart)];
			}
			m_kernel.process(x, m_scratchLeft[i], m_scratchRight[i]);
		}
		for (std::size_t t = 0; t < m_hop; ++t)
		{
			m_outLeft.push_back(m_scratchLeft[length - 1 - t]);
			m_outRight.push_back(m_scratchRight[length - 1 - t]);
		}
	}

	std::size_t m_window;
	std::size_t m_hop;
	ReverseKernel m_kernel;
	std::vector<float> m_scratchLeft;
	std::vector<float> m_scratchRight;
	std::vector<float> m_input;
	std::uint64_t m_inputStart = 0;
	std::uint64_t m_pushed = 0;
	std::uint64_t m_blockStart = 0;
	std::uint64_t m_emitted = 0;
	std::uint64_t m_consumed = 0;
	bool m_finished = false;
	std::vector<float> m_outLeft;
	std::vector<float> m_outRight;
	std::size_t m_outHead = 0;
};

} // namespace mitiru_mml
