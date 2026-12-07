#pragma once
/// @file ModernSongScript.hpp
/// @brief 現代的な曲を、# で始まる指示の行と MML で書く文書から ModernSong を作る
/// @details 読み取りの前半 (#track の行と、続く MML) は SongText と同じで、ChipSong と同じテキストの形になる。
///          指示の行は MML の外に置くので、MML の文法とは衝突しない。# の行は 1 行で 1 つの指示。
///          # のない行は、直前の #track の MML になる (; で始まる行はコメント)。
///
/// 指示の一覧
///   #tempo 128                           曲のテンポ (MML の T が優先)。小数も書ける (#tempo 159.9744)
///   #meter 7/8*4 5/4*2 3/4               拍子。小節の長さの並び (7/8 が 4 小節、5/4 が 2 小節、そのあと 3/4 がずっと)。#meter 7/8 だけなら全体が 7/8。MML の M7/8 と同じマーカー
///   #dots 2                              付点を 2 つまで数える (C4.. は 7/4 倍)。書かなければ 2 つ目の付点は数えない (従来どおり)
///   #swing 0.62 grid=8                   スウィング。表拍が周期に占める割合 (0.5 でなし、0.667 で 3 連符の跳ね)。grid は 4、8、16
///   #limiter ceiling=-1 release=80 lookahead=3    マスターのリミッター。#limiter off で切る
///   #master gain=-1 width=1.1 monolow=120 drive=3   マスターのゲイン (dB) とステレオ幅。monolow は、これ以下の低域を左右同じにする Hz。drive はサチュレーションの dB
///   #eq low=2 mid=-1 high=1.5 lowfreq=120 midfreq=1000 midq=0.8 highfreq=6000   マスターの 3 バンド EQ (dB)。#eq off で切る
///   #compressor threshold=-18 ratio=2 knee=6 attack=30 release=auto makeup=0   マスターのバスコンプレッサー (リミッターの前)。release は ms か auto (beats= 拍。曲のテンポに合わせる)。#compressor off で切る
///   #reverb type=hall room=0.7 damp=0.4 predelay=20 hpf=150 wet=0.3 width=1   send= のリバーブをステレオにする。type は room、hall、plate。#reverb off で従来のモノラルへ
///   #reverb name=hall2 type=conv preset=hall rt60=2.4 predelay=20 hpf=160 lpf=9000 wet=0.3 duck=-6   名前を付けたリバーブ。send=hall2:35 で選ぶ。type=conv は IR の畳み込み (ir=path.wav か preset=hall|plate|room|spring|box)。名前なしの #reverb と共存する
///   #delay time=375 feedback=0.4 damp=0.3 hpf=120 wet=0.3 pingpong=on    send= のディレイをステレオにする (beats=0.75 なら曲のテンポの四分音符の 0.75 個分)
///   #humanize time=6 vel=10 seed=1       発音の時刻を ±6 ミリ秒、音量を ±10% 揺らす (synth、sampler、drums のトラックだけ)。#humanize off で切る
///   #tail 2.0                            最後のイベントのあとに描く秒数 (#loop が 2 以上なら、最後の周の末尾の休符のあと)
///   #loop 2                              曲を流す回数。2 以上なら 1 周の長さを全グループで揃え、末尾の休符も数える。#loop forever はストリームで終わらずに繰り返す (render() は 1 回)
///   #segment battle start=9 end=17 next=battle,boss layers=drums,bass,lead fade=2   区間 (小節 9 から 17 の手前まで)。ModernSongStream が区間を遷移で切り替える。AdaptiveSegments.hpp
///   #transition from=explore to=battle at=bar entry=start mode=crossfade beats=4   区間のあいだの遷移の規則。at は immediate、beat、bar、end。mode は cut か crossfade
///   #dither on                           16bit への変換でディザを掛ける (既定は on)
///   #rate 48000                          サンプルレート
///   #sf2 path/to/file.sf2                SF2 の読み込み (SF3 と 24bit の SF2 も読める)
///   #sfz name=timpani path=dir/Timpani.sfz   SFZ の読み込み。name を省くとファイル名の拡張子を除いた部分。path= は最後に書き、行末までがパス。
///                                        トラックは chip=sampler sfz=timpani で選ぶ (SFZ を使うトラックの音色は、SFZ が決める)
///   #group bass gain=-2 hpf=40 drive=6 width=0.8 send=hall2:20   グループのゲイン (dB)、ハイパス (Hz)、サチュレーションの dB、ステレオ幅、グループ全体の送り (トラックの send= が同じ名前を書けばトラックが優先)。トラックが書いたグループは自動で作られる
///   #group tape sat=tape drive=8 os=2 wow=12 flutter=4 wander=3 bits=8 srate=11025 revsend=30 revtime=1.2   サチュレーションの型 (tanh tape tube hard fold) とオーバーサンプリング (1 2 4)、
///                                        テープの揺れ (cent。wowrate= flutterrate= wanderrate= は Hz)、ビットクラッシャー (bits は 1〜16 の小数も可、srate は Hz、crushdither=on)、
///                                        逆再生リバーブ (revsend は %、revtime は秒、revdamp は 0〜1)。書いた項目だけが効く
///   #duck target=bass,pad by=kick depth=-9 attack=4 release=180   ダッキング (kick の発音で bass と pad を下げる)
///   #duck target=pad by=drums mode=signal threshold=-30 ratio=8 lowpass=150 release=200   ドラムの音を検出に使うサイドチェーン
///   #track [名前] chip=... voice=... ch=... pan=... vol=... group=... drum=... send=reverb:30,delay:10   トラック (SongText.hpp に書き方の全部)
///   humanize=time:6,vel:10,bias:15 で発音の揺れ、double=12,7,-6,60,150 でトラックの複製 (遅れ ms、デチューン cent、音量 dB、定位、低域のカット Hz)
///   chip は opna、opm、opl、opl2、opl3、sn76489、ay8910、nes、synth、drums、sampler。
///   drums の drum は kick snare hat tom cymbal rim clap openhat kit。rhythm は B S H F Y I のリズム文法。
///   opna は part=ssg で SSG、rhythm でドラム。

#include <mitiru_mml/ModernSong.hpp>
#include <mitiru_mml/SfzDirective.hpp>
#include <mitiru_mml/ReverbDirective.hpp>
#include <mitiru_mml/SongText.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace mitiru_mml
{

/// @brief 文書から ModernSong を作る
class ModernSongScript
{
public:
	/// @brief トラックの send= の宣言 (ModernSong::TrackSpec::sends にも入り、ミックスに効く)
	struct TrackSend
	{
		std::string track;
		std::string effect;     ///< reverb、delay、chorus
		float percent = 0.0f;   ///< 0〜100
	};

	/// @brief 読み取りの結果
	struct ParseResult
	{
		ModernSong song;
		std::vector<TrackSend> sends;                  ///< send= で書かれた送りの一覧 (song のトラックにも入っている)
		/// @brief #group の send= の宣言 (トラックの send= に書いた名前が無ければ、そのグループの全トラックに足される)
		struct GroupSend
		{
			std::string group;
			std::vector<EffectSend> sends;
			int line = 0;
		};
		std::vector<GroupSend> groupSends;
		std::vector<std::string> errors;               ///< 読み取れなかった行 (行番号つき)
		std::vector<std::string> unknownDirectives;    ///< この読み取りが知らない # の行 (ほかの読み取りに渡すために残す)
		std::vector<std::string> warnings;             ///< 読めたが一部を無視した物 (SFZ の対応しない opcode など。行番号つき)
		std::vector<std::string> sfzNames;             ///< #sfz で宣言された名前 (読み込みに失敗した物も含む)
		[[nodiscard]] bool ok() const noexcept
		{
			return errors.empty();
		}
	};

	/// @param text 文書
	/// @param soundFont 先に読み込んだ SF2 (文書の #sf2 が優先)
	/// @param songDirectory #tuning の scl= と kbm= の相対パスを、作業ディレクトリのあとに探す、曲のファイルの置き場
	[[nodiscard]] static ParseResult parse(std::string_view text, std::shared_ptr<const Sf2File> soundFont = nullptr,
		std::string_view songDirectory = {})
	{
		ParseResult result;
		if (soundFont)
		{
			result.song.setSoundFont(std::move(soundFont));
		}

		SongTextResult read = SongText::parse(text, songDirectory);
		result.errors = std::move(read.errors);
		result.song.setTuning(read.tuning);
		if (!read.fmVoices.empty())
		{
			result.song.setFmVoices(read.fmVoices.library());
		}
		for (const auto& directive : read.directives)
		{
			handleDirective(result, directive.text, directive.line, directive.indent);
		}
		checkGroupSends(result);
		if (read.variant.defined)
		{
			result.song.setVariant(read.variant);
		}
		// #part の中の同じ名前のトラックは、部品ごとの MML を持つ 1 本のトラックにまとめる
		std::vector<ModernSong::TrackSpec> specs;
		std::map<std::string, std::size_t> partTrackIndex;
		for (const AdaptiveSpec::Problem& problem : result.song.adaptive().check(MeterMap(result.song.options().meters)))
		{
			result.errors.push_back(where(problem.line) + problem.text);
		}
		for (const auto& decl : read.tracks)
		{
			if (!decl.sfz.empty() && std::find(result.sfzNames.begin(), result.sfzNames.end(), decl.sfz) == result.sfzNames.end())
			{
				result.errors.push_back(SongProblem{decl.line, decl.sfzColumn,
					"sfz '" + decl.sfz + "' は #sfz で宣言されていません (#sfz name=" + decl.sfz + " path=... を書きます)"}.text());
			}
			std::size_t index = specs.size();
			if (decl.part >= 0)
			{
				const auto found = partTrackIndex.find(decl.name);
				if (found != partTrackIndex.end())
				{
					index = found->second;
				}
			}
			if (index == specs.size())
			{
				ModernSong::TrackSpec spec = toTrackSpec(decl, groupSendsOf(result, decl.group));
				if (decl.part >= 0)
				{
					spec.mml.clear();
					spec.partMml.assign(read.variant.parts.size(), std::string());
					partTrackIndex[decl.name] = index;
				}
				specs.push_back(std::move(spec));
				for (const auto& send : decl.sends)
				{
					result.sends.push_back({decl.name, send.effect, send.percent});
				}
			}
			if (decl.part >= 0)
			{
				specs[index].partMml[static_cast<std::size_t>(decl.part)] = decl.mml;
			}
		}
		for (ModernSong::TrackSpec& spec : specs)
		{
			result.song.addTrack(spec);
		}
		return result;
	}

private:
	using Args = std::map<std::string, std::string>;

	static std::string where(int lineNo)
	{
		return SongText::prefix(lineNo);
	}

	static std::string trim(const std::string& s)
	{
		std::size_t a = 0;
		std::size_t b = s.size();
		while (a < b && std::isspace(static_cast<unsigned char>(s[a])) != 0) ++a;
		while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])) != 0) --b;
		return s.substr(a, b - a);
	}

	static std::string lower(std::string s)
	{
		for (char& c : s)
		{
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return s;
	}

	static std::vector<std::string> splitWords(const std::string& s)
	{
		std::vector<std::string> words;
		std::istringstream in(s);
		std::string w;
		while (in >> w)
		{
			words.push_back(w);
		}
		return words;
	}

	static std::vector<std::string> splitComma(const std::string& s)
	{
		std::vector<std::string> parts;
		std::string cur;
		for (const char c : s)
		{
			if (c == ',')
			{
				if (!cur.empty()) parts.push_back(cur);
				cur.clear();
			}
			else
			{
				cur += c;
			}
		}
		if (!cur.empty()) parts.push_back(cur);
		return parts;
	}

	static bool toFloat(const std::string& s, float& out)
	{
		char* end = nullptr;
		const float v = std::strtof(s.c_str(), &end);
		if (end == s.c_str() || *end != '\0')
		{
			return false;
		}
		out = v;
		return true;
	}

	static bool toInt(const std::string& s, int& out)
	{
		char* end = nullptr;
		const long v = std::strtol(s.c_str(), &end, 10);
		if (end == s.c_str() || *end != '\0')
		{
			return false;
		}
		out = static_cast<int>(v);
		return true;
	}

	/// @brief key=value の語を map にし、= の無い語は positional に入れる
	static Args parseArgs(const std::vector<std::string>& words, std::size_t from, std::vector<std::string>& positional)
	{
		Args args;
		for (std::size_t i = from; i < words.size(); ++i)
		{
			const auto eq = words[i].find('=');
			if (eq == std::string::npos)
			{
				positional.push_back(words[i]);
			}
			else
			{
				args[lower(words[i].substr(0, eq))] = words[i].substr(eq + 1);
			}
		}
		return args;
	}

	/// @brief 数値の引数を読む。無ければ何もしない。読めなければ errors に積む
	static void number(const Args& args, const char* key, float& target, ParseResult& r, int lineNo)
	{
		const auto it = args.find(key);
		if (it == args.end())
		{
			return;
		}
		if (!toFloat(it->second, target))
		{
			r.errors.push_back(where(lineNo) + "'" + key + "' は数で書きます ('" + it->second + "' は読めません)");
		}
	}

	/// @brief グループの send= を、書かれた順に重ねた一覧 (同じ送り先は、あとの行が前の行を置き換える)
	static std::vector<EffectSend> groupSendsOf(const ParseResult& r, const std::string& group)
	{
		std::vector<EffectSend> merged;
		for (const ParseResult::GroupSend& g : r.groupSends)
		{
			if (g.group != group)
			{
				continue;
			}
			for (const EffectSend& send : g.sends)
			{
				const auto same = std::find_if(merged.begin(), merged.end(), [&](const EffectSend& e) { return e.effect == send.effect; });
				if (same != merged.end())
				{
					*same = send;
				}
				else
				{
					merged.push_back(send);
				}
			}
		}
		return merged;
	}

	/// @brief #group の send= の送り先が、reverb、delay、chorus か、名前付きの #reverb のどれかか調べる
	static void checkGroupSends(ParseResult& r)
	{
		const auto& named = r.song.options().namedReverbs;
		for (const ParseResult::GroupSend& g : r.groupSends)
		{
			for (const EffectSend& send : g.sends)
			{
				const bool known = send_names::isBuiltInEffect(send.effect)
					|| std::any_of(named.begin(), named.end(), [&](const NamedReverbSettings& n) { return n.name == send.effect; });
				if (!known)
				{
					r.errors.push_back(where(g.line) + "#group " + g.group + " の send= の送り先 '" + send.effect
						+ "' は使えません (reverb、delay、chorus、または #reverb name= で付けた名前)");
				}
			}
		}
	}

	/// @brief SongText の宣言を ModernSong のトラックにする
	/// @param groupSends トラックのグループの send=。トラックが同じ送り先を書いていれば、トラックの量が優先
	static ModernSong::TrackSpec toTrackSpec(const ChipTrackDecl& decl, const std::vector<EffectSend>& groupSends)
	{
		ModernSong::TrackSpec spec;
		spec.name = decl.name;
		spec.group = decl.group;
		spec.rhythm = decl.rhythm;
		spec.swing = decl.swing;
		spec.mml = decl.mml;
		spec.channel = decl.channel;
		spec.pan = decl.pan;
		spec.volume = decl.volume;
		spec.samplerMods = decl.mods;
		spec.sfz = decl.sfz;
		spec.humanize = decl.humanize;
		spec.doubling = decl.doubling;
		spec.tuned = decl.tuned;
		spec.dcBlockHz = decl.dcBlockHz;
		const auto addSend = [&spec](const EffectSend& send)
		{
			if (!send_names::isBuiltInEffect(send.effect))
			{
				spec.namedSends.push_back({send.effect, send.percent / 100.0f});
				return;
			}
			const std::size_t effect = send.effect == "reverb" ? SendBus::REVERB : send.effect == "delay" ? SendBus::DELAY : SendBus::CHORUS;
			spec.sends[effect] = send.percent / 100.0f;
		};
		for (const EffectSend& send : groupSends)
		{
			const bool written = std::any_of(decl.sends.begin(), decl.sends.end(), [&](const EffectSend& e) { return e.effect == send.effect; });
			if (!written)
			{
				addSend(send);
			}
		}
		for (const EffectSend& send : decl.sends)
		{
			addSend(send);
		}
		switch (decl.kind)
		{
		case ChipKind::Synth:
			spec.chip = ModernSong::ChipKind::Synth;
			spec.voice = decl.voiceGiven ? decl.voice : 0;
			break;
		case ChipKind::Drums:
			spec.chip = ModernSong::ChipKind::Drums;
			spec.drum = decl.drum;
			break;
		case ChipKind::Sampler:
			spec.chip = ModernSong::ChipKind::Sampler;
			spec.voice = decl.voiceGiven ? decl.voice : -1;
			spec.drum = decl.percussion ? 0 : -1;
			break;
		case ChipKind::OpnaFm:
			spec.chip = ModernSong::ChipKind::Opna;
			spec.voice = decl.voiceGiven ? decl.voice : 0;
			break;
		case ChipKind::OpnaSsg:
			spec.chip = ModernSong::ChipKind::Opna;
			spec.ssg = true;
			spec.voice = decl.voiceGiven ? decl.voice : -1;
			break;
		case ChipKind::OpnaRhythm:
			spec.chip = ModernSong::ChipKind::Opna;
			spec.voice = 0;
			break;
		case ChipKind::Opm: spec.chip = ModernSong::ChipKind::Opm; spec.voice = decl.voice; break;
		case ChipKind::Opl: spec.chip = ModernSong::ChipKind::Opl; spec.voice = decl.voice; break;
		case ChipKind::Opl2: spec.chip = ModernSong::ChipKind::Opl2; spec.voice = decl.voice; break;
		case ChipKind::Opl3: spec.chip = ModernSong::ChipKind::Opl3; spec.voice = decl.voice; break;
		case ChipKind::Sn76489: spec.chip = ModernSong::ChipKind::Sn76489; spec.voice = decl.voice; break;
		case ChipKind::Ay8910: spec.chip = ModernSong::ChipKind::Ay8910; spec.voice = decl.voice; break;
		case ChipKind::Nes: spec.chip = ModernSong::ChipKind::Nes; spec.voice = decl.voice; break;
		case ChipKind::GameBoy: spec.chip = ModernSong::ChipKind::GameBoy; spec.voice = decl.voice; break;
		case ChipKind::Scc: spec.chip = ModernSong::ChipKind::Scc; spec.voice = decl.voice; break;
		case ChipKind::Sid: spec.chip = ModernSong::ChipKind::Sid; spec.voice = decl.voice; break;
		case ChipKind::Sid8580: spec.chip = ModernSong::ChipKind::Sid8580; spec.voice = decl.voice; break;
		}
		return spec;
	}

	/// @brief #sfz の行を読んで SFZ を読み込み、ModernSong に名前をつけて渡す
	static void handleSfz(ParseResult& r, const std::string& line, int lineNo, int indent)
	{
		const SfzDirective read = parseSfzDirective(line, lineNo, indent);
		for (const SongProblem& problem : read.problems)
		{
			r.errors.push_back(problem.text());
		}
		if (!read.problems.empty())
		{
			if (!read.name.empty())
			{
				r.sfzNames.push_back(read.name);
			}
			return;
		}
		if (std::find(r.sfzNames.begin(), r.sfzNames.end(), read.name) != r.sfzNames.end())
		{
			r.errors.push_back(SongProblem{lineNo, read.nameColumn, "#sfz の名前 '" + read.name + "' は、すでに使われています"}.text());
			return;
		}
		r.sfzNames.push_back(read.name);
		auto sfz = std::make_shared<SfzFile>();
		if (!sfz->loadFile(read.path))
		{
			r.errors.push_back(SongProblem{lineNo, read.pathColumn, "SFZ '" + read.path + "' を読めません ("
				+ (sfz->error().empty() ? std::string("region が 1 つもありません") : sfz->error()) + ")"}.text());
			return;
		}
		for (const std::string& warning : sfz->warnings())
		{
			r.warnings.push_back(SongProblem{lineNo, read.pathColumn, "SFZ '" + read.name + "': " + warning}.text());
		}
		r.song.setSfz(read.name, std::move(sfz));
	}

	static void handleDirective(ParseResult& r, const std::string& line, int lineNo, int indent = 0)
	{
		const auto words = splitWords(line.substr(1));
		if (words.empty())
		{
			r.errors.push_back(where(lineNo) + "# のあとに指示の名前が要ります");
			return;
		}
		const std::string name = lower(words[0]);
		std::vector<std::string> positional;
		const Args args = parseArgs(words, 1, positional);
		ModernSong::Options& opt = r.song.options();

		const auto firstNumber = [&](float& target)
		{
			if (positional.empty() || !toFloat(positional[0], target))
			{
				r.errors.push_back(where(lineNo) + "#" + name + " には数が要ります");
			}
		};

		if (name == "tempo")
		{
			float v = 0.0f;
			firstNumber(v);
			opt.tempo = static_cast<int>(v);
			opt.tempoMicro = 0;
			if (!positional.empty())
			{
				// 小数は文字列から読む (float にすると 159.9744 の下の桁が落ちる)
				const double exact = std::strtod(positional[0].c_str(), nullptr);
				const double whole = std::floor(exact);
				opt.tempo = static_cast<int>(whole);
				opt.tempoMicro = static_cast<int>(std::llround((exact - whole) * 1.0e6));
				if (opt.tempoMicro >= 1000000)
				{
					opt.tempoMicro = 0;
					++opt.tempo;
				}
			}
		}
		else if (name == "meter")
		{
			handleMeter(r, positional, lineNo);
		}
		else if (name == "dots")
		{
			int dots = 1;
			if (positional.empty() || !toInt(positional[0], dots) || (dots != 1 && dots != 2))
			{
				r.errors.push_back(where(lineNo) + "#dots には 1 か 2 を書きます (2 で付点を 2 つまで数えます)");
			}
			else
			{
				opt.doubleDots = (dots == 2);
			}
		}
		else if (name == "swing")
		{
			float v = 0.5f;
			firstNumber(v);
			opt.swingRatio = (v > 1.0f) ? v / 100.0f : v;
			float grid = 8.0f;
			number(args, "grid", grid, r, lineNo);
			opt.swingGrid = static_cast<int>(grid);
		}
		else if (name == "limiter")
		{
			if (!positional.empty() && lower(positional[0]) == "off")
			{
				opt.limiter = false;
				return;
			}
			opt.limiter = true;
			number(args, "ceiling", opt.limit.ceilingDb, r, lineNo);
			number(args, "release", opt.limit.releaseMs, r, lineNo);
			number(args, "lookahead", opt.limit.lookaheadMs, r, lineNo);
		}
		else if (name == "master")
		{
			number(args, "gain", opt.masterGainDb, r, lineNo);
			number(args, "width", opt.stereoWidth, r, lineNo);
			handleMasterFx(r, args, lineNo);
		}
		else if (name == "tail")
		{
			float v = 0.0f;
			firstNumber(v);
			opt.tailSeconds = static_cast<double>(v);
		}
		else if (name == "loop")
		{
			if (!positional.empty() && lower(positional[0]) == "forever")
			{
				opt.loopCount = LOOP_FOREVER;
				return;
			}
			float v = 1.0f;
			firstNumber(v);
			opt.loopCount = std::max(1, static_cast<int>(v));
		}
		else if (name == "segment" || name == "transition")
		{
			for (const AdaptiveMessage& message : parseAdaptiveDirective(splitWords(line), r.song.adaptive(), lineNo))
			{
				r.errors.push_back(where(lineNo) + message.text);
			}
		}
		else if (name == "dither")
		{
			opt.dither = positional.empty() || lower(positional[0]) != "off";
		}
		else if (name == "rate")
		{
			float v = 44100.0f;
			firstNumber(v);
			opt.sampleRate = static_cast<std::uint32_t>(std::max(8000.0f, v));
		}
		else if (name == "sf2")
		{
			const std::string path = trim(line.substr(line.find(words[0]) + words[0].size()));
			auto sf = std::make_shared<Sf2File>();
			if (sf->loadFile(path))
			{
				r.song.setSoundFont(std::move(sf));
			}
			else
			{
				r.errors.push_back(where(lineNo) + "SF2 '" + path + "' を読めません (" + sf->error() + ")");
			}
		}
		else if (name == "sfz")
		{
			handleSfz(r, line, lineNo, indent);
		}
		else if (name == "group")
		{
			ModernSong::GroupSpec g;
			if (positional.empty())
			{
				r.errors.push_back(where(lineNo) + "#group には名前が要ります");
				return;
			}
			// 同じグループを何行かに分けて書いたときは、hpf、drive、width はあとの行が書いた項目だけを変える。
			// gain は従来どおり、書かない行で 0 dB に戻る (新しい項目を使わない曲の出力を変えないため)
			for (const ModernSong::GroupSpec& existing : r.song.groups())
			{
				if (existing.name == positional[0])
				{
					g = existing;
					g.gainDb = 0.0f;
				}
			}
			g.name = positional[0];
			number(args, "gain", g.gainDb, r, lineNo);
			ranged(args, "hpf", g.hpfHz, 0.0f, 2000.0f, r, lineNo);
			if (const auto drive = optionalRanged(args, "drive", -24.0f, 48.0f, r, lineNo))
			{
				g.driveDb = drive;
			}
			if (const auto width = optionalRanged(args, "width", 0.0f, 4.0f, r, lineNo))
			{
				g.width = width;
			}
			if (const auto sendArg = args.find("send"); sendArg != args.end())
			{
				ParseResult::GroupSend groupSend;
				groupSend.group = g.name;
				groupSend.line = lineNo;
				for (const SongProblem& problem : SongText::parseSends(sendArg->second, groupSend.sends, lineNo, 0))
				{
					r.errors.push_back(problem.text());
				}
				r.groupSends.push_back(std::move(groupSend));
			}
			for (const auto& [key, value] : args)
			{
				if (!isGroupLofiKey(key))
				{
					continue;
				}
				std::string message;
				applyGroupLofiWord(key, value, g.lofi, message);
				if (!message.empty())
				{
					r.errors.push_back(where(lineNo) + message);
				}
			}
			for (const std::string& message : checkGroupLofi(g.lofi, g.driveDb.has_value()))
			{
				r.errors.push_back(where(lineNo) + message);
			}
			r.song.addGroup(g);
		}
		else if (name == "duck")
		{
			handleDuck(r, args, lineNo);
		}
		else if (name == "eq")
		{
			handleEq(r, args, positional, lineNo);
		}
		else if (name == "compressor")
		{
			handleCompressor(r, args, positional, lineNo);
		}
		else if (name == "reverb")
		{
			std::vector<std::string> full(words);
			full[0] = "#" + words[0];
			const ReverbDirective parsed = ReverbDirectiveParser::parse(full);
			if (parsed.kind == ReverbDirective::Kind::Named)
			{
				handleNamedReverb(r, parsed, lineNo);
			}
			else
			{
				handleReverb(r, args, positional, lineNo);
			}
		}
		else if (name == "delay")
		{
			handleDelay(r, args, positional, lineNo);
		}
		else if (name == "humanize")
		{
			const HumanizeParse parsed = parseHumanizeDirective(std::vector<std::string>(words.begin() + 1, words.end()), opt.humanize);
			for (const std::string& message : parsed.messages)
			{
				r.errors.push_back(where(lineNo) + message);
			}
		}
		else
		{
			r.unknownDirectives.push_back(line);
		}
	}

	/// @brief #meter。小節の長さの並びを Options::meters にする。最後の拍子は曲の終わりまで続く
	static void handleMeter(ParseResult& r, const std::vector<std::string>& positional, int lineNo)
	{
		if (positional.empty())
		{
			r.errors.push_back(where(lineNo) + "#meter には 7/8 のような拍子が要ります (7/8*4 5/4*2 3/4 のように並べられます)");
			return;
		}
		std::vector<MeterMark> marks;
		std::int64_t tick = 0;
		for (std::size_t i = 0; i < positional.size(); ++i)
		{
			std::int64_t barTicks = 0;
			std::int64_t count = 0;
			const std::string problem = parseMeterWord(positional[i], barTicks, count);
			if (!problem.empty())
			{
				r.errors.push_back(where(lineNo) + problem);
				return;
			}
			if (count == 0 && i + 1 < positional.size())
			{
				r.errors.push_back(where(lineNo) + "'" + positional[i] + "' に小節の数がありません (最後の拍子以外は 7/8*4 のように * で小節の数を書きます)");
				return;
			}
			marks.push_back({tick, barTicks});
			tick += barTicks * std::max<std::int64_t>(count, 1);
		}
		r.song.options().meters = std::move(marks);
	}

	/// @brief 範囲のある数の引数を読む。無ければ何もしない。範囲の外は errors に積んで、値は変えない
	static void ranged(const Args& args, const char* key, float& target, float low, float high, ParseResult& r, int lineNo)
	{
		float v = target;
		const std::size_t before = r.errors.size();
		number(args, key, v, r, lineNo);
		if (r.errors.size() != before || args.find(key) == args.end())
		{
			return;
		}
		if (!(v >= low && v <= high))
		{
			r.errors.push_back(where(lineNo) + "'" + key + "' は " + std::to_string(low) + " 以上 " + std::to_string(high) + " 以下で書きます");
			return;
		}
		target = v;
	}

	/// @brief 範囲のある数の引数を読んで返す。無いか、読めないか、範囲の外なら空
	static std::optional<float> optionalRanged(const Args& args, const char* key, float low, float high, ParseResult& r, int lineNo)
	{
		if (args.find(key) == args.end())
		{
			return std::nullopt;
		}
		float v = 0.0f;
		const std::size_t before = r.errors.size();
		ranged(args, key, v, low, high, r, lineNo);
		if (r.errors.size() != before)
		{
			return std::nullopt;
		}
		return v;
	}

	/// @brief on か off の引数を読む。無ければ何もしない
	static void flag(const Args& args, const char* key, bool& target, ParseResult& r, int lineNo)
	{
		const auto it = args.find(key);
		if (it == args.end())
		{
			return;
		}
		const std::string v = lower(it->second);
		if (v == "on")
		{
			target = true;
		}
		else if (v == "off")
		{
			target = false;
		}
		else
		{
			r.errors.push_back(where(lineNo) + "'" + key + "' は on か off で書きます ('" + it->second + "' は読めません)");
		}
	}

	static void rejectKeys(const Args& args, std::initializer_list<const char*> keys, const char* why, ParseResult& r, int lineNo)
	{
		for (const char* key : keys)
		{
			if (args.find(key) != args.end())
			{
				r.errors.push_back(where(lineNo) + "'" + key + "' は " + why + " では使えません");
			}
		}
	}

	/// @brief #master の monolow= (低域をモノラルにする境目の Hz) と drive= (サチュレーションの dB)
	static void handleMasterFx(ParseResult& r, const Args& args, int lineNo)
	{
		MasterFxSettings& fx = r.song.options().masterFx;
		if (const auto hz = optionalRanged(args, "monolow", 20.0f, 500.0f, r, lineNo))
		{
			fx.monoLowHz = hz;
		}
		if (const auto db = optionalRanged(args, "drive", -24.0f, 48.0f, r, lineNo))
		{
			fx.driveDb = db;
		}
	}

	/// @brief #eq。書いた行はマスターの EQ を有効にする。#eq off で切る
	static void handleEq(ParseResult& r, const Args& args, const std::vector<std::string>& positional, int lineNo)
	{
		MasterFxSettings& fx = r.song.options().masterFx;
		if (!positional.empty() && lower(positional[0]) == "off")
		{
			fx.eq.reset();
			return;
		}
		EqSettings s;
		ranged(args, "low", s.lowDb, -24.0f, 24.0f, r, lineNo);
		ranged(args, "mid", s.midDb, -24.0f, 24.0f, r, lineNo);
		ranged(args, "high", s.highDb, -24.0f, 24.0f, r, lineNo);
		ranged(args, "lowfreq", s.lowHz, 20.0f, 1000.0f, r, lineNo);
		ranged(args, "midfreq", s.midHz, 100.0f, 10000.0f, r, lineNo);
		ranged(args, "midq", s.midQ, 0.1f, 10.0f, r, lineNo);
		ranged(args, "highfreq", s.highHz, 1000.0f, 20000.0f, r, lineNo);
		fx.eq = s;
	}

	/// @brief #compressor。書いた行はマスターのバスコンプレッサーを有効にする。#compressor off で切る
	static void handleCompressor(ParseResult& r, const Args& args, const std::vector<std::string>& positional, int lineNo)
	{
		MasterFxSettings& fx = r.song.options().masterFx;
		if (!positional.empty() && lower(positional[0]) == "off")
		{
			fx.compressor.reset();
			return;
		}
		BusCompressorSettings s;
		ranged(args, "threshold", s.thresholdDb, -60.0f, 0.0f, r, lineNo);
		ranged(args, "ratio", s.ratio, 1.0f, 20.0f, r, lineNo);
		ranged(args, "knee", s.kneeDb, 0.0f, 24.0f, r, lineNo);
		ranged(args, "attack", s.attackMs, 0.1f, 500.0f, r, lineNo);
		ranged(args, "beats", s.releaseBeats, 0.05f, 8.0f, r, lineNo);
		ranged(args, "makeup", s.makeupDb, -12.0f, 24.0f, r, lineNo);
		const auto release = args.find("release");
		if (release != args.end())
		{
			if (lower(release->second) == "auto")
			{
				s.releaseMs = 0.0f;
			}
			else
			{
				ranged(args, "release", s.releaseMs, 1.0f, 5000.0f, r, lineNo);
			}
		}
		fx.compressor = s;
	}

	/// @brief #reverb。書いた行は send= の reverb をステレオにする。stereo=off なら従来のモノラルのまま room、damp、wet だけ変える
	static void handleReverb(ParseResult& r, const Args& args, const std::vector<std::string>& positional, int lineNo)
	{
		ModernSong::Options& opt = r.song.options();
		if (!positional.empty() && lower(positional[0]) == "off")
		{
			opt.stereoReverb.reset();
			opt.sendReverb = Reverb();
			return;
		}
		bool stereo = true;
		flag(args, "stereo", stereo, r, lineNo);
		if (!stereo)
		{
			rejectKeys(args, {"type", "predelay", "hpf", "width"}, "stereo=off", r, lineNo);
			opt.stereoReverb.reset();
			float room = 0.6f;
			float damp = 0.5f;
			float wet = 0.28f;
			ranged(args, "room", room, 0.0f, 1.0f, r, lineNo);
			ranged(args, "damp", damp, 0.0f, 1.0f, r, lineNo);
			ranged(args, "wet", wet, 0.0f, 1.0f, r, lineNo);
			opt.sendReverb.setRoomSize(room).setDamping(damp).setWet(wet);
			return;
		}
		ReverbType type = ReverbType::Room;
		const auto typeArg = args.find("type");
		if (typeArg != args.end())
		{
			const std::string v = lower(typeArg->second);
			if (v == "room") type = ReverbType::Room;
			else if (v == "hall") type = ReverbType::Hall;
			else if (v == "plate") type = ReverbType::Plate;
			else r.errors.push_back(where(lineNo) + "'type' は room、hall、plate のどれかで書きます ('" + typeArg->second + "' は読めません)");
		}
		StereoReverbSettings s = StereoReverbSettings::preset(type);
		ranged(args, "room", s.room, 0.0f, 1.0f, r, lineNo);
		ranged(args, "damp", s.damp, 0.0f, 1.0f, r, lineNo);
		ranged(args, "predelay", s.predelayMs, 0.0f, 500.0f, r, lineNo);
		ranged(args, "hpf", s.hpfHz, 0.0f, 2000.0f, r, lineNo);
		ranged(args, "wet", s.wet, 0.0f, 1.0f, r, lineNo);
		ranged(args, "width", s.width, 0.0f, 1.0f, r, lineNo);
		opt.stereoReverb = s;
	}

	/// @brief 名前付きの #reverb。読み取りの問題と、ir= のファイルの読み込みの失敗を errors に積む。問題が無ければ Options::namedReverbs に足す
	static void handleNamedReverb(ParseResult& r, const ReverbDirective& parsed, int lineNo)
	{
		const std::size_t before = r.errors.size();
		for (const ReverbDirective::Message& message : parsed.messages)
		{
			r.errors.push_back(where(lineNo) + message.text);
		}
		NamedReverbSettings settings = parsed.settings;
		auto& list = r.song.options().namedReverbs;
		if (r.errors.size() == before && std::any_of(list.begin(), list.end(), [&](const NamedReverbSettings& n) { return n.name == settings.name; }))
		{
			r.errors.push_back(where(lineNo) + "名前 '" + settings.name + "' の #reverb が 2 回書かれています");
		}
		if (r.errors.size() == before && settings.engine == ReverbEngine::Convolution && !settings.irPath.empty())
		{
			auto ir = std::make_shared<ImpulseResponse>();
			std::string error;
			if (IrFile::readWavFile(settings.irPath, *ir, error))
			{
				settings.ir = std::move(ir);
			}
			else
			{
				r.errors.push_back(where(lineNo) + "IR '" + settings.irPath + "' を読めません (" + error + ")");
			}
		}
		if (r.errors.size() == before)
		{
			list.push_back(std::move(settings));
		}
	}

	/// @brief #delay。書いた行は send= の delay をステレオにする。stereo=off なら従来のモノラルのまま time、feedback、wet だけ変える
	static void handleDelay(ParseResult& r, const Args& args, const std::vector<std::string>& positional, int lineNo)
	{
		ModernSong::Options& opt = r.song.options();
		if (!positional.empty() && lower(positional[0]) == "off")
		{
			opt.stereoDelay.reset();
			opt.sendDelay = Delay();
			return;
		}
		bool stereo = true;
		flag(args, "stereo", stereo, r, lineNo);
		StereoDelaySettings s;
		ranged(args, "time", s.timeMs, 1.0f, 4000.0f, r, lineNo);
		ranged(args, "beats", s.beats, 0.0f, 16.0f, r, lineNo);
		ranged(args, "feedback", s.feedback, 0.0f, 0.95f, r, lineNo);
		ranged(args, "damp", s.damp, 0.0f, 1.0f, r, lineNo);
		ranged(args, "hpf", s.hpfHz, 0.0f, 2000.0f, r, lineNo);
		ranged(args, "wet", s.wet, 0.0f, 1.0f, r, lineNo);
		flag(args, "pingpong", s.pingPong, r, lineNo);
		if (!stereo)
		{
			rejectKeys(args, {"beats", "damp", "hpf", "pingpong"}, "stereo=off", r, lineNo);
			opt.stereoDelay.reset();
			opt.sendDelay.setTime(s.timeMs * 0.001f).setFeedback(s.feedback).setWet(s.wet);
			return;
		}
		opt.stereoDelay = s;
	}

	static void handleDuck(ParseResult& r, const Args& args, int lineNo)
	{
		ModernSong::DuckRule rule;
		const auto target = args.find("target");
		const auto by = args.find("by");
		if (target == args.end() || by == args.end())
		{
			r.errors.push_back(where(lineNo) + "#duck には target= と by= が要ります");
			return;
		}
		rule.targets = splitComma(target->second);
		rule.by = by->second;
		number(args, "depth", rule.duck.depthDb, r, lineNo);
		number(args, "attack", rule.duck.attackMs, r, lineNo);
		number(args, "hold", rule.duck.holdMs, r, lineNo);
		number(args, "release", rule.duck.releaseMs, r, lineNo);
		const auto mode = args.find("mode");
		rule.signal = (mode != args.end() && lower(mode->second) == "signal");
		number(args, "threshold", rule.sidechain.thresholdDb, r, lineNo);
		number(args, "ratio", rule.sidechain.ratio, r, lineNo);
		number(args, "lowpass", rule.sidechain.keyLowPassHz, r, lineNo);
		rule.sidechain.attackMs = rule.duck.attackMs;
		rule.sidechain.releaseMs = rule.duck.releaseMs;
		r.song.addDuck(rule);
	}
};

} // namespace mitiru_mml
