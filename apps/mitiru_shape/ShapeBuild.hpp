#pragma once

/// @file ShapeBuild.hpp
/// @brief 形の宣言 (geom/ShapeSpec.hpp) を Manifold でメッシュにし、GLB の場面へ写す
/// @details smooth が 0 なら部品のメッシュを厳密に足し引きし、面ごとの法線で角を立てる。0 より大きければ距離場を
///          Manifold の LevelSet でメッシュにし、法線は距離場の傾きから取る。どちらも閉じた (水の漏れない) メッシュになる。

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <manifold/manifold.h>

#include <mitiru/geom/ShapeSpec.hpp>
#include <mitiru/render/GltfTypes.hpp>

namespace mitiru::shape
{

struct ShapeStats
{
	std::size_t triangles = 0;
	double volume = 0.0;
	int genus = 0;
};

struct ShapeResult
{
	render::GltfSceneData scene;
	ShapeStats stats;
};

namespace detail
{

[[nodiscard]] inline int segmentsFor(double radius, double resolution)
{
	const double around = 2.0 * 3.14159265358979 * radius / resolution;
	return std::max(12, static_cast<int>(std::ceil(around)));
}

[[nodiscard]] inline manifold::Manifold partMesh(const geom::ShapePart& p, double resolution)
{
	manifold::Manifold m;
	if (p.kind == geom::ShapeKind::Sphere) { m = manifold::Manifold::Sphere(p.radius, segmentsFor(p.radius, resolution)); }
	else if (p.kind == geom::ShapeKind::Cylinder)
	{
		// Manifold の円柱の軸は Z。宣言は glTF と同じ Y を軸にするので、先に X で 90 度回す
		m = manifold::Manifold::Cylinder(p.height, p.radius, -1.0, segmentsFor(p.radius, resolution), true).Rotate(90.0, 0.0, 0.0);
	}
	else { m = manifold::Manifold::Cube({ p.size.x, p.size.y, p.size.z }, true); }
	return m.Rotate(p.rotateDeg.x, p.rotateDeg.y, p.rotateDeg.z).Translate({ p.at.x, p.at.y, p.at.z });
}

[[nodiscard]] inline manifold::Manifold exactShape(const geom::ShapeSpec& spec)
{
	manifold::Manifold m = partMesh(spec.parts.front(), spec.resolution);
	for (std::size_t i = 1; i < spec.parts.size(); ++i)
	{
		const manifold::Manifold b = partMesh(spec.parts[i], spec.resolution);
		switch (spec.parts[i].op)
		{
		case geom::ShapeOp::Union: m = m + b; break;
		case geom::ShapeOp::Subtract: m = m - b; break;
		case geom::ShapeOp::Intersect: m = m ^ b; break;
		}
	}
	return m;
}

[[nodiscard]] inline manifold::Manifold smoothShape(const geom::ShapeSpec& spec)
{
	const geom::ShapeBounds b = geom::shapeBounds(spec);
	const manifold::Box box({ b.min.x, b.min.y, b.min.z }, { b.max.x, b.max.y, b.max.z });
	// Manifold の LevelSet は内側を正に取るので、距離場の符号を返す。並列にしない (同じ宣言から同じメッシュを出す)
	const auto inside = [&spec](manifold::vec3 p) {
		return -static_cast<double>(geom::shapeDistance(spec, { static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z) }));
	};
	return manifold::Manifold::LevelSet(inside, box, spec.resolution, 0.0, -1.0, false);
}

[[nodiscard]] inline sgc::Vec3f normalized(sgc::Vec3f v)
{
	const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
	return (len > 0.0f) ? sgc::Vec3f{ v.x / len, v.y / len, v.z / len } : sgc::Vec3f{ 0.0f, 1.0f, 0.0f };
}

[[nodiscard]] inline sgc::Vec3f fieldNormal(const geom::ShapeSpec& spec, sgc::Vec3f p)
{
	const float e = spec.resolution * 0.1f;
	const auto d = [&](float x, float y, float z) { return geom::shapeDistance(spec, { x, y, z }); };
	return normalized({ d(p.x + e, p.y, p.z) - d(p.x - e, p.y, p.z), d(p.x, p.y + e, p.z) - d(p.x, p.y - e, p.z),
	                    d(p.x, p.y, p.z + e) - d(p.x, p.y, p.z - e) });
}

/// 角を立てるため、三角形ごとに頂点を分けて面の法線を持たせる
inline void appendFlat(const manifold::MeshGL& mesh, render::GltfMeshPrimitive& out, const sgc::Colorf& color)
{
	const auto pos = [&](std::uint32_t v) {
		const std::size_t i = static_cast<std::size_t>(v) * mesh.numProp;
		return sgc::Vec3f{ mesh.vertProperties[i], mesh.vertProperties[i + 1], mesh.vertProperties[i + 2] };
	};
	for (std::size_t t = 0; t + 2 < mesh.triVerts.size(); t += 3)
	{
		const sgc::Vec3f a = pos(mesh.triVerts[t]), b = pos(mesh.triVerts[t + 1]), c = pos(mesh.triVerts[t + 2]);
		const sgc::Vec3f u{ b.x - a.x, b.y - a.y, b.z - a.z }, w{ c.x - a.x, c.y - a.y, c.z - a.z };
		const sgc::Vec3f n = normalized({ u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z, u.x * w.y - u.y * w.x });
		for (const sgc::Vec3f& p : { a, b, c })
		{
			out.indices.push_back(static_cast<std::uint32_t>(out.vertices.size()));
			out.vertices.emplace_back(p, n, sgc::Vec2f{}, color);
		}
	}
}

inline void appendSmooth(const manifold::MeshGL& mesh, const geom::ShapeSpec& spec, render::GltfMeshPrimitive& out,
                         const sgc::Colorf& color)
{
	const std::size_t count = mesh.vertProperties.size() / mesh.numProp;
	for (std::size_t v = 0; v < count; ++v)
	{
		const std::size_t i = v * mesh.numProp;
		const sgc::Vec3f p{ mesh.vertProperties[i], mesh.vertProperties[i + 1], mesh.vertProperties[i + 2] };
		out.vertices.emplace_back(p, fieldNormal(spec, p), sgc::Vec2f{}, color);
	}
	out.indices.assign(mesh.triVerts.begin(), mesh.triVerts.end());
}

} // namespace detail

/// @brief メッシュにできなければ error に理由を入れて nullopt
[[nodiscard]] inline std::optional<ShapeResult> buildShape(const geom::ShapeSpec& spec, const std::string& name, std::string& error)
{
	const manifold::Manifold m = (spec.smooth > 0.0f) ? detail::smoothShape(spec) : detail::exactShape(spec);
	if (m.Status() != manifold::Manifold::Error::NoError || m.NumTri() == 0)
	{
		error = (m.NumTri() == 0) ? "形が空になりました (引きすぎか、交わらない intersect)" : "Manifold がメッシュを作れませんでした";
		return std::nullopt;
	}
	const sgc::Colorf color{ spec.color[0], spec.color[1], spec.color[2], spec.color[3] };
	render::GltfMeshPrimitive prim;
	prim.materialIndex = 0;
	const manifold::MeshGL mesh = m.GetMeshGL();
	if (spec.smooth > 0.0f) { detail::appendSmooth(mesh, spec, prim, color); }
	else { detail::appendFlat(mesh, prim, color); }

	ShapeResult result;
	render::GltfMaterialData material;
	material.name = name;
	material.baseColor = color;
	result.scene.materials.push_back(material);
	render::GltfMeshData meshData;
	meshData.name = name;
	meshData.primitives.push_back(std::move(prim));
	result.scene.meshes.push_back(std::move(meshData));
	render::GltfNode node;
	node.name = name;
	node.mesh = 0;
	result.scene.nodes.push_back(node);
	result.stats = { m.NumTri(), m.Volume(), m.Genus() };
	return result;
}

} // namespace mitiru::shape
