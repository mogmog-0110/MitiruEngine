#pragma once
/// @file AdaptiveSongPlayer.hpp
/// @brief ModernSongStream を 2 台使い、区間のあいだをクロスフェードでつなぐ再生
/// @details クロスフェードの間は、今の曲 (outgoing) を鳴らしたまま、遷移先の区間から始まる 2 台目のストリーム (incoming) を
/// 同じ出力フレームで進め、等パワー (cos と sin) で混ぜる。2 台は別のチップ、別のリミッター、別の残響を持つので、
/// 混ぜたあとの音は、どちらか 1 台の曲より最大 +3 dB (相関が高い場合) 大きくなりうる。
/// 即切り替え (Cut) は 1 台の中の遷移で、残響は止まらない。
///
/// クロスフェードの終わりで、2 台目が主になる。そのとき、ゲームが主に出していた層のゲインの命令のうち、クロスフェードの要求より前のものは 2 台目に届かない
/// (要求のあとに出した命令は両方に届く)。2 台目の層は、遷移先の区間の layers= の組み合わせで始まる。
/// クロスフェードの要求から終わりまでの間は、次の要求を出せない。2 台目のストリームは要求の時点で作るので、その時間 (ドライバーの初期化) がかかる。
/// next=return の区間へクロスフェードすると、戻り先を覚えていないので、自分の頭へ戻る。

#include <mitiru_mml/ModernSongStream.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace mitiru_mml
{

class AdaptiveSongPlayer
{
public:
	explicit AdaptiveSongPlayer(const ModernSong& song, const ModernSongStream::StartOptions& start = {})
		: m_song(song)
		, m_main(std::make_unique<ModernSongStream>(song, start))
	{
	}

	/// @brief クロスフェードの k 番目 (0 から) のフレームのゲイン。outgoing² + incoming² = 1
	static void crossfadeGains(std::uint64_t k, std::uint64_t length, float& outgoing, float& incoming) noexcept
	{
		const double theta = 1.57079632679489661923 * (static_cast<double>(k) + 0.5) / static_cast<double>(std::max<std::uint64_t>(1, length));
		outgoing = static_cast<float>(std::cos(theta));
		incoming = static_cast<float>(std::sin(theta));
	}

	[[nodiscard]] std::uint32_t sampleRate() const noexcept
	{
		return m_main->sampleRate();
	}

	[[nodiscard]] std::uint64_t position() const noexcept
	{
		return m_position;
	}

	/// @brief frames フレームを float ステレオ (L, R, L, R...) で取り出す
	[[nodiscard]] std::size_t read(float* out, std::size_t frames)
	{
		return readImpl(out, frames, nullptr);
	}

	/// @brief read() と同じ音を取り出し、その範囲に始まる拍を markers に入れる (前の中身は消す)
	/// @details クロスフェードの間は、遷移先の曲の拍を渡す。frame は position() と同じ出力フレーム番号。
	[[nodiscard]] std::size_t readWithBeats(float* out, std::size_t frames, std::vector<BeatMarker>& markers)
	{
		return readImpl(out, frames, &markers);
	}

	/// @brief クロスフェードを要求してから終わるまで真。この間は、遷移も行き先の選択以外の要求も出せない
	[[nodiscard]] bool crossfading() const noexcept
	{
		return m_fade.has_value();
	}

	[[nodiscard]] std::size_t segmentCount() const noexcept
	{
		return m_main->segmentCount();
	}

	[[nodiscard]] std::size_t findSegment(const std::string& name) const
	{
		return m_main->findSegment(name);
	}

	/// @brief position() の位置で鳴っている主の区間の番号
	[[nodiscard]] std::size_t currentSegment() const
	{
		return m_main->segmentAt(m_position - m_origin);
	}

	/// @brief #transition の規則 (無ければ次の小節の頭、遷移先の頭、Cut) のとおりに遷移を要求する
	TransitionTicket requestTransition(std::size_t segment)
	{
		checkIdle();
		const std::uint64_t effective = m_main->position() + m_main->transitionLeadFrames();
		const std::size_t from = m_main->segmentAt(effective);
		const ResolvedRule* rule = m_main->adaptive().findRule(from < m_main->segmentCount() ? static_cast<int>(from) : -1,
			static_cast<int>(segment));
		if (rule == nullptr)
		{
			return requestTransition(segment, TransitionAt::NextBar, TransitionEntry::SegmentStart, TransitionMode::Cut, 0.0f);
		}
		return requestTransition(segment, rule->at, rule->entry, rule->mode, rule->crossfadeBeats);
	}

	/// @param beats クロスフェードの長さ (拍)。Cut では使わない
	/// @return executeFrame は、遷移先の最初の tick が鳴り始める出力フレーム (position() と同じ数え方)。クロスフェードはここから beats 拍かけて混ぜる
	/// @throws std::logic_error クロスフェードの途中、区間を使わない曲のとき
	TransitionTicket requestTransition(std::size_t segment, TransitionAt at, TransitionEntry entry, TransitionMode mode, float beats)
	{
		checkIdle();
		if (mode == TransitionMode::Cut)
		{
			TransitionTicket ticket = m_main->requestTransition(segment, at, entry);
			ticket.executeFrame += m_origin;
			return ticket;
		}
		if (!(beats > 0.0f))
		{
			throw std::invalid_argument("a crossfade needs a length in beats greater than 0");
		}
		const TransitionTicket ticket = m_main->predictTransition(segment, at, entry);
		const Playhead::Tempo tempo = m_main->tempoBefore(ticket.targetTick);
		const double bpm = std::max(1.0, static_cast<double>(tempo.bpm) + static_cast<double>(tempo.micro) * 1.0e-6);
		const double frames = static_cast<double>(beats) * static_cast<double>(m_main->sampleRate()) * 60.0 / bpm;
		ModernSongStream::StartOptions start;
		start.initialSegment = m_main->adaptive().segments[segment].name;
		start.initialTick = ticket.targetTick;
		Fade fade;
		fade.incoming = std::make_unique<ModernSongStream>(m_song, start);
		fade.start = ticket.executeFrame + m_origin;
		fade.length = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::llround(frames)));
		m_fade = std::move(fade);
		TransitionTicket out = ticket;
		out.executeFrame = m_fade->start;
		return out;
	}

	/// @brief 区間が終わったあとの行き先を選ぶ (クロスフェードの途中は、2 台目にも伝える)
	void setNextSegment(std::size_t segment, int next)
	{
		m_main->setNextSegment(segment, next);
		if (m_fade)
		{
			m_fade->incoming->setNextSegment(segment, next);
		}
	}

	/// @brief startFrame (position() と同じ数え方) から rampFrames かけて、層のゲインを target に変える
	void scheduleLayerGain(std::size_t layer, std::uint64_t startFrame, float target, std::uint32_t rampFrames,
		FadeCurve curve = FadeCurve::EqualPower)
	{
		m_main->scheduleLayerGain(layer, toDeck(startFrame, m_origin), target, rampFrames, curve);
		if (m_fade)
		{
			m_fade->incoming->scheduleLayerGain(layer, toDeck(startFrame, m_fade->start), target, rampFrames, curve);
		}
	}

	/// @brief atOrAfterFrame 以降の最初の小節の頭から、層のゲインを動かす。戻り値は position() と同じ数え方
	std::uint64_t scheduleLayerGainAtBar(std::size_t layer, std::uint64_t atOrAfterFrame, float target, std::uint32_t rampFrames,
		FadeCurve curve = FadeCurve::EqualPower, std::int64_t ticksPerBar = TickGrid::TICKS_PER_BAR_4_4)
	{
		const std::uint64_t start = m_main->scheduleLayerGainAtBar(layer, toDeck(atOrAfterFrame, m_origin), target, rampFrames, curve, ticksPerBar);
		if (m_fade)
		{
			m_fade->incoming->scheduleLayerGain(layer, toDeck(start + m_origin, m_fade->start), target, rampFrames, curve);
		}
		return start + m_origin;
	}

	[[nodiscard]] std::size_t layerCount() const noexcept
	{
		return m_main->layerCount();
	}

	[[nodiscard]] std::size_t findLayer(const std::string& groupName) const
	{
		return m_main->findLayer(groupName);
	}

private:
	struct Fade
	{
		std::unique_ptr<ModernSongStream> incoming;
		std::uint64_t start = 0;    ///< 混ぜ始める出力フレーム
		std::uint64_t length = 0;
	};

	[[nodiscard]] static std::uint64_t toDeck(std::uint64_t frame, std::uint64_t origin) noexcept
	{
		return frame > origin ? frame - origin : 0;
	}

	void checkIdle() const
	{
		if (m_fade)
		{
			throw std::logic_error("a crossfade is already scheduled; wait until crossfading() is false");
		}
	}

	std::size_t readImpl(float* out, std::size_t frames, std::vector<BeatMarker>* markers)
	{
		if (markers != nullptr)
		{
			markers->clear();
		}
		std::size_t done = 0;
		while (done < frames)
		{
			float* dst = out + done * 2;
			std::size_t want = frames - done;
			std::size_t got = 0;
			if (m_fade && m_position >= m_fade->start)
			{
				const std::uint64_t k0 = m_position - m_fade->start;
				want = std::min<std::size_t>(want, static_cast<std::size_t>(m_fade->length - k0));
				m_outgoing.resize(want * 2);
				m_incoming.resize(want * 2);
				const std::size_t a = m_main->read(m_outgoing.data(), want);
				const std::size_t b = readDeck(*m_fade->incoming, m_incoming.data(), want, markers, m_fade->start);
				got = std::min(a, b);
				for (std::size_t i = 0; i < got; ++i)
				{
					float gOut = 0.0f;
					float gIn = 0.0f;
					crossfadeGains(k0 + i, m_fade->length, gOut, gIn);
					dst[i * 2] = m_outgoing[i * 2] * gOut + m_incoming[i * 2] * gIn;
					dst[i * 2 + 1] = m_outgoing[i * 2 + 1] * gOut + m_incoming[i * 2 + 1] * gIn;
				}
				m_position += got;
				if (got > 0 && k0 + got == m_fade->length)
				{
					m_origin = m_fade->start;
					m_main = std::move(m_fade->incoming);
					m_fade.reset();
				}
			}
			else
			{
				if (m_fade)
				{
					want = std::min<std::size_t>(want, static_cast<std::size_t>(m_fade->start - m_position));
				}
				got = readDeck(*m_main, dst, want, markers, m_origin);
				m_position += got;
			}
			done += got;
			if (got == 0)
			{
				break;
			}
		}
		return done;
	}

	std::size_t readDeck(ModernSongStream& deck, float* out, std::size_t frames, std::vector<BeatMarker>* markers, std::uint64_t origin)
	{
		if (markers == nullptr)
		{
			return deck.read(out, frames);
		}
		const std::size_t n = deck.readWithBeats(out, frames, m_deckMarkers);
		for (BeatMarker marker : m_deckMarkers)
		{
			marker.frame += origin;
			markers->push_back(marker);
		}
		return n;
	}

	ModernSong m_song;
	std::unique_ptr<ModernSongStream> m_main;
	std::optional<Fade> m_fade;
	std::uint64_t m_origin = 0;     ///< 主のストリームの 0 フレーム目の出力フレーム番号
	std::uint64_t m_position = 0;
	std::vector<float> m_outgoing;
	std::vector<float> m_incoming;
	std::vector<BeatMarker> m_deckMarkers;
};

} // namespace mitiru_mml
