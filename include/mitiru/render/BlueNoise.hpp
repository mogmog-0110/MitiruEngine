#pragma once

/// @file BlueNoise.hpp
/// @brief ディザのしきい値に使う blue-noise の tile (void-and-cluster、Ulichney 1993)
/// @details 4x4 の Bayer は格子の模様が目に付くが、blue-noise はドットが散って模様にならない。tile は周期的につながるので、
///          画面に敷き詰めても継ぎ目が出ない。ink-studio の src/kit/p73-blue-noise.js (MIT、commit 66eafbc) から移した。
///          乱数は別の物なので、同じ seed でも ranks は ink-studio と一致しない。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace mitiru::render
{

inline constexpr int kBlueNoiseSize = 32;
inline constexpr int kBlueNoiseCells = kBlueNoiseSize * kBlueNoiseSize;

/// @brief GPU へ渡す形。rank 2 個を 1 語に詰める (下位 16 bit が偶数番、上位が奇数番)
using BlueNoisePacked = std::array<std::uint32_t, kBlueNoiseCells / 2>;

struct BlueNoiseTile
{
	int width = 0;
	int height = 0;
	std::vector<std::uint16_t> ranks;   ///< 0..width*height-1 の並べ替え。小さい番号ほど先に点が打たれる

	/// @brief (x, y) のしきい値 0..1。tile の外は折り返す
	[[nodiscard]] float threshold(int x, int y) const noexcept
	{
		const int tx = ((x % width) + width) % width;
		const int ty = ((y % height) + height) % height;
		const std::uint16_t r = ranks[static_cast<std::size_t>(ty) * static_cast<std::size_t>(width) + static_cast<std::size_t>(tx)];
		return (static_cast<float>(r) + 0.5f) / static_cast<float>(ranks.size());
	}
};

namespace detail
{

/// splitmix64。tile は seed だけで決まる (起動ごとに変わるとリプレイの描画結果が揃わない)
class BlueNoiseRng
{
public:
	explicit BlueNoiseRng(std::uint64_t seed) noexcept : m_state(seed ^ 0x9e3779b97f4a7c15ull) {}

	[[nodiscard]] double next() noexcept
	{
		std::uint64_t z = (m_state += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		z ^= z >> 31;
		return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
	}

private:
	std::uint64_t m_state;
};

/// 点の集合と、各マスの「周りの点の濃さ」(ガウスで重み付けした和)。濃さが最大の点が一番混んだ所、最小の空きが一番空いた所
class VoidAndCluster
{
public:
	VoidAndCluster(int width, int height, double sigma) : m_width(width), m_height(height),
		m_heat(static_cast<std::size_t>(width * height), 0.0), m_on(static_cast<std::size_t>(width * height), 0),
		m_priority(static_cast<std::size_t>(width * height), 0)
	{
		const int radius = static_cast<int>(std::ceil(3.0 * sigma));
		const int ry0 = -std::min(radius, height / 2), ry1 = std::min(radius, (height - 1) / 2);
		const int rx0 = -std::min(radius, width / 2), rx1 = std::min(radius, (width - 1) / 2);
		for (int y = ry0; y <= ry1; ++y)
		{
			for (int x = rx0; x <= rx1; ++x)
			{
				if (x * x + y * y > radius * radius) { continue; }
				m_kernel.push_back({x, y, std::exp(-static_cast<double>(x * x + y * y) / (2.0 * sigma * sigma))});
			}
		}
	}

	[[nodiscard]] int size() const noexcept { return m_width * m_height; }
	[[nodiscard]] bool on(int i) const noexcept { return m_on[static_cast<std::size_t>(i)] != 0; }
	[[nodiscard]] double heat(int i) const noexcept { return m_heat[static_cast<std::size_t>(i)]; }
	void setPriority(int i, int p) noexcept { m_priority[static_cast<std::size_t>(i)] = p; }

	void toggle(int i, bool value) noexcept
	{
		const int x = i % m_width, y = i / m_width;
		const double sign = value ? 1.0 : -1.0;
		for (const Tap& d : m_kernel)
		{
			const int tx = ((x + d.x) % m_width + m_width) % m_width;
			const int ty = ((y + d.y) % m_height + m_height) % m_height;
			m_heat[static_cast<std::size_t>(ty * m_width + tx)] += d.weight * sign;
		}
		m_on[static_cast<std::size_t>(i)] = value ? 1 : 0;
	}

	/// 一番混んだ点 (wantCluster) か一番空いたマス。並んだときは shuffle の順で先の物を取る (seed だけで結果を決めるため)
	[[nodiscard]] int extreme(bool wantCluster) const noexcept
	{
		constexpr double kTie = 1e-11;
		int selected = -1;
		double best = -std::numeric_limits<double>::infinity();
		for (int i = 0; i < size(); ++i)
		{
			if (on(i) != wantCluster) { continue; }
			const double value = wantCluster ? heat(i) : -heat(i);
			const bool tieWins = selected >= 0 && std::abs(value - best) <= kTie &&
			                     m_priority[static_cast<std::size_t>(i)] < m_priority[static_cast<std::size_t>(selected)];
			if (value > best + kTie || tieWins)
			{
				best = value;
				selected = i;
			}
		}
		return selected;
	}

	/// 点を全部消して、onMask の点だけを打ち直す
	void reset(const std::vector<std::uint8_t>& onMask) noexcept
	{
		std::fill(m_heat.begin(), m_heat.end(), 0.0);
		std::fill(m_on.begin(), m_on.end(), std::uint8_t{0});
		for (int i = 0; i < size(); ++i)
		{
			if (onMask[static_cast<std::size_t>(i)] != 0) { toggle(i, true); }
		}
	}

	[[nodiscard]] std::vector<std::uint8_t> snapshot() const { return m_on; }

private:
	struct Tap
	{
		int x;
		int y;
		double weight;
	};

	int m_width;
	int m_height;
	std::vector<Tap> m_kernel;
	std::vector<double> m_heat;
	std::vector<std::uint8_t> m_on;
	std::vector<int> m_priority;
};

/// 最初の点を、混んだ点を一番空いた所へ移す入れ替えで均す。動かなくなったら止める
inline void relaxBlueNoise(VoidAndCluster& field, int attempts) noexcept
{
	constexpr double kTie = 1e-11;
	for (int i = 0; i < attempts; ++i)
	{
		const int from = field.extreme(true);
		field.toggle(from, false);
		const int to = field.extreme(false);
		if (to == from || field.heat(from) - field.heat(to) < kTie)
		{
			field.toggle(from, true);
			return;
		}
		field.toggle(to, true);
	}
}

}  // namespace detail

/// @brief seed で決まる blue-noise の tile を作る。sigma は点どうしを離す距離 (マス)、density は最初に打つ点の割合
[[nodiscard]] inline BlueNoiseTile makeBlueNoiseTile(std::uint32_t seed, int size = kBlueNoiseSize, double sigma = 1.4,
                                                     double density = 0.13)
{
	detail::VoidAndCluster field(size, size, sigma);
	const int cells = field.size();
	const int half = cells / 2;
	const int first = std::min(half - 1, std::max(1, static_cast<int>(std::lround(cells * density))));

	std::vector<int> order(static_cast<std::size_t>(cells));
	std::iota(order.begin(), order.end(), 0);
	detail::BlueNoiseRng rng(seed);
	for (int i = 0; i < cells - 1; ++i)
	{
		const int j = i + static_cast<int>(rng.next() * static_cast<double>(cells - i));
		std::swap(order[static_cast<std::size_t>(i)], order[static_cast<std::size_t>(j)]);
	}
	for (int i = 0; i < cells; ++i) { field.setPriority(order[static_cast<std::size_t>(i)], i); }
	for (int i = 0; i < first; ++i) { field.toggle(order[static_cast<std::size_t>(i)], true); }
	detail::relaxBlueNoise(field, cells * 2);

	BlueNoiseTile tile{size, size, std::vector<std::uint16_t>(static_cast<std::size_t>(cells), 0)};
	const auto assign = [&tile](int at, int rank) { tile.ranks[static_cast<std::size_t>(at)] = static_cast<std::uint16_t>(rank); };
	const std::vector<std::uint8_t> prototype = field.snapshot();
	// 最初の点は混んだ順に抜いて、後ろの番号から振る
	for (int rank = first - 1; rank >= 0; --rank)
	{
		const int at = field.extreme(true);
		assign(at, rank);
		field.toggle(at, false);
	}
	// 半分までは、一番空いた所へ足していく
	field.reset(prototype);
	for (int rank = first; rank < half; ++rank)
	{
		const int at = field.extreme(false);
		assign(at, rank);
		field.toggle(at, true);
	}
	// 残りは空きの側を点と見なして、混んだ所 (= 打たれた点から一番遠い空き) から順に振る
	std::vector<std::uint8_t> complement = field.snapshot();
	for (std::uint8_t& v : complement) { v = static_cast<std::uint8_t>(1 - v); }
	field.reset(complement);
	for (int rank = half; rank < cells; ++rank)
	{
		const int at = field.extreme(true);
		assign(at, rank);
		field.toggle(at, false);
	}
	return tile;
}

/// @brief kBlueNoiseSize の tile を GPU の定数へ詰める。大きさが違えば全部 0
[[nodiscard]] inline BlueNoisePacked packBlueNoise(const BlueNoiseTile& tile) noexcept
{
	BlueNoisePacked out{};
	if (tile.ranks.size() != static_cast<std::size_t>(kBlueNoiseCells)) { return out; }
	for (std::size_t k = 0; k < out.size(); ++k)
	{
		out[k] = static_cast<std::uint32_t>(tile.ranks[2 * k]) | (static_cast<std::uint32_t>(tile.ranks[2 * k + 1]) << 16);
	}
	return out;
}

/// @brief packBlueNoise した値から (x, y) のしきい値 0..1 を引く。HLSL / WGSL の側と同じ式
[[nodiscard]] inline float packedBlueNoiseThreshold(const BlueNoisePacked& packed, std::uint32_t x, std::uint32_t y) noexcept
{
	const std::uint32_t i = (y & (kBlueNoiseSize - 1)) * kBlueNoiseSize + (x & (kBlueNoiseSize - 1));
	const std::uint32_t word = packed[i >> 1];
	const std::uint32_t rank = ((i & 1u) != 0u) ? (word >> 16) : (word & 0xffffu);
	return (static_cast<float>(rank) + 0.5f) / static_cast<float>(kBlueNoiseCells);
}

}  // namespace mitiru::render
