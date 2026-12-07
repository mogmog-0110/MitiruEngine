#pragma once
/// @file VariantStream.hpp
/// @brief `#variant` の曲を、終わりなく流す
/// @details 部品を partsPerSegment 個ずつの区間に分け、区間ごとに ModernSongStream を作る。区間の最後の部品のあとで次の区間を始め、
///          前の区間の残響の尾と、鳴り終わっていない音は、次の区間に重ねて足す (どちらも線形の足し算なので、尾は途切れない)。
///          部品の選び方 (VariantSequence) は区間をまたいで続くので、next の規則は区間の継ぎ目でも守られ、同じ種からは同じ並びになる。
///          read() の塊の切り方で結果は変わらない。
///
///          1 つの ModernSong::render() とは、ビットまで同じにならない。区間ごとにリミッター、コンプレッサー、送りの残響が別なので、
///          継ぎ目より前の状態は次の区間に引き継がれず、尾の音だけが足される。曲全体を 1 つの ModernSongStream で流す場合
///          (部品が有限個) は、一括の render() とビットまで同じ。

#include <mitiru_mml/ModernSongStream.hpp>
#include <mitiru_mml/Variant.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

namespace mitiru_mml
{

class VariantStream
{
public:
	/// @param song #variant を持つ曲 (コピーして使う)
	/// @param seed 部品を選ぶ種
	/// @param partsPerSegment 1 つの区間に並べる部品の数 (1 以上)。小さいほど、準備の時間とメモリが小さい
	/// @throws std::invalid_argument #variant が無い、または partsPerSegment が 1 未満のとき
	VariantStream(const ModernSong& song, std::uint32_t seed, int partsPerSegment = 4)
		: m_song(song)
		, m_sequence(m_song.variant(), seed)
		, m_partsPerSegment(partsPerSegment)
	{
		if (partsPerSegment < 1)
		{
			throw std::invalid_argument("VariantStream: partsPerSegment must be 1 or more");
		}
		startSegment(0);
	}

	VariantStream(const VariantStream&) = delete;
	VariantStream& operator=(const VariantStream&) = delete;

	[[nodiscard]] std::uint32_t sampleRate() const noexcept
	{
		return m_song.options().sampleRate;
	}

	/// @brief frames フレームを float ステレオ (L, R, L, R...) で取り出す。曲は終わらないので、いつも frames を返す
	std::size_t read(float* out, std::size_t frames)
	{
		std::fill(out, out + frames * 2, 0.0f);
		std::size_t done = 0;
		while (done < frames)
		{
			const std::uint64_t boundary = m_segmentStart + m_bodyFrames;
			if (m_position >= boundary)
			{
				startSegment(boundary);
				continue;
			}
			const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(frames - done, boundary - m_position));
			m_scratch.resize(n * 2);
			for (Active& active : m_active)
			{
				if (active.finished)
				{
					continue;
				}
				const std::size_t got = active.stream->read(m_scratch.data(), n);
				for (std::size_t i = 0; i < got * 2; ++i)
				{
					out[done * 2 + i] += m_scratch[i];
				}
				active.finished = got < n;
			}
			m_active.erase(std::remove_if(m_active.begin(), m_active.end(), [](const Active& a) { return a.finished; }), m_active.end());
			done += n;
			m_position += n;
		}
		return frames;
	}

	/// @brief ここまでに始めた部品の並び (区間をまたいで続く)
	[[nodiscard]] const std::vector<int>& startedParts() const noexcept
	{
		return m_started;
	}

	/// @brief ここまでに取り出したフレーム数
	[[nodiscard]] std::uint64_t position() const noexcept
	{
		return m_position;
	}

private:
	struct Active
	{
		std::unique_ptr<ModernSongStream> stream;
		bool finished = false;
	};

	void startSegment(std::uint64_t start)
	{
		std::vector<int> order;
		for (int i = 0; i < m_partsPerSegment; ++i)
		{
			order.push_back(m_sequence.next(false));
		}
		ModernSong segment = m_song;
		segment.setVariantOrder(order);
		m_bodyFrames = segment.variantBodyFrames();
		m_segmentStart = start;
		m_started.insert(m_started.end(), order.begin(), order.end());
		Active active;
		active.stream = std::make_unique<ModernSongStream>(segment);
		m_active.push_back(std::move(active));
	}

	ModernSong m_song;
	VariantSequence m_sequence;
	int m_partsPerSegment;
	std::uint64_t m_segmentStart = 0;
	std::uint64_t m_bodyFrames = 0;
	std::uint64_t m_position = 0;
	std::vector<Active> m_active;
	std::vector<int> m_started;
	std::vector<float> m_scratch;
};

} // namespace mitiru_mml
