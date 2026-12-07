#pragma once
/// @file MultiChipStream.hpp
/// @brief MultiChipSequencer の曲を小さな塊ずつ取り出すストリーミング
/// @details read() が呼ばれた分だけチップを進める。チップへの generate() は一括処理と同じ tick の区切りで呼ぶため、分割単位を変えても render() と同じ float / PCM になる。
/// 層はチップごとに 1 つあり、実行中に音量を変更できる。詳細は LayerGains.hpp を参照。
///
/// 層を外してもチップは鳴り続けるため、戻したときにほかの層とずれない。ゲインの変化は出力フレーム番号で決まり、実時間や乱数には依存しない。
/// startFrame が processedFrames() より前の場合は、次のフレームから変化する。この場合だけ、結果が read() の分割単位に依存する。

#include <mitiru_mml/ChipStreamSource.hpp>
#include <mitiru_mml/LayerGains.hpp>
#include <mitiru_mml/MultiChipSequencer.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

class MultiChipStream
{
public:
	/// @brief チップを reset() し、各トラックの音色を設定して出力を開始する
	/// @param sequencer stream より長く保持し、使用中はほかの render() や stream から使わない
	/// @param loopCount 曲を流す回数。render() の引数と同じ。0 以下なら終わらずに繰り返す (finished() は偽のまま)
	/// @param adaptive 区間 (#segment) と遷移の規則。空でなければ、最初の区間から規則に従って鳴らす
	/// @param initialSegment 最初に鳴らす区間の名前。空なら最初に書いた区間
	/// @throws std::invalid_argument 区間の指示に誤りがあるとき
	explicit MultiChipStream(MultiChipSequencer& sequencer, int loopCount = 1, const AdaptiveSpec& adaptive = {},
		const std::string& initialSegment = {})
		: m_options(sequencer.m_options)
	{
		if (sequencer.m_trackEvents.empty())
		{
			m_layers = LayerControl(sequencer.m_chips.size(), TickGrid{});
			return;
		}
		std::vector<SeqEvent> merged;
		for (const auto& list : sequencer.m_trackEvents)
		{
			merged.insert(merged.end(), list.begin(), list.end());
		}
		sortSeqEvents(merged);
		const auto events = std::make_shared<const std::vector<SeqEvent>>(std::move(merged));

		Playhead::Config headConfig;
		headConfig.outputRate = m_options.outputRate;
		headConfig.initialBpm = 120;
		headConfig.loopCount = loopCount;
		headConfig.adaptive = adaptive.resolve();
		if (!initialSegment.empty() && !headConfig.adaptive.empty())
		{
			headConfig.initialSegment = headConfig.adaptive.find(initialSegment);
			if (headConfig.initialSegment < 0)
			{
				throw std::invalid_argument("initial segment '" + initialSegment + "' is not defined");
			}
		}
		int slowest = 120;
		for (const SeqEvent& ev : *events)
		{
			if (ev.type == SeqEventType::Tempo)
			{
				slowest = std::min(slowest, std::max(1, ev.a));
			}
		}
		const double tickFrames = std::ceil(static_cast<double>(m_options.outputRate) * 60.0 / (static_cast<double>(slowest) * 48.0));
		headConfig.leadFrames = static_cast<std::uint64_t>(tickFrames) + 16;
		headConfig.prune = loopCount <= 0 || !headConfig.adaptive.empty();
		const bool segmented = !headConfig.adaptive.empty();
		m_playhead = std::make_shared<Playhead>(std::move(headConfig), events);
		const std::shared_ptr<Playhead> sourceHead = segmented ? m_playhead : nullptr;

		ChipStreamSource::Config config;
		config.outputRate = m_options.outputRate;
		config.initialBpm = 120;
		config.tailNativeFrames = 0;
		config.allowDirect = false;
		for (std::size_t c = 0; c < sequencer.m_chips.size(); ++c)
		{
			ChipDriver& driver = *sequencer.m_chips[c].driver;
			driver.reset();
			for (const auto& v : sequencer.m_voices)
			{
				if (static_cast<std::size_t>(v.chip) == c)
				{
					driver.setVoice(v.channel, v.voice);
				}
			}
			m_mix.addSource(ChipStreamSource(driver, static_cast<std::uint32_t>(c), events, loopCount, config, sourceHead),
				sequencer.m_chips[c].gain);
		}
		m_layers = LayerControl(sequencer.m_chips.size(), TickGrid(m_playhead));
	}

	[[nodiscard]] std::uint32_t sampleRate() const noexcept
	{
		return m_options.outputRate;
	}

	/// @brief frames フレームを float ステレオ（L, R, L, R...）で取り出す。値は render() の対応する部分と同じ
	/// @param out frames * 2 個の float を書き込める領域
	/// @return 書き込んだフレーム数。曲の終わりでは frames より少なく、終了後は 0
	[[nodiscard]] std::size_t read(float* out, std::size_t frames)
	{
		const std::uint64_t from = m_position;
		const std::size_t n = readCore(out, frames);
		afterRead(from);
		return n;
	}

	/// @brief read() と同じ音を取り出し、その範囲に始まる拍を markers に入れる (前の中身は消す)。frame は position() と同じ出力フレーム番号
	[[nodiscard]] std::size_t readWithBeats(float* out, std::size_t frames, std::vector<BeatMarker>& markers)
	{
		const std::uint64_t from = m_position;
		const std::size_t n = readCore(out, frames);
		markers.clear();
		if (m_playhead)
		{
			m_playhead->collectMarkers(from, m_position, markers);
		}
		afterRead(from);
		return n;
	}

	/// @brief 拍が始まる位置を通る read() のたびに、その拍を渡す関数
	void setBeatCallback(std::function<void(const BeatMarker&)> callback)
	{
		m_beatCallback = std::move(callback);
	}

	[[nodiscard]] bool segmented() const noexcept
	{
		return m_playhead && m_playhead->segmented();
	}

	[[nodiscard]] std::size_t segmentCount() const noexcept
	{
		return m_playhead ? m_playhead->adaptive().segments.size() : 0;
	}

	/// @brief 区間の名前に対応する番号。無ければ segmentCount()
	[[nodiscard]] std::size_t findSegment(const std::string& name) const
	{
		const int index = m_playhead ? m_playhead->adaptive().find(name) : -1;
		return index < 0 ? segmentCount() : static_cast<std::size_t>(index);
	}

	/// @brief position() の位置で鳴っている区間の番号。区間を使わない曲は segmentCount()
	[[nodiscard]] std::size_t currentSegment() const
	{
		const std::int32_t segment = m_playhead ? m_playhead->segmentAt(m_position) : -1;
		return segment < 0 ? segmentCount() : static_cast<std::size_t>(segment);
	}

	/// @brief 遷移の要求から実行までの最低の間隔 (出力フレーム)。この関数の戻り値より前の位置は、要求の時点でチップが先に進めてある
	[[nodiscard]] std::uint64_t transitionLeadFrames() const noexcept
	{
		return m_playhead ? m_playhead->leadFrames() : 0;
	}

	/// @brief 区間 segment への遷移を、position() + transitionLeadFrames() 以降で at に合う最初の tick に実行する。つなぎ方は Cut
	/// @details 詳しくは ModernSongStream::requestTransition を参照。
	/// @throws std::logic_error 区間を使わない曲のとき
	TransitionTicket requestTransition(std::size_t segment, TransitionAt at, TransitionEntry entry = TransitionEntry::SegmentStart)
	{
		if (!segmented())
		{
			throw std::logic_error("this song has no segment, so it cannot make a transition");
		}
		return m_playhead->request(static_cast<int>(segment), at, entry, m_position + m_playhead->leadFrames());
	}

	/// @brief 区間が終わったあとの行き先を、position() + transitionLeadFrames() 以降に終わる区間から next にする
	/// @throws std::invalid_argument next が segment の行き先にないとき
	void setNextSegment(std::size_t segment, int next)
	{
		if (!segmented())
		{
			throw std::logic_error("this song has no segment");
		}
		m_playhead->setNext(static_cast<int>(segment), next, m_position + m_playhead->leadFrames());
	}

	[[nodiscard]] std::size_t retainedPlayheadRecords() const noexcept
	{
		return m_playhead ? m_playhead->retainedRecords() : 0;
	}

	/// @brief frames フレームを 16 bit ステレオで取り出す。変換は StereoBuffer::toPcm16Stereo と同じ
	[[nodiscard]] std::size_t readPcm16(std::int16_t* out, std::size_t frames)
	{
		m_scratch.resize(frames * 2);
		const std::size_t n = read(m_scratch.data(), frames);
		for (std::size_t i = 0; i < n * 2; ++i)
		{
			out[i] = StereoBuffer::floatToPcm16(m_scratch[i]);
		}
		return n;
	}

	[[nodiscard]] bool finished()
	{
		return m_mix.exhausted();
	}

	[[nodiscard]] std::uint64_t position() const noexcept
	{
		return m_position;
	}

	/// @brief 層はチップごとに 1 つあり、番号は addChip() の戻り値と同じ
	[[nodiscard]] std::size_t layerCount() const noexcept
	{
		return m_layers.layerCount();
	}

	/// @brief startFrame から rampFrames かけて、層のゲインを target に変える。0 は無音、1 は元の音量
	/// @throws std::out_of_range 層の番号が範囲外のとき
	void scheduleLayerGain(std::size_t layer, std::uint64_t startFrame, float target, std::uint32_t rampFrames,
		FadeCurve curve = FadeCurve::EqualPower)
	{
		m_layers.schedule(layer, startFrame, target, rampFrames, curve);
	}

	/// @brief atOrAfterFrame 以降の最初の小節の頭から、層のゲインを変える
	/// @param ticksPerBar 1 小節の tick 数。既定値は 4/4 拍子の 192。拍の頭には TickGrid::TICKS_PER_BEAT を使う
	/// @return 変化を始めるフレーム番号。曲の終わりまでに境界がなければ atOrAfterFrame
	std::uint64_t scheduleLayerGainAtBar(std::size_t layer, std::uint64_t atOrAfterFrame, float target,
		std::uint32_t rampFrames, FadeCurve curve = FadeCurve::EqualPower, std::int64_t ticksPerBar = TickGrid::TICKS_PER_BAR_4_4)
	{
		return m_layers.scheduleAtBoundary(layer, atOrAfterFrame, target, rampFrames, curve, ticksPerBar);
	}

	[[nodiscard]] std::uint64_t nextBarFrame(std::uint64_t atOrAfterFrame, std::int64_t ticksPerBar = TickGrid::TICKS_PER_BAR_4_4) const
	{
		return m_layers.nextBoundary(atOrAfterFrame, ticksPerBar);
	}

	/// @brief ゲインを処理済みのフレーム数。これ以降を指す命令は、read() の分割単位によらず同じ結果になる
	[[nodiscard]] std::uint64_t processedFrames() const noexcept
	{
		return m_layers.processedFrames();
	}

private:
	std::size_t readCore(float* out, std::size_t frames)
	{
		const std::size_t n = m_mix.read(out, frames, &m_layers.tracks());
		for (std::size_t i = 0; i < n * 2; ++i)
		{
			out[i] = MultiChipSequencer::masterSample(out[i], m_options);
		}
		m_position += n;
		return n;
	}

	void afterRead(std::uint64_t from)
	{
		if (!m_playhead)
		{
			return;
		}
		if (m_beatCallback)
		{
			m_beatScratch.clear();
			m_playhead->collectMarkers(from, m_position, m_beatScratch);
			for (const BeatMarker& marker : m_beatScratch)
			{
				m_beatCallback(marker);
			}
		}
		m_playhead->pruneBefore(m_position);
	}

	MultiChipSequencer::Options m_options;
	ChipMixStream m_mix;
	LayerControl m_layers;
	std::shared_ptr<Playhead> m_playhead;
	std::function<void(const BeatMarker&)> m_beatCallback;
	std::vector<BeatMarker> m_beatScratch;
	std::uint64_t m_position = 0;
	std::vector<float> m_scratch;
};

} // namespace mitiru_mml
