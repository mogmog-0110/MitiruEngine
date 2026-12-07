#pragma once

/// @file AnimCompress.hpp
/// @brief AnimClip を ACL (Animation Compression Library、MIT) で圧縮し、圧縮したまま姿勢を引く
/// @details AnimClip と cache の形は変えず、別の型 CompressedAnimClip に持つ。圧縮は、クリップを sampleClip で等間隔に
///          サンプルして全ノードの TRS を ACL に渡す (チャンネルの無いノードはレスト姿勢の一定の値になり、ACL がほぼ 0 byte に
///          詰める)。誤差は ACL がスキンの見かけの点 (shell distance) で測り、precision 以下に抑える。展開は RTM の SIMD を
///          組んだ時に決めた命令で行い、実行中に CPU を見て経路を替えないので、同じ build なら同じ姿勢になる。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <acl/compression/compress.h>
#include <acl/compression/track_array.h>
#include <acl/compression/transform_error_metrics.h>
#include <acl/core/ansi_allocator.h>
#include <acl/decompression/decompress.h>

#include <mitiru/animation/AnimPose.hpp>

namespace mitiru::animation
{

/// 既定のサンプルの細かさの下限と上限 (1 秒あたり)
inline constexpr float kAnimCompressMinRate = 30.0f;
inline constexpr float kAnimCompressMaxRate = 240.0f;

struct AnimCompressSettings
{
	float sampleRate = 0.0f;      ///< 1 秒に何回サンプルするか。0 はクリップのキーの間隔から決める (sampleRateFor)
	float precision = 0.0001f;    ///< 許す誤差 (モデルの単位。メートルなら 0.1 mm)
	float shellDistance = 0.03f;  ///< 誤差を測る、骨から見かけの点までの距離 (モデルの単位)
};

class CompressedAnimClip
{
public:
	[[nodiscard]] const acl::compressed_tracks* tracks() const noexcept
	{
		return reinterpret_cast<const acl::compressed_tracks*>(m_bytes.get());
	}
	[[nodiscard]] std::size_t sizeBytes() const noexcept { return m_size; }
	[[nodiscard]] float durationSec() const noexcept { return m_duration; }
	[[nodiscard]] std::uint32_t trackCount() const noexcept { return m_trackCount; }

private:
	struct AlignedFree
	{
		void operator()(std::uint8_t* p) const noexcept { ::operator delete[](p, kAlign); }
	};

	static constexpr std::align_val_t kAlign{ alignof(acl::compressed_tracks) };

	friend std::optional<CompressedAnimClip> compressAnimClip(
		const AnimAsset&, const AnimClip&, const AnimCompressSettings&, std::string&);

	std::unique_ptr<std::uint8_t[], AlignedFree> m_bytes;
	std::size_t m_size = 0;
	float m_duration = 0.0f;
	std::uint32_t m_trackCount = 0;
};

namespace detail
{

[[nodiscard]] inline rtm::qvvf toQvv(const NodeTRS& p)
{
	return rtm::qvv_set(rtm::quat_set(p.r.x, p.r.y, p.r.z, p.r.w), rtm::vector_set(p.t.x, p.t.y, p.t.z),
	                    rtm::vector_set(p.s.x, p.s.y, p.s.z));
}

struct AnimPoseWriter final : public acl::track_writer
{
	std::span<NodeTRS> out;

	explicit AnimPoseWriter(std::span<NodeTRS> pose) : out(pose) {}

	void RTM_SIMD_CALL write_rotation(uint32_t i, rtm::quatf_arg0 q)
	{
		if (i < out.size()) { out[i].r = { rtm::quat_get_x(q), rtm::quat_get_y(q), rtm::quat_get_z(q), rtm::quat_get_w(q) }; }
	}
	void RTM_SIMD_CALL write_translation(uint32_t i, rtm::vector4f_arg0 v)
	{
		if (i < out.size()) { out[i].t = { rtm::vector_get_x(v), rtm::vector_get_y(v), rtm::vector_get_z(v) }; }
	}
	void RTM_SIMD_CALL write_scale(uint32_t i, rtm::vector4f_arg0 v)
	{
		if (i < out.size()) { out[i].s = { rtm::vector_get_x(v), rtm::vector_get_y(v), rtm::vector_get_z(v) }; }
	}
};

[[nodiscard]] inline acl::track_array_qvvf sampleRawTracks(
	acl::iallocator& allocator, const AnimAsset& asset, const AnimClip& clip, const AnimCompressSettings& settings,
	std::uint32_t samples, float rate)
{
	const auto count = static_cast<std::uint32_t>(asset.nodes.size());
	acl::track_array_qvvf raw(allocator, count);
	std::vector<NodeTRS> pose(count);
	std::vector<acl::track_qvvf> tracks;
	tracks.reserve(count);
	for (std::uint32_t n = 0; n < count; ++n)
	{
		acl::track_desc_transformf desc;
		desc.output_index = n;
		const int parent = asset.nodes[n].parent;
		desc.parent_index = (parent >= 0 && static_cast<std::uint32_t>(parent) < count) ? static_cast<std::uint32_t>(parent)
		                                                                                 : acl::k_invalid_track_index;
		desc.precision = settings.precision;
		desc.shell_distance = settings.shellDistance;
		tracks.push_back(acl::track_qvvf::make_reserve(desc, allocator, samples, rate));
	}
	for (std::uint32_t i = 0; i < samples; ++i)
	{
		const float t = std::min(static_cast<float>(i) / rate, clip.durationSec);
		sampleClip(asset, clip, t, pose);
		for (std::uint32_t n = 0; n < count; ++n) { tracks[n][i] = toQvv(pose[n]); }
	}
	for (std::uint32_t n = 0; n < count; ++n) { raw[n] = std::move(tracks[n]); }
	return raw;
}

/// キーの時刻が格子に乗るかを、サンプル 1 つの 1% まで許して見る
[[nodiscard]] inline bool keysOnGrid(const AnimClip& clip, float rate)
{
	for (const auto& ch : clip.channels)
	{
		for (const float t : ch.times)
		{
			const float x = t * rate;
			if (std::abs(x - std::round(x)) > 1.0f / 100.0f) { return false; }
		}
	}
	return true;
}

/// キーの時刻と違う格子でサンプルすると、キーの角を直線で削ってしまう (狐の Run は 1/120 秒の格子にキーがあり、48 Hz で取ると
/// 前脚で 0.07 rad ずれた)。そこで、一番短いキーの間隔の整数倍の細かさのうち、kAnimCompressMinRate 以上で全部のキーが格子に
/// 乗る最初のものを使う。kAnimCompressMaxRate までに見つからなければ下限の細かさで取り、角は少し丸まる
[[nodiscard]] inline float sampleRateFor(const AnimClip& clip, const AnimCompressSettings& settings)
{
	if (settings.sampleRate > 0.0f) { return settings.sampleRate; }
	float interval = 0.0f;
	for (const auto& ch : clip.channels)
	{
		for (std::size_t i = 1; i < ch.times.size(); ++i)
		{
			const float d = ch.times[i] - ch.times[i - 1];
			if (d > 0.0f && (interval == 0.0f || d < interval)) { interval = d; }
		}
	}
	if (interval <= 0.0f) { return kAnimCompressMinRate; }
	const float base = 1.0f / interval;
	const float first = base * std::ceil(kAnimCompressMinRate / base);
	for (float rate = first; rate <= kAnimCompressMaxRate; rate += base)
	{
		if (keysOnGrid(clip, rate)) { return rate; }
	}
	return first;
}

/// 最後のサンプルは終わりの時刻かその後に置く (後なら sampleClip が終わりの姿勢を返す)。長さ × 間隔がちょうど整数でも
/// float の丸めで 1 つ増えないよう、サンプル 1 つの千分の一だけ引いてから切り上げる
[[nodiscard]] inline std::uint32_t sampleCount(const AnimClip& clip, float rate)
{
	return static_cast<std::uint32_t>(std::ceil(clip.durationSec * rate - 1.0f / 1000.0f)) + 1u;
}

} // namespace detail

/// @brief 圧縮できなければ error に ACL の理由を入れて nullopt
[[nodiscard]] inline std::optional<CompressedAnimClip> compressAnimClip(
	const AnimAsset& asset, const AnimClip& clip, const AnimCompressSettings& settings, std::string& error)
{
	if (asset.nodes.empty() || clip.durationSec <= 0.0f || settings.sampleRate < 0.0f)
	{
		error = "ノードの無いモデルか、長さ 0 のクリップは圧縮できません";
		return std::nullopt;
	}
	const float rate = detail::sampleRateFor(clip, settings);
	const std::uint32_t samples = detail::sampleCount(clip, rate);
	acl::ansi_allocator allocator;
	const acl::track_array_qvvf raw = detail::sampleRawTracks(allocator, asset, clip, settings, samples, rate);
	acl::compression_settings cs = acl::get_default_compression_settings();
	acl::qvvf_transform_error_metric metric;
	cs.error_metric = &metric;
	acl::output_stats stats;
	acl::compressed_tracks* out = nullptr;
	const acl::error_result result = acl::compress_track_list(allocator, raw, cs, out, stats);
	if (result.any() || out == nullptr)
	{
		error = std::string("ACL: ") + result.c_str();
		return std::nullopt;
	}
	CompressedAnimClip c;
	c.m_size = out->get_size();
	c.m_bytes.reset(static_cast<std::uint8_t*>(::operator new[](c.m_size, CompressedAnimClip::kAlign)));
	std::memcpy(c.m_bytes.get(), out, c.m_size);
	allocator.deallocate(out, out->get_size());
	c.m_duration = clip.durationSec;
	c.m_trackCount = static_cast<std::uint32_t>(asset.nodes.size());
	return c;
}

/// @brief 圧縮したクリップから姿勢を引く。sampleClip と同じく out はノード数ぶん。展開の作業場を持つので使い回す
class CompressedClipSampler
{
public:
	void sample(const CompressedAnimClip& clip, float t, std::span<NodeTRS> out)
	{
		if (!m_context.is_bound_to(*clip.tracks()) && !m_context.initialize(*clip.tracks())) { return; }
		m_context.seek(std::clamp(t, 0.0f, clip.durationSec()), acl::sample_rounding_policy::none);
		detail::AnimPoseWriter writer(out);
		m_context.decompress_tracks(writer);
	}

private:
	acl::decompression_context<acl::default_transform_decompression_settings> m_context;
};

} // namespace mitiru::animation
