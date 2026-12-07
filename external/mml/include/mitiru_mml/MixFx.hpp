#pragma once
/// @file MixFx.hpp
/// @brief グループごとの処理 (ハイパス、サチュレーション、ステレオ幅) と、マスターの処理 (低域のモノラル化、EQ、サチュレーション、コンプレッサー)
/// @details どれも指定した処理だけを通す。何も指定しない曲は、これらを作らないので出力が 1 ビットも変わらない。
///          1 サンプルずつ状態を進めるので、ModernSong::render() と ModernSongStream が同じクラスを呼べば、
///          塊の切り方によらず同じ float になる。
///          グループの処理は、グループのゲインとダッキングのあと、送りに渡さないステムの音に掛かる (送りには送りごとの hpf= がある)。
///          マスターの処理は、マスターのゲインと幅のあと、リミッターの前に、monolow、EQ、サチュレーション、コンプレッサーの順に通る。

#include <mitiru_mml/Biquad.hpp>
#include <mitiru_mml/BusCompressor.hpp>
#include <mitiru_mml/GroupLofi.hpp>
#include <mitiru_mml/LofiFx.hpp>
#include <mitiru_mml/Saturator.hpp>
#include <mitiru_mml/ShapedSaturator.hpp>
#include <mitiru_mml/StereoEq.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace mitiru_mml
{

/// @brief 左右の低域をモノラルにする。mid はそのままで、side だけを 4 次 (Linkwitz-Riley) のハイパスに通す
/// @details L + R は変わらないので、モノラルに畳んでも低域は痩せない。side は hz の半分で約 24 dB、4 分の 1 で約 48 dB 下がる。
class MonoLow
{
public:
	MonoLow(float hz, std::uint32_t sampleRate)
	{
		const auto rate = static_cast<float>(sampleRate);
		m_first.set(BiquadType::HighPass, rate, hz, 0.70710678f);
		m_second.set(BiquadType::HighPass, rate, hz, 0.70710678f);
	}

	void process(float& left, float& right)
	{
		const float mid = 0.5f * (left + right);
		const float side = m_second.process(m_first.process(0.5f * (left - right)));
		left = mid + side;
		right = mid - side;
	}

private:
	Biquad m_first;
	Biquad m_second;
};

/// @brief ステレオ幅を、グループとマスターの applyStereoWidth と同じ式で 1 フレームずつ掛ける
inline void widenFrame(float& left, float& right, float width) noexcept
{
	const float mid = 0.5f * (left + right);
	const float side = 0.5f * (left - right) * width;
	left = mid + side;
	right = mid - side;
}

/// @brief グループの処理。ハイパス、テープの揺れ、サチュレーション、ビットクラッシャー、幅の順
/// @details テープの揺れを先にするのは、揺れたあとの音を歪ませるため (実機のテープは録音の歪みの後に再生の揺れが乗る)。
///          ビットクラッシャーをサチュレーションの後ろにするのは、粗さを最後に残すため。
class GroupFx
{
public:
	/// @param hpfHz 0 より大きいと、2 次のハイパス
	/// @param driveDb 書いたときだけ、サチュレーションを通す
	/// @param width 書いたときだけ、ステレオ幅を掛ける
	GroupFx(float hpfHz, std::optional<float> driveDb, std::optional<float> width, std::uint32_t sampleRate)
		: GroupFx(hpfHz, driveDb, width, GroupLofi{}, sampleRate, 0)
	{
	}

	/// @param lofi 型、オーバーサンプリング、テープの揺れ、ビットクラッシャーの指定。何も書かなければ新しい段は作らない
	/// @param seed ディザとランダムな揺れの乱数のシード。グループの番号を、一括版とストリームで同じに渡す
	GroupFx(float hpfHz, std::optional<float> driveDb, std::optional<float> width, const GroupLofi& lofi,
		std::uint32_t sampleRate, std::uint32_t seed)
		: m_width(width)
	{
		if (hpfHz > 0.0f)
		{
			m_hpf.emplace();
			m_hpf->left.set(BiquadType::HighPass, static_cast<float>(sampleRate), hpfHz, 0.70710678f);
			m_hpf->right = m_hpf->left;
		}
		if (lofi.hasTape())
		{
			m_tape.emplace(lofi, sampleRate, seed);
		}
		if (driveDb || lofi.wantsSaturation())
		{
			const float drive = driveDb ? *driveDb : group_lofi_limit::DEFAULT_SAT_DRIVE_DB;
			if (lofi.usesShapedSaturator())
			{
				const int oversample = lofi.oversample == 0 ? 4 : lofi.oversample;
				const double rate = static_cast<double>(sampleRate);
				m_shaped.emplace(ShapedSaturator(lofi.sat, drive, oversample, rate), ShapedSaturator(lofi.sat, drive, oversample, rate));
			}
			else
			{
				m_sat.emplace(Saturator(drive), Saturator(drive));
			}
		}
		if (lofi.hasCrush())
		{
			m_crush.emplace(lofi, sampleRate, seed);
		}
	}

	/// @brief テープの揺れで曲の頭から遅れるフレーム数。揺れが無ければ 0
	[[nodiscard]] std::size_t latencyFrames() const noexcept
	{
		return m_tape ? m_tape->latencyFrames() : 0;
	}

	void process(float& left, float& right)
	{
		if (m_hpf)
		{
			left = m_hpf->left.process(left);
			right = m_hpf->right.process(right);
		}
		if (m_tape)
		{
			m_tape->process(left, right);
		}
		if (m_sat)
		{
			left = m_sat->first.process(left);
			right = m_sat->second.process(right);
		}
		if (m_shaped)
		{
			left = m_shaped->first.process(left);
			right = m_shaped->second.process(right);
		}
		if (m_crush)
		{
			m_crush->process(left, right);
		}
		if (m_width)
		{
			widenFrame(left, right, *m_width);
		}
	}

private:
	struct HpfPair
	{
		Biquad left;
		Biquad right;
	};

	std::optional<HpfPair> m_hpf;
	std::optional<WowFlutter> m_tape;
	std::optional<std::pair<Saturator, Saturator>> m_sat;
	std::optional<std::pair<ShapedSaturator, ShapedSaturator>> m_shaped;
	std::optional<BitCrusher> m_crush;
	std::optional<float> m_width;
};

struct MasterFxSettings
{
	std::optional<float> monoLowHz;
	std::optional<EqSettings> eq;
	std::optional<float> driveDb;
	std::optional<BusCompressorSettings> compressor;

	[[nodiscard]] bool any() const noexcept
	{
		return monoLowHz || eq || driveDb || compressor;
	}
};

/// @brief マスターの処理。monolow、EQ、サチュレーション、コンプレッサーの順
class MasterFx
{
public:
	/// @param tempo 曲の最初のテンポ (コンプレッサーの release を拍に合わせるのに使う)
	MasterFx(const MasterFxSettings& settings, std::uint32_t sampleRate, int tempo)
	{
		if (settings.monoLowHz)
		{
			m_monoLow.emplace(*settings.monoLowHz, sampleRate);
		}
		if (settings.eq)
		{
			m_eq.emplace(*settings.eq, sampleRate);
		}
		if (settings.driveDb)
		{
			m_sat.emplace(Saturator(*settings.driveDb), Saturator(*settings.driveDb));
		}
		if (settings.compressor)
		{
			m_comp.emplace(*settings.compressor, sampleRate, tempo);
		}
	}

	void process(float& left, float& right)
	{
		if (m_monoLow)
		{
			m_monoLow->process(left, right);
		}
		if (m_eq)
		{
			m_eq->process(left, right);
		}
		if (m_sat)
		{
			left = m_sat->first.process(left);
			right = m_sat->second.process(right);
		}
		if (m_comp)
		{
			m_comp->process(left, right);
		}
	}

	/// @brief コンプレッサーのここまでの最大の下げ量 (dB、0 以上)。コンプレッサーが無ければ 0
	[[nodiscard]] double compressorReductionDb() const noexcept
	{
		return m_comp ? m_comp->maxReductionDb() : 0.0;
	}

private:
	std::optional<MonoLow> m_monoLow;
	std::optional<StereoEq> m_eq;
	std::optional<std::pair<Saturator, Saturator>> m_sat;
	std::optional<BusCompressor> m_comp;
};

/// @brief interleaved のステレオ frames フレームに、フレームごとの処理を掛ける
template <class Fx>
inline void processFrames(Fx& fx, float* interleaved, std::size_t frames)
{
	for (std::size_t i = 0; i < frames; ++i)
	{
		fx.process(interleaved[i * 2], interleaved[i * 2 + 1]);
	}
}

} // namespace mitiru_mml
