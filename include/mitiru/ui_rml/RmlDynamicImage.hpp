#pragma once
// 要素が CPU で描いた画素を、毎フレーム作り直さずに同じ GPU テクスチャへ上書きするための受け渡し。
// 要素は画素の置き場を登録して "mitiru-dynamic:N" の名前をもらい、RmlUi の LoadTexture にその名前を渡す。
// 描画の口 (DX12 / Dawn) は描くたびに serial を見て、変わっていれば同じテクスチャへ書き込む。
// 描画の口の Dawn 側は ui_rml より下の層なので、表は header だけで持つ。

#include <RmlUi/Core/Types.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mitiru::ui_rml
{

inline constexpr std::string_view kDynamicImageScheme = "mitiru-dynamic:";

struct RmlDynamicImage
{
	int width = 0;
	int height = 0;
	std::vector<Rml::byte> rgba;   ///< 乗算済みの RGBA8。width * height * 4
	std::uint64_t serial = 0;      ///< 画素を書き換えるたびに増やす。0 はまだ描いていない
};

namespace detail
{

struct DynamicImageRegistry
{
	std::unordered_map<std::uint32_t, const RmlDynamicImage*> byId;
	std::unordered_map<const RmlDynamicImage*, std::uint32_t> byImage;
	// 番号は使い回さない。RmlUi は名前でテクスチャを覚えるので、手放した置き場の名前に別の画素が来ないようにする
	std::uint32_t next = 1;
};

inline DynamicImageRegistry& dynamicImageRegistry()
{
	static DynamicImageRegistry r;
	return r;
}

} // namespace detail

/// @return LoadTexture に渡す名前。image は unregisterDynamicImage まで生きていること
inline Rml::String registerDynamicImage(const RmlDynamicImage* image)
{
	auto& r = detail::dynamicImageRegistry();
	const std::uint32_t id = r.next++;
	r.byId[id] = image;
	r.byImage[image] = id;
	return Rml::String(kDynamicImageScheme) + std::to_string(id);
}

inline void unregisterDynamicImage(const RmlDynamicImage* image)
{
	auto& r = detail::dynamicImageRegistry();
	const auto it = r.byImage.find(image);
	if (it == r.byImage.end()) { return; }
	r.byId.erase(it->second);
	r.byImage.erase(it);
}

/// @return 名前から引いた番号。0 は "mitiru-dynamic:" の名前でない
inline std::uint32_t dynamicImageId(const Rml::String& source)
{
	if (source.rfind(kDynamicImageScheme, 0) != 0) { return 0; }
	return static_cast<std::uint32_t>(std::strtoul(source.c_str() + kDynamicImageScheme.size(), nullptr, 10));
}

/// @return 登録中の置き場。手放した後は nullptr
inline const RmlDynamicImage* findDynamicImage(std::uint32_t id)
{
	const auto& r = detail::dynamicImageRegistry();
	const auto it = r.byId.find(id);
	return it == r.byId.end() ? nullptr : it->second;
}

} // namespace mitiru::ui_rml
