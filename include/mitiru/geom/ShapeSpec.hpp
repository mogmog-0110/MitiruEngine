#pragma once

/// @file ShapeSpec.hpp
/// @brief 箱・球・円柱を足し引きした形の宣言 (JSON) と、その距離場。mitiru_shape が GLB にする
/// @details 部品は並べた順に、前までの形へ op (union / subtract / intersect) で重ねる。smooth が 0 なら mitiru_shape は
///          Manifold の厳密なブーリアン演算で角を残し、0 より大きければ距離場をその幅でなめらかにつないで (2 次の smin)
///          メッシュにする。つなぎの式は ink-studio の src/sculpt.js の smooth union (MIT、commit 66eafbc) と同じ。回転は度で、x、y、z の順に掛ける。
///          座標は glTF と同じ Y が上。

#include <array>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <sgc/math/Vec3.hpp>

namespace mitiru::geom
{

enum class ShapeKind
{
	Box,
	Sphere,
	Cylinder,   ///< 軸は Y
};

enum class ShapeOp
{
	Union,
	Subtract,
	Intersect,
};

struct ShapePart
{
	ShapeKind kind = ShapeKind::Box;
	ShapeOp op = ShapeOp::Union;
	sgc::Vec3f size{ 1.0f, 1.0f, 1.0f };   ///< 箱の x・y・z の長さ
	float radius = 0.5f;                     ///< 球と円柱
	float height = 1.0f;                     ///< 円柱
	sgc::Vec3f at{};                         ///< 中心
	sgc::Vec3f rotateDeg{};
};

struct ShapeSpec
{
	std::vector<ShapePart> parts;
	float smooth = 0.0f;       ///< つなぎの幅。0 は角を残す
	float resolution = 0.05f;  ///< メッシュのエッジの長さの目安 (球と円柱の分割、なめらかなときの格子)
	std::array<float, 4> color{ 0.8f, 0.8f, 0.8f, 1.0f };
};

namespace detail
{

[[nodiscard]] inline bool readVec3(const nlohmann::json& j, const char* key, sgc::Vec3f& out)
{
	if (!j.contains(key)) { return true; }
	const auto& v = j[key];
	if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number()) { return false; }
	out = { v[0].get<float>(), v[1].get<float>(), v[2].get<float>() };
	return true;
}

[[nodiscard]] inline std::optional<ShapePart> readPart(const nlohmann::json& j, std::size_t index, std::string& error)
{
	const std::string where = "parts[" + std::to_string(index) + "]";
	const std::string shape = j.value("shape", "");
	const std::string op = j.value("op", "union");
	ShapePart p;
	if (shape == "box") { p.kind = ShapeKind::Box; }
	else if (shape == "sphere") { p.kind = ShapeKind::Sphere; }
	else if (shape == "cylinder") { p.kind = ShapeKind::Cylinder; }
	else { error = where + ".shape は box / sphere / cylinder のどれかです"; return std::nullopt; }
	if (op == "union") { p.op = ShapeOp::Union; }
	else if (op == "subtract") { p.op = ShapeOp::Subtract; }
	else if (op == "intersect") { p.op = ShapeOp::Intersect; }
	else { error = where + ".op は union / subtract / intersect のどれかです"; return std::nullopt; }
	p.radius = j.value("radius", p.radius);
	p.height = j.value("height", p.height);
	if (!readVec3(j, "size", p.size) || !readVec3(j, "at", p.at) || !readVec3(j, "rotate", p.rotateDeg))
	{
		error = where + " の size / at / rotate は数 3 つの配列です";
		return std::nullopt;
	}
	if (p.radius <= 0.0f || p.height <= 0.0f || p.size.x <= 0.0f || p.size.y <= 0.0f || p.size.z <= 0.0f)
	{
		error = where + " の大きさ (size / radius / height) は 0 より大きくしてください";
		return std::nullopt;
	}
	return p;
}

[[nodiscard]] inline sgc::Vec3f rotateAxis(sgc::Vec3f p, int axis, float degrees)
{
	const float r = degrees * 3.14159265358979f / 180.0f;
	const float c = std::cos(r);
	const float s = std::sin(r);
	if (axis == 0) { return { p.x, p.y * c - p.z * s, p.y * s + p.z * c }; }
	if (axis == 1) { return { p.x * c + p.z * s, p.y, -p.x * s + p.z * c }; }
	return { p.x * c - p.y * s, p.x * s + p.y * c, p.z };
}

/// 世界の点を部品の中の座標へ戻す (x、y、z の順に回した逆)
[[nodiscard]] inline sgc::Vec3f toLocal(const ShapePart& part, sgc::Vec3f p)
{
	sgc::Vec3f q{ p.x - part.at.x, p.y - part.at.y, p.z - part.at.z };
	q = rotateAxis(q, 2, -part.rotateDeg.z);
	q = rotateAxis(q, 1, -part.rotateDeg.y);
	return rotateAxis(q, 0, -part.rotateDeg.x);
}

[[nodiscard]] inline float partDistance(const ShapePart& part, sgc::Vec3f p)
{
	const sgc::Vec3f q = toLocal(part, p);
	if (part.kind == ShapeKind::Sphere) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z) - part.radius; }
	if (part.kind == ShapeKind::Cylinder)
	{
		const float dr = std::sqrt(q.x * q.x + q.z * q.z) - part.radius;
		const float dy = std::abs(q.y) - part.height * 0.5f;
		const float ox = std::max(dr, 0.0f);
		const float oy = std::max(dy, 0.0f);
		return std::min(std::max(dr, dy), 0.0f) + std::sqrt(ox * ox + oy * oy);
	}
	const float dx = std::abs(q.x) - part.size.x * 0.5f;
	const float dy = std::abs(q.y) - part.size.y * 0.5f;
	const float dz = std::abs(q.z) - part.size.z * 0.5f;
	const float ox = std::max(dx, 0.0f);
	const float oy = std::max(dy, 0.0f);
	const float oz = std::max(dz, 0.0f);
	return std::sqrt(ox * ox + oy * oy + oz * oz) + std::min(std::max(dx, std::max(dy, dz)), 0.0f);
}

/// k が 0 なら min。k の幅だけ 2 つの面をなめらかにつなぐ
[[nodiscard]] inline float smoothMin(float a, float b, float k)
{
	if (k <= 0.0f) { return std::min(a, b); }
	const float h = std::max(k - std::abs(a - b), 0.0f) / k;
	return std::min(a, b) - h * h * k * 0.25f;
}

} // namespace detail

/// @brief 読めなければ error に理由を入れて nullopt
[[nodiscard]] inline std::optional<ShapeSpec> parseShapeSpec(const nlohmann::json& j, std::string& error)
{
	if (!j.is_object() || !j.contains("parts") || !j["parts"].is_array() || j["parts"].empty())
	{
		error = "形の宣言には parts の配列 (部品 1 つ以上) が要ります";
		return std::nullopt;
	}
	ShapeSpec spec;
	spec.smooth = j.value("smooth", 0.0f);
	spec.resolution = j.value("resolution", spec.resolution);
	if (spec.smooth < 0.0f || spec.resolution <= 0.0f)
	{
		error = "smooth は 0 以上、resolution は 0 より大きくしてください";
		return std::nullopt;
	}
	if (j.contains("color"))
	{
		const auto& c = j["color"];
		if (!c.is_array() || c.size() < 3 || c.size() > 4) { error = "color は 0 から 1 の数 3 つか 4 つです"; return std::nullopt; }
		for (std::size_t i = 0; i < c.size(); ++i) { spec.color[i] = c[i].get<float>(); }
	}
	for (std::size_t i = 0; i < j["parts"].size(); ++i)
	{
		auto part = detail::readPart(j["parts"][i], i, error);
		if (!part) { return std::nullopt; }
		spec.parts.push_back(*part);
	}
	return spec;
}

/// @brief 形の距離場 (外が正)。smooth の幅でつなぐ
[[nodiscard]] inline float shapeDistance(const ShapeSpec& spec, sgc::Vec3f p)
{
	float d = detail::partDistance(spec.parts.front(), p);
	for (std::size_t i = 1; i < spec.parts.size(); ++i)
	{
		const float b = detail::partDistance(spec.parts[i], p);
		switch (spec.parts[i].op)
		{
		case ShapeOp::Union: d = detail::smoothMin(d, b, spec.smooth); break;
		case ShapeOp::Subtract: d = -detail::smoothMin(-d, b, spec.smooth); break;
		case ShapeOp::Intersect: d = -detail::smoothMin(-d, -b, spec.smooth); break;
		}
	}
	return d;
}

/// @brief 形を囲む箱 (smooth と resolution のぶん広げる)。引く部品と交わる部品は形を広げないので数えない
struct ShapeBounds
{
	sgc::Vec3f min;
	sgc::Vec3f max;
};

[[nodiscard]] inline ShapeBounds shapeBounds(const ShapeSpec& spec)
{
	ShapeBounds b{ { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f } };
	for (std::size_t i = 0; i < spec.parts.size(); ++i)
	{
		const ShapePart& p = spec.parts[i];
		if (i > 0 && p.op != ShapeOp::Union) { continue; }
		// 回しても中心からの距離は変わらないので、外接球の半径で囲む
		const float r = (p.kind == ShapeKind::Sphere) ? p.radius
			: (p.kind == ShapeKind::Cylinder) ? std::sqrt(p.radius * p.radius + p.height * p.height * 0.25f)
			: 0.5f * std::sqrt(p.size.x * p.size.x + p.size.y * p.size.y + p.size.z * p.size.z);
		b.min = { std::min(b.min.x, p.at.x - r), std::min(b.min.y, p.at.y - r), std::min(b.min.z, p.at.z - r) };
		b.max = { std::max(b.max.x, p.at.x + r), std::max(b.max.y, p.at.y + r), std::max(b.max.z, p.at.z + r) };
	}
	const float pad = spec.smooth + 2.0f * spec.resolution;
	b.min = { b.min.x - pad, b.min.y - pad, b.min.z - pad };
	b.max = { b.max.x + pad, b.max.y + pad, b.max.z + pad };
	return b;
}

} // namespace mitiru::geom
