#pragma once
/// @file ModernSong.hpp
/// @brief 現代的な曲を、トラックのグループ (バス) ごとに描いて、ステムとミックスを返す
/// @details トラックはグループに属する。グループは自分のチップ (シンセ、ドラムシンセ、SF2 サンプラー) を持ち、
///          別のグループとは何も共有しないので、グループごとに描いた結果 (ステム) の和が、そのままミックスになる。
///          ステムは、グループのゲインとダッキングを掛けたあと、マスターのゲイン、幅、リミッターの手前の音。
///          流れ: MML -> イベント (スウィングを掛ける) -> グループごとにチップを鳴らす -> ダッキング -> 足す -> 幅 -> リミッター。
///          乱数は音ごとにシードが決まっているので、同じ MML から毎回同じ PCM になる。
///
/// @code
/// mitiru_mml::ModernSong song;
/// song.addTrack({"kick", "drums", ModernSong::ChipKind::Drums, -1, 0, false, true, "T128 O4 [C4]16"});
/// song.addTrack({"bass", "bass", ModernSong::ChipKind::Synth, 0, -1, false, true, "T128 O2 [CC8>C8<]8"});
/// song.addDuck({{"bass"}, "kick", {-10.0f, 4.0f, 0.0f, 160.0f}});
/// auto result = song.render();
/// @endcode

#include <mitiru_mml/AdaptiveSegments.hpp>
#include <mitiru_mml/BoxDecimator.hpp>
#include <mitiru_mml/ChipCatalog.hpp>
#include <mitiru_mml/ChipDriver.hpp>
#include <mitiru_mml/Dynamics.hpp>
#include <mitiru_mml/DoubleTrack.hpp>
#include <mitiru_mml/DrumSynthDriver.hpp>
#include <mitiru_mml/EventTransforms.hpp>
#include <mitiru_mml/GroupLofi.hpp>
#include <mitiru_mml/Humanize.hpp>
#include <mitiru_mml/LayerGains.hpp>
#include <mitiru_mml/MmlEventBuilder.hpp>
#include <mitiru_mml/MixFx.hpp>
#include <mitiru_mml/MmlParser.hpp>
#include <mitiru_mml/NamedReverbBus.hpp>
#include <mitiru_mml/SendNames.hpp>
#include <mitiru_mml/OpnaDriver.hpp>
#include <mitiru_mml/ReverseTail.hpp>
#include <mitiru_mml/Playhead.hpp>
#include <mitiru_mml/SamplerDriver.hpp>
#include <mitiru_mml/SendBus.hpp>
#include <mitiru_mml/Sf2File.hpp>
#include <mitiru_mml/SfzFile.hpp>
#include <mitiru_mml/StereoBuffer.hpp>
#include <mitiru_mml/SynthDriver.hpp>
#include <mitiru_mml/TimeMarks.hpp>
#include <mitiru_mml/Timeline.hpp>
#include <mitiru_mml/TrackRate.hpp>
#include <mitiru_mml/Tuning.hpp>
#include <mitiru_mml/Variant.hpp>
#include <mitiru_mml/WavWriter.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mitiru_mml
{

class ModernSongStream;

/// @brief 現代的な曲 (グループ、トラック、ダッキング、リミッター)
class ModernSong
{
	friend class ModernSongStream;

public:
	/// @brief トラックを鳴らすチップ
	enum class ChipKind : int
	{
		Synth = 0,    ///< 減算シンセ。voice = 組み込みの音色の番号 (-1 なら patch)
		Drums = 1,    ///< ドラムシンセ。drum = 0〜7 で種類、-1 で GM の割り当て (1 本の MML で曲全体のドラム)
		Sampler = 2,  ///< SF2。voice = GM のプログラム番号。drum >= 0 のとき、パーカッション (チャンネル 9)
		Opna = 3,     ///< OPNA (YM2608)。voice = FM の音色の番号。ssg が true なら SSG、rhythm が true ならドラム
		Opm = 4,      ///< YM2151。voice = OPM の音色の番号
		Opl = 5,      ///< YM3526
		Opl2 = 6,     ///< YM3812
		Opl3 = 7,     ///< YMF262
		Sn76489 = 8,  ///< SN76489。ノイズは channel = Sn76489Driver::NOISE_CHANNEL
		Ay8910 = 9,   ///< AY-3-8910 / YM2149
		Nes = 10,     ///< NES の APU
		GameBoy = 11, ///< Game Boy の APU
		Scc = 12,     ///< Konami SCC
		Sid = 13,     ///< MOS 6581 (SID)
		Sid8580 = 14, ///< MOS 8580 (SID)
	};

	static constexpr std::size_t CHIP_KIND_COUNT = 15;

	/// @brief 名前付きリバーブへの送り 1 つ
	struct NamedSend
	{
		std::string name;
		float amount = 0.0f;
	};

	/// @brief トラック 1 本
	struct TrackSpec
	{
		std::string name;
		std::string group = "main";
		ChipKind chip = ChipKind::Synth;
		int voice = -1;
		int drum = -1;
		bool rhythm = false;     ///< MML を既存のリズム文法 (B S H F Y I) として読む
		bool ssg = false;        ///< Opna のとき、FM でなく SSG のチャンネルに置く
		bool swing = true;       ///< 曲のスウィングを掛ける
		bool samplerMods = false; ///< Sampler のとき、SF2 のモジュレーターと LFO を効かせる (MML の先頭に Xmods=on を足すのと同じ)
		std::string sfz;         ///< Sampler のとき、setSfz で渡した SFZ の名前。空なら SF2 (voice の GM のプログラム)。書いたときは voice を使わない
		std::string mml;
		std::optional<SynthPatch> patch;
		int channel = -1;        ///< Driver のチャンネル番号を決める。-1 は自動 (グループの中で先着順)
		int pan = -1;            ///< 0 左、1 中央、2 右。-1 は MML に任せる (MML の先頭に P を足すのと同じ)
		int volume = -1;         ///< 0〜15。-1 は MML に任せる (MML の先頭に V を足すのと同じ)
		/// @brief エフェクトへの送り量。SendBus::REVERB、DELAY、CHORUS の順に 0〜1 で指定し、0 は送らない
		/// @details グループのゲインとダッキングを掛けたあとに送り、トラックの dry とは別に加える。dry は変えない。
		/// 送りのあるトラックは、そのトラックだけをもう 1 度描く。
		SendBus::Amounts sends{};
		/// @brief 名前付きリバーブ (Options::namedReverbs) への送り量 (0〜1)。sends と同じく、トラックだけを描き直して足す
		std::vector<NamedSend> namedSends;
		/// @brief 発音のタイミングとベロシティの揺れ。synth、sampler、drums のトラックだけに効く
		/// @details 曲全体の Options::humanize* の上に重なる。何も書かなければ、揺れは入らない。
		HumanizeSpec humanize;
		/// @brief ダブリング。addTrack が、元のトラックの直後に複製のトラックを足す (1 チャンネルを使う)
		/// @details 複製は、遅れ (サンプル精度)、デチューン、音量、定位が違う同じ演奏。synth と、旋律の sampler のトラックだけに付けられる。
		DoubleSpec doubling;
		/// @brief 複製のトラックに ModernSong が付ける、元のトラックの番号。-1 は元のトラック。自分では書かない
		int doubleOf = -1;
		/// @brief #variant の部品ごとの MML (part の番号の添字)。空でなければ mml の代わりに、選ばれた部品の順につなぐ。
		/// @details 各部品の MML は、O4 L4 V12 の初期値から読み始める (前の部品の状態は引き継がない)。そのトラックに無い部品は空
		std::vector<std::string> partMml;
		bool tuned = true;       ///< setTuning の音律を使う (ドラムとパーカッションには掛からない)
		double dcBlockHz = 0.0;  ///< 0 より大きいと、矩形波チップ (Nes) の出力から直流を除く高域通過をこの遮断周波数 (Hz) で掛ける
	};

	/// @brief グループ (バス) の設定
	struct GroupSpec
	{
		std::string name;
		float gainDb = 0.0f;
		/// @brief ダッキングのあと、ステムになる前に通す処理。hpfHz が 0 以下、driveDb と width が空なら通さない (送りには掛けない)
		float hpfHz = 0.0f;
		std::optional<float> driveDb;   ///< サチュレーションの drive (dB)
		std::optional<float> width;     ///< ステレオ幅。0 でモノラル、1 より大きいと広がる
		/// @brief サチュレーションの型、テープの揺れ、ビットクラッシャー、逆再生リバーブ。何も書かなければ通らない
		GroupLofi lofi;

		[[nodiscard]] bool hasFx() const noexcept
		{
			return hpfHz > 0.0f || driveDb.has_value() || width.has_value() || lofi.hasInlineFx() || lofi.wantsSaturation();
		}
	};

	/// @brief ダッキングの規則
	struct DuckRule
	{
		std::vector<std::string> targets;  ///< 下げるグループ
		std::string by;                    ///< 合図のトラック名かグループ名。signal のときはグループ名
		DuckSettings duck;
		bool signal = false;               ///< true なら by のグループの音を検出に使う (サイドチェーン)
		SidechainSettings sidechain;
	};

	/// @brief 曲全体の設定
	struct Options
	{
		std::uint32_t sampleRate = 44100;
		double tailSeconds = 1.5;          ///< 最後のイベントのあとも、リリースと残響のために描く時間 (loopCount が 2 以上なら、最後の周の末尾の休符のあと)
		int loopCount = 1;
		float masterGainDb = 0.0f;
		float stereoWidth = 1.0f;
		bool limiter = true;
		LimiterSettings limit;
		bool dither = true;                ///< 16bit にするときにディザを掛ける
		bool parallelGroups = false;       ///< グループごとに別スレッドで描く (結果は変わらない)
		float swingRatio = 0.5f;           ///< 0.5 でスウィングなし
		int swingGrid = 8;
		int tempo = 0;                     ///< 0 より大きいと、曲の最初のテンポ (0 なら 120)。MML の T はこの上に重なる
		int tempoMicro = 0;                ///< tempo に足す端数 (百万分の 1 BPM 単位。0〜999999)。#tempo 120.5 なら tempo = 120、tempoMicro = 500000
		bool doubleDots = false;           ///< true なら、付点を 2 つまで数える (C4.. は 7/4 倍)。false なら 2 つ目の付点は数えない (#dots 2)
		/// @brief 拍子の指定 (#meter)。tick から先の 1 小節の長さ。MML の M7/8 と同じマーカーで、同じ tick なら MML の M が優先する
		std::vector<MeterMark> meters;
		/// @brief 送り先のエフェクト。送り量は 100% とし、wet の大きさを戻りの量に使う
		Reverb sendReverb;
		Delay sendDelay;
		Chorus sendChorus = Chorus().setMix(0.7f);
		/// @brief 書いたときだけ、reverb と delay の戻りを sendReverb、sendDelay の代わりにこのステレオの設定にする
		std::optional<StereoReverbSettings> stereoReverb;
		std::optional<StereoDelaySettings> stereoDelay;
		/// @brief 名前を付けた #reverb。トラックの namedSends が名前で選ぶ。書かなければ空で、出力は変わらない
		std::vector<NamedReverbSettings> namedReverbs;
		/// @brief マスターの幅のあと、リミッターの前に通す処理 (低域のモノラル化、EQ、サチュレーション、コンプレッサー)
		MasterFxSettings masterFx;
		/// @brief 発音のタイミングとベロシティの揺れ (#humanize)。0 なら揺らさない。synth、sampler、drums のトラックだけに効く
		HumanizeSettings humanize;
	};

	/// @brief グループ 1 つぶんの音
	struct Stem
	{
		std::string name;
		StereoBuffer audio;
	};

	/// @brief 描いた結果
	struct Result
	{
		StereoBuffer mix;              ///< マスターのあとの音 (リミッターを通ったもの)
		std::vector<Stem> stems;       ///< グループごとの音 (ゲインとダッキングのあと、マスターの手前)
		float limiterReductionDb = 0.0f;
		float compressorReductionDb = 0.0f;  ///< #compressor の最大のゲインリダクション (dB。0 以下)
		bool ditherDefault = true;

		/// @brief 16bit ステレオ PCM に直す
		[[nodiscard]] PcmBuffer toPcm16(bool dither) const
		{
			return toPcm16StereoDithered(mix, dither);
		}
	};

	ModernSong() = default;
	explicit ModernSong(const Options& options) : m_options(options) {}

	[[nodiscard]] Options& options() noexcept
	{
		return m_options;
	}

	[[nodiscard]] const Options& options() const noexcept
	{
		return m_options;
	}

	/// @brief SF2 を渡す (Sampler のトラックだけが使う)
	void setSoundFont(std::shared_ptr<const Sf2File> soundFont)
	{
		m_soundFont = std::move(soundFont);
	}

	/// @brief 名前をつけた SFZ を渡す (TrackSpec::sfz が選ぶ)。同じ名前があれば置き換える
	void setSfz(const std::string& name, std::shared_ptr<const SfzFile> sfz)
	{
		const std::lock_guard<std::mutex> lock(*m_sfzMutex);
		m_sfz[name] = std::move(sfz);
		m_sfzBuilt.clear();
	}

	[[nodiscard]] bool hasSfz(const std::string& name) const
	{
		return m_sfz.count(name) != 0;
	}

	/// @brief 微分音の音律を渡す。TrackSpec::tuned のトラックの鍵が、音律の度数になる (空なら 12 平均律)
	void setTuning(std::shared_ptr<const Tuning> tuning)
	{
		m_tuning = std::move(tuning);
	}

	/// @brief #fmvoice で定義した FM 音色の表を渡す (OPNA、OPM、OPL のトラックが @名前 で呼ぶ)
	void setFmVoices(std::shared_ptr<const FmVoiceLibrary> library)
	{
		m_fmVoices = std::move(library);
	}

	/// @brief #variant の定義を渡す (TrackSpec::partMml の部品の名前と数に合わせる)
	void setVariant(const VariantSpec& spec)
	{
		m_variant = spec;
	}

	/// @brief 部品を選ぶ種を、曲に書いた種の代わりにする (ゲームが再生のたびに渡す)
	void setVariantSeed(std::uint32_t seed)
	{
		m_variantSeed = seed;
	}

	[[nodiscard]] const VariantSpec& variant() const noexcept
	{
		return m_variant;
	}

	/// @brief 部品の並びを、種から選ぶ代わりに指定する (VariantStream が、終わりのない再生の 1 区間ずつに使う)。空の並びで解除する
	void setVariantOrder(std::vector<int> order)
	{
		m_variantOrder = std::move(order);
	}

	/// @brief 選ばれた部品の並び (部品の番号)。#variant が無ければ空
	[[nodiscard]] std::vector<int> variantOrder() const
	{
		if (!m_variant.defined)
		{
			return {};
		}
		if (!m_variantOrder.empty())
		{
			for (const int part : m_variantOrder)
			{
				if (part < 0 || static_cast<std::size_t>(part) >= m_variant.parts.size())
				{
					throw std::invalid_argument("ModernSong: variant order has part " + std::to_string(part) + ", but #variant defines "
						+ std::to_string(m_variant.parts.size()));
				}
			}
			return m_variantOrder;
		}
		return chooseVariantOrder(m_variant, m_variantSeed.value_or(m_variant.seed));
	}

	/// @brief #variant の曲で、選ばれた部品を全部流す長さ (出力レートのフレーム数。残響の尾は含まない)
	/// @details 次の部品を始める位置。VariantStream が、区間の継ぎ目を決めるのに使う。
	[[nodiscard]] std::uint64_t variantBodyFrames() const
	{
		const Prepared prep = prepare();
		std::int64_t ticks = 0;
		for (const int part : m_variantCache.order)
		{
			ticks += m_variantCache.partTicks[static_cast<std::size_t>(part)];
		}
		std::vector<SeqEvent> tempos;
		for (const SeqEvent& ev : prep.shared)
		{
			if (ev.type == SeqEventType::Tempo)
			{
				tempos.push_back(ev);
			}
		}
		sortSeqEvents(tempos);
		TickClock clock(m_options.sampleRate, TickClock::Rounding::CarryRemainder, initialTempo());
		std::uint64_t frames = 0;
		std::size_t next = 0;
		for (std::int64_t tick = 0; tick < ticks; ++tick)
		{
			while (next < tempos.size() && tempos[next].tick <= tick)
			{
				clock.setTempo(tempos[next].a);
				++next;
			}
			frames += clock.advance();
		}
		return frames;
	}

	/// @brief グループを作る (ゲインを決めたいときに使う。トラックに書いた名前のグループは自動で作られる。同名があれば、設定ごと置き換える)
	void addGroup(const GroupSpec& group)
	{
		const int index = findGroup(group.name);
		if (index >= 0)
		{
			m_groups[static_cast<std::size_t>(index)] = group;
			return;
		}
		m_groups.push_back(group);
	}

	void addTrack(const TrackSpec& track)
	{
		if (findGroup(track.group) < 0)
		{
			m_groups.push_back({track.group, 0.0f});
		}
		m_tracks.push_back(track);
		if (track.doubling.enabled && track.doubleOf < 0)
		{
			TrackSpec copy = track;
			copy.name = track.name + ".double";
			copy.doubleOf = static_cast<int>(m_tracks.size()) - 1;
			copy.channel = -1;
			m_tracks.push_back(std::move(copy));
		}
	}

	void addDuck(const DuckRule& rule)
	{
		m_ducks.push_back(rule);
	}

	[[nodiscard]] int trackCount() const noexcept
	{
		return static_cast<int>(m_tracks.size());
	}

	[[nodiscard]] const std::vector<GroupSpec>& groups() const noexcept
	{
		return m_groups;
	}

	[[nodiscard]] const std::vector<TrackSpec>& tracks() const noexcept
	{
		return m_tracks;
	}

	/// @brief 適応型音楽の区間と遷移の規則 (#segment、#transition)。ModernSongStream が読む。render() は無視する
	[[nodiscard]] AdaptiveSpec& adaptive() noexcept
	{
		return m_adaptive;
	}

	[[nodiscard]] const AdaptiveSpec& adaptive() const noexcept
	{
		return m_adaptive;
	}

	/// @brief 全トラックを描く
	/// @throws std::invalid_argument チャンネルが足りない、ダッキングの対象が見つからないなど
	[[nodiscard]] Result render() const
	{
		const Prepared prep = prepare();
		const auto& plan = prep.plan;
		const auto& trackEvents = prep.trackEvents;
		const auto& shared = prep.shared;
		const auto& groupEvents = prep.groupEvents;
		const std::size_t groupCount = m_groups.size();

		// 2. グループごとに鳴らす
		std::vector<StereoBuffer> raw(groupCount);
		if (m_options.parallelGroups && groupCount > 1)
		{
			std::vector<std::future<StereoBuffer>> futures;
			for (std::size_t g = 0; g < groupCount; ++g)
			{
				futures.push_back(std::async(std::launch::async,
					[this, g, &groupEvents, &plan]() { return renderGroup(g, groupEvents[g], plan); }));
			}
			for (std::size_t g = 0; g < groupCount; ++g)
			{
				raw[g] = futures[g].get();
			}
		}
		else
		{
			for (std::size_t g = 0; g < groupCount; ++g)
			{
				raw[g] = renderGroup(g, groupEvents[g], plan);
			}
		}

		std::size_t frames = 0;
		for (const auto& b : raw)
		{
			frames = std::max(frames, b.frames());
		}
		for (auto& b : raw)
		{
			b.sampleRate = m_options.sampleRate;
			b.growTo(frames);
		}

		// 3. グループのゲイン。ダッキングの検出は、ゲインを掛けたあと、ダッキングの前の音を使う
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			const float gain = dbToLinear(m_groups[g].gainDb);
			for (float& s : raw[g].samples)
			{
				s *= gain;
			}
		}
		const std::vector<StereoBuffer> keys = raw;

		// 4. ダッキング
		std::map<std::string, std::vector<std::uint64_t>> triggerCache;
		const auto applyDucks = [&](StereoBuffer& buffer, std::size_t g)
		{
			for (const auto& rule : m_ducks)
			{
				for (const auto& target : rule.targets)
				{
					if (static_cast<std::size_t>(findGroup(target)) != g)
					{
						continue;
					}
					if (rule.signal)
					{
						applySidechainCompressor(buffer, keys[static_cast<std::size_t>(findGroup(rule.by))], rule.sidechain);
					}
					else
					{
						if (triggerCache.find(rule.by) == triggerCache.end())
						{
							triggerCache[rule.by] = triggerPositions(trackEvents, shared, rule.by);
						}
						applyGainCurve(buffer, buildDuckCurve(frames, triggerCache[rule.by], m_options.sampleRate, rule.duck));
					}
				}
			}
		};
		std::vector<std::vector<float>> reverseTaps(groupCount);
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			applyDucks(raw[g], g);
			// 逆再生リバーブの入力は、送りと同じく、グループのゲインとダッキングのあと、グループの処理の前の音
			if (m_groups[g].lofi.hasReverse())
			{
				reverseTaps[g] = reverseTap(raw[g], m_groups[g].lofi.revSend);
			}
			if (m_groups[g].hasFx())
			{
				GroupFx fx(m_groups[g].hpfHz, m_groups[g].driveDb, m_groups[g].width, m_groups[g].lofi, m_options.sampleRate,
					static_cast<std::uint32_t>(g));
				processFrames(fx, raw[g].samples.data(), raw[g].frames());
			}
		}

		// 5. エフェクトへの送り。送りのあるトラックだけをもう 1 度描いてバスに加える
		const SendPlan sendPlan = planSends();
		const std::optional<StereoDelaySettings> delay = resolvedStereoDelay();
		std::optional<SendBus> bus;
		std::optional<NamedReverbBus> namedBus;
		if (sendPlan.any())
		{
			if (sendPlan.anyBuiltIn())
			{
				bus.emplace(m_options.sendReverb, m_options.sendDelay, m_options.sendChorus, m_options.sampleRate, sendPlan.used,
					m_options.stereoReverb ? &*m_options.stereoReverb : nullptr, delay ? &*delay : nullptr);
				bus->begin(frames);
			}
			if (sendPlan.anyNamed())
			{
				namedBus.emplace(m_options.namedReverbs, sendPlan.namedUsed, m_options.sampleRate);
				namedBus->begin(frames);
			}
			for (const std::size_t t : sendPlan.tracks)
			{
				StereoBuffer tap = renderIsolatedTrack(t, prep);
				tap.sampleRate = m_options.sampleRate;
				tap.growTo(frames);
				const std::size_t g = static_cast<std::size_t>(findGroup(m_tracks[t].group));
				const float gain = dbToLinear(m_groups[g].gainDb);
				for (float& s : tap.samples)
				{
					s *= gain;
				}
				applyDucks(tap, g);
				if (bus)
				{
					bus->addTap(tap.samples.data(), frames, m_tracks[t].sends);
				}
				if (namedBus)
				{
					namedBus->addTap(tap.samples.data(), frames, namedAmountsOf(t));
				}
			}
		}

		// 6. グループ順、送りの戻りの順に加算。幅、リミッター
		Result result;
		result.ditherDefault = m_options.dither;
		result.mix.sampleRate = m_options.sampleRate;
		result.mix.growTo(frames);
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			result.stems.push_back({m_groups[g].name, raw[g]});
			result.mix.addScaled(raw[g], 1.0f);
		}
		if (bus)
		{
			bus->process(result.mix.samples.data(), frames);
			for (std::size_t e = 0; e < SendBus::EFFECT_COUNT; ++e)
			{
				if (!bus->used(e))
				{
					continue;
				}
				StereoBuffer stem;
				stem.sampleRate = m_options.sampleRate;
				stem.samples.resize(frames * 2);
				for (std::size_t i = 0; i < frames; ++i)
				{
					stem.samples[i * 2] = bus->returns(e)[i];
					stem.samples[i * 2 + 1] = bus->returnsRight(e)[i];
				}
				result.stems.push_back({std::string("send_") + SendBus::effectName(e), std::move(stem)});
			}
		}
		if (namedBus)
		{
			namedBus->process(result.mix.samples.data(), frames);
			for (std::size_t i = 0; i < namedBus->count(); ++i)
			{
				if (!namedBus->used(i))
				{
					continue;
				}
				StereoBuffer stem;
				stem.sampleRate = m_options.sampleRate;
				stem.samples.resize(frames * 2);
				for (std::size_t f = 0; f < frames; ++f)
				{
					stem.samples[f * 2] = namedBus->returnsLeft(i)[f];
					stem.samples[f * 2 + 1] = namedBus->returnsRight(i)[f];
				}
				result.stems.push_back({"send_" + m_options.namedReverbs[i].name, std::move(stem)});
			}
		}
		addReverseReturns(result, reverseTaps, frames);
		const float master = dbToLinear(m_options.masterGainDb);
		for (float& s : result.mix.samples)
		{
			s *= master;
		}
		if (std::fabs(m_options.stereoWidth - 1.0f) > 1.0e-6f)
		{
			applyStereoWidth(result.mix, m_options.stereoWidth);
		}
		if (m_options.masterFx.any())
		{
			MasterFx fx(m_options.masterFx, m_options.sampleRate, initialTempo());
			processFrames(fx, result.mix.samples.data(), result.mix.frames());
			result.compressorReductionDb = -static_cast<float>(fx.compressorReductionDb());
		}
		if (m_options.limiter)
		{
			result.limiterReductionDb = applyLimiter(result.mix, m_options.limit);
		}
		return result;
	}

	/// @brief 曲の時間軸の表 (tick と出力フレームの対応、小節の頭)。描かずに、テンポの変化とループをたどって作る
	/// @details 拍子が小節ごとに違う曲 (M7/8、#meter) の小節の頭も、ここから取れる。ModernSongStream が持つ表と同じ。
	/// @throws std::invalid_argument render() と同じ条件を満たさないとき
	[[nodiscard]] TickGrid tickGrid() const
	{
		return tickGrid(prepare(true));
	}

	/// @brief 曲の小節の表。小節の頭の tick、出力フレーム番号、長さを、ループの周ごとに返す
	[[nodiscard]] std::vector<BarInfo> barTable() const
	{
		return tickGrid().bars();
	}

	/// @brief ループの 1 周の長さ
	struct LoopPeriod
	{
		std::int64_t ticks = 0;       ///< tick の数
		std::uint64_t frames = 0;     ///< 出力フレームの数 (テンポの変化とループ点を含めて数えた値)
	};

	/// @brief ループの 1 周 (loopCount が 2 以上なら、2 周目の 1 周分。1 なら曲全体) の長さを、描かずに返す
	/// @details MML の音符と休符の合計 (SongLint の totalTicks) と違い、最後の tick に置いたイベント (X のランプの終わりなど) があれば、
	///          その tick も 1 周に入る。ループの継ぎ目の切り出しには、こちらを使う。
	[[nodiscard]] LoopPeriod loopPeriod() const
	{
		const TickGrid grid = tickGrid();
		const int pass = grid.passCount() >= 2 ? 1 : 0;
		return {grid.passTicks(pass), grid.passFrames(pass)};
	}

	/// @brief ステムとミックスを WAV に書く
	/// @param directory 書き出し先 (無ければ作る)
	/// @param baseName ファイル名の先頭。<baseName>_mix.wav と <baseName>_<グループ名>.wav ができる
	/// @return 書いたファイルの数
	static int exportStems(const Result& result, const std::filesystem::path& directory,
		const std::string& baseName, bool dither = true)
	{
		std::filesystem::create_directories(directory);
		int written = 0;
		const auto write = [&](const std::string& suffix, const StereoBuffer& audio)
		{
			const auto pcm = toPcm16StereoDithered(audio, dither);
			const auto wav = WavWriter::toWav(pcm, audio.sampleRate, 2);
			std::ofstream ofs(directory / (baseName + "_" + suffix + ".wav"), std::ios::binary);
			if (ofs)
			{
				ofs.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
				if (ofs.good())
				{
					++written;
				}
			}
		};
		write("mix", result.mix);
		for (const auto& stem : result.stems)
		{
			write(stem.name, stem.audio);
		}
		return written;
	}

private:
	/// @brief トラックを割り当てるチャンネル
	struct Placement
	{
		int channel = 0;
		int rhythmBase = -1;  ///< リズム MML のとき、ドラム 0 のチャンネル
	};

	static constexpr int SYNTH_FIRST_FREE = 0;

	/// @brief 曲の最初のテンポ。#tempo の指定があればそれ、無ければ 120。MML の T は、その上に重なる
	[[nodiscard]] int initialTempo() const noexcept
	{
		return m_options.tempo > 0 ? m_options.tempo : 120;
	}

	/// @brief 曲の最初のテンポの端数 (百万分の 1 BPM 単位)。テンポの指定が無ければ 0
	[[nodiscard]] int initialTempoMicro() const noexcept
	{
		return m_options.tempo > 0 ? std::clamp(m_options.tempoMicro, 0, 999999) : 0;
	}

	/// @brief stereoDelay の beats を、曲の最初のテンポで ms に直したもの
	[[nodiscard]] std::optional<StereoDelaySettings> resolvedStereoDelay() const
	{
		if (!m_options.stereoDelay)
		{
			return std::nullopt;
		}
		return m_options.stereoDelay->resolved(initialTempo());
	}

	[[nodiscard]] int findGroup(const std::string& name) const
	{
		for (std::size_t i = 0; i < m_groups.size(); ++i)
		{
			if (m_groups[i].name == name)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	/// @brief 逆再生リバーブの入力。左右を足して半分にし、送りと同じ式で量を掛ける
	[[nodiscard]] static std::vector<float> reverseTap(const StereoBuffer& audio, float amount)
	{
		std::vector<float> tap(audio.frames());
		for (std::size_t i = 0; i < tap.size(); ++i)
		{
			tap[i] = (0.5f * (audio.samples[i * 2] + audio.samples[i * 2 + 1])) * amount;
		}
		return tap;
	}

	/// @brief 逆再生リバーブの戻りを、グループ順に mix へ足し、ステム send_reverse にする
	/// @details 戻りは送りの戻りのあと、マスターのゲインの前に足す。ModernSongStream も同じ順に足す。
	void addReverseReturns(Result& result, const std::vector<std::vector<float>>& taps, std::size_t frames) const
	{
		StereoBuffer stem;
		bool any = false;
		for (std::size_t g = 0; g < m_groups.size(); ++g)
		{
			if (!m_groups[g].lofi.hasReverse())
			{
				continue;
			}
			if (!any)
			{
				stem.sampleRate = m_options.sampleRate;
				stem.samples.assign(frames * 2, 0.0f);
				any = true;
			}
			ReverseTail tail(m_groups[g].lofi.revTime, m_groups[g].lofi.revDamp, m_options.sampleRate);
			tail.push(taps[g].data(), taps[g].size());
			tail.finish();
			const float* left = tail.peekLeft();
			const float* right = tail.peekRight();
			for (std::size_t i = 0; i < frames; ++i)
			{
				result.mix.samples[i * 2] += left[i];
				result.mix.samples[i * 2 + 1] += right[i];
				stem.samples[i * 2] += left[i];
				stem.samples[i * 2 + 1] += right[i];
			}
		}
		if (any)
		{
			result.stems.push_back({"send_reverse", std::move(stem)});
		}
	}

	/// @brief 周波数の指定は、ナイキストの手前 (サンプルレートの 0.45 倍) までにする。biquad が指定の帯域と違う特性になるのを防ぐ
	void validateMixFrequencies() const
	{
		const double limit = 0.45 * static_cast<double>(m_options.sampleRate);
		const auto check = [limit](const char* what, double hz)
		{
			if (hz > limit)
			{
				throw std::invalid_argument(std::string("ModernSong: ") + what + " " + std::to_string(static_cast<int>(hz))
					+ " Hz is above 0.45 of the sample rate (" + std::to_string(static_cast<int>(limit)) + " Hz)");
			}
		};
		for (const GroupSpec& group : m_groups)
		{
			check(("group '" + group.name + "' hpf").c_str(), static_cast<double>(group.hpfHz));
			if (group.lofi.srate && static_cast<double>(*group.lofi.srate) >= static_cast<double>(m_options.sampleRate))
			{
				throw std::invalid_argument("ModernSong: group '" + group.name + "' srate " + std::to_string(static_cast<int>(*group.lofi.srate))
					+ " Hz must be below the sample rate (" + std::to_string(m_options.sampleRate) + " Hz)");
			}
		}
		if (m_options.stereoReverb)
		{
			check("#reverb hpf", static_cast<double>(m_options.stereoReverb->hpfHz));
		}
		if (m_options.stereoDelay)
		{
			check("#delay hpf", static_cast<double>(m_options.stereoDelay->hpfHz));
		}
		const MasterFxSettings& fx = m_options.masterFx;
		if (fx.monoLowHz)
		{
			check("#master monolow", static_cast<double>(*fx.monoLowHz));
		}
		if (fx.eq)
		{
			check("#eq lowfreq", fx.eq->lowDb != 0.0f ? static_cast<double>(fx.eq->lowHz) : 0.0);
			check("#eq midfreq", fx.eq->midDb != 0.0f ? static_cast<double>(fx.eq->midHz) : 0.0);
			check("#eq highfreq", fx.eq->highDb != 0.0f ? static_cast<double>(fx.eq->highHz) : 0.0);
		}
	}

	/// @brief 名前付きリバーブの名前の重なりと、設定の矛盾、トラックの送り先の有無を調べる
	void validateNamedReverbs() const
	{
		const double limit = 0.45 * static_cast<double>(m_options.sampleRate);
		std::set<std::string> names;
		for (const NamedReverbSettings& r : m_options.namedReverbs)
		{
			const std::string where = "ModernSong: #reverb '" + r.name + "'";
			if (!send_names::isValidName(r.name) || send_names::isBuiltInEffect(r.name))
			{
				throw std::invalid_argument(where + ": name must be lowercase letters, digits and _, and not reverb, delay or chorus");
			}
			if (!names.insert(r.name).second)
			{
				throw std::invalid_argument(where + ": name is defined twice");
			}
			if (findGroup("send_" + r.name) >= 0)
			{
				throw std::invalid_argument("ModernSong: group name 'send_" + r.name + "' is reserved for the return stem of the send");
			}
			if (static_cast<double>(r.hpfHz) > limit || static_cast<double>(r.lpfHz) > limit)
			{
				throw std::invalid_argument(where + ": hpf and lpf must be below 0.45 of the sample rate");
			}
			if (r.engine == ReverbEngine::Convolution && r.ir && (r.ir->left.empty() || (r.ir->stereo() && r.ir->right.size() != r.ir->left.size())))
			{
				throw std::invalid_argument(where + ": the impulse response is empty or its channels differ in length");
			}
		}
		for (const TrackSpec& track : m_tracks)
		{
			std::set<std::string> sentTo;
			for (const NamedSend& send : track.namedSends)
			{
				if (!sentTo.insert(send.name).second)
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' sends to '" + send.name + "' twice");
				}
				if (names.count(send.name) == 0)
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' sends to '" + send.name + "', which is not a named #reverb");
				}
				if (!(send.amount >= 0.0f && send.amount <= 1.0f))
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' has a send to '" + send.name + "' outside 0 to 1");
				}
			}
		}
	}

	void validate() const
	{
		validateMixFrequencies();
		for (const TrackSpec& track : m_tracks)
		{
			const bool melodic = (track.chip == ChipKind::Synth || track.chip == ChipKind::Sampler) && !track.rhythm
				&& !(track.chip == ChipKind::Sampler && track.drum >= 0);
			if (track.doubling.enabled && !melodic)
			{
				throw std::invalid_argument("ModernSong: track '" + track.name
					+ "' cannot use double= (only melodic synth and sampler tracks can be doubled)");
			}
			validateTimingSpec(track);
			if (!track.sfz.empty())
			{
				if (track.chip != ChipKind::Sampler || track.rhythm)
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' uses sfz= but is not a sampler track (rhythm tracks cannot use sfz=)");
				}
				if (!hasSfz(track.sfz))
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' uses sfz '" + track.sfz + "' which was not given to setSfz");
				}
			}
			for (const float amount : track.sends)
			{
				if (!(amount >= 0.0f && amount <= 1.0f))
				{
					throw std::invalid_argument("ModernSong: track '" + track.name + "' has a send outside 0 to 1");
				}
			}
		}
		validateNamedReverbs();
		// 戻りのステム名は send_<エフェクト名>。同名のグループがあると書き出すファイルが重なる
		const SendPlan sends = planSends();
		for (std::size_t e = 0; e < SendBus::EFFECT_COUNT; ++e)
		{
			const std::string stemName = std::string("send_") + SendBus::effectName(e);
			if (sends.used[e] && findGroup(stemName) >= 0)
			{
				throw std::invalid_argument("ModernSong: group name '" + stemName + "' is reserved for the return stem of the send");
			}
		}
		for (const GroupSpec& group : m_groups)
		{
			if (group.name == "send_reverse")
			{
				for (const GroupSpec& other : m_groups)
				{
					if (other.lofi.hasReverse())
					{
						throw std::invalid_argument("ModernSong: group name 'send_reverse' is reserved for the return stem of revsend=");
					}
				}
			}
		}
		for (const auto& rule : m_ducks)
		{
			for (const auto& target : rule.targets)
			{
				if (findGroup(target) < 0)
				{
					throw std::invalid_argument("ModernSong: duck target group '" + target + "' does not exist");
				}
			}
			if (rule.signal)
			{
				if (findGroup(rule.by) < 0)
				{
					throw std::invalid_argument("ModernSong: signal duck needs a group name, but '" + rule.by + "' is not a group");
				}
			}
			else if (!isTrackOrGroup(rule.by))
			{
				throw std::invalid_argument("ModernSong: duck source '" + rule.by + "' is neither a track nor a group");
			}
		}
	}

	/// @brief API から渡された humanize と double= の数が、文書から読むときと同じ範囲に入っているか (NaN と範囲外は音が壊れる)
	static void validateTimingSpec(const TrackSpec& track)
	{
		const auto check = [&track](const char* what, float value, float low, float high)
		{
			if (!(value >= low && value <= high))
			{
				throw std::invalid_argument("ModernSong: track '" + track.name + "' has " + what + " outside " + std::to_string(low)
					+ " to " + std::to_string(high));
			}
		};
		check("humanize bias", track.humanize.biasMs, -humanize_limit::MAX_BIAS_MS, humanize_limit::MAX_BIAS_MS);
		check("humanize time", track.humanize.timeMs.value_or(0.0f), 0.0f, humanize_limit::MAX_TIME_MS);
		check("humanize vel", track.humanize.velPercent.value_or(0.0f), 0.0f, humanize_limit::MAX_VEL_PERCENT);
		if (track.doubling.enabled)
		{
			check("double delay", track.doubling.delayMs, 0.0f, double_limit::MAX_DELAY_MS);
			check("double detune", track.doubling.detuneCents, -double_limit::MAX_DETUNE_CENTS, double_limit::MAX_DETUNE_CENTS);
			check("double gain", track.doubling.gainDb, double_limit::MIN_GAIN_DB, double_limit::MAX_GAIN_DB);
			check("double pan", track.doubling.pan, -double_limit::MAX_PAN, double_limit::MAX_PAN);
			check("double low cut", track.doubling.lowCutHz, 0.0f, double_limit::MAX_LOW_CUT_HZ);
		}
	}

	[[nodiscard]] bool isTrackOrGroup(const std::string& name) const
	{
		if (findGroup(name) >= 0)
		{
			return true;
		}
		return std::any_of(m_tracks.begin(), m_tracks.end(), [&](const TrackSpec& t) { return t.name == name; });
	}

	/// @brief 同じチップの中でチャンネルを取り合うトラックの区分 (OPNA の FM と SSG は別)
	[[nodiscard]] static int slotOf(const TrackSpec& spec) noexcept
	{
		const int kind = static_cast<int>(spec.chip);
		return (spec.chip == ChipKind::Opna && spec.ssg) ? static_cast<int>(CHIP_KIND_COUNT) + kind : kind;
	}

	/// @brief ch= で明示できるチャンネルの範囲。古いチップの範囲は buildEvents が Driver に問い合わせる
	[[nodiscard]] static std::pair<int, int> explicitSpan(const TrackSpec& spec) noexcept
	{
		switch (spec.chip)
		{
		case ChipKind::Synth: return {0, SynthDevice::CHANNELS - 1};
		case ChipKind::Drums: return {0, DrumSynthDriver::KIT_CHANNEL};
		case ChipKind::Sampler: return {0, SamplerDevice::CHANNELS - 1};
		case ChipKind::Opna:
			return spec.ssg ? std::make_pair(OpnaDriver::SSG_CHANNEL_BASE, OpnaDriver::DRUM_CHANNEL_BASE - 1)
				: std::make_pair(OpnaDriver::FM_CHANNEL_BASE, OpnaDriver::SSG_CHANNEL_BASE - 1);
		default: return {0, 1 << 20};
		}
	}

	/// @brief 古いチップ (OPM から SID まで) を ChipCatalog の種類に直す
	[[nodiscard]] static mitiru_mml::ChipKind catalogKindOf(ChipKind kind) noexcept
	{
		switch (kind)
		{
		case ChipKind::Opm: return mitiru_mml::ChipKind::Opm;
		case ChipKind::Opl: return mitiru_mml::ChipKind::Opl;
		case ChipKind::Opl2: return mitiru_mml::ChipKind::Opl2;
		case ChipKind::Opl3: return mitiru_mml::ChipKind::Opl3;
		case ChipKind::Sn76489: return mitiru_mml::ChipKind::Sn76489;
		case ChipKind::Ay8910: return mitiru_mml::ChipKind::Ay8910;
		case ChipKind::Nes: return mitiru_mml::ChipKind::Nes;
		case ChipKind::GameBoy: return mitiru_mml::ChipKind::GameBoy;
		case ChipKind::Scc: return mitiru_mml::ChipKind::Scc;
		case ChipKind::Sid: return mitiru_mml::ChipKind::Sid;
		case ChipKind::Sid8580: return mitiru_mml::ChipKind::Sid8580;
		default: return mitiru_mml::ChipKind::OpnaFm;
		}
	}

	[[nodiscard]] static bool isLegacyChip(ChipKind kind) noexcept
	{
		return kind != ChipKind::Synth && kind != ChipKind::Drums && kind != ChipKind::Sampler;
	}

	/// @brief チャンネルが足りないときの、double= の複製についての注記 (複製が 1 本も無ければ空)
	[[nodiscard]] std::string doubleNote(const TrackSpec& spec) const
	{
		int copies = 0;
		for (const TrackSpec& other : m_tracks)
		{
			copies += (other.doubleOf >= 0 && other.group == spec.group && other.chip == spec.chip) ? 1 : 0;
		}
		if (copies == 0)
		{
			return {};
		}
		return ", " + std::to_string(copies) + " of the tracks of this group on this chip are copies made by double=, and each copy takes one channel";
	}

	/// @brief 各トラックのチャンネルを決める (グループごと、チップごとに、先着順。ch= を書いたトラックの分は避ける)
	[[nodiscard]] std::vector<Placement> planTracks() const
	{
		std::vector<Placement> plan(m_tracks.size());
		using Slot = std::pair<int, int>; // (グループ, 区分)
		std::map<Slot, std::set<int>> taken;
		// OPNA のリズム (ドラム) のトラックがあるグループでは、ドラムが FM のチャンネル 3〜5 を使う
		std::set<int> rhythmGroups;
		for (const TrackSpec& spec : m_tracks)
		{
			if (spec.chip == ChipKind::Opna && spec.rhythm)
			{
				rhythmGroups.insert(findGroup(spec.group));
			}
		}
		const auto fmLast = [&](const TrackSpec& spec)
		{
			return rhythmGroups.count(findGroup(spec.group)) != 0 ? OpnaDriver::FM_CHANNEL_BASE + 2 : OpnaDriver::SSG_CHANNEL_BASE - 1;
		};
		for (const TrackSpec& spec : m_tracks)
		{
			if (spec.channel < 0)
			{
				continue;
			}
			if (spec.chip == ChipKind::Sampler && spec.drum < 0 && !spec.rhythm && spec.channel == SamplerDevice::PERCUSSION_CHANNEL)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' asks for channel 9, which is the GM percussion channel (use drum=)");
			}
			if (spec.chip == ChipKind::Opna && !spec.ssg && !spec.rhythm && spec.channel > fmLast(spec) && spec.channel < OpnaDriver::SSG_CHANNEL_BASE)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' asks for FM channel " + std::to_string(spec.channel)
					+ ", which the OPNA rhythm track of group '" + spec.group + "' uses");
			}
			if (spec.rhythm)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' is a rhythm track and cannot take ch=");
			}
			const auto span = explicitSpan(spec);
			if (spec.channel < span.first || spec.channel > span.second)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' asks for channel " + std::to_string(spec.channel)
					+ ", which this chip does not have");
			}
			if (!taken[{findGroup(spec.group), slotOf(spec)}].insert(spec.channel).second)
			{
				throw std::invalid_argument("ModernSong: channel " + std::to_string(spec.channel) + " is already used in group '"
					+ spec.group + "' (track '" + spec.name + "')");
			}
		}

		std::map<Slot, int> nextChannel;
		const auto pick = [&](const TrackSpec& spec, int first, int last, bool skipPercussion) -> int
		{
			const Slot slot{findGroup(spec.group), slotOf(spec)};
			int& next = nextChannel.try_emplace(slot, first).first->second;
			const std::set<int>& used = taken[slot];
			while (next <= last && (used.count(next) != 0 || (skipPercussion && next == SamplerDevice::PERCUSSION_CHANNEL)))
			{
				++next;
			}
			if (next > last)
			{
				throw std::invalid_argument("ModernSong: group '" + spec.group + "' has no free channel left on this chip (track '"
					+ spec.name + "')" + doubleNote(spec));
			}
			return next++;
		};

		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const TrackSpec& spec = m_tracks[t];
			Placement p;
			if (spec.chip == ChipKind::Drums)
			{
				if (spec.rhythm)
				{
					p.channel = 0;
					p.rhythmBase = 0;
				}
				else if (spec.channel >= 0)
				{
					p.channel = spec.channel;
				}
				else
				{
					p.channel = (spec.drum >= 0) ? spec.drum : DrumSynthDriver::KIT_CHANNEL;
				}
			}
			else if (spec.chip == ChipKind::Sampler)
			{
				if (spec.rhythm)
				{
					p.channel = SamplerDriver::RHYTHM_CHANNEL_BASE;
					p.rhythmBase = SamplerDriver::RHYTHM_CHANNEL_BASE;
				}
				else if (spec.channel >= 0)
				{
					p.channel = spec.channel;
				}
				else if (spec.drum >= 0)
				{
					p.channel = SamplerDevice::PERCUSSION_CHANNEL;
				}
				else
				{
					p.channel = pick(spec, 0, SamplerDevice::CHANNELS - 1, true);
				}
			}
			else if (spec.chip == ChipKind::Opna)
			{
				if (spec.rhythm)
				{
					p.channel = OpnaDriver::DRUM_CHANNEL_BASE;
					p.rhythmBase = OpnaDriver::DRUM_CHANNEL_BASE;
				}
				else if (spec.channel >= 0)
				{
					p.channel = spec.channel;
				}
				else if (spec.ssg)
				{
					p.channel = pick(spec, OpnaDriver::SSG_CHANNEL_BASE, OpnaDriver::DRUM_CHANNEL_BASE - 1, false);
				}
				else
				{
					p.channel = pick(spec, OpnaDriver::FM_CHANNEL_BASE, fmLast(spec), false);
				}
			}
			else if (spec.chip == ChipKind::Synth)
			{
				p.channel = (spec.channel >= 0) ? spec.channel : pick(spec, SYNTH_FIRST_FREE, SynthDevice::CHANNELS - 1, false);
			}
			else
			{
				if (spec.rhythm)
				{
					throw std::invalid_argument("ModernSong: track '" + spec.name + "' cannot use rhythm on this chip");
				}
				const chip_catalog::ChannelRange range = chip_catalog::autoRange(catalogKindOf(spec.chip), false);
				p.channel = (spec.channel >= 0) ? spec.channel : pick(spec, range.first, range.last, false);
			}
			plan[t] = p;
		}
		return plan;
	}

	/// @brief トラック 1 本のイベント (拡張文法を有効にして、スウィングを掛けたもの)
	/// @param endTick 末尾の休符まで含めたトラックの長さ (tick)。スウィングを掛けたあとの値
	/// @param sourcePlace 複製のトラックのとき、元のトラックの割り当て (複製は元のイベントを写す)
	/// @param marks 渡すと、拍子 (M) と時間の速さ (Xrate=) の変更を書き込む。複製のトラックは、元のトラックの記録を受け取る
	[[nodiscard]] std::vector<SeqEvent> buildEvents(std::size_t t, const Placement& place, std::int64_t& endTick,
		const Placement* sourcePlace = nullptr, TrackTimeMarks* marks = nullptr) const
	{
		const TrackSpec& spec = m_tracks[t];
		if (spec.doubleOf >= 0 && sourcePlace != nullptr)
		{
			const std::vector<SeqEvent> source = buildEvents(static_cast<std::size_t>(spec.doubleOf), *sourcePlace, endTick, nullptr, marks);
			return makeDoubleEvents(source, spec.doubling, static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(spec.chip), place.channel);
		}
		if (!spec.partMml.empty())
		{
			return assembleVariantEvents(t, endTick);
		}
		return buildSegment(t, place, spec.mml, endTick, marks);
	}

	/// @brief 音律を掛けてよいトラックか (ドラムとパーカッションは、鍵が音高でないので掛けない)
	[[nodiscard]] bool takesTuning(const TrackSpec& spec) const noexcept
	{
		return m_tuning && spec.tuned && !spec.rhythm && spec.chip != ChipKind::Drums
			&& !(spec.chip == ChipKind::Sampler && spec.drum >= 0);
	}

	/// @brief 1 つの MML (トラック全体、または #variant の部品 1 つ) からイベントを作る
	/// @param marks #variant の部品には渡さない (部品の中の M と Xrate= は、拍子の表とトラックの速さに入らない)
	[[nodiscard]] std::vector<SeqEvent> buildSegment(std::size_t t, const Placement& place, const std::string& segmentMml,
		std::int64_t& endTick, TrackTimeMarks* marks = nullptr) const
	{
		const TrackSpec& spec = m_tracks[t];
		TrackTarget target;
		target.track = static_cast<std::uint32_t>(t);
		target.chip = static_cast<std::uint32_t>(spec.chip);
		target.channel = place.channel;
		target.caps.valid = true;
		target.caps.volumeEvents = true;
		target.caps.glideParam = (spec.chip == ChipKind::Synth || spec.chip == ChipKind::Sampler);
		target.extended = !isLegacyChip(spec.chip);
		target.doubleDots = m_options.doubleDots;
		target.initialTempoMicro = static_cast<std::int64_t>(initialTempo()) * 1000000 + initialTempoMicro();
		if (takesTuning(spec))
		{
			target.tuning = m_tuning;
		}
		if (isLegacyChip(spec.chip))
		{
			// 古いチップは今までの文法のまま。レガートやポルタメントが使えるかは、チャンネルの能力を見て決める
			const std::unique_ptr<ChipDriver> probe = (spec.chip == ChipKind::Opna)
				? std::unique_ptr<ChipDriver>(std::make_unique<OpnaDriver>())
				: chip_catalog::makeDriver(catalogKindOf(spec.chip));
			if (place.channel < 0 || place.channel >= probe->channelCount() || !probe->channelCaps(place.channel).valid)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' uses channel " + std::to_string(place.channel)
					+ ", which this chip does not have");
			}
			target.caps = probe->channelCaps(place.channel);
		}
		// pan= と vol= は、MML の先頭に P と V を書くのと同じ (リズム文法には付けない)
		std::string mml;
		if (!spec.rhythm)
		{
			if (spec.pan >= 0)
			{
				mml += "P" + std::to_string(spec.pan) + " ";
			}
			if (spec.volume >= 0)
			{
				mml += "V" + std::to_string(spec.volume) + " ";
			}
			if (spec.samplerMods && spec.chip == ChipKind::Sampler)
			{
				mml += "Xmods=on ";
			}
		}
		mml += segmentMml;
		std::vector<SeqEvent> events = spec.rhythm
			? MmlEventBuilder::fromRhythm(expandTextLoops(mml), target, place.rhythmBase, &endTick)
			: MmlEventBuilder::fromMelodic(MmlEventBuilder::expandLoops(MmlParser::parse(mml)), target, &endTick, marks);
		if (spec.swing)
		{
			applySwing(events, m_options.swingGrid, m_options.swingRatio);
			if (std::fabs(m_options.swingRatio - 0.5f) >= 1.0e-6f)
			{
				endTick = swingTick(endTick, m_options.swingGrid, m_options.swingRatio);
			}
		}
		return events;
	}

	/// @brief #variant: 部品ごとの長さ (tick)。部品の MML を単独で読んだ、全トラックのうち最も長い末尾
	struct VariantCache
	{
		std::vector<int> order;                              ///< 選ばれた部品の並び
		std::vector<std::int64_t> partTicks;                 ///< 部品ごとの長さ
		std::vector<std::vector<std::vector<SeqEvent>>> segments; ///< [トラック][部品] の単独のイベント
	};

	/// @brief 選ばれた部品の順に、トラックの部品のイベントをつなぐ。各部品は、全トラックで同じ長さ (partTicks) を占める
	[[nodiscard]] std::vector<SeqEvent> assembleVariantEvents(std::size_t t, std::int64_t& endTick) const
	{
		std::vector<SeqEvent> out;
		std::int64_t offset = 0;
		std::uint32_t orderNo = 0;
		for (const int part : m_variantCache.order)
		{
			const auto p = static_cast<std::size_t>(part);
			for (SeqEvent ev : m_variantCache.segments[t][p])
			{
				ev.tick += offset;
				ev.order = orderNo++;
				out.push_back(ev);
			}
			offset += m_variantCache.partTicks[p];
		}
		endTick = offset;
		return out;
	}

	/// @brief #variant の並びを決め、各部品の長さを測る (prepare が最初に呼ぶ)
	void resolveVariant(const std::vector<Placement>& plan) const
	{
		m_variantCache = VariantCache{};
		if (!m_variant.defined)
		{
			return;
		}
		const std::size_t partCount = m_variant.parts.size();
		for (const TrackSpec& spec : m_tracks)
		{
			if (!spec.partMml.empty() && spec.partMml.size() != partCount)
			{
				throw std::invalid_argument("ModernSong: track '" + spec.name + "' has " + std::to_string(spec.partMml.size())
					+ " parts but #variant defines " + std::to_string(partCount));
			}
		}
		m_variantCache.order = variantOrder();
		m_variantCache.partTicks.assign(partCount, 0);
		m_variantCache.segments.assign(m_tracks.size(), {});
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const TrackSpec& spec = m_tracks[t];
			if (spec.partMml.empty() || spec.doubleOf >= 0)
			{
				continue;
			}
			m_variantCache.segments[t].resize(partCount);
			for (std::size_t p = 0; p < partCount; ++p)
			{
				if (spec.partMml[p].empty())
				{
					continue;
				}
				std::int64_t end = 0;
				m_variantCache.segments[t][p] = buildSegment(t, plan[t], spec.partMml[p], end);
				m_variantCache.partTicks[p] = std::max(m_variantCache.partTicks[p], end);
			}
		}
		// 複製のトラックは、元のトラックと同じ部品のイベントを使う
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if (m_tracks[t].doubleOf >= 0 && !m_tracks[t].partMml.empty())
			{
				m_variantCache.segments[t] = m_variantCache.segments[static_cast<std::size_t>(m_tracks[t].doubleOf)];
			}
		}
		for (std::size_t p = 0; p < partCount; ++p)
		{
			if (m_variantCache.partTicks[p] <= 0)
			{
				throw std::invalid_argument("ModernSong: #variant part '" + m_variant.parts[p].name + "' has no notes or rests");
			}
		}
	}

	/// @brief 描く前の準備: チャンネルの割り当て、トラックのイベント、全グループに配るテンポとループ、グループごとのイベント
	/// @details render() と ModernSongStream が同じものを使う。
	struct Prepared
	{
		std::vector<Placement> plan;
		std::vector<std::vector<SeqEvent>> trackEvents;
		std::vector<SeqEvent> shared;
		std::vector<std::vector<SeqEvent>> groupEvents;
		std::vector<MeterMark> meters;   ///< 拍子の指定 (Options::meters と、全トラックの M)。tick の並びでなくてもよい
	};

	/// @param forStream true なら、loopCount が 0 以下 (終わらない曲) を 2 回以上の #loop と同じに扱う。render() は 0 以下を 1 回と数える
	[[nodiscard]] Prepared prepare(bool forStream = false) const
	{
		validate();
		const bool manyLoops = m_options.loopCount >= 2 || (forStream && m_options.loopCount <= 0);
		Prepared prep;
		prep.plan = planTracks();
		resolveVariant(prep.plan);
		const std::size_t groupCount = m_groups.size();
		const auto& plan = prep.plan;
		auto& trackEvents = prep.trackEvents;
		auto& shared = prep.shared;
		auto& groupEvents = prep.groupEvents;

		// 1. トラックごとのイベント (スウィングは MML の tick に掛ける)
		std::int64_t songEnd = 0;
		std::int64_t lastEventTick = -1;
		std::vector<TrackTimeMarks> marks(m_tracks.size());
		prep.meters = m_options.meters;
		std::vector<std::int64_t> trackEnds(m_tracks.size(), 0);
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			std::int64_t endTick = 0;
			const int source = m_tracks[t].doubleOf;
			trackEvents.push_back(buildEvents(t, plan[t], endTick, source >= 0 ? &plan[static_cast<std::size_t>(source)] : nullptr, &marks[t]));
			trackEnds[t] = endTick;
			prep.meters.insert(prep.meters.end(), marks[t].meters.begin(), marks[t].meters.end());
		}
		applyTrackRates(trackEvents, marks, trackEnds);
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			songEnd = std::max(songEnd, trackEnds[t]);
			for (const auto& ev : trackEvents[t])
			{
				lastEventTick = std::max(lastEventTick, ev.tick);
			}
		}
		humanizeTracks(trackEvents, songEnd, lastEventTick, manyLoops);
		sendTempoForLfoSync(trackEvents, plan);

		// 全グループが同じ時間軸になるよう、全トラックのテンポとループの位置を全グループへ配る。
		// 同じ tick に別のテンポがあれば、(トラック番号、通し番号) が後ろのものが効く
		for (const auto& list : trackEvents)
		{
			for (const auto& ev : list)
			{
				if (ev.type == SeqEventType::Tempo || ev.type == SeqEventType::LoopPoint)
				{
					shared.push_back(ev);
				}
			}
		}

		// #loop の周期は、全グループで同じにする。グループごとに「最後のイベントの tick」で折り返すと、
		// 末尾が休符のグループが先に 2 周目へ入ってずれる。周期は、全トラックの末尾 (休符を含む) と
		// 最後のイベントの tick の大きい方。後者を下回らないのは、遅れて来る NoteOff を落とさないため。
		// #loop が 1 回の曲には End を足さない (従来どおり最後のイベントで終わる)
		if (manyLoops)
		{
			SeqEvent end;
			end.tick = std::max(songEnd - 1, lastEventTick);
			end.track = END_EVENT_TRACK;
			end.type = SeqEventType::End;
			if (end.tick >= 0)
			{
				shared.push_back(end);
			}
		}

		groupEvents.resize(groupCount);
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const auto g = static_cast<std::size_t>(findGroup(m_tracks[t].group));
			groupEvents[g].insert(groupEvents[g].end(), trackEvents[t].begin(), trackEvents[t].end());
		}
		for (std::size_t g = 0; g < groupCount; ++g)
		{
			for (const auto& ev : shared)
			{
				bool own = false;
				for (std::size_t t = 0; t < m_tracks.size(); ++t)
				{
					if (ev.track == t && static_cast<std::size_t>(findGroup(m_tracks[t].group)) == g)
					{
						own = true;
					}
				}
				if (!own)
				{
					groupEvents[g].push_back(ev);
				}
			}
			sortSeqEvents(groupEvents[g]);
		}
		return prep;
	}

	/// @brief prepare() の結果から、層の切り替えと小節の表に使う時間軸の表を作る
	/// @details 全トラックのイベントと、1 周の長さを決める End を、曲の最初のテンポの端数を含めてたどる。
	[[nodiscard]] TickGrid tickGrid(const Prepared& prep) const
	{
		return TickGrid(gridEvents(prep), m_options.loopCount, m_options.sampleRate, initialTempo(), MeterMap(prep.meters), initialTempoMicro());
	}

	/// @brief 時間軸の表と Playhead がたどるイベント: 全トラックのイベントと、1 周の長さを決める End
	[[nodiscard]] std::vector<SeqEvent> gridEvents(const Prepared& prep) const
	{
		std::vector<SeqEvent> all;
		for (const auto& list : prep.trackEvents)
		{
			all.insert(all.end(), list.begin(), list.end());
		}
		for (const auto& ev : prep.shared)
		{
			if (ev.type == SeqEventType::End)
			{
				all.push_back(ev);
			}
		}
		sortSeqEvents(all);
		return all;
	}

	/// @brief Xrate= を書いたトラックのイベントと長さを、全体の時間軸に直す
	/// @details 速さ r のトラックの tick t は全体の t / r tick にあたる。tick の途中の位置は sampleOffset にする。
	///          Xrate= を 1 つも書かない曲では何もしない。チップ音源のトラックには効かない (sampleOffset が出力レートの時刻なので)。
	/// @param trackEnds 各トラックの長さ (tick)。速さを掛けた長さに直す
	void applyTrackRates(std::vector<std::vector<SeqEvent>>& trackEvents, const std::vector<TrackTimeMarks>& marks,
		std::vector<std::int64_t>& trackEnds) const
	{
		std::vector<RateMap> maps(m_tracks.size());
		bool any = false;
		std::int64_t farthest = 0;
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if (isLegacyChip(m_tracks[t].chip) || !marks[t].hasRate())
			{
				continue;
			}
			maps[t] = RateMap(marks[t].rates);
			any = true;
			// 長さは切り上げる (端数の tick も、トラックが鳴っている)
			trackEnds[t] = (maps[t].map(trackEnds[t]) + RateMap::MICRO - 1) / RateMap::MICRO;
			farthest = std::max(farthest, trackEnds[t]);
			for (const SeqEvent& ev : trackEvents[t])
			{
				farthest = std::max(farthest, maps[t].map(ev.tick) / RateMap::MICRO);
			}
		}
		if (!any)
		{
			return;
		}
		std::vector<SeqEvent> tempo;
		std::int64_t lastTick = farthest;
		for (const auto& list : trackEvents)
		{
			for (const SeqEvent& ev : list)
			{
				lastTick = std::max(lastTick, ev.tick);
				if (ev.type == SeqEventType::Tempo)
				{
					tempo.push_back(ev);
				}
			}
		}
		sortSeqEvents(tempo);
		const std::vector<std::uint64_t> positions = tickPositions(tempo, initialTempo(), m_options.sampleRate, lastTick + 1, initialTempoMicro());
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if (!maps[t].isIdentity())
			{
				trackEvents[t] = applyTrackRate(trackEvents[t], maps[t], positions);
			}
		}
	}

	/// @brief テンポ同期の LFO (Xlfo2sync) を使う synth のトラックに、曲のテンポの変化を Param で送る
	/// @details Device はテンポを知らない。使わない曲にはイベントを足さない。送るテンポは、最初のテンポと全トラックの T で、
	///          同じ tick なら後ろ (トラック番号、通し番号) が効く。時間軸と同じ並びなので、一括の描画とストリームで同じになる。
	void sendTempoForLfoSync(std::vector<std::vector<SeqEvent>>& trackEvents, const std::vector<Placement>& plan) const
	{
		std::vector<SeqEvent> tempo;
		for (const auto& list : trackEvents)
		{
			for (const SeqEvent& ev : list)
			{
				if (ev.type == SeqEventType::Tempo)
				{
					tempo.push_back(ev);
				}
			}
		}
		sortSeqEvents(tempo);
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if (m_tracks[t].chip != ChipKind::Synth)
			{
				continue;
			}
			auto& list = trackEvents[t];
			bool uses = false;
			std::uint32_t order = 0;
			for (const SeqEvent& ev : list)
			{
				uses = uses || (ev.type == SeqEventType::Param && ev.a == modern_param::LFO2SYNC && ev.b > 0);
				order = std::max(order, ev.order + 1);
			}
			if (!uses)
			{
				continue;
			}
			const auto add = [&](std::int64_t tick, int bpm)
			{
				SeqEvent ev;
				ev.tick = tick;
				ev.track = static_cast<std::uint32_t>(t);
				ev.order = order++;
				ev.chip = static_cast<std::uint32_t>(m_tracks[t].chip);
				ev.type = SeqEventType::Param;
				ev.channel = plan[t].channel;
				ev.a = modern_param::TEMPO;
				ev.b = bpm;
				list.push_back(ev);
			};
			add(0, initialTempo());
			for (const SeqEvent& ev : tempo)
			{
				add(ev.tick, ev.a);
			}
			sortSeqEvents(list);
		}
	}

	/// @brief トラックの humanize の指定 (曲全体の指定と合わせたもの)。チップ音源のトラックは揺らさない
	[[nodiscard]] HumanizeParams humanizeParamsOf(const TrackSpec& spec) const noexcept
	{
		if (isLegacyChip(spec.chip))
		{
			return {};
		}
		HumanizeParams params = resolveHumanize(m_options.humanize, spec.humanize);
		if (spec.doubleOf >= 0)
		{
			params.biasMs += spec.doubling.delayMs;
			params.gainScale = dbToLinear(spec.doubling.gainDb);
		}
		return params;
	}

	/// @brief 揺れの指定があるトラックのイベントを、サンプル精度の時刻とゲインに直す
	/// @details 1 周の最後の tick は、End を置く位置と同じ。揺れた時刻は、その tick の中に収める。
	void humanizeTracks(std::vector<std::vector<SeqEvent>>& trackEvents, std::int64_t songEnd, std::int64_t lastEventTick, bool manyLoops) const
	{
		std::vector<HumanizeParams> params(m_tracks.size());
		bool any = false;
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			params[t] = humanizeParamsOf(m_tracks[t]);
			any = any || params[t].active();
		}
		if (!any)
		{
			return;
		}
		HumanizeWindow window;
		window.lastTick = manyLoops ? std::max(songEnd - 1, lastEventTick) : lastEventTick;
		std::vector<SeqEvent> tempo;
		for (const auto& list : trackEvents)
		{
			for (const SeqEvent& ev : list)
			{
				if (ev.type == SeqEventType::Tempo)
				{
					tempo.push_back(ev);
				}
				else if (ev.type == SeqEventType::LoopPoint && (window.loopTick < 0 || ev.tick < window.loopTick))
				{
					window.loopTick = ev.tick;
				}
			}
		}
		sortSeqEvents(tempo);
		const std::vector<std::uint64_t> positions = tickPositions(tempo, initialTempo(), m_options.sampleRate,
			std::max<std::int64_t>(window.lastTick, 0), initialTempoMicro());
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if (params[t].active())
			{
				trackEvents[t] = humanizeEvents(trackEvents[t], params[t], positions, m_options.sampleRate, static_cast<std::uint32_t>(t), window);
			}
		}
	}

	/// @brief エフェクトへの送りがあるトラックと、使用するエフェクト
	struct SendPlan
	{
		std::vector<std::size_t> tracks;
		std::array<bool, SendBus::EFFECT_COUNT> used{};
		std::vector<bool> namedUsed;  ///< Options::namedReverbs と同じ並びで、送りがあるもの

		[[nodiscard]] bool any() const noexcept
		{
			return !tracks.empty();
		}

		[[nodiscard]] bool anyBuiltIn() const noexcept
		{
			return std::any_of(used.begin(), used.end(), [](bool u) { return u; });
		}

		[[nodiscard]] bool anyNamed() const noexcept
		{
			return std::any_of(namedUsed.begin(), namedUsed.end(), [](bool u) { return u; });
		}
	};

	/// @brief トラック t の名前付きリバーブへの送り量。Options::namedReverbs と同じ並び
	[[nodiscard]] std::vector<float> namedAmountsOf(std::size_t t) const
	{
		std::vector<float> amounts(m_options.namedReverbs.size(), 0.0f);
		for (const NamedSend& send : m_tracks[t].namedSends)
		{
			for (std::size_t i = 0; i < amounts.size(); ++i)
			{
				if (m_options.namedReverbs[i].name == send.name)
				{
					amounts[i] += send.amount;
				}
			}
		}
		return amounts;
	}

	[[nodiscard]] SendPlan planSends() const
	{
		SendPlan plan;
		plan.namedUsed.assign(m_options.namedReverbs.size(), false);
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			bool has = false;
			for (std::size_t e = 0; e < SendBus::EFFECT_COUNT; ++e)
			{
				if (m_tracks[t].sends[e] > 0.0f)
				{
					has = true;
					plan.used[e] = true;
				}
			}
			const std::vector<float> named = namedAmountsOf(t);
			for (std::size_t i = 0; i < named.size(); ++i)
			{
				if (named[i] > 0.0f)
				{
					has = true;
					plan.namedUsed[i] = true;
				}
			}
			if (has)
			{
				plan.tracks.push_back(t);
			}
		}
		return plan;
	}

	static constexpr std::uint32_t NO_CHIP = 0xFFFFFFFFu;
	/// @brief End のイベントの track。どのトラックの番号とも重ならず、全グループに配られる
	static constexpr std::uint32_t END_EVENT_TRACK = 0xFFFFFFFFu;

	/// @brief トラック t だけが鳴るイベント
	/// @details グループのイベントを写し、ほかのトラックの発音は一致しないチップ番号に変える。
	/// Tempo、LoopPoint、End、全イベントの最後の tick は残し、ループの 2 周目を含む時間軸をグループと揃える
	[[nodiscard]] std::vector<SeqEvent> isolatedEvents(std::size_t t, const Prepared& prep) const
	{
		std::vector<SeqEvent> events = prep.groupEvents[static_cast<std::size_t>(findGroup(m_tracks[t].group))];
		for (SeqEvent& ev : events)
		{
			if (ev.track != static_cast<std::uint32_t>(t) && ev.type != SeqEventType::Tempo && ev.type != SeqEventType::LoopPoint
				&& ev.type != SeqEventType::End)
			{
				ev.chip = NO_CHIP;
			}
		}
		return events;
	}

	[[nodiscard]] StereoBuffer renderIsolatedTrack(std::size_t t, const Prepared& prep) const
	{
		DriverSet drivers = makeTrackDrivers(t, prep.plan);
		return renderDrivers(drivers, isolatedEvents(t, prep));
	}

	/// @brief 合図のトラック (またはグループのトラック全部) の発音の、サンプル位置
	[[nodiscard]] std::vector<std::uint64_t> triggerPositions(
		const std::vector<std::vector<SeqEvent>>& trackEvents, const std::vector<SeqEvent>& shared,
		const std::string& by) const
	{
		std::set<std::uint32_t> sources;
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			// 複製は、元のトラックの少しあとの発音なので、ダッキングの合図に数えない
			if ((m_tracks[t].name == by || m_tracks[t].group == by) && m_tracks[t].doubleOf < 0)
			{
				sources.insert(static_cast<std::uint32_t>(t));
			}
		}
		std::vector<SeqEvent> all = shared;
		for (const auto& list : trackEvents)
		{
			for (const auto& ev : list)
			{
				if (ev.type != SeqEventType::Tempo && ev.type != SeqEventType::LoopPoint)
				{
					all.push_back(ev);
				}
			}
		}
		// shared には各トラックのテンポが入っている。全トラックのイベントと合わせても (track, order) は一意
		std::sort(all.begin(), all.end(), seqEventBefore);
		all.erase(std::unique(all.begin(), all.end(), [](const SeqEvent& a, const SeqEvent& b)
			{ return a.track == b.track && a.order == b.order; }), all.end());

		std::vector<std::uint64_t> positions;
		TickClock clock(m_options.sampleRate, TickClock::Rounding::CarryRemainder, initialTempo(), initialTempoMicro());
		playTimelineOffsets(all, m_options.loopCount, clock,
			[](const SeqEvent& ev) { return ev.sampleOffset > 0; },
			[&](const SeqEvent& ev)
			{
				if (ev.type == SeqEventType::NoteOn && sources.count(ev.track) != 0)
				{
					// 描くときと同じ丸め (tick の長さを超えたら、その tick の最後) にする
					positions.push_back(clock.position() + std::min<std::uint64_t>(static_cast<std::uint64_t>(ev.sampleOffset), clock.peek()));
				}
			},
			[](std::uint32_t) {});
		// 揺れた発音は tick の途中に入るので、並べ直してから同じ位置を 1 つにまとめる
		std::sort(positions.begin(), positions.end());
		positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
		return positions;
	}

	/// @brief triggerPositions() と同じ合図の発音を、tick ごとの (tick の先頭からのサンプル数) の表にしたもの。終わらない曲と区間を使う曲が、再生位置を進めながら位置を作るのに使う
	[[nodiscard]] Playhead::TriggerTable triggerTable(const std::vector<std::vector<SeqEvent>>& trackEvents, const std::string& by) const
	{
		std::set<std::uint32_t> sources;
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			if ((m_tracks[t].name == by || m_tracks[t].group == by) && m_tracks[t].doubleOf < 0)
			{
				sources.insert(static_cast<std::uint32_t>(t));
			}
		}
		Playhead::TriggerTable table;
		for (const auto& list : trackEvents)
		{
			for (const auto& ev : list)
			{
				if (ev.type == SeqEventType::NoteOn && sources.count(ev.track) != 0)
				{
					table[ev.tick].push_back(ev.sampleOffset);
				}
			}
		}
		for (auto& entry : table)
		{
			std::sort(entry.second.begin(), entry.second.end());
		}
		return table;
	}

	using DriverSet = std::array<std::unique_ptr<ChipDriver>, CHIP_KIND_COUNT>;

	/// @brief OPNA、OPM、OPL の Driver に、#fmvoice の音色の表を渡す
	void installFmVoices(ChipKind chip, ChipDriver& driver) const
	{
		if (!m_fmVoices)
		{
			return;
		}
		switch (chip)
		{
		case ChipKind::Opna: static_cast<OpnaDriver&>(driver).setCustomVoices(m_fmVoices); break;
		case ChipKind::Opm: static_cast<OpmDriver&>(driver).setCustomVoices(m_fmVoices); break;
		case ChipKind::Opl:
		case ChipKind::Opl2:
		case ChipKind::Opl3: static_cast<OplDriver&>(driver).setCustomVoices(m_fmVoices); break;
		default: break;
		}
	}

	/// @brief グループのトラックが使うチップの Driver を作り、reset と音色の設定まで済ませる (ChipKind の番号の位置に入る)
	[[nodiscard]] DriverSet makeGroupDrivers(std::size_t group, const std::vector<Placement>& plan) const
	{
		return makeDrivers([&](std::size_t t) { return static_cast<std::size_t>(findGroup(m_tracks[t].group)) == group; }, plan);
	}

	/// @brief 送りのために、トラック 1 本だけを鳴らす Driver を作る
	[[nodiscard]] DriverSet makeTrackDrivers(std::size_t track, const std::vector<Placement>& plan) const
	{
		return makeDrivers([&](std::size_t t) { return t == track; }, plan);
	}

	/// @param include トラック番号を受け取り、そのトラックの Driver を作るかを返す
	template <class Include>
	[[nodiscard]] DriverSet makeDrivers(const Include& include, const std::vector<Placement>& plan) const
	{
		DriverSet drivers;
		SynthDriver* synth = nullptr;
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const TrackSpec& spec = m_tracks[t];
			if (!include(t))
			{
				continue;
			}
			const auto kind = static_cast<std::size_t>(spec.chip);
			if (!drivers[kind])
			{
				switch (spec.chip)
				{
				case ChipKind::Synth:
				{
					auto d = std::make_unique<SynthDriver>(m_options.sampleRate);
					synth = d.get();
					drivers[kind] = std::move(d);
					break;
				}
				case ChipKind::Drums:
					drivers[kind] = std::make_unique<DrumSynthDriver>(m_options.sampleRate);
					break;
				case ChipKind::Sampler:
				{
					auto d = std::make_unique<SamplerDriver>(m_options.sampleRate);
					d->setSoundFont(m_soundFont);
					drivers[kind] = std::move(d);
					break;
				}
				case ChipKind::Opna:
					drivers[kind] = std::make_unique<OpnaDriver>();
					break;
				default:
					drivers[kind] = chip_catalog::makeDriver(catalogKindOf(spec.chip));
					break;
				}
				installFmVoices(spec.chip, *drivers[kind]);
			}
			if (spec.chip == ChipKind::Synth && spec.patch.has_value())
			{
				synth->setPatch(plan[t].channel, *spec.patch);
			}
		}

		for (auto& d : drivers)
		{
			if (d)
			{
				d->reset();
			}
		}
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const TrackSpec& spec = m_tracks[t];
			if (include(t) && spec.dcBlockHz > 0.0)
			{
				drivers[static_cast<std::size_t>(spec.chip)]->setParam(plan[t].channel, chip_param::DC_BLOCK,
					static_cast<int>(std::lround(spec.dcBlockHz * 10.0)), 0);
			}
			if (include(t) && spec.voice >= 0
				&& !(spec.chip == ChipKind::Synth && spec.patch.has_value()))
			{
				drivers[static_cast<std::size_t>(spec.chip)]->setVoice(plan[t].channel, spec.voice);
			}
		}
		for (std::size_t t = 0; t < m_tracks.size(); ++t)
		{
			const TrackSpec& spec = m_tracks[t];
			if (include(t) && spec.chip == ChipKind::Sampler && !spec.sfz.empty())
			{
				static_cast<SamplerDriver*>(drivers[static_cast<std::size_t>(spec.chip)].get())->setInstrument(plan[t].channel, sfzInstrument(spec.sfz));
			}
		}
		return drivers;
	}

	/// @brief 名前の SFZ を出力レートで楽器にする (レートが同じ間は 1 度だけ作る。グループと送りの Driver が同じ楽器を共有する)
	[[nodiscard]] std::shared_ptr<const MultiSampleInstrument> sfzInstrument(const std::string& name) const
	{
		const std::lock_guard<std::mutex> lock(*m_sfzMutex);   // グループは並列に描くので、キャッシュを守る
		const auto built = m_sfzBuilt.find(name);
		if (built != m_sfzBuilt.end() && m_sfzBuiltRate == m_options.sampleRate)
		{
			return built->second;
		}
		if (m_sfzBuiltRate != m_options.sampleRate)
		{
			m_sfzBuilt.clear();
			m_sfzBuiltRate = m_options.sampleRate;
		}
		auto instrument = std::make_shared<const MultiSampleInstrument>(m_sfz.at(name)->buildInstrument(m_options.sampleRate));
		m_sfzBuilt[name] = instrument;
		return instrument;
	}

	/// @brief グループ 1 つを鳴らして、ステレオの音を返す
	/// @details チップごとに自分のネイティブレートで最後まで描き (OPNA は約 998 kHz)、出力レートに落としてから、
	///          チップの並びの順に足す。
	[[nodiscard]] StereoBuffer renderGroup(std::size_t group, const std::vector<SeqEvent>& events,
		const std::vector<Placement>& plan) const
	{
		DriverSet drivers = makeGroupDrivers(group, plan);
		return renderDrivers(drivers, events);
	}

	/// @brief Driver をチップ順に加え、ステレオの音にする
	[[nodiscard]] StereoBuffer renderDrivers(DriverSet& drivers, const std::vector<SeqEvent>& events) const
	{
		StereoBuffer out;
		out.sampleRate = m_options.sampleRate;

		for (std::size_t k = 0; k < drivers.size(); ++k)
		{
			if (!drivers[k])
			{
				continue;
			}
			const std::vector<float> chipOut = renderChip(*drivers[k], static_cast<std::uint32_t>(k), events);
			out.growTo(chipOut.size() / 2);
			for (std::size_t i = 0; i < chipOut.size(); ++i)
			{
				out.samples[i] += chipOut[i];
			}
		}
		return out;
	}

	/// @brief チップ 1 つを、そのネイティブレートの時間軸で最後まで (リリースの尾も含めて) 描き、出力レートで返す
	[[nodiscard]] std::vector<float> renderChip(ChipDriver& driver, std::uint32_t chipIndex,
		const std::vector<SeqEvent>& events) const
	{
		ChipDevice& device = driver.device();
		const std::uint32_t native = device.nativeRate();
		const std::uint32_t outRate = m_options.sampleRate;
		// ネイティブレートが出力より低いチップは、同じフレームを繰り返して出力以上に揃えてから落とす
		const std::uint32_t repeat = (native >= outRate) ? 1u : (outRate + native - 1) / native;
		const std::uint32_t inRate = native * repeat;
		const bool direct = (inRate == outRate);

		TickClock clock(native, TickClock::Rounding::CarryRemainder, initialTempo(), initialTempoMicro());
		BoxDecimatorStereo decimator(inRate, outRate);
		std::vector<float> out;
		std::vector<float> block;
		std::vector<float> held;
		const auto renderFrames = [&](std::uint32_t frames)
		{
			block.resize(static_cast<std::size_t>(frames) * 2);
			device.generate(block.data(), frames);
			if (direct)
			{
				out.insert(out.end(), block.begin(), block.end());
			}
			else if (repeat == 1)
			{
				decimator.push(block.data(), frames, out);
			}
			else
			{
				held.resize(static_cast<std::size_t>(frames) * repeat * 2);
				for (std::size_t i = 0; i < frames; ++i)
				{
					for (std::uint32_t r = 0; r < repeat; ++r)
					{
						held[(i * repeat + r) * 2] = block[i * 2];
						held[(i * repeat + r) * 2 + 1] = block[i * 2 + 1];
					}
				}
				decimator.push(held.data(), static_cast<std::size_t>(frames) * repeat, out);
			}
		};

		playTimelineOffsets(events, m_options.loopCount, clock,
			[chipIndex](const SeqEvent& ev) { return isDelayedFor(ev, chipIndex); },
			[&](const SeqEvent& ev)
			{
				if (ev.chip == chipIndex)
				{
					applySeqEvent(driver, ev);
				}
			},
			renderFrames);

		// 最後のイベントのあとの、リリースの尾
		std::uint64_t tail = static_cast<std::uint64_t>(m_options.tailSeconds * static_cast<double>(native));
		while (tail > 0)
		{
			const auto chunk = static_cast<std::uint32_t>(std::min<std::uint64_t>(tail, 4096));
			renderFrames(chunk);
			tail -= chunk;
		}
		if (!direct)
		{
			decimator.finish(out);
		}
		return out;
	}

	Options m_options;
	std::vector<GroupSpec> m_groups;
	std::vector<TrackSpec> m_tracks;
	std::vector<DuckRule> m_ducks;
	AdaptiveSpec m_adaptive;
	std::shared_ptr<const Sf2File> m_soundFont;
	std::map<std::string, std::shared_ptr<const SfzFile>> m_sfz;
	mutable std::map<std::string, std::shared_ptr<const MultiSampleInstrument>> m_sfzBuilt;
	mutable std::uint32_t m_sfzBuiltRate = 0;
	std::shared_ptr<std::mutex> m_sfzMutex = std::make_shared<std::mutex>();   // shared_ptr にして ModernSong をコピーできるまま保つ
	std::shared_ptr<const Tuning> m_tuning;
	std::shared_ptr<const FmVoiceLibrary> m_fmVoices;
	VariantSpec m_variant;
	std::optional<std::uint32_t> m_variantSeed;
	std::vector<int> m_variantOrder;
	mutable VariantCache m_variantCache; ///< prepare() が resolveVariant() で作る (同じ入力からは同じ中身になる)
};

} // namespace mitiru_mml
