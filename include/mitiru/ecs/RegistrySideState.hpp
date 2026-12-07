#pragma once

/// @file RegistrySideState.hpp
/// @brief EnTT の registry を、部品の型の並びごと MITIRU_SIDE_STATE (ADR 0054) で host へ預ける。
/// @details 物を static に置き、MITIRU_SIDE_STATE("world", 1, 物) と書く。実体の表は空き番号の列と世代ごと、部品は
/// storage の並びのまま書くので、戻した後に作る実体の番号も view を回す順も、戻す前と同じになる。並びに無い部品は
/// 保存されず、戻すと消える。部品の穴 (padding) は 0 にして書くので、hash は値だけで決まる。
/// 保存のたびに registry を調べ、並びに無い部品を持つ実体があれば 1 度だけ型の名前を知らせ、その間は窓口の
/// kSideStateExact を落とす (host は遊んでいる状態を写して戻す検査を止める)。

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <entt/entt.hpp>

#include <mitiru/debug/ConsoleOut.hpp>
#include <mitiru/module/SideState.hpp>

namespace mitiru::ecs
{

namespace registry_state_detail
{

/// @brief cap を超えても書いたつもりで数え続け、要る byte 数を返せるようにする
struct Writer
{
	std::uint8_t* dst;
	std::uint64_t cap;
	std::uint64_t size = 0;

	void bytes(const void* p, std::uint64_t n)
	{
		if (size + n <= cap) { std::memcpy(dst + size, p, n); }
		size += n;
	}
	template <class T>
	void value(const T& v) { bytes(&v, sizeof(T)); }
};

/// @brief Writer と同じ呼び口で、書く代わりに FNV-1a (64 bit) を進める。部品ごとの hash が、保存する bytes と同じ並びから決まるようにする
struct Hasher
{
	std::uint64_t hash = 0xCBF29CE484222325ull;

	void bytes(const void* p, std::uint64_t n)
	{
		const auto* b = static_cast<const std::uint8_t*>(p);
		for (std::uint64_t i = 0; i < n; ++i) { hash = (hash ^ b[i]) * 0x100000001B3ull; }
	}
	template <class T>
	void value(const T& v) { bytes(&v, sizeof(T)); }
};

/// @brief 部品の名前を out に写す。長いときは後ろ (型自身の名前) を残す
inline void copyPartName(module::SideStatePart& out, std::string_view name) noexcept
{
	constexpr std::size_t kCap = sizeof(out.name) - 1;
	if (name.size() > kCap) { name.remove_prefix(name.size() - kCap); }
	std::memset(out.name, 0, sizeof(out.name));
	std::memcpy(out.name, name.data(), name.size());
}

struct Reader
{
	const std::uint8_t* src;
	std::uint64_t       size;
	std::uint64_t       at = 0;

	bool bytes(void* p, std::uint64_t n)
	{
		if (at + n > size) { return false; }
		std::memcpy(p, src + at, n);
		at += n;
		return true;
	}
	template <class T>
	bool value(T& v) { return bytes(&v, sizeof(T)); }
};

/// @brief 部品の穴 (メンバーの間と末尾の padding) を 0 にした写しを返す。穴は関数の戻り値などで作った部品では毎回違う値になり、
///        そのまま窓口の hash に入ると、同じ記録の再生が不一致になる。組み込みが無い処理系は写しをそのまま返す
template <class T>
[[nodiscard]] T withoutPadding(const T& value) noexcept
{
	T copy = value;
#if defined(_MSC_VER) && !defined(__clang__)
	__builtin_zero_non_value_bits(&copy);
#elif defined(__GNUC__) && !defined(__clang__)
	__builtin_clear_padding(&copy);
#endif
	return copy;
}

} // namespace registry_state_detail

/// @brief 部品の型の並び Components... を保存する registry
template <class... Components>
class RegistrySideState
{
	static_assert((std::is_trivially_copyable_v<Components> && ...), "部品は POD にする");

public:
	/// 並びに無い部品を見つけるまでは、保存と復元で registry が全部戻る
	static constexpr bool kSideStateExact = true;

	entt::registry registry;

	/// @brief dst へ書いて要る byte 数を返す。cap が足りなければ要る量だけ返す
	std::uint64_t saveState(void* dst, std::uint64_t cap) const
	{
		noteUnlistedComponents();
		registry_state_detail::Writer w{static_cast<std::uint8_t*>(dst), cap};
		(w.value(static_cast<std::uint32_t>(sizeof(Components))), ...);
		saveEntities(w);
		(saveComponent<Components>(w), ...);
		return w.size;
	}

	/// @brief saveState の bytes から作り直す。形が違えば何もせず false
	bool restoreState(const void* src, std::uint64_t size)
	{
		registry_state_detail::Reader r{static_cast<const std::uint8_t*>(src), size};
		if (!(checkSize<Components>(r) && ...)) { return false; }
		entt::registry next;
		if (!loadEntities(r, next) || !(loadComponent<Components>(r, next) && ...)) { return false; }
		registry = std::move(next);
		return true;
	}

	/// @brief 実体の表と部品の型ごとの hash を out へ最大 cap 個書き、全部の数を返す (ADR 0165)。
	/// @details 保存する bytes と同じ書き方を通すので、replay の食い違いがどの部品で起きたかをチャンネルの hash より細かく言える。
	///          名前は実体の表が "(entities)"、部品は型の名前。順番は型の並びのまま
	std::int32_t partHashes(module::SideStatePart* out, std::int32_t cap) const
	{
		std::int32_t n = 0;
		const auto put = [&](std::string_view name, const registry_state_detail::Hasher& h)
		{
			if (out != nullptr && n < cap)
			{
				registry_state_detail::copyPartName(out[n], name);
				out[n].hash = h.hash;
			}
			++n;
		};
		{
			registry_state_detail::Hasher h;
			saveEntities(h);
			put("(entities)", h);
		}
		(hashComponent<Components>(put), ...);
		return n;
	}

	/// @brief 並びに無い部品を持つ実体がある型の名前 (", " 区切り)。無ければ空
	[[nodiscard]] std::string unlistedComponentNames() const
	{
		std::string names;
		for (const auto [id, storage] : registry.storage())
		{
			(void)id;
			if (storage.empty() || listed(storage.type())) { continue; }
			names += names.empty() ? "" : ", ";
			names += std::string(storage.type().name());
		}
		return names;
	}

private:
	[[nodiscard]] static bool listed(const entt::type_info& type) noexcept
	{
		return type == entt::type_id<entt::entity>() || ((type == entt::type_id<Components>()) || ...);
	}

	/// @brief 毎フレームの保存で呼ぶので、名前の文字列は知らせる時だけ作る
	void noteUnlistedComponents() const
	{
		bool unlisted = false;
		for (const auto [id, storage] : registry.storage())
		{
			(void)id;
			unlisted = unlisted || (!storage.empty() && !listed(storage.type()));
		}
		module::detail::setSideStateExact(this, !unlisted);
		if (!unlisted || m_warned) { return; }
		m_warned = true;
		const std::string names = unlistedComponentNames();
		console::verbosef("MITIRU_SIDE_STATE に預けた registry に、型の並びに無い部品 (%s) を持つ実体があります。"
		                 "この部品は保存されず、巻き戻し・ロード・ホットリロードで消えます。残したい部品は型の並びに入れてください。",
		                 names.c_str());
	}

	template <class T, class Put>
	void hashComponent(const Put& put) const
	{
		registry_state_detail::Hasher h;
		saveComponent<T>(h);
		put(entt::type_id<T>().name(), h);
	}

	/// @brief 実体の表 (生きている実体の数、空き番号の列を含む全部の実体の値)
	template <class W>
	void saveEntities(W& w) const
	{
		const auto* entities = registry.template storage<entt::entity>();
		const auto  size = entities != nullptr ? static_cast<std::uint32_t>(entities->size()) : 0u;
		w.value(size);
		w.value(entities != nullptr ? static_cast<std::uint32_t>(entities->free_list()) : 0u);
		for (std::uint32_t i = 0; i < size; ++i) { w.value(entt::to_integral(entities->data()[i])); }
	}

	static bool loadEntities(registry_state_detail::Reader& r, entt::registry& reg)
	{
		std::uint32_t size = 0;
		std::uint32_t alive = 0;
		if (!r.value(size) || !r.value(alive) || alive > size) { return false; }
		auto& entities = reg.storage<entt::entity>();
		for (std::uint32_t i = 0; i < size; ++i)
		{
			std::uint32_t value = 0;
			if (!r.value(value)) { return false; }
			entities.emplace(static_cast<entt::entity>(value));
		}
		entities.free_list(alive);
		return true;
	}

	/// @brief storage の並び (data の順) のまま書く。戻す時も同じ順に足すので、view を回す順が変わらない
	template <class T, class W>
	void saveComponent(W& w) const
	{
		const auto* storage = registry.template storage<T>();
		const auto  size = storage != nullptr ? static_cast<std::uint32_t>(storage->size()) : 0u;
		w.value(size);
		for (std::uint32_t i = 0; i < size; ++i)
		{
			const entt::entity e = storage->data()[i];
			w.value(entt::to_integral(e));
			w.value(registry_state_detail::withoutPadding(storage->get(e)));
		}
	}

	template <class T>
	static bool checkSize(registry_state_detail::Reader& r)
	{
		std::uint32_t size = 0;
		return r.value(size) && size == sizeof(T);
	}

	template <class T>
	static bool loadComponent(registry_state_detail::Reader& r, entt::registry& reg)
	{
		std::uint32_t count = 0;
		if (!r.value(count)) { return false; }
		for (std::uint32_t i = 0; i < count; ++i)
		{
			std::uint32_t id = 0;
			T             value{};
			if (!r.value(id) || !r.value(value)) { return false; }
			const auto e = static_cast<entt::entity>(id);
			if (!reg.valid(e)) { return false; }
			reg.emplace<T>(e, value);
		}
		return true;
	}

	mutable bool m_warned = false;
};

} // namespace mitiru::ecs
