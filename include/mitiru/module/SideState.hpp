#pragma once

/// @file SideState.hpp
/// @brief GameMemory の外に持つ状態を host へ預ける窓口の、game DLL 側の書き方 (ADR 0054)。
/// @details 物理エンジンの world のように flat POD に置けない状態は、保存 (bytes へ書く) と復元
/// (bytes から戻す) の 2 関数を持つ物として申告する。host はそれを GameMemory と同じ時点で記録し、
/// 巻き戻し・分岐・セーブ・ホットリロードで GameMemory と一緒に戻す。
///
/// 預ける物は saveState と restoreState を持つ。saveState は dst へ書いて必要な byte 数を返し、
/// cap が足りなければ書かずに必要量だけ返す。restoreState は戻せたら true を返す。どちらも先頭に
/// GameMemory の pointer を取る形でもよい。stateHash() があれば replay の照合はそれを使う。
/// 物を static に置き、ファイルスコープで MITIRU_SIDE_STATE("名前", 形の番号, 物) と書く。
/// 保存と復元の往復で状態が全部戻る物は static constexpr bool kSideStateExact = true を持たせる (kSideStateExact)。
/// 持たない窓口がある game では、host は遊んでいる途中の状態を写して戻す検査 (決定論の見張り) と分岐・候補をしない。

#include <concepts>
#include <cstdint>
#include <cstring>

#include <mitiru/debug/ConsoleOut.hpp>
#include <mitiru/module/ModuleApi.hpp>

namespace mitiru::module
{

namespace detail
{

/// @brief この DLL が申告した窓口の表。`MITIRU_SIDE_STATE` が DLL の読み込み時に積み、
///        host は `mitiru_module_side_states` で写し取る。
struct SideStateRegistry
{
	SideStateChannel       channels[kMaxSideStateChannels]{};
	/// channels と同じ添字。部品ごとの hash を出せないチャンネルは nullptr (ADR 0165)
	ModuleSideStatePartsFn parts[kMaxSideStateChannels]{};
	std::int32_t           count = 0;
};

inline SideStateRegistry& sideStateRegistry() noexcept
{
	static SideStateRegistry registry;
	return registry;
}

inline bool sameSideStateName(const char* a, const char* b) noexcept
{
	return std::strncmp(a, b, sizeof(SideStateChannel::name)) == 0;
}

/// @return 積めたら true。同名は申告の誤りなので積まずに知らせる (後勝ちにすると片方が黙って消える)。
inline bool registerSideStateChannel(const SideStateChannel& channel, ModuleSideStatePartsFn parts = nullptr) noexcept
{
	SideStateRegistry& r = sideStateRegistry();
	for (std::int32_t i = 0; i < r.count; ++i)
	{
		if (sameSideStateName(r.channels[i].name, channel.name))
		{
			console::verbosef("MITIRU_SIDE_STATE の \"%s\" が 2 回書かれているので、2 回目は使いません。"
			                 "名前が重ならないようにしてください。", channel.name);
			return false;
		}
	}
	if (r.count >= kMaxSideStateChannels)
	{
		console::verbosef("MITIRU_SIDE_STATE は %d 個までなので、\"%s\" は使いません。", kMaxSideStateChannels, channel.name);
		return false;
	}
	r.parts[r.count] = parts;
	r.channels[r.count++] = channel;
	return true;
}

/// @brief 申告済みの窓口を out へ最大 cap 個写し、全件数を返す (`mitiru_module_side_states` の中身)。
inline std::int32_t copySideStates(SideStateChannel* out, std::int32_t cap) noexcept
{
	const SideStateRegistry& r = sideStateRegistry();
	if (out == nullptr || cap <= 0) { return r.count; }
	const std::int32_t n = (r.count < cap) ? r.count : cap;
	for (std::int32_t i = 0; i < n; ++i) { out[i] = r.channels[i]; }
	return r.count;
}

/// @brief ctx のチャンネルの部品ごとの hash を out へ写す (`mitiru_module_side_state_parts` の中身)。部品を持たないチャンネルは 0
inline std::int32_t copySideStateParts(void* ctx, SideStatePart* out, std::int32_t cap) noexcept
{
	const SideStateRegistry& r = sideStateRegistry();
	for (std::int32_t i = 0; i < r.count; ++i)
	{
		if (r.channels[i].ctx == ctx && r.parts[i] != nullptr) { return r.parts[i](ctx, out, cap); }
	}
	return 0;
}

template<class C>
std::uint64_t sideSaveTrampoline(void* ctx, const void* memory, void* dst, std::uint64_t cap) noexcept
{
	// 例外を DLL 境界の外へ出さない。0 は「何も書けない」で、host は記録できないことを知らせる。
	try
	{
		C& c = *static_cast<C*>(ctx);
		if constexpr (requires { c.saveState(memory, dst, cap); }) { return c.saveState(memory, dst, cap); }
		else { (void)memory; return c.saveState(dst, cap); }
	}
	catch (...) { return 0; }
}

template<class C>
std::int32_t sideRestoreTrampoline(void* ctx, void* memory, const void* src, std::uint64_t size) noexcept
{
	try
	{
		C& c = *static_cast<C*>(ctx);
		bool ok = false;
		if constexpr (requires { c.restoreState(memory, src, size); }) { ok = c.restoreState(memory, src, size); }
		else { (void)memory; ok = c.restoreState(src, size); }
		return ok ? 1 : 0;
	}
	catch (...) { return 0; }
}

template<class C>
std::uint64_t sideHashTrampoline(void* ctx, const void* /*memory*/) noexcept
{
	try { return static_cast<const C*>(ctx)->stateHash(); }
	catch (...) { return 0; }
}

template<class C>
std::int32_t sidePartsTrampoline(void* ctx, SideStatePart* out, std::int32_t cap) noexcept
{
	try { return static_cast<const C*>(ctx)->partHashes(out, cap); }
	catch (...) { return 0; }
}

/// @brief C が partHashes(SideStatePart*, int32) を持つときだけ、host へ出す関数を返す。無ければ nullptr
template<class C>
[[nodiscard]] ModuleSideStatePartsFn sidePartsOf(C* /*obj*/) noexcept
{
	if constexpr (requires(const C& c, SideStatePart* out, std::int32_t cap)
	              { { c.partHashes(out, cap) } -> std::convertible_to<std::int32_t>; })
	{
		return &sidePartsTrampoline<C>;
	}
	else { return nullptr; }
}

/// @brief ctx を持つ窓口の kSideStateExact を立てるか落とす。保存の途中で、窓口の外に残る状態を見つけた物が呼ぶ
inline void setSideStateExact(const void* ctx, bool exact) noexcept
{
	SideStateRegistry& r = sideStateRegistry();
	for (std::int32_t i = 0; i < r.count; ++i)
	{
		if (r.channels[i].ctx != ctx) { continue; }
		r.channels[i].flags = exact ? (r.channels[i].flags | kSideStateExact) : (r.channels[i].flags & ~kSideStateExact);
	}
}

/// @brief ファイルスコープの static として置き、DLL の読み込み時に窓口を積む。
struct SideStateRegistrar
{
	explicit SideStateRegistrar(const SideStateChannel& channel, ModuleSideStatePartsFn parts = nullptr) noexcept
	{
		(void)registerSideStateChannel(channel, parts);
	}
};

}  // namespace detail

/// @brief C++ の物 obj を、保存と復元の C 関数の組に包む。obj は DLL が終わるまで生きていること。
template<class C>
[[nodiscard]] SideStateChannel makeSideStateChannel(const char* name, std::uint32_t version, C* obj,
                                                    std::uint32_t flags = 0) noexcept
{
	static_assert(requires(C& c, void* d, std::uint64_t n) { c.saveState(d, n); }
	           || requires(C& c, const void* m, void* d, std::uint64_t n) { c.saveState(m, d, n); },
		"MITIRU_SIDE_STATE: std::uint64_t saveState(void* dst, std::uint64_t cap) が必要です");
	static_assert(requires(C& c, const void* s, std::uint64_t n) { c.restoreState(s, n); }
	           || requires(C& c, void* m, const void* s, std::uint64_t n) { c.restoreState(m, s, n); },
		"MITIRU_SIDE_STATE: bool restoreState(const void* src, std::uint64_t size) が必要です");

	SideStateChannel ch{};
	std::size_t      length = 0;
	while (name != nullptr && length + 1 < sizeof(ch.name) && name[length] != '\0') { ++length; }
	if (length > 0) { std::memcpy(ch.name, name, length); }
	ch.version = version;
	ch.flags   = flags;
	if constexpr (requires { { C::kSideStateExact } -> std::convertible_to<bool>; })
	{
		if (C::kSideStateExact) { ch.flags |= kSideStateExact; }
	}
	ch.ctx     = obj;
	ch.save    = &detail::sideSaveTrampoline<C>;
	ch.restore = &detail::sideRestoreTrampoline<C>;
	if constexpr (requires(const C& c) { { c.stateHash() } -> std::convertible_to<std::uint64_t>; })
	{
		ch.hash = &detail::sideHashTrampoline<C>;
	}
	return ch;
}

}  // namespace mitiru::module

#if defined(_WIN32)
#  define MITIRU_SIDE_STATE_EXPORT __declspec(dllexport)
#else
#  define MITIRU_SIDE_STATE_EXPORT __attribute__((visibility("default"), used))
#endif

// host が GetProcAddress で引く窓口の表。inline なので、この header を読む翻訳単位が幾つあっても
// DLL に 1 つだけ残る。窓口を 1 つも申告しない DLL では 0 を返す。
extern "C" MITIRU_SIDE_STATE_EXPORT inline std::int32_t mitiru_module_side_states(
	::mitiru::module::SideStateChannel* out, std::int32_t cap) noexcept
{
	return ::mitiru::module::detail::copySideStates(out, cap);
}

// 部品ごとの hash の表 (ADR 0165、optional)。host が replay の食い違いに部品の名前を出すときだけ引く。
// チャンネルの物が partHashes を持たなければ何も返さず、host はチャンネルの名前までを出す。
extern "C" MITIRU_SIDE_STATE_EXPORT inline std::int32_t mitiru_module_side_state_parts(
	void* ctx, ::mitiru::module::SideStatePart* out, std::int32_t cap) noexcept
{
	return ::mitiru::module::detail::copySideStateParts(ctx, out, cap);
}

#define MITIRU_SIDE_STATE_CAT_(a, b) a##b
#define MITIRU_SIDE_STATE_CAT(a, b)  MITIRU_SIDE_STATE_CAT_(a, b)

/// GameMemory の外に持つ状態 object を、名前 name・形の番号 version で host へ預ける。
/// ファイルスコープに書く。object は static (DLL が終わるまで生きる物) にする。
#define MITIRU_SIDE_STATE(name, version, object)                                                  \
	static const ::mitiru::module::detail::SideStateRegistrar                                       \
		MITIRU_SIDE_STATE_CAT(_mitiruSideState_, __LINE__){                                          \
			::mitiru::module::makeSideStateChannel((name), (version), &(object)),                       \
			::mitiru::module::detail::sidePartsOf(&(object))}
