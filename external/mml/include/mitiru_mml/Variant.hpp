#pragma once
/// @file Variant.hpp
/// @brief `#variant`: 部品 (パート) の候補を、種から決まる擬似乱数で選んでつなぐ
/// @details 同じ種からは必ず同じ並びになる (xorshift だけを使い、rand() と時刻は使わない)。
///          どの部品の次にどれを選べるか (next)、選ばれやすさ (weight)、最初と最後の部品、同じ部品を続けてよいかを持つ。

#include <mitiru_mml/ModernRng.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace mitiru_mml
{

/// @brief 部品 1 つの選ばれ方
struct VariantPart
{
	std::string name;
	int weight = 1;                  ///< 選ばれやすさ。0 なら first か next で名指しされたときだけ
	std::vector<std::string> next;   ///< この部品の次に選べる部品。空なら、どれでも (`*` と同じ)
	int line = 0;
	int column = 0;
	int nextColumn = 0;              ///< next= の値の列 (読み取りの報告に使う)
};

/// @brief `#variant` の定義
struct VariantSpec
{
	bool defined = false;
	std::vector<VariantPart> parts;
	int count = 8;                   ///< 並べる部品の数
	std::string first;               ///< 空なら weight で選ぶ
	std::string last;                ///< 空なら、最後も weight で選ぶ。書くと、最後の 1 つだけがこの部品で、途中には現れない
	bool allowRepeat = true;         ///< false なら、ほかに選べる部品があるかぎり同じ部品を続けない
	std::uint32_t seed = 1;          ///< 曲に書いた種。ゲームが ModernSong::setVariantSeed で替えられる
	int line = 0;                    ///< #variant の行 (0 なら書かれていない)
	int firstColumn = 0;
	int lastColumn = 0;

	[[nodiscard]] int indexOf(const std::string& name) const noexcept
	{
		for (std::size_t i = 0; i < parts.size(); ++i)
		{
			if (parts[i].name == name)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}
};

/// @brief 部品を 1 つずつ選んでいく (途中から続けられる。終わりのない再生が、続きを選ぶのに使う)
class VariantSequence
{
public:
	VariantSequence(const VariantSpec& spec, std::uint32_t seed)
		: m_spec(&spec)
		, m_rng(mixSeed(seed, 0x5641u, 0x5254u))
	{
		if (!spec.defined || spec.parts.empty())
		{
			throw std::invalid_argument("variant: no parts are defined");
		}
	}

	/// @brief 次の部品の番号
	/// @param final これが最後の 1 つか。最後が決まっている (last) ときは、それを返す
	/// @throws std::invalid_argument 前の部品の next に、選べる部品が 1 つもないとき
	[[nodiscard]] int next(bool final = false)
	{
		const VariantSpec& spec = *m_spec;
		std::vector<int> candidates;
		const int lastIndex = spec.last.empty() ? -1 : spec.indexOf(spec.last);
		if (m_previous < 0)
		{
			if (!spec.first.empty())
			{
				candidates.push_back(spec.indexOf(spec.first));
			}
			else
			{
				for (std::size_t i = 0; i < spec.parts.size(); ++i)
				{
					candidates.push_back(static_cast<int>(i));
				}
			}
		}
		else
		{
			const VariantPart& before = spec.parts[static_cast<std::size_t>(m_previous)];
			for (std::size_t i = 0; i < spec.parts.size(); ++i)
			{
				const bool allowed = before.next.empty()
					|| std::find(before.next.begin(), before.next.end(), "*") != before.next.end()
					|| std::find(before.next.begin(), before.next.end(), spec.parts[i].name) != before.next.end();
				if (allowed)
				{
					candidates.push_back(static_cast<int>(i));
				}
			}
		}
		if (lastIndex >= 0)
		{
			const auto isLast = [lastIndex](int i) { return i == lastIndex; };
			if (final)
			{
				if (std::find(candidates.begin(), candidates.end(), lastIndex) == candidates.end())
				{
					throw std::invalid_argument("variant: part '" + (m_previous >= 0 ? spec.parts[static_cast<std::size_t>(m_previous)].name : std::string("(start)"))
						+ "' cannot be followed by the last part '" + spec.last + "'");
				}
				candidates.assign(1, lastIndex);
			}
			else
			{
				candidates.erase(std::remove_if(candidates.begin(), candidates.end(), isLast), candidates.end());
			}
		}
		if (!spec.allowRepeat && m_previous >= 0 && candidates.size() > 1)
		{
			candidates.erase(std::remove(candidates.begin(), candidates.end(), m_previous), candidates.end());
		}
		if (candidates.empty())
		{
			throw std::invalid_argument("variant: part '" + (m_previous >= 0 ? spec.parts[static_cast<std::size_t>(m_previous)].name : std::string("(start)"))
				+ "' has no part it may be followed by");
		}
		std::uint64_t total = 0;
		for (const int c : candidates)
		{
			total += static_cast<std::uint64_t>(std::max(0, spec.parts[static_cast<std::size_t>(c)].weight));
		}
		int chosen = candidates.front();
		if (candidates.size() > 1 || total == 0)
		{
			// weight が全部 0 なら、等しい重みで選ぶ
			const bool uniform = (total == 0);
			const std::uint64_t sum = uniform ? candidates.size() : total;
			std::uint64_t r = m_rng.nextU32() % sum;
			for (const int c : candidates)
			{
				const std::uint64_t w = uniform ? 1u : static_cast<std::uint64_t>(std::max(0, spec.parts[static_cast<std::size_t>(c)].weight));
				if (r < w)
				{
					chosen = c;
					break;
				}
				r -= w;
			}
		}
		else
		{
			static_cast<void>(m_rng.nextU32());
		}
		m_previous = chosen;
		return chosen;
	}

	/// @brief 直前に選んだ部品。まだなら -1
	[[nodiscard]] int previous() const noexcept
	{
		return m_previous;
	}

private:
	const VariantSpec* m_spec;
	ModernRng m_rng;
	int m_previous = -1;
};

/// @brief 部品を count 個並べる。count が負なら spec.count
[[nodiscard]] inline std::vector<int> chooseVariantOrder(const VariantSpec& spec, std::uint32_t seed, int count = -1)
{
	const int n = count < 0 ? spec.count : count;
	VariantSequence sequence(spec, seed);
	std::vector<int> order;
	order.reserve(static_cast<std::size_t>(std::max(n, 0)));
	for (int i = 0; i < n; ++i)
	{
		order.push_back(sequence.next(i == n - 1));
	}
	return order;
}

} // namespace mitiru_mml
