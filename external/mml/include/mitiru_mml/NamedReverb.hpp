#pragma once
/// @file NamedReverb.hpp
/// @brief 名前を付けて send= で選べるリバーブ 1 つ (畳み込み、または Freeverb 系) と、その戻りの処理
/// @details 流れは、入力 → (低域カット hpf → 高域カット lpf → プリディレイ) → リバーブ本体 → 幅 → wet → ダッキング。
///          hpf、lpf、プリディレイは時間に依らない処理なので、リバーブ本体の前に置いても戻りに置いても同じ音になり、
///          入力 1 本の側で済ませるほうが安い。時間で変わるのは、ダッキングだけ (戻りに掛ける)。
///          ダッキングは、入力 (フィルターの前) の大きさを検出して、しきい値を超えている間だけ戻りを duckDb まで下げる。
///          Freeverb 系を選んだときは、StereoReverb::Stream が hpf、プリディレイ、wet、幅を持つので、lpf とダッキングだけをここで足す。
///          畳み込みの IR は、曲のサンプルレートに合わせて作る (ファイルの IR はサンプルレートを変換し、合成 IR は直接そのレートで作る)。

#include <mitiru_mml/Biquad.hpp>
#include <mitiru_mml/IrFile.hpp>
#include <mitiru_mml/PartitionedConvolver.hpp>
#include <mitiru_mml/ReverbIr.hpp>
#include <mitiru_mml/StereoReverb.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mitiru_mml
{

enum class ReverbEngine
{
	Algorithmic,   ///< Freeverb 系 (StereoReverb)
	Convolution,   ///< IR の畳み込み
};

struct NamedReverbSettings
{
	/// @brief 畳み込みの wet の既定値。IR のエネルギーを 1 に揃えるので、1 なら入力と同じ大きさのノイズが戻る
	static constexpr float DEFAULT_CONV_WET = 0.3f;
	/// @brief ダッキングが全部掛かるまでの、しきい値からの高さ (dB)
	static constexpr float DUCK_RANGE_DB = 12.0f;

	std::string name;
	ReverbEngine engine = ReverbEngine::Algorithmic;

	// Freeverb 系 (engine が Algorithmic のとき)
	ReverbType type = ReverbType::Hall;
	float room = 0.72f;
	float damp = 0.35f;

	// 畳み込み (engine が Convolution のとき)。ir が空なら synth を使う
	std::shared_ptr<const ImpulseResponse> ir;
	SynthIrSettings synth;
	bool normalize = true;              ///< IR のエネルギー (左右の平均) を 1 にそろえる
	std::string irPath;                 ///< ir を読んだファイル (報告用)

	// 共通
	float predelayMs = 0.0f;
	float hpfHz = 0.0f;                 ///< 0 で切る
	float lpfHz = 0.0f;                 ///< 0 で切る
	float wet = DEFAULT_CONV_WET;
	float width = 1.0f;
	float duckDb = 0.0f;                ///< 0 でダッキングしない。負の値まで戻りを下げる
	float duckThresholdDb = -40.0f;
	float duckAttackMs = 10.0f;
	float duckReleaseMs = 250.0f;

	[[nodiscard]] bool ducks() const noexcept
	{
		return duckDb < 0.0f;
	}
};

/// @brief 曲のサンプルレートに合わせた、使う直前の IR を作る。エネルギーをそろえる設定ならそろえる
[[nodiscard]] inline ImpulseResponse prepareIr(const NamedReverbSettings& settings, std::uint32_t sampleRate)
{
	ImpulseResponse ir;
	if (settings.ir)
	{
		ir = *settings.ir;
		if (ir.sampleRate != sampleRate)
		{
			ir.left = IrFile::resample(ir.left, ir.sampleRate, sampleRate);
			if (ir.stereo())
			{
				ir.right = IrFile::resample(ir.right, ir.sampleRate, sampleRate);
			}
			ir.sampleRate = sampleRate;
		}
	}
	else
	{
		ir = ReverbIr::synthesize(settings.synth, sampleRate, true);
	}
	if (settings.normalize)
	{
		double sum = 0.0;
		for (const float v : ir.left)
		{
			sum += static_cast<double>(v) * v;
		}
		for (const float v : ir.right)
		{
			sum += static_cast<double>(v) * v;
		}
		sum /= ir.stereo() ? 2.0 : 1.0;
		if (sum > 0.0)
		{
			const auto scale = static_cast<float>(1.0 / std::sqrt(sum));
			for (float& v : ir.left)
			{
				v *= scale;
			}
			for (float& v : ir.right)
			{
				v *= scale;
			}
		}
	}
	return ir;
}

class NamedReverbStream
{
public:
	NamedReverbStream(const NamedReverbSettings& settings, std::uint32_t sampleRate)
		: m_wet(std::clamp(settings.wet, 0.0f, 4.0f)), m_width(std::clamp(settings.width, 0.0f, 1.0f))
	{
		const auto rate = static_cast<float>(sampleRate);
		if (settings.lpfHz > 0.0f)
		{
			m_lpf.set(BiquadType::LowPass, rate, settings.lpfHz, 0.70710678f);
			m_useLpf = true;
		}
		if (settings.engine == ReverbEngine::Algorithmic)
		{
			StereoReverbSettings algo = StereoReverbSettings::preset(settings.type);
			algo.room = settings.room;
			algo.damp = settings.damp;
			algo.predelayMs = settings.predelayMs;
			algo.hpfHz = settings.hpfHz;
			algo.wet = std::min(settings.wet, 1.0f);
			algo.width = settings.width;
			m_algo.emplace(algo, sampleRate);
			m_wet = 1.0f; // wet は Stream の中で掛ける
		}
		else
		{
			if (settings.hpfHz > 0.0f)
			{
				m_hpf.set(BiquadType::HighPass, rate, settings.hpfHz, 0.70710678f);
				m_useHpf = true;
			}
			const auto delay = static_cast<std::size_t>(std::lround(std::max(0.0f, settings.predelayMs) * 0.001f * rate));
			if (delay > 0)
			{
				m_predelay.assign(delay, 0.0f);
			}
			const ImpulseResponse ir = prepareIr(settings, sampleRate);
			m_conv = std::make_unique<PartitionedConvolver>(ir.left, ir.right, PartitionedConvolver::Config{});
		}
		if (settings.ducks())
		{
			m_duck.emplace(settings, sampleRate);
		}
	}

	/// @brief 入力 1 サンプルに対する、戻りの左右 (wet とダッキングを掛けたもの)
	void process(float x, float& left, float& right)
	{
		const float gain = m_duck ? m_duck->next(x) : 1.0f;
		if (m_useLpf)
		{
			x = m_lpf.process(x);
		}
		float l = 0.0f;
		float r = 0.0f;
		if (m_algo)
		{
			m_algo->process(x, l, r);
		}
		else
		{
			if (m_useHpf)
			{
				x = m_hpf.process(x);
			}
			if (!m_predelay.empty())
			{
				const float delayed = m_predelay[m_pre];
				m_predelay[m_pre] = x;
				if (++m_pre >= m_predelay.size())
				{
					m_pre = 0;
				}
				x = delayed;
			}
			m_conv->process(x, l, r);
			if (m_width < 1.0f)
			{
				const float mid = 0.5f * (l + r);
				const float side = 0.5f * (l - r) * m_width;
				l = mid + side;
				r = mid - side;
			}
		}
		left = l * m_wet * gain;
		right = r * m_wet * gain;
	}

	/// @brief 畳み込みの段の数 (Freeverb 系では 0)
	[[nodiscard]] std::size_t convolverStages() const noexcept
	{
		return m_conv ? m_conv->stageCount() : 0;
	}

private:
	class Ducker
	{
	public:
		Ducker(const NamedReverbSettings& s, std::uint32_t sampleRate)
			: m_depthDb(s.duckDb), m_thresholdDb(s.duckThresholdDb)
		{
			const double rate = static_cast<double>(sampleRate);
			m_attack = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.01, static_cast<double>(s.duckAttackMs)) * 0.001 * rate)));
			m_release = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.01, static_cast<double>(s.duckReleaseMs)) * 0.001 * rate)));
		}

		float next(float x)
		{
			const float a = std::fabs(x);
			m_env += (a > m_env ? m_attack : m_release) * (a - m_env);
			const float levelDb = m_env > 1.0e-9f ? 20.0f * std::log10(m_env) : -180.0f;
			const float amount = std::clamp((levelDb - m_thresholdDb) / NamedReverbSettings::DUCK_RANGE_DB, 0.0f, 1.0f);
			return amount > 0.0f ? std::pow(10.0f, m_depthDb * amount / 20.0f) : 1.0f;
		}

	private:
		float m_depthDb;
		float m_thresholdDb;
		float m_attack = 0.0f;
		float m_release = 0.0f;
		float m_env = 0.0f;
	};

	std::optional<StereoReverb::Stream> m_algo;
	std::unique_ptr<PartitionedConvolver> m_conv;
	std::optional<Ducker> m_duck;
	Biquad m_hpf;
	Biquad m_lpf;
	bool m_useHpf = false;
	bool m_useLpf = false;
	std::vector<float> m_predelay;
	std::size_t m_pre = 0;
	float m_wet;
	float m_width;
};

} // namespace mitiru_mml
