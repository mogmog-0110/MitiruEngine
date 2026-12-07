#pragma once
/// @file ModernSongStream.hpp
/// @brief ModernSong の曲を小さな塊ずつ取り出すストリーミング
/// @details 曲全体を先に生成せず、read() で取り出す分だけチップを進める。区切り方を変えても、ModernSong::render() の mix と同じ float になり、readPcm16() は toPcm16() と同じ PCM になる。
/// グループごとのチップ、ダッキング、グループとマスターのゲイン、ステレオ幅、リミッター、ディザは、一括版と同じ式を同じ順序で 1 フレームずつ処理する。処理は StreamingDynamics.hpp にある。
/// トラックの send= (リバーブ、ディレイ、コーラス) も一括版と同じ SendBus を通す。送りのあるトラックは、そのトラックだけを描くチップをもう 1 組持つ。
/// グループのハイパス、サチュレーション、幅 (#group の hpf= drive= width=) は、ダッキングのあと、層のゲインの手前で通す。マスターの monolow、EQ、サチュレーション、コンプレッサー (#master、#eq、#compressor) は、マスターの幅のあと、リミッターの手前で通す。どれも一括版と同じクラスを 1 フレームずつ呼ぶ。
/// リミッターの先読みは既定で 3 ms で、その分だけ出力が入力より遅れる。
/// 逆再生リバーブ (#group の revsend=) は、音の頭の手前に膨らむ尾を作るので、音より revtime の 1.25 倍ほど先の入力まで要る。
/// 使うときは、チップを先へ進めて入力をためておき、ミックスの音の方を待たせて尾と揃える。read() が返すフレームは一括版の続きと同じで、
/// 取り出しの遅れ (latencyFrames()) が増えるだけ。層のゲインは、先へ進めた入力の位置で掛かる。
///
/// @par ゲームの状態による層の切り替え
/// 層はグループ 1 つに 1 つ。外した層も処理を続けるため、戻したときに小節がずれない。
/// 層のゲインは、グループのゲインとダッキングのあと、グループを足す前に掛かる。外した kick の #duck も低音を下げ続ける。
/// 層を外すと、そのグループのトラックの送りも止まる (エフェクトに残った残響は、そのまま鳴り終わる)。
/// ゲインの動きは出力のフレーム番号で決まり、実時間と乱数は使わない。
/// startFrame が processedFrames() より前なら、次のフレームから動き始める。この場合だけ、結果が read() の区切り方に依存する。
/// processedFrames() は position() より、リミッターの先読みと内部のまとまりの分だけ先に進む。ゲーム側では position() に十分な余裕を足したフレームか、小節の頭を指定する。

#include <mitiru_mml/ChipStreamSource.hpp>
#include <mitiru_mml/LayerGains.hpp>
#include <mitiru_mml/ModernSong.hpp>
#include <mitiru_mml/StreamingDynamics.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

/// @brief ModernSongStream の始め方
struct StreamStartOptions
{
	std::string initialSegment;      ///< 区間を使う曲で、最初に鳴らす区間の名前。空なら最初に書いた区間
	std::int64_t initialTick = -1;   ///< 0 以上なら、その区間の頭でなく、この tick から鳴らす (区間の中であること)
};

class ModernSongStream
{
public:
	using StartOptions = StreamStartOptions;

	/// @brief 曲の設定をコピーし、グループごとのチップを作る
	/// @details Options::loopCount が 0 以下なら、曲は終わらずに繰り返す (finished() は偽のまま)。
	/// 曲に #segment があれば、最初の区間から区間の規則 (ModernSong::adaptive()) に従って鳴らす。
	/// @throws std::invalid_argument ModernSong::render() と同じ条件を満たさないとき。区間の指示に誤りがあるとき
	explicit ModernSongStream(const ModernSong& song, const StartOptions& start = {})
		: m_options(song.m_options)
		, m_master(dbToLinear(song.m_options.masterGainDb))
		, m_rng(0x2545F491u)
	{
		const bool forever = m_options.loopCount <= 0;
		const ModernSong::Prepared prep = song.prepare(forever);
		const std::size_t groupCount = song.m_groups.size();

		for (std::size_t g = 0; g < groupCount; ++g)
		{
			m_groupNames.push_back(song.m_groups[g].name);
			m_groupGain.push_back(dbToLinear(song.m_groups[g].gainDb));
			const ModernSong::GroupSpec& spec = song.m_groups[g];
			m_groupFx.emplace_back();
			if (spec.hasFx())
			{
				m_groupFx.back().emplace(spec.hpfHz, spec.driveDb, spec.width, spec.lofi, m_options.sampleRate, static_cast<std::uint32_t>(g));
			}
			if (spec.lofi.hasReverse())
			{
				m_reverse.emplace_back(g, spec.lofi, m_options.sampleRate);
				m_reverseLatency = std::max(m_reverseLatency, m_reverse.back().tail.latencyFrames());
			}
		}

		const int initialTempo = song.initialTempo();
		const int initialMicro = song.initialTempoMicro();
		std::vector<SeqEvent> all = song.gridEvents(prep);
		const MeterMap meter(prep.meters);

		Playhead::Config headConfig;
		headConfig.outputRate = m_options.sampleRate;
		headConfig.initialBpm = initialTempo;
		headConfig.initialBpmMicro = initialMicro;
		headConfig.loopCount = m_options.loopCount;
		headConfig.meter = meter;
		headConfig.adaptive = song.m_adaptive.resolve(meter);
		headConfig.initialSegment = initialSegmentIndex(headConfig.adaptive, start.initialSegment);
		headConfig.initialTick = start.initialTick;
		checkLayerNames(headConfig.adaptive);
		headConfig.leadFrames = leadFrames(all, initialTempo);
		headConfig.prune = forever || !headConfig.adaptive.empty();
		std::vector<std::size_t> duckSet(song.m_ducks.size(), 0);
		if (headConfig.prune)
		{
			for (std::size_t i = 0; i < song.m_ducks.size(); ++i)
			{
				if (!song.m_ducks[i].signal)
				{
					duckSet[i] = headConfig.triggers.size();
					headConfig.triggers.push_back(song.triggerTable(prep.trackEvents, song.m_ducks[i].by));
				}
			}
		}
		const bool segmented = !headConfig.adaptive.empty();
		m_playhead = std::make_shared<Playhead>(std::move(headConfig), std::make_shared<const std::vector<SeqEvent>>(std::move(all)));
		const std::shared_ptr<Playhead> sourceHead = segmented ? m_playhead : nullptr;
		if (segmented)
		{
			m_presetConsumer = m_playhead->addConsumer();
		}

		m_drivers.reserve(groupCount);
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			m_drivers.push_back(song.makeGroupDrivers(g, prep.plan));
			const auto events = std::make_shared<const std::vector<SeqEvent>>(prep.groupEvents[g]);
			ChipMixStream mix;
			for (std::size_t k = 0; k < m_drivers[g].size(); ++k)
			{
				if (!m_drivers[g][k])
				{
					continue;
				}
				ChipDriver& driver = *m_drivers[g][k];
				ChipStreamSource::Config config;
				config.outputRate = m_options.sampleRate;
				config.initialBpm = initialTempo;
				config.initialBpmMicro = initialMicro;
				config.tailNativeFrames = static_cast<std::uint64_t>(
					m_options.tailSeconds * static_cast<double>(driver.device().nativeRate()));
				config.allowDirect = true;
				mix.addSource(ChipStreamSource(driver, static_cast<std::uint32_t>(k), events, m_options.loopCount, config, sourceHead), 1.0f);
			}
			m_groups.push_back(std::move(mix));
		}

		const ModernSong::SendPlan sendPlan = song.planSends();
		if (sendPlan.any())
		{
			if (sendPlan.anyBuiltIn())
			{
				const std::optional<StereoDelaySettings> delay = song.resolvedStereoDelay();
				m_bus.emplace(m_options.sendReverb, m_options.sendDelay, m_options.sendChorus, m_options.sampleRate, sendPlan.used,
					m_options.stereoReverb ? &*m_options.stereoReverb : nullptr, delay ? &*delay : nullptr);
			}
			if (sendPlan.anyNamed())
			{
				m_namedBus.emplace(m_options.namedReverbs, sendPlan.namedUsed, m_options.sampleRate);
			}
			m_sendSources.reserve(sendPlan.tracks.size());
			for (const std::size_t t : sendPlan.tracks)
			{
				SendSource send;
				send.group = static_cast<std::size_t>(song.findGroup(song.m_tracks[t].group));
				send.amounts = song.m_tracks[t].sends;
				send.namedAmounts = song.namedAmountsOf(t);
				send.drivers = song.makeTrackDrivers(t, prep.plan);
				const auto events = std::make_shared<const std::vector<SeqEvent>>(song.isolatedEvents(t, prep));
				for (std::size_t k = 0; k < send.drivers.size(); ++k)
				{
					if (!send.drivers[k])
					{
						continue;
					}
					ChipDriver& driver = *send.drivers[k];
					ChipStreamSource::Config config;
					config.outputRate = m_options.sampleRate;
					config.initialBpm = initialTempo;
					config.initialBpmMicro = initialMicro;
					config.tailNativeFrames = static_cast<std::uint64_t>(
						m_options.tailSeconds * static_cast<double>(driver.device().nativeRate()));
					config.allowDirect = true;
					send.stream.addSource(ChipStreamSource(driver, static_cast<std::uint32_t>(k), events, m_options.loopCount, config, sourceHead), 1.0f);
				}
				m_sendSources.push_back(std::move(send));
			}
		}

		std::map<std::string, std::vector<std::uint64_t>> triggerCache;
		for (std::size_t i = 0; i < song.m_ducks.size(); ++i)
		{
			const auto& rule = song.m_ducks[i];
			DuckRuntime runtime;
			for (const auto& target : rule.targets)
			{
				runtime.targets.push_back(static_cast<std::size_t>(song.findGroup(target)));
			}
			if (rule.signal)
			{
				runtime.keyGroup = static_cast<std::size_t>(song.findGroup(rule.by));
				runtime.sidechain.emplace(m_options.sampleRate, rule.sidechain);
				m_needKeys = true;
			}
			else if (m_playhead && (forever || segmented))
			{
				runtime.curve.emplace(m_playhead, duckSet[i], m_options.sampleRate, rule.duck);
			}
			else
			{
				if (triggerCache.find(rule.by) == triggerCache.end())
				{
					triggerCache[rule.by] = song.triggerPositions(prep.trackEvents, prep.shared, rule.by);
				}
				runtime.curve.emplace(triggerCache[rule.by], m_options.sampleRate, rule.duck);
			}
			m_ducks.push_back(std::move(runtime));
		}

		if (m_options.masterFx.any())
		{
			m_masterFx.emplace(m_options.masterFx, m_options.sampleRate, initialTempo);
		}
		if (m_options.limiter)
		{
			m_limiter.emplace(m_options.limit, m_options.sampleRate);
		}

		m_layers = LayerControl(groupCount, (forever || segmented) ? TickGrid(m_playhead) : song.tickGrid(prep));

		m_raw.resize(groupCount);
		m_keys.resize(groupCount);
	}

	/// @brief 逆再生リバーブの先読みで、取り出しが遅れる最大のフレーム数。逆再生リバーブを使わない曲は 0
	/// @details 曲の音の時刻は変わらない。ゲーム側の層のゲインなどの命令が、音になって返るまでの遅れの目安。
	[[nodiscard]] std::size_t latencyFrames() const noexcept
	{
		return m_reverseLatency;
	}

	[[nodiscard]] std::uint32_t sampleRate() const noexcept
	{
		return m_options.sampleRate;
	}

	/// @brief frames フレームを float ステレオ (L, R, L, R...) で取り出す。値は render() の mix の続きと同じ
	/// @param out frames * 2 個の float が入る領域
	/// @return 書き込んだフレーム数。曲の終わりでは frames より少なくなり、終了後は 0
	[[nodiscard]] std::size_t read(float* out, std::size_t frames)
	{
		const std::uint64_t from = m_position;
		const std::size_t n = readCore(out, frames);
		afterRead(from);
		return n;
	}

	/// @brief read() と同じ音を取り出し、その範囲に始まる拍を markers に入れる (前の中身は消す)
	/// @details marker.frame は position() と同じ出力フレーム番号で、frame - (読む前の position()) がこの塊の中の位置になる。
	[[nodiscard]] std::size_t readWithBeats(float* out, std::size_t frames, std::vector<BeatMarker>& markers)
	{
		const std::uint64_t from = m_position;
		const std::size_t n = readCore(out, frames);
		markers.clear();
		m_playhead->collectMarkers(from, m_position, markers);
		afterRead(from);
		return n;
	}

private:
	std::size_t readCore(float* out, std::size_t frames)
	{
		fill(frames);
		const std::size_t n = std::min(frames, readyFrames());
		std::copy(m_ready.begin() + static_cast<std::ptrdiff_t>(m_readyHead),
			m_ready.begin() + static_cast<std::ptrdiff_t>(m_readyHead + n * 2), out);
		dropReady(n);
		m_position += n;
		return n;
	}

public:
	/// @brief 拍が始まる位置を通る read() のたびに、その拍を渡す関数。read() の中から呼ばれる
	void setBeatCallback(std::function<void(const BeatMarker&)> callback)
	{
		m_beatCallback = std::move(callback);
	}

	/// @brief frames フレームを 16 bit ステレオで取り出す。Options::dither が true ならディザを加え、toPcm16() と同じ方法で変換する
	/// @details ディザの乱数は取り出した順に進むため、read() と混ぜず、どちらか一方を使い続ける。
	[[nodiscard]] std::size_t readPcm16(std::int16_t* out, std::size_t frames)
	{
		m_scratch.resize(frames * 2);
		const std::size_t n = read(m_scratch.data(), frames);
		for (std::size_t i = 0; i < n * 2; ++i)
		{
			if (!m_options.dither)
			{
				out[i] = StereoBuffer::floatToPcm16(m_scratch[i]);
				continue;
			}
			const float noise = 0.5f * (m_rng.nextSigned() + m_rng.nextSigned());
			const float scaled = std::clamp(m_scratch[i], -1.0f, 1.0f) * 32767.0f + noise;
			out[i] = static_cast<std::int16_t>(std::clamp(std::lrint(scaled), -32768L, 32767L));
		}
		return n;
	}

	[[nodiscard]] bool finished()
	{
		fill(1);
		return readyFrames() == 0;
	}

	/// @brief ここまでに取り出したフレーム数
	[[nodiscard]] std::uint64_t position() const noexcept
	{
		return m_position;
	}

	/// @brief ここまでのリミッターの最大ゲインリダクション。単位は dB で 0 以下。リミッターが無ければ 0
	[[nodiscard]] float limiterReductionDb() const noexcept
	{
		return m_limiter ? m_limiter->reductionDb() : 0.0f;
	}

	/// @brief ここまでの #compressor の最大のゲインリダクション。単位は dB で 0 以下。コンプレッサーが無ければ 0
	[[nodiscard]] float compressorReductionDb() const noexcept
	{
		return m_masterFx ? -static_cast<float>(m_masterFx->compressorReductionDb()) : 0.0f;
	}

	/// @brief 層の数。グループの数と同じ
	[[nodiscard]] std::size_t layerCount() const noexcept
	{
		return m_layers.layerCount();
	}

	/// @brief グループ名に対応する層の番号。無ければ layerCount()
	[[nodiscard]] std::size_t findLayer(const std::string& groupName) const
	{
		const auto it = std::find(m_groupNames.begin(), m_groupNames.end(), groupName);
		return static_cast<std::size_t>(it - m_groupNames.begin());
	}

	/// @brief startFrame から rampFrames フレームかけて、層のゲインを target に変える。0 は無音、1 は元の音量
	/// @throws std::out_of_range 層の番号が範囲外のとき
	void scheduleLayerGain(std::size_t layer, std::uint64_t startFrame, float target, std::uint32_t rampFrames,
		FadeCurve curve = FadeCurve::EqualPower)
	{
		m_layers.schedule(layer, startFrame, target, rampFrames, curve);
	}

	/// @brief atOrAfterFrame 以降で最初の小節の頭から、層のゲインを動かす
	/// @param ticksPerBar 1 小節の tick 数。既定 (TickGrid::SONG_METER) は曲の拍子 (M7/8 や #meter の小節。指定が無ければ 4/4 の 192)。
	///        固定の長さを渡すと、曲の拍子と関係なく、その tick の倍数の位置になる。拍の頭を使う場合は TickGrid::TICKS_PER_BEAT
	/// @return 動き始めるフレーム番号。曲の最後までに境界が無ければ atOrAfterFrame
	std::uint64_t scheduleLayerGainAtBar(std::size_t layer, std::uint64_t atOrAfterFrame, float target,
		std::uint32_t rampFrames, FadeCurve curve = FadeCurve::EqualPower, std::int64_t ticksPerBar = TickGrid::SONG_METER)
	{
		return m_layers.scheduleAtBoundary(layer, atOrAfterFrame, target, rampFrames, curve, ticksPerBar);
	}

	[[nodiscard]] std::uint64_t nextBarFrame(std::uint64_t atOrAfterFrame, std::int64_t ticksPerBar = TickGrid::SONG_METER) const
	{
		return m_layers.nextBoundary(atOrAfterFrame, ticksPerBar);
	}

	/// @brief 曲の小節の表。小節の頭の tick と出力フレーム番号、長さを、ループの周ごとに返す
	/// @details 拍子が小節ごとに違う曲 (7/8、5/4、3/4 の混在) でも、小節の頭に層を合わせられる。描かずに、テンポの変化とループをたどって作る。
	[[nodiscard]] std::vector<BarInfo> barTable() const
	{
		return m_layers.grid().bars();
	}

	/// @brief 曲の中の tick が pass 周目で始まる出力フレーム番号。tick と秒 (frame / sampleRate()) の対応
	[[nodiscard]] std::uint64_t frameOfTick(std::int64_t tick, int pass = 0) const
	{
		return m_layers.grid().frameOfTick(tick, pass);
	}

	/// @brief 出力フレーム番号が入る tick (曲の中の位置)
	[[nodiscard]] std::int64_t tickAtFrame(std::uint64_t frame) const
	{
		return m_layers.grid().tickAtFrame(frame);
	}

	/// @brief 層のゲインを処理済みのフレーム数。これ以降を指定した命令は、処理の区切り方によらず同じ結果になる
	[[nodiscard]] std::uint64_t processedFrames() const noexcept
	{
		return m_layers.processedFrames();
	}

	/// @brief 区間を使う曲か
	[[nodiscard]] bool segmented() const noexcept
	{
		return m_playhead->segmented();
	}

	[[nodiscard]] std::size_t segmentCount() const noexcept
	{
		return m_playhead->adaptive().segments.size();
	}

	/// @brief 区間の名前に対応する番号。無ければ segmentCount()
	[[nodiscard]] std::size_t findSegment(const std::string& name) const
	{
		const int index = m_playhead->adaptive().find(name);
		return index < 0 ? segmentCount() : static_cast<std::size_t>(index);
	}

	/// @brief position() の位置で鳴っている区間の番号。区間を使わない曲は segmentCount()
	[[nodiscard]] std::size_t currentSegment() const
	{
		const std::int32_t segment = m_playhead->segmentAt(m_position);
		return segment < 0 ? segmentCount() : static_cast<std::size_t>(segment);
	}

	/// @brief 遷移を要求してから実行するまでの最低の間隔 (出力フレーム)。read() の区切り方に結果が依存しないための余裕
	[[nodiscard]] std::uint64_t transitionLeadFrames() const noexcept
	{
		return m_playhead->leadFrames();
	}

	/// @brief 区間 segment への遷移を、at の位置で実行するよう要求する。つなぎ方は Cut (遷移先の tick へ即座に移る)
	/// @details 実行するのは、position() + transitionLeadFrames() 以降で、at に合う最初の tick。
	/// 要求は出した順に実行し、先の要求が実行されるまで次は待つ。実行の時刻 (戻り値) は、同じ呼び出しの列なら read() の区切りによらず同じ。
	/// 鳴っている音は離し、遷移先より前の音量、定位、音色、パラメーターを当て直す。残響は止めず、そのまま鳴り終わる。
	/// 遷移先の区間に layers= があれば、遷移の時刻から fade= の拍で、層のゲインをその組み合わせへ切り替える。
	/// @throws std::logic_error 区間を使わない曲のとき
	/// @throws std::out_of_range segment が範囲外のとき
	TransitionTicket requestTransition(std::size_t segment, TransitionAt at, TransitionEntry entry = TransitionEntry::SegmentStart)
	{
		return m_playhead->request(static_cast<int>(segment), at, entry, m_position + m_playhead->leadFrames());
	}

	/// @brief requestTransition と同じ要求を出さずに、どこで実行されるかだけを返す
	[[nodiscard]] TransitionTicket predictTransition(std::size_t segment, TransitionAt at, TransitionEntry entry = TransitionEntry::SegmentStart)
	{
		return m_playhead->request(static_cast<int>(segment), at, entry, m_position + m_playhead->leadFrames(), false);
	}

	/// @brief frame を含む tick の区間の番号。区間を使わない曲は segmentCount()
	[[nodiscard]] std::size_t segmentAt(std::uint64_t frame) const
	{
		const std::int32_t segment = m_playhead->segmentAt(frame);
		return segment < 0 ? segmentCount() : static_cast<std::size_t>(segment);
	}

	/// @brief tick より前で最後に有効だったテンポ (整数部と端数)
	[[nodiscard]] Playhead::Tempo tempoBefore(std::int64_t tick) const
	{
		return m_playhead->tempoBefore(tick);
	}

	/// @brief #transition の規則 (今の区間から segment への規則、無ければどこからでもの規則) のとおりに要求する。規則が無ければ次の小節の頭、遷移先の頭から
	/// @details 規則の mode が crossfade でも、この関数は Cut で実行する。クロスフェードは AdaptiveSongPlayer が行う。
	TransitionTicket requestTransition(std::size_t segment)
	{
		if (!m_playhead->segmented())
		{
			throw std::logic_error("this song has no #segment, so it cannot make a transition");
		}
		const std::uint64_t effective = m_position + m_playhead->leadFrames();
		const ResolvedRule* rule = m_playhead->adaptive().findRule(m_playhead->segmentAt(effective), static_cast<int>(segment));
		return m_playhead->request(static_cast<int>(segment), rule ? rule->at : TransitionAt::NextBar,
			rule ? rule->entry : TransitionEntry::SegmentStart, effective);
	}

	/// @brief 区間 segment が終わったあとの行き先を next にする。segment の next= に書いた区間か、SELF、RETURN だけ選べる
	/// @details position() + transitionLeadFrames() 以降に終わる区間から効く。
	/// @param next 区間の番号、または ResolvedSegment::SELF (自分の頭へ)、ResolvedSegment::RETURN (割り込まれた位置へ)
	/// @throws std::invalid_argument next が segment の行き先にないとき
	void setNextSegment(std::size_t segment, int next)
	{
		m_playhead->setNext(static_cast<int>(segment), next, m_position + m_playhead->leadFrames());
	}

	/// @brief 区間と遷移の規則 (名前を解いたあと)
	[[nodiscard]] const ResolvedAdaptive& adaptive() const noexcept
	{
		return m_playhead->adaptive();
	}

	/// @brief 再生位置が持っている記録の数 (メモリが増えないことの検査用)
	[[nodiscard]] std::size_t retainedPlayheadRecords() const noexcept
	{
		return m_playhead->retainedRecords();
	}

private:
	static constexpr std::size_t BLOCK_FRAMES = 1024;

	/// @brief send= のあるトラック 1 本の、そのトラックだけを描くチップとストリーム
	struct SendSource
	{
		std::size_t group = 0;
		SendBus::Amounts amounts{};
		std::vector<float> namedAmounts;
		ModernSong::DriverSet drivers;
		ChipMixStream stream;
		std::vector<float> raw;
	};

	/// @brief 逆再生リバーブを使うグループ 1 つの尾と、その入力
	struct ReverseRuntime
	{
		ReverseRuntime(std::size_t groupIndex, const GroupLofi& lofi, std::uint32_t sampleRate)
			: group(groupIndex), amount(lofi.revSend), tail(lofi.revTime, lofi.revDamp, sampleRate)
		{
		}

		std::size_t group;
		float amount;
		ReverseTail tail;
		std::vector<float> tap;
	};

	struct DuckRuntime
	{
		std::vector<std::size_t> targets;
		std::size_t keyGroup = 0;
		std::optional<StreamingDuckCurve> curve;
		std::optional<StreamingSidechain> sidechain;
	};

	[[nodiscard]] static int initialSegmentIndex(const ResolvedAdaptive& adaptive, const std::string& name)
	{
		if (name.empty() || adaptive.empty())
		{
			return 0;
		}
		const int index = adaptive.find(name);
		if (index < 0)
		{
			throw std::invalid_argument("initial segment '" + name + "' is not defined by #segment");
		}
		return index;
	}

	void checkLayerNames(const ResolvedAdaptive& adaptive) const
	{
		for (const ResolvedSegment& seg : adaptive.segments)
		{
			for (const std::string& layer : seg.layers)
			{
				if (std::find(m_groupNames.begin(), m_groupNames.end(), layer) == m_groupNames.end())
				{
					throw std::invalid_argument("segment '" + seg.name + "' lists layer '" + layer + "' in layers=, but no group has that name");
				}
			}
		}
	}

	/// @brief 遷移の要求から実行までにあける出力フレーム数
	/// @details 要求の時点で、チップはすでに position() より先まで進んでいる。その先は変えられないので、先に進んだ最大の量
	/// (処理のまとまり 2 つ、リミッターの先読み、1 tick) より後ろに実行を置く。
	[[nodiscard]] std::uint64_t leadFrames(const std::vector<SeqEvent>& events, int initialTempo) const
	{
		int slowest = std::max(1, initialTempo);
		for (const SeqEvent& ev : events)
		{
			if (ev.type == SeqEventType::Tempo)
			{
				slowest = std::min(slowest, std::max(1, ev.a));
			}
		}
		const double rate = static_cast<double>(m_options.sampleRate);
		const auto tickFrames = static_cast<std::uint64_t>(std::ceil(rate * 60.0 / (static_cast<double>(slowest) * 48.0))) + 1;
		const auto lookahead = static_cast<std::uint64_t>(std::ceil(static_cast<double>(m_options.limit.lookaheadMs) * 0.001 * rate)) + 2;
		return 2 * BLOCK_FRAMES + lookahead + tickFrames + 16;
	}

	void afterRead(std::uint64_t from)
	{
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

	/// @brief 遷移の記録のうち、遷移先の区間が層の組み合わせ (layers=) を持つ物を、層のゲインの変化にする
	/// @details 遷移の時刻 (出力フレーム) で始まるので、チップを読む区切りには依存しない。
	void applyLayerPresets()
	{
		if (!m_playhead->segmented())
		{
			return;
		}
		const ResolvedAdaptive& adaptive = m_playhead->adaptive();
		while (m_presetNext < m_playhead->jumpCount())
		{
			const Playhead::Jump& jump = m_playhead->jump(m_presetNext);
			++m_presetNext;
			const ResolvedSegment& seg = adaptive.segments[static_cast<std::size_t>(jump.segment)];
			if (jump.plain || !seg.hasLayers)
			{
				continue;
			}
			const double bpm = jump.tempoBpm > 0 ? static_cast<double>(jump.tempoBpm) + static_cast<double>(jump.tempoMicro) * 1.0e-6 : 120.0;
			const double frames = static_cast<double>(seg.fadeBeats) * static_cast<double>(m_options.sampleRate) * 60.0 / bpm;
			const std::uint32_t ramp = jump.step == 0 ? 0u : static_cast<std::uint32_t>(std::llround(frames));
			for (std::size_t g = 0; g < m_groupNames.size(); ++g)
			{
				const bool on = std::find(seg.layers.begin(), seg.layers.end(), m_groupNames[g]) != seg.layers.end();
				m_layers.schedule(g, jump.frame, on ? 1.0f : 0.0f, ramp, FadeCurve::EqualPower);
			}
		}
		m_playhead->setConsumed(m_presetConsumer, m_presetNext);
	}

	[[nodiscard]] std::size_t readyFrames() const noexcept
	{
		return (m_ready.size() - m_readyHead) / 2;
	}

	void dropReady(std::size_t frames)
	{
		m_readyHead += frames * 2;
		if (m_readyHead >= 65536 && m_readyHead * 2 >= m_ready.size())
		{
			m_ready.erase(m_ready.begin(), m_ready.begin() + static_cast<std::ptrdiff_t>(m_readyHead));
			m_readyHead = 0;
		}
	}

	void fill(std::size_t frames)
	{
		while (readyFrames() < frames && !m_inputEnded)
		{
			processBlock();
		}
	}

	void pullLimiter()
	{
		const std::size_t n = m_limiter->available();
		m_ready.insert(m_ready.end(), m_limiter->peek(), m_limiter->peek() + n * 2);
		m_limiter->consume(n);
	}

	void processBlock()
	{
		const std::size_t groupCount = m_groups.size();
		std::size_t frames = 0;
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			m_raw[g].assign(BLOCK_FRAMES * 2, 0.0f);
			frames = std::max(frames, m_groups[g].read(m_raw[g].data(), BLOCK_FRAMES));
		}
		if (frames == 0)
		{
			m_inputEnded = true;
			for (ReverseRuntime& reverse : m_reverse)
			{
				reverse.tail.finish();
			}
			emitAligned();
			if (m_limiter)
			{
				m_limiter->finish();
				pullLimiter();
			}
			return;
		}

		for (SendSource& send : m_sendSources)
		{
			send.raw.assign(BLOCK_FRAMES * 2, 0.0f);
			(void)send.stream.read(send.raw.data(), BLOCK_FRAMES);
		}
		applyLayerPresets();

		// グループのゲインを掛けたあと、ダッキングを掛ける前の音をダッキングの検出に使う
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			for (std::size_t i = 0; i < frames * 2; ++i)
			{
				m_raw[g][i] *= m_groupGain[g];
			}
		}
		for (SendSource& send : m_sendSources)
		{
			for (std::size_t i = 0; i < frames * 2; ++i)
			{
				send.raw[i] *= m_groupGain[send.group];
			}
		}
		if (m_needKeys)
		{
			m_keys = m_raw;
		}

		m_gains.resize(frames);
		for (auto& rule : m_ducks)
		{
			for (std::size_t i = 0; i < frames; ++i)
			{
				m_gains[i] = rule.sidechain
					? rule.sidechain->next(m_keys[rule.keyGroup][i * 2], m_keys[rule.keyGroup][i * 2 + 1])
					: rule.curve->next();
			}
			for (const std::size_t target : rule.targets)
			{
				for (std::size_t i = 0; i < frames; ++i)
				{
					m_raw[target][i * 2] *= m_gains[i];
					m_raw[target][i * 2 + 1] *= m_gains[i];
				}
				for (SendSource& send : m_sendSources)
				{
					if (send.group != target)
					{
						continue;
					}
					for (std::size_t i = 0; i < frames; ++i)
					{
						send.raw[i * 2] *= m_gains[i];
						send.raw[i * 2 + 1] *= m_gains[i];
					}
				}
			}
		}

		for (ReverseRuntime& reverse : m_reverse)
		{
			reverse.tap.resize(frames);
			for (std::size_t i = 0; i < frames; ++i)
			{
				reverse.tap[i] = (0.5f * (m_raw[reverse.group][i * 2] + m_raw[reverse.group][i * 2 + 1])) * reverse.amount;
			}
		}
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			if (m_groupFx[g])
			{
				processFrames(*m_groupFx[g], m_raw[g].data(), frames);
			}
			LayerGainTrack& track = m_layers.tracks()[g];
			m_layerGain.resize(frames);
			for (std::size_t i = 0; i < frames; ++i)
			{
				m_layerGain[i] = track.next();
			}
			applyLayerGain(m_raw[g], frames);
			for (ReverseRuntime& reverse : m_reverse)
			{
				if (reverse.group == g)
				{
					for (std::size_t i = 0; i < frames; ++i)
					{
						reverse.tap[i] *= m_layerGain[i];
					}
				}
			}
			for (SendSource& send : m_sendSources)
			{
				if (send.group == g)
				{
					applyLayerGain(send.raw, frames);
				}
			}
		}

		m_mix.sampleRate = m_options.sampleRate;
		m_mix.samples.assign(frames * 2, 0.0f);
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			for (std::size_t i = 0; i < frames * 2; ++i)
			{
				m_mix.samples[i] += m_raw[g][i];
			}
		}
		if (m_bus)
		{
			m_bus->begin(frames);
			for (const SendSource& send : m_sendSources)
			{
				m_bus->addTap(send.raw.data(), frames, send.amounts);
			}
			m_bus->process(m_mix.samples.data(), frames);
		}
		if (m_namedBus)
		{
			m_namedBus->begin(frames);
			for (const SendSource& send : m_sendSources)
			{
				m_namedBus->addTap(send.raw.data(), frames, send.namedAmounts);
			}
			m_namedBus->process(m_mix.samples.data(), frames);
		}
		if (!m_reverse.empty())
		{
			m_dry.insert(m_dry.end(), m_mix.samples.begin(), m_mix.samples.end());
			for (ReverseRuntime& reverse : m_reverse)
			{
				reverse.tail.push(reverse.tap.data(), frames);
			}
			emitAligned();
			return;
		}
		emitMix(frames);
	}

	/// @brief 逆再生リバーブの尾が出せたところまで、ためておいたミックスに尾を足して、マスターへ送る
	void emitAligned()
	{
		std::size_t n = (m_dry.size() - m_dryHead) / 2;
		for (const ReverseRuntime& reverse : m_reverse)
		{
			n = std::min(n, reverse.tail.available());
		}
		if (n == 0)
		{
			return;
		}
		m_mix.sampleRate = m_options.sampleRate;
		m_mix.samples.assign(m_dry.begin() + static_cast<std::ptrdiff_t>(m_dryHead), m_dry.begin() + static_cast<std::ptrdiff_t>(m_dryHead + n * 2));
		m_dryHead += n * 2;
		if (m_dryHead >= 65536 && m_dryHead * 2 >= m_dry.size())
		{
			m_dry.erase(m_dry.begin(), m_dry.begin() + static_cast<std::ptrdiff_t>(m_dryHead));
			m_dryHead = 0;
		}
		for (ReverseRuntime& reverse : m_reverse)
		{
			const float* left = reverse.tail.peekLeft();
			const float* right = reverse.tail.peekRight();
			for (std::size_t i = 0; i < n; ++i)
			{
				m_mix.samples[i * 2] += left[i];
				m_mix.samples[i * 2 + 1] += right[i];
			}
			reverse.tail.consume(n);
		}
		emitMix(n);
	}

	/// @brief m_mix の先頭 frames フレームに、マスターのゲイン、幅、マスターの処理、リミッターを掛けて、取り出せる音に積む
	void emitMix(std::size_t frames)
	{
		for (float& s : m_mix.samples)
		{
			s *= m_master;
		}
		if (std::fabs(m_options.stereoWidth - 1.0f) > 1.0e-6f)
		{
			applyStereoWidth(m_mix, m_options.stereoWidth);
		}
		if (m_masterFx)
		{
			processFrames(*m_masterFx, m_mix.samples.data(), frames);
		}

		if (m_limiter)
		{
			m_limiter->push(m_mix.samples.data(), frames);
			pullLimiter();
		}
		else
		{
			m_ready.insert(m_ready.end(), m_mix.samples.begin(), m_mix.samples.end());
		}
	}

	/// @brief m_layerGain をバッファの先頭 frames フレームに掛ける (1 の所は触らない)
	void applyLayerGain(std::vector<float>& buffer, std::size_t frames) const
	{
		for (std::size_t i = 0; i < frames; ++i)
		{
			if (m_layerGain[i] != 1.0f)
			{
				buffer[i * 2] *= m_layerGain[i];
				buffer[i * 2 + 1] *= m_layerGain[i];
			}
		}
	}

	ModernSong::Options m_options;
	float m_master;
	ModernRng m_rng;
	std::vector<std::string> m_groupNames;
	std::vector<float> m_groupGain;
	std::vector<ModernSong::DriverSet> m_drivers;
	std::vector<ChipMixStream> m_groups;
	std::vector<std::optional<GroupFx>> m_groupFx;
	std::vector<ReverseRuntime> m_reverse;
	std::vector<float> m_dry;
	std::size_t m_dryHead = 0;
	std::size_t m_reverseLatency = 0;
	std::optional<MasterFx> m_masterFx;
	std::vector<DuckRuntime> m_ducks;
	std::optional<SendBus> m_bus;
	std::optional<NamedReverbBus> m_namedBus;
	std::vector<SendSource> m_sendSources;
	std::vector<float> m_layerGain;
	bool m_needKeys = false;
	std::optional<StreamingLimiter> m_limiter;
	LayerControl m_layers;
	std::shared_ptr<Playhead> m_playhead;
	std::size_t m_presetConsumer = 0;
	std::uint64_t m_presetNext = 0;
	std::function<void(const BeatMarker&)> m_beatCallback;
	std::vector<BeatMarker> m_beatScratch;

	std::vector<std::vector<float>> m_raw;
	std::vector<std::vector<float>> m_keys;
	std::vector<float> m_gains;
	StereoBuffer m_mix;
	std::vector<float> m_ready;
	std::size_t m_readyHead = 0;
	std::vector<float> m_scratch;
	bool m_inputEnded = false;
	std::uint64_t m_position = 0;
};

} // namespace mitiru_mml
