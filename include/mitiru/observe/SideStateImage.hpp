#pragma once

/// @file SideStateImage.hpp
/// @brief GameMemory の外に持つ状態 (ADR 0054) を 1 フレーム分まとめた bytes の形と読み書き。
/// @details 窓口ごとに {名前, 形の番号, hash, bytes} を並べる。巻き戻しのリング・.msav の末尾・
/// .mtrr の state blob の末尾が同じ形を使う。bytes を省いて hash だけを持つ形もあり、replay の
/// 毎フレームの照合はそちらで足りる (ロードを代用するフレームだけ bytes ごと持つ)。
/// 形: [SideImageHeader] + チャンネルの数だけ [SideImageEntry + bytes (kSideEntryHasBytes のときだけ) + 部品の hash (kSideEntryHasParts のときだけ)]。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <mitiru/module/ModuleApi.hpp>

namespace mitiru::observe
{

inline constexpr std::uint32_t kSideImageMagic = 0x3153534Du;  // "MSS1" (little endian)

struct SideImageHeader
{
	std::uint32_t magic;
	std::uint32_t count;
};

/// @brief bytes を持っているか (無ければ hash だけ)。
inline constexpr std::uint32_t kSideEntryHasBytes = 1u << 0;
/// @brief hash を計算せず 0 で置いた (bytes があるので SideImageItem::hash() が bytes から同じ値を出す)。
inline constexpr std::uint32_t kSideEntryHashDeferred = 1u << 1;

/// @brief bytes の後ろに部品ごとの hash が付いている (ADR 0165)。付き方は uint32 の数 + {uint64 の名前の hash, uint64 の hash} × 数。
///        replay の食い違いがチャンネルのどの部品で起きたかを言うための記録で、--record-side-parts を付けた録画にだけ入る。
///        このフラグを知らない host は、このフラグのある image を壊れた形として断る (フラグの無い image は今までどおり読める)。
inline constexpr std::uint32_t kSideEntryHasParts = 1u << 2;

/// @brief 部品 1 つぶんの image 上の大きさ (名前の hash と hash)
inline constexpr std::size_t kSideImagePartBytes = 2 * sizeof(std::uint64_t);

/// @brief 部品の数の上限。これを超える数が書かれた image は壊れた形として断る
inline constexpr std::uint32_t kSideImageMaxParts = static_cast<std::uint32_t>(module::kMaxSideStateParts);

struct SideImageEntry
{
	char          name[32];
	std::uint32_t version;
	std::uint32_t flags;
	std::uint64_t hash;
	std::uint64_t size;    ///< 元の bytes 数 (hash だけの形でも save が書いた量を持つ)
};
static_assert(sizeof(SideImageHeader) == 8, "SideImageHeader はファイル形式 (.msav / .mtrr の末尾)");
static_assert(sizeof(SideImageEntry) == 56, "SideImageEntry はファイル形式 (.msav / .mtrr の末尾)");

/// @brief FNV-1a 64bit。窓口が hash を出さないときに host が bytes から作る。
[[nodiscard]] inline std::uint64_t fnv1a64(const void* data, std::size_t n) noexcept
{
	std::uint64_t h = 0xCBF29CE484222325ull;
	const auto* p = static_cast<const std::uint8_t*>(data);
	for (std::size_t i = 0; i < n; ++i) { h = (h ^ p[i]) * 0x100000001B3ull; }
	return h;
}

/// @brief 読んだ image の 1 窓口分 (bytes は image の中を指す。無ければ nullptr)。
struct SideImageItem
{
	SideImageEntry      entry{};
	const std::uint8_t*   bytes = nullptr;
	const std::uint8_t*   parts = nullptr;   ///< 部品の {名前の hash, hash} の列 (kSideImagePartBytes × partCount)。image の中を指す。無ければ nullptr
	std::uint32_t         partCount = 0;

	/// @brief i 番目の部品の名前の hash。image は 8 byte 境界とは限らないので memcpy で読む
	[[nodiscard]] std::uint64_t partNameHash(std::uint32_t i) const noexcept { return partWord(i, 0); }

	/// @brief i 番目の部品の hash
	[[nodiscard]] std::uint64_t partHash(std::uint32_t i) const noexcept { return partWord(i, 1); }

	[[nodiscard]] std::uint64_t partWord(std::uint32_t i, std::size_t word) const noexcept
	{
		std::uint64_t v = 0;
		if (parts != nullptr && i < partCount)
		{
			std::memcpy(&v, parts + static_cast<std::size_t>(i) * kSideImagePartBytes + word * sizeof(v), sizeof(v));
		}
		return v;
	}

	/// @brief 窓口の hash。後回しで置いた物は bytes から計算する (記録した時に計算した値と同じ)。
	[[nodiscard]] std::uint64_t hash() const noexcept
	{
		if ((entry.flags & kSideEntryHashDeferred) == 0 || bytes == nullptr) { return entry.hash; }
		return fnv1a64(bytes, static_cast<std::size_t>(entry.size));
	}
};

/// @brief image を窓口ごとに区切った読み口。parse が成功したときだけ中身が有効。
struct SideImageView
{
	SideImageItem items[module::kMaxSideStateChannels]{};
	std::uint32_t count = 0;

	[[nodiscard]] const SideImageItem* find(std::string_view name) const noexcept
	{
		for (std::uint32_t i = 0; i < count; ++i)
		{
			const char* n = items[i].entry.name;
			if (name == std::string_view(n, ::strnlen(n, sizeof(items[i].entry.name)))) { return &items[i]; }
		}
		return nullptr;
	}
};

/// @return 形が正しければ true。窓口の数が上限を超える・途中で切れている等は false (中身を信じない)。
[[nodiscard]] inline bool parseSideImage(const std::uint8_t* p, std::size_t n, SideImageView& out) noexcept
{
	out = SideImageView{};
	if (p == nullptr || n < sizeof(SideImageHeader)) { return false; }
	SideImageHeader h{};
	std::memcpy(&h, p, sizeof(h));
	if (h.magic != kSideImageMagic || h.count > static_cast<std::uint32_t>(module::kMaxSideStateChannels)) { return false; }
	std::size_t r = sizeof(h);
	for (std::uint32_t i = 0; i < h.count; ++i)
	{
		if (n - r < sizeof(SideImageEntry)) { return false; }
		SideImageEntry e{};
		std::memcpy(&e, p + r, sizeof(e));  // image は GameMemory の後ろに続くので 8 byte 境界とは限らない
		r += sizeof(SideImageEntry);
		const std::uint8_t* bytes = nullptr;
		if ((e.flags & kSideEntryHasBytes) != 0)
		{
			if (e.size > n - r) { return false; }
			bytes = p + r;
			r += static_cast<std::size_t>(e.size);
		}
		const std::uint8_t* parts = nullptr;
		std::uint32_t partCount = 0;
		if ((e.flags & kSideEntryHasParts) != 0)
		{
			if (n - r < sizeof(partCount)) { return false; }
			std::memcpy(&partCount, p + r, sizeof(partCount));
			r += sizeof(partCount);
			if (partCount > kSideImageMaxParts || static_cast<std::size_t>(partCount) * kSideImagePartBytes > n - r)
			{
				return false;
			}
			parts = p + r;
			r += static_cast<std::size_t>(partCount) * kSideImagePartBytes;
		}
		out.items[i] = SideImageItem{e, bytes, parts, partCount};
	}
	out.count = h.count;
	return r == n;
}

/// @brief 計算を後回しにした hash を、image の中で計算して書き込む。形が壊れていれば false で何も直さない。
inline bool resolveDeferredHashes(std::uint8_t* image, std::size_t n) noexcept
{
	SideImageView view;
	if (!parseSideImage(image, n, view)) { return false; }
	std::size_t r = sizeof(SideImageHeader);
	for (std::uint32_t i = 0; i < view.count; ++i)
	{
		SideImageEntry e = view.items[i].entry;
		if ((e.flags & kSideEntryHashDeferred) != 0 && view.items[i].bytes != nullptr)
		{
			e.hash = view.items[i].hash();
			e.flags &= ~kSideEntryHashDeferred;
			std::memcpy(image + r, &e, sizeof(e));
		}
		r += sizeof(SideImageEntry) + ((e.flags & kSideEntryHasBytes) != 0 ? static_cast<std::size_t>(e.size) : 0u);
		if ((e.flags & kSideEntryHasParts) != 0)
		{
			r += sizeof(std::uint32_t) + static_cast<std::size_t>(view.items[i].partCount) * kSideImagePartBytes;
		}
	}
	return true;
}

/// @brief 2 つの image の hash を窓口ごとに比べ、最初に食い違った窓口の名前を返す (一致なら空)。
///        窓口の並び・形の番号が違うのも食い違いとして名前を返す。
[[nodiscard]] inline std::string_view firstDivergedSideChannel(const SideImageView& a, const SideImageView& b) noexcept
{
	if (a.count != b.count) { return "(窓口の数)"; }
	for (std::uint32_t i = 0; i < a.count; ++i)
	{
		const SideImageEntry& x = a.items[i].entry;
		const SideImageEntry& y = b.items[i].entry;
		const bool same = std::strncmp(x.name, y.name, sizeof(x.name)) == 0
		               && x.version == y.version && a.items[i].hash() == b.items[i].hash();
		if (!same) { return std::string_view(x.name, ::strnlen(x.name, sizeof(x.name))); }
	}
	return {};
}

/// @brief 録画のチャンネル recorded の部品の hash と、今の部品 live を比べた結果 (ADR 0165)。
struct SidePartDivergence
{
	std::vector<std::string> names;   ///< hash が違った部品の名前 (並びの順)
	std::string              note;    ///< 部品で絞れなかった理由。絞れたときは空
};

/// @brief チャンネルの食い違いを部品に絞る。録画に部品の hash が無い、今の DLL が部品を返さない、部品の数が違うときは、
///        絞れない理由を note に書いて names を空にする。
[[nodiscard]] inline SidePartDivergence divergedSideParts(const SideImageItem& recorded, const module::SideStatePart* live,
                                                          std::int32_t liveCount)
{
	SidePartDivergence d;
	if (recorded.partCount == 0)
	{
		d.note = "録画に部品の hash が入っていません。--record-side-parts を付けて録り直すと、食い違った部品の名前が出ます";
		return d;
	}
	if (live == nullptr || liveCount <= 0)
	{
		d.note = "今の DLL が mitiru_module_side_state_parts を出していないか、このチャンネルの物に partHashes がありません";
		return d;
	}
	if (static_cast<std::uint32_t>(liveCount) != recorded.partCount)
	{
		d.note = "部品の並びが録画のときと違います (録画 " + std::to_string(recorded.partCount) + " 個 / 今 " + std::to_string(liveCount)
		       + " 個)。録画のときと同じ DLL で再生してください";
		return d;
	}
	for (std::uint32_t i = 0; i < recorded.partCount; ++i)
	{
		const std::size_t nameLen = ::strnlen(live[i].name, sizeof(live[i].name));
		if (recorded.partNameHash(i) != fnv1a64(live[i].name, nameLen))
		{
			d.names.clear();
			d.note = "部品の並びが録画のときと違います (" + std::to_string(i + 1) + " 番目が " + std::string(live[i].name, nameLen)
			       + " ではありません)。録画のときと同じ DLL で再生してください";
			return d;
		}
		if (recorded.partHash(i) == live[i].hash) { continue; }
		d.names.emplace_back(live[i].name, nameLen);
	}
	if (d.names.empty()) { d.note = "部品の hash は全部一致しました。チャンネルの bytes のうち、部品の外 (並びの情報など) が違います"; }
	return d;
}

}  // namespace mitiru::observe
