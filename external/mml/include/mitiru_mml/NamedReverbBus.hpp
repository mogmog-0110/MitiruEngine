#pragma once
/// @file NamedReverbBus.hpp
/// @brief 名前付きリバーブ (NamedReverbSettings) ごとのバス。SendBus と同じ作りで、リバーブ 1 つにモノラルのバス 1 本
/// @details トラックの送りを、リバーブごとのモノラルのバスに足し、1 サンプルずつ NamedReverbStream に通して、
///          戻りを mix の左右へ足す。一括の render() とストリームが同じ部品を同じ順に呼ぶので、塊の切り方によらず同じ float になる。
///          送りが 1 つも無いリバーブは、状態も IR も作らない。

#include <mitiru_mml/NamedReverb.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace mitiru_mml
{

class NamedReverbBus
{
public:
	/// @param used settings と同じ長さ。false のリバーブは作らない
	NamedReverbBus(const std::vector<NamedReverbSettings>& settings, const std::vector<bool>& used, std::uint32_t sampleRate)
		: m_count(settings.size()), m_streams(settings.size()), m_input(settings.size()), m_left(settings.size()), m_right(settings.size())
	{
		for (std::size_t i = 0; i < m_count; ++i)
		{
			if (i < used.size() && used[i])
			{
				m_streams[i] = std::make_unique<NamedReverbStream>(settings[i], sampleRate);
			}
		}
	}

	[[nodiscard]] std::size_t count() const noexcept
	{
		return m_count;
	}

	[[nodiscard]] bool used(std::size_t index) const noexcept
	{
		return m_streams[index] != nullptr;
	}

	void begin(std::size_t frames)
	{
		for (std::size_t i = 0; i < m_count; ++i)
		{
			if (m_streams[i])
			{
				m_input[i].assign(frames, 0.0f);
			}
		}
	}

	/// @param amounts リバーブごとの送り量 (0〜1)。0 には足さない
	void addTap(const float* stereo, std::size_t frames, const std::vector<float>& amounts)
	{
		for (std::size_t e = 0; e < m_count && e < amounts.size(); ++e)
		{
			if (amounts[e] <= 0.0f || !m_streams[e])
			{
				continue;
			}
			std::vector<float>& bus = m_input[e];
			for (std::size_t i = 0; i < frames; ++i)
			{
				bus[i] += (0.5f * (stereo[i * 2] + stereo[i * 2 + 1])) * amounts[e];
			}
		}
	}

	/// @brief バスをリバーブに通し、戻りを mix (L, R, L, R...) の左右に足す
	void process(float* mix, std::size_t frames)
	{
		for (std::size_t e = 0; e < m_count; ++e)
		{
			if (!m_streams[e])
			{
				continue;
			}
			m_left[e].resize(frames);
			m_right[e].resize(frames);
			for (std::size_t i = 0; i < frames; ++i)
			{
				m_streams[e]->process(m_input[e][i], m_left[e][i], m_right[e][i]);
			}
			for (std::size_t i = 0; i < frames; ++i)
			{
				mix[i * 2] += m_left[e][i];
				mix[i * 2 + 1] += m_right[e][i];
			}
		}
	}

	[[nodiscard]] const std::vector<float>& returnsLeft(std::size_t index) const noexcept
	{
		return m_left[index];
	}

	[[nodiscard]] const std::vector<float>& returnsRight(std::size_t index) const noexcept
	{
		return m_right[index];
	}

private:
	std::size_t m_count;
	std::vector<std::unique_ptr<NamedReverbStream>> m_streams;
	std::vector<std::vector<float>> m_input;
	std::vector<std::vector<float>> m_left;
	std::vector<std::vector<float>> m_right;
};

} // namespace mitiru_mml
