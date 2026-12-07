# MitiruMML - Claude Configuration

## Project Overview
MitiruMML は YM2608 (OPNA) FM音源エミュレーションベースの MML 音楽エンジン。
MitiruEngine の git submodule として `external/mml/` に配置される。

## 依存関係
```
MitiruEngine (親)
├── external/sgc/  ← ShiggyGameCore (submodule)
└── external/mml/  ← MitiruMML (このプロジェクト, submodule)
    └── external/ymfm/ ← ymfm YM2608エミュレータ (submodule, BSD-3)
```

- **上位**: MitiruEngine が依存する（MitiruMML は MitiruEngine に依存しない）
- **下位**: ymfm (YM2608チップエミュレーション)
- **SGC**: ShiggyGameCore には依存しない（完全独立）

## Language & Standard
- **C++20** / header-only + ymfm static library
- コンパイラ: MSVC 2022, GCC 12+, Clang 15+

## Build
```bash
cmake --preset default
cmake --build build --config Debug
ctest --test-dir build -C Debug
```

## Directory Structure
```
MitiruMML/
├── include/mitiru_mml/
│   ├── MmlTypes.hpp         — 共通型定義
│   ├── MmlParser.hpp        — MMLテキストパーサー
│   ├── Synthesizer.hpp      — ソフトウェア波形合成（旧方式、後方互換）
│   ├── Track.hpp            — トラック状態管理
│   ├── Sequencer.hpp        — ソフトウェアシーケンサー（旧方式）
│   ├── ChipDevice.hpp       — チップの口 層1: レジスタ書き込みとサンプル生成だけの Device
│   ├── ChipDriver.hpp       — チップの口 層2: 音符やイベントをレジスタ書き込みに変える Driver
│   ├── OpnaDevice.hpp       — YM2608 の Device（ymfm を包む）
│   ├── OpnaDriver.hpp       — YM2608 の Driver（FMドラム合成含む。ChipDriver を実装）
│   ├── OpnaVoice.hpp        — OPNA の FM 音色データ型
│   ├── Timeline.hpp         — チップ非依存のイベント、安定な並び、整数の時間軸（TickClock）
│   ├── MmlEventBuilder.hpp  — MML コマンド列 → チップ非依存のイベント
│   ├── MultiChipSequencer.hpp — 複数チップを同じ時間軸で鳴らし float ステレオで返す
│   ├── BoxDecimator.hpp     — 箱型フィルターの流し込み式デシメーター
│   ├── StereoBuffer.hpp     — float ステレオのバッファ
│   ├── OpmDevice/OpmDriver/OpmPresets.hpp — YM2151 (OPM)。FM 8ch、手で作ったプリセット 8 種
│   ├── OplDevice/OplDriver/OplPresets.hpp — YM3526、YM3812、YMF262 (OPL 系)。2 オペレーター FM、プリセット 8 種
│   ├── Sn76489Device/Sn76489Driver.hpp — SN76489 (emu76489、MIT)。矩形波 3 声とノイズ
│   ├── Ay8910Device/Ay8910Driver.hpp — AY-3-8910 / YM2149 (ymfm)。矩形波 3 声、ノイズ、エンベロープ
│   ├── NesApuDevice/NesApuDriver.hpp — NES の APU (vgsound_emu、zlib)。矩形波 2、三角波、ノイズ (DPCM は無音)
│   ├── GbApuDevice/GbApuDriver.hpp — Game Boy の APU (自前の実装)。矩形波 2 (スイープ)、波形メモリ、ノイズ。ネイティブレート 2097152 Hz
│   ├── SccDevice/SccDriver.hpp — Konami SCC / SCC+ (自前の実装)。8bit × 32 点の波形 5 声。ネイティブレート 3579545 Hz で、変わる点まで同じ値を詰めて生成する
│   ├── SidDevice/SidDriver.hpp — MOS 6581 / 8580 SID (自前の実装)。3 声、ADSR、リングモジュレーション、シンク、フィルター。ネイティブレートはクロックの 1/4
│   ├── DcBlocker.hpp        — 矩形波チップの直流除去
│   ├── ChipCatalog.hpp      — チップの種類、名前、音色、チャンネルの表と、古いチップの Driver の工場
│   ├── SongText.hpp         — 曲のテキスト (`#track` の行と # の指示) の読み取り。ChipSong と ModernSongScript が共有
│   ├── SongDefinitions.hpp  — `#let` の変数と `#macro` のマクロ (引数つき)、整数の式の定義と展開 (MML をパーサーへ渡す前の文字列の置き換え)
│   ├── SongLint.hpp         — 曲のテキストの検査 (音域外、音量の飽和、ループ点、未定義のマクロと変数)。行と列つきで報告する
│   ├── ChipSong.hpp         — 古いチップのトラックを MultiChipSequencer で鳴らす曲のテキストの読み手
│   ├── VgmMultiPlayer.hpp   — 複数チップの VGM プレイヤー (SN76489、OPM、OPNA、OPL 系、AY、NES)
│   ├── OpnaPresets.hpp      — FM音色プリセット12種（Furnace TFI実データ）
│   ├── OpnaSequencer.hpp    — OPNAシーケンサー（メイン再生エンジン）
│   ├── WavWriter.hpp        — PCM→WAV変換
│   ├── AudioOutput.hpp      — Win32 PlaySound再生
│   ├── MusicTheory.hpp      — スケール/コード/進行
│   ├── PatternLibrary.hpp   — ドラム/ベース/アルペジオパターン
│   ├── PhraseDictionary.hpp — 旋律フレーズ辞書（46フレーズ）
│   ├── PhraseComposer.hpp   — フレーズベース自動作曲
│   ├── SongBuilder.hpp      — 宣言的楽曲構築
│   ├── MusicPrompt.hpp      — AI向け音楽プロンプト
│   ├── AiComposer.hpp       — AI作曲支援フレームワーク
│   ├── MotifEngine.hpp      — モチーフ変奏エンジン
│   ├── MmlExtensions.hpp    — 拡張文法 (X パラメーター、和音) の読み取りとパラメーターの表
│   ├── ModernTrackState.hpp — 拡張文法をイベントに展開 (ランプ、和音、アルペジエーター、Q)
│   ├── ModernDsp.hpp / ModernRng.hpp — 現代的な音源が共有する DSP の部品と、シード固定の乱数
│   ├── SynthPatch.hpp / SynthDevice.hpp / SynthDriver.hpp — 減算シンセ (supersaw を含む)。オシレーターにウェーブテーブルも選べる (音色 10〜15)
│   ├── Wavetable.hpp        — ウェーブテーブルの表 (24 フレーム × 帯域制限 10 段)。組み込み 6 種は式から作る (basic、vowel、pwm、organ、digital、fold)
│   ├── DrumSynthDevice.hpp / DrumSynthDriver.hpp — サンプルなしのドラムシンセ
│   ├── SamplerDevice.hpp / SamplerDriver.hpp — SF2 のストリーミング再生 (GM の音色とドラム)。`mods=on` のチャンネルだけ、SF2 のモジュレーターと LFO も効かせる
│   ├── Sf2Modulators.hpp    — SF2 のモジュレーター (imod/pmod) の型と評価、既定の 3 つ、LFO の波形
│   ├── Sf3Decoder.hpp       — SF3 の Ogg Vorbis を 16bit に展開する (external/stb_vorbis、CMake の静的ライブラリ。THIRD_PARTY_NOTICES の 5)
│   ├── SfzFile.hpp / SfzDirective.hpp — SFZ のローダー (opcode、ラウンドロビン、group と off_by、#define と #include、警告) と、`#sfz` の行の読み取り
│   ├── Dynamics.hpp         — リミッター、サイドチェーン、ダッキング、ステレオ幅、ディザ
│   ├── Humanize.hpp         — 発音のタイミングとベロシティの揺れ (humanizeEvents)、#humanize と humanize= の読み取り、tick の先頭のサンプル位置の表
│   ├── DoubleTrack.hpp      — ダブリング (double=) の指定の読み取りと、複製のトラックのイベント (makeDoubleEvents)
│   ├── EventTransforms.hpp  — スウィング
│   ├── RealFft.hpp / PartitionedConvolver.hpp — 自前の実数 FFT (基数 2) と、レイテンシ 0 のパーティション分割の畳み込み (先頭 64 タップは時間領域、残りはブロック長が 4 倍ずつ増える overlap-save)。process() は 1 サンプルずつで、塊の切り方によらず同じ float
│   ├── ReverbIr.hpp / IrFile.hpp — 畳み込みリバーブの IR の型と、決定的な合成 IR (hall、plate、room、spring、box)。IR の WAV (PCM 8〜32 bit、float、ステレオ) の読み込みと、sinc のサンプルレート変換
│   ├── NamedReverb.hpp / NamedReverbBus.hpp / ReverbDirective.hpp / SendNames.hpp — `#reverb name=` の名前付きリバーブ (畳み込み、または Freeverb 系。hpf、lpf、プリディレイ、ダッキング付き)、そのバス、`#reverb` の語の読み取り (ModernSongScript と SongLint が共有)、send= の名前の決まり
│   ├── Tuning.hpp           — 微分音の音律 (度数の cent の表、Scala の .scl と .kbm と同じ意味の鍵盤の対応)。鍵の番号から A4 = 440 Hz を 0 とした cent を返す
│   ├── FmVoiceDef.hpp       — `#fmvoice` の FM 音色の定義 (OPNA、OPM、OPL)、レジスタの型への変換、Driver に渡す音色の表 (FmVoiceLibrary)
│   ├── SongDirectives.hpp / DirectiveText.hpp / FmVoiceDirective.hpp / TuningDirective.hpp — `#fmvoice`、`#tuning`、`#variant` の 1 行の読み取り (行と列つきのエラー)。SongText が呼ぶ
│   ├── Variant.hpp / VariantStream.hpp — `#variant` の部品の選び方 (種から決まる並び、next の規則)、終わりなく流す VariantStream (区間ごとの ModernSongStream の尾を重ねる)
│   ├── SendBus.hpp          — トラックの send= のバス (リバーブ、ディレイ、コーラス。既存の Reverb、Delay、Chorus を 1 サンプルずつ通す)
│   ├── StereoReverb.hpp / StereoDelay.hpp — send= のステレオの戻り。リバーブは Freeverb 系を左右 1 本ずつ (型は room、hall、plate)、ディレイはピンポンを選べる。どちらも入力の低域カット (hpf) を持つ
│   ├── Saturator.hpp        — tanh 型のサチュレーション。半帯域の IIR (オールパスの並列) で 4 倍にオーバーサンプリングする
│   ├── GroupLofi.hpp        — #group の sat= os= wow= flutter= wander= bits= srate= crushdither= revsend= revtime= revdamp= の設定と読み取り (ModernSongScript と SongLint が同じ関数を使う)
│   ├── ShapedSaturator.hpp  — 型 (tanh、tape、tube、hard、fold) とオーバーサンプリング (1、2、4) を選べるサチュレーター。tanh の 4 倍は従来の Saturator のまま
│   ├── LofiFx.hpp           — BitCrusher (量子化とゼロ次ホールド) と WowFlutter (遅れを揺らす遅延線。3 次補間)
│   ├── ReverseTail.hpp      — 逆再生リバーブ (時間を逆向きに流したリバーブの応答)。先読みが要るので、区間ごとに逆順に流す
│   ├── StereoEq.hpp / BusCompressor.hpp — float ステレオの 3 バンド EQ (Biquad.hpp を使う) と、マスターの前のバスコンプレッサー (テンポに合わせたリリース)
│   ├── MixFx.hpp            — グループの処理 (hpf、drive、width) と、マスターの処理 (monolow、EQ、サチュレーション、コンプレッサー)。1 サンプルずつ状態を進める
│   ├── ModernSong.hpp       — グループ (バス) ごとに描き、ステムとミックスを返す
│   ├── ModernSongScript.hpp — # の指示と MML の文書から ModernSong を作る
│   ├── LayerGains.hpp       — 層のゲインの自動操作 (LayerGainTrack)、tick と出力フレームの対応と小節の表 (TickGrid、BarInfo)、LayerControl
│   ├── TimeMarks.hpp        — 拍子 (MeterMark、MeterMap) とトラックごとの速さ (RateMark、RateMap)。イベントの列には入らない記録
│   ├── TrackRate.hpp        — Xrate= を、イベントの tick と sampleOffset に直す (applyTrackRate)
│   ├── ChipStreamSource.hpp — チップ 1 つを 1 tick ずつ進めて引き出す音源と、足す口 (ChipMixStream)
│   ├── StreamingDynamics.hpp — リミッター、ダッキング、サイドチェーンを 1 フレームずつ流せる版 (一括版とビットが同じ)
│   ├── MultiChipStream.hpp  — MultiChipSequencer の曲を小さな塊で出すストリーミング
│   ├── ModernSongStream.hpp — ModernSong の曲 (ダッキング、リミッター込み) を小さな塊で出すストリーミング
│   ├── MmlValidator.hpp     — トラック長検証 (validate) と、曲のテキスト全体の検査の入口 (validateSong → SongLint)
│   ├── TfiImporter.hpp      — TFI音色ファイルインポート
│   └── MitiruMML.hpp        — アンブレラヘッダー
├── external/ymfm/           — YM2608 などのエミュレータ（submodule）
├── external/emu76489/       — SN76489 (MIT。取得したまま)
├── external/vgsound_emu/    — NES APU (zlib。2 か所を直した)
├── THIRD_PARTY_NOTICES      — インポートした外部ソースの出典と licence
├── tests/TestChipGameBoy.cpp / TestChipScc.cpp / TestChipSid.cpp — Game Boy、SCC、SID の検査 (mml_tests)。tests/NewChipCheck.hpp は共有の道具
├── tests/TestModernWavetable.cpp — ウェーブテーブルのシンセの検査 (mml_modern_tests)。表の式、帯域制限、音程、位置の動き、決定性、ストリーミング
├── tests/TestModernSamplerRich.cpp / TestModernSfz.cpp / SyntheticSf2Rich.hpp / SyntheticOgg.hpp / SamplerRigTools.hpp — sm24、SF3、サステインペダル、アタックとサステインの上書き、チャンネルのカットオフ、ベロシティ → カットオフ、モジュレーションエンベロープ、SFZ、`#sfz` の検査 (mml_modern_tests)。測定の道具は SamplerMeasure.cpp (mml_sampler_measure)、SamplerBench.cpp (mml_sampler_bench)
├── tests/TestModernSf2Mods.cpp / SyntheticSf2Mods.hpp — SF2 のモジュレーターの検査 (mml_modern_tests)。モジュレーターと LFO を持つ小さな SF2 をコードで作る。実物の SF2 の検査は TestRealSf2.cpp の [sf2mods]
├── tests/TestModernChips2.cpp — 新しい 3 チップの曲のテキスト、SongLint、ModernSong、examples/chips_*.mml の検査 (mml_modern_tests)
├── tests/TestMml.cpp         — テスト（157ケース）
├── tests/TestGrammar.cpp     — マクロ、変数、send=、SongLint の検査と examples/ の曲 (mml_modern_tests)
├── tests/TestMacroArgs.cpp   — マクロの引数と整数の式の検査 (mml_modern_tests)
├── tests/TestLoopSync.cpp    — #loop の 1 周の長さが全グループで揃うことの検査 (mml_modern_tests)
├── tests/TestSend.cpp        — send= がミックスに効くことの検査 (mml_modern_tests)
├── tests/TestReverbConvolver.cpp / TestReverbSynthIr.cpp / TestNamedReverb.cpp — 畳み込みリバーブの検査 (mml_modern_tests)。FFT と畳み込みを直接の畳み込みと比べる、WAV とサンプルレート変換、合成 IR の残響時間、名前付きリバーブの読み取りと検証、ストリームとのビット一致。tests/ReverbMetrics.hpp は測定の道具、tests/ReverbBench.cpp (mml_reverb_bench) は CPU 時間の測定
├── tests/TestMisc*.cpp       — 微分音 (#tuning、N<鍵>)、FM 音色 (#fmvoice)、変奏 (#variant)、drums の Xvel と帯域、NES の dcblock の検査 (mml_misc_tests。mml_modern_tests と別の実行ファイル)。tests/MiscTestUtil.hpp は共有の道具。例は examples/microtonal_scale.mml、fm_custom_voices.mml、variant_parts.mml、drums_velocity_tone.mml、nes_dcblock.mml
├── tests/TestRicherCombined.cpp — 統合ブランチ mml-richer の組み合わせの検査 (mml_modern_tests)。3 連符と小数のテンポ、#dots 2、Xrate=、synth の Xglide / Xpenv / Xlfo2* / Xvelcutsemi、名前付きの #reverb、#group のテープとビットクラッシャー、#tuning と N<鍵> を 1 曲で使い、SongLint に Error が出ないこと、一括の描画とストリームのビット一致、描くたびに同じになることを確かめる
├── tests/TestStereoSend.cpp / TestMixFx.cpp / TestLintLowEnd.cpp — ステレオの送り、EQ・サチュレーション・コンプレッサー・monolow・グループの処理、SongLint の低域の警告の検査 (mml_modern_tests)。測った数字は MML_MODERN.md の「ミックス段の処理」
├── examples/*.mml            — マクロ、変数、引数、式、send= を使った曲のテキストの例 4 本と、Game Boy、SCC、SID の例 (chips_*.mml) 4 本。stereo_space.mml と mix_chain.mml はミックス段の例
├── tests/TestFoundation.cpp  — チップの口、時間軸、複数チップの検査（ダミーチップは tests/DummyChip.hpp）
├── tests/TestOpnaFoundation.cpp — OPNA の載せ替えと、従来の出力との一致の検査
├── tests/MmlBench.cpp        — render の時間とハッシュを測る道具（Release でビルド）
├── tests/TestModern*.cpp     — 現代的な音源と制作の機能の検査 (mml_modern_tests)。tests/ModernHashes.hpp は例の曲のハッシュ表
├── tests/TestStreamMulti.cpp / TestStreamModern.cpp — ストリーミングと層の切り替えの検査。tests/StreamTestUtil.hpp は塊の切り方の道具
├── tests/ModernDemo.cpp      — 例の曲を WAV (ミックスとステム) に書く道具 (mml_modern_demo、Release)
├── MML_MODERN.md             — 現代的な音源と制作の機能の文法と使い方
└── MML_REFERENCE.md          — Claude作曲リファレンス
```

## MML文法（主要コマンド）
- 音符: `C D E F G A B` / シャープ `C+` / フラット `C-`
- 音長: `C4`=四分, `C8`=八分, `C4.`=付点
- 制御: `T120`=テンポ, `O4`=オクターブ, `L8`=デフォルト音長, `V12`=音量
- FM音色: `@FM0`〜`@FM11` (Piano/Bell/Brass/Strings/Organ/E.Piano/Bass/Flute/Koto/SynLead/Vibes/DistGt)
- 曲で定義した FM 音色: `#fmvoice name=brass chip=opm algo=4 ... op1=tl:20,...` を書いて `@brass` か `voice=brass` (MML_MODERN.md)
- 鍵の番号で書く音符: `N69` `N69,8` (#tuning の度数に直接当てる)
- SSG: `@SSG`, リズム: `@RHYTHM` (B=キック,S=スネア,H=ハイハット)
- パン: `P0`=左, `P1`=中央, `P2`=右
- ループ: `[CDEF]4`, ループポイント: `$`

## チップの口（2 層）
- Device（層1）: `nativeRate()` `write(port, reg, value)` `generate(float* LR, frames)` `saveState/loadState`。音楽の知識を持たない。
- Driver（層2）: `noteOn` `noteOff` `setVoice` `setVolume` `setPan` `setPitch` `setParam`。チャンネル番号は Driver が決める連番。
- 新しいチップは Device と Driver を 1 組作り、`MultiChipSequencer::addChip` に渡す。最小の例は `tests/DummyChip.hpp`。
- 同じ tick のイベントは (tick, トラック番号, 通し番号) で並ぶ。tick→サンプル数は整数（`TickClock`）。

## 複数チップ
- 曲のテキストは 1 つの形で、`#track [名前] chip=<チップ> [voice=] [ch=] [pan=] [vol=] [group=] [drum=] [part=] [rhythm] [noswing]` の行でトラックごとにチップを選ぶ。
  チップ: opna、opna-ssg、opna-rhythm、opm、opl、opl2、opl3、sn76489、ay8910、nes、gb、scc、sid、sid8580、synth、drums、sampler。書き方の全部は MML_REFERENCE.md の「Song text」。
- 読み取りは `SongText::parse` (SongText.hpp) の 1 本。チップの名前、音色、チャンネルの表は ChipCatalog.hpp。
- `#let 名前 = 整数` と `#macro 名前 = MML` (複数行は `#macro 名前` から `#endmacro`) は SongText が先に全部読み、MML の `!名前` と `%名前` (名前のあとが英数字なら `!{名前}`) を文字列のまま展開してから MmlParser へ渡す。定義は書く場所を問わない。定義が無い曲でも `!名前` は未定義のエラー (MmlParser は `!` を読み飛ばすので、音符として鳴ってしまうのを防ぐ)。
- マクロの引数: `#macro 名前(a, b) = 本体` と `!名前(1, 2)`。本体の `%a` が渡された文字 (整数か MML の断片) に置き換わる。引数は呼んだ側で先に展開してから渡す。整数の式は `%a+1` (`%名前` の直後に `+ - *` と項を空白なしで続ける) と `%{(a+b)*2}` (中は名前に % が要らない)。足し算、引き算、掛け算、括弧、±1000000000 まで。MmlParser は変えていない (SongDefinitions.hpp の展開だけ)。
- 報告の位置: 本体を調べるだけで分かる問題 (未定義の名前、本体の中の呼び出しの引数の数、読めない式) は `SongDefinitions::validate` が本体を書いた位置に 1 度だけ出す。値が決まって初めて分かる問題 (整数でない引数を式に使った、式の値が大きすぎる) は、展開中に一番外側の呼び出しの位置に `(マクロ '名前' の中)` つきで出す (呼ばれないマクロには出ない)。
- `send=reverb:30,delay:10` は `ModernSongScript` が `ModernSong::TrackSpec::sends` (0〜1) に入れてミックスに効かせる (`SendBus`)。送りのあるトラックだけ、そのトラックだけを描く Driver をもう 1 組作り、グループのゲインとダッキングを掛けた音をモノラルにしてバスへ足す。戻りは グループの和のあと、マスターの手前に足し、`send_reverb`、`send_delay`、`send_chorus` のステムにもなる。`send=` を書かない曲はこの経路に入らず、出力は 1 ビットも変わらない。`ChipSong` は読んで無視する。`ChipTrackDecl::sends` と `ModernSongScript::ParseResult::sends` にも値が残る。
- `#loop N` (2 以上) の 1 周は、全トラック・全グループで同じ長さ。新しい指定はなく、`#loop N` と書くだけで効く。`ModernSong::prepare()` が、全トラックの末尾の tick (`MmlEventBuilder::fromMelodic`/`fromRhythm` の `endTick`。末尾の休符を含み、`noswing` でないトラックはスウィング後) と最後のイベントの tick の大きい方に、`SeqEventType::End` のイベントを 1 つ置き (track は 0xFFFFFFFF、全グループに配る)、`playTimeline` と `TimelineCursor` が最後の tick の計算にだけ使う。音は鳴らさない。`#loop` が 1 回の曲には置かず、従来どおり最後のイベントで終わる。以前はグループごとに最後のイベントで折り返し、末尾が休符のグループが先に 2 周目へ入ってずれた。`MultiChipSequencer`、`OpnaSequencer` の `render(loopCount)` は変えていない。検査は tests/TestLoopSync.cpp。
- 報告は `N 行目 M 列: ...` の形 (列が分からないものは `N 行目: ...`)。`MmlCommand::offset` は MmlParser が読んだ位置で、SongLint が展開前の行と列に戻すのに使う。
- 検査は `MmlValidator::validateSong(text)`。Error は書いたとおりに鳴らない物 (未定義、対応しない `[` `]`)、Warning は鳴るが意図と違うかもしれない物 (音域外、V の 15 超え、T の範囲外、`$` の食い違い、使われない定義)。
- `ModernSongScript::parse(text, soundFont)` が全部のチップと `#tempo`、`#swing`、`#tail`、`#group`、`#duck` などの指示を読み、グループごとのステムとミックスを返す (ModernSong)。
- `ChipSong::build(text)` は古いチップだけを `MultiChipSequencer` で鳴らす。synth、drums、sampler のトラックはエラー、# の指示は `ignored` に残る。
- `chip=` を省いたトラックは OPNA の FM。`#track` が 1 つも無いテキストは OPNA の FM 1 本。#track があるのにその前に MML があるとエラー。
- MmlParser は `X` `x` `'` を 1 つのコマンドとして読む。拡張文法が無いチャンネル (OPNA を含む古いチップ) では、X は捨てられ、和音は最初の音だけが鳴る。
- 音程は周期や F-Number の整数で決まるチップが多く、12 平均律から 1 セントを超えてずれる音がある (各 Driver の先頭の説明)。
- 本物の SF2 (GeneralUser GS など) は環境変数 MITIRU_MML_TEST_SF2 にパスを渡すと tests/TestRealSf2.cpp が動く。無ければスキップ。ファイルはリポジトリに含めない。
- Game Boy、SCC、SID は外部のソースを使わない自前の実装 (THIRD_PARTY_NOTICES の 4)。`chip=gb` (別名 gameboy、dmg)、`scc` (k051649)、`sid` (6581)、`sid8580` (8580)。音色は `voice=` の名前で選ぶ。SID は声ごとの音量が実機に無いので拡張のレジスタ (0x20〜0x22) に V を書く。ChipKind は末尾に足したので、既存のチップの番号とミックスの順は変わらない。
- 外部ソース: external/emu76489 は取得したまま。external/vgsound_emu/src/nes は 2 か所を直してあり (ノイズの LFSR と三角波の出力)、zlib の条件どおり先頭に明記した。THIRD_PARTY_NOTICES を見ること。

## ウェーブテーブルと SF2 のモジュレーター
- ウェーブテーブル: `Xwave=wt` (または `Xwave2=wt`、`voice=wt-pad` など音色 10〜15) で、オシレーターが表を読む。`Xtable`、`Xwtpos`、`Xwtlfo`、`Xwtenv`、`Xwtvel` で表と位置を動かす。位置は LFO、フィルターエンベロープ、ベロシティ (V / 15) で動く。MML_MODERN.md の「ウェーブテーブル」に表の中身と式がある。
- 既存のシンセの音は変えていない。`SYNTH_PRESET_COUNT` は 10 のまま (0〜9)、ウェーブテーブルの音色は `SYNTH_ALL_PRESET_COUNT` (16) までの 10〜15。`modern_hashes.txt` の既存の行は同じで、新しい音 (`synth_wt-*`、`sampler_mods_*`) は末尾に足しただけ。
- `SynthDriver::noteOn` は、V をベロシティとして REG_NOTE_ON の上位に載せる (従来のオシレーターは読まない)。
- SF2 のモジュレーター: `#track ... chip=sampler mods=on` (または MML の `Xmods=on`、API は `TrackSpec::samplerMods`) のチャンネルだけ。書かなければ `SamplerDevice::renderVoice` を通り、出力は従来と 1 ビットも変わらない。`mods=on` は別の `renderVoiceMods` を通る (変化が 0 のときは式を通さないので、効く物が無ければ従来とビットまで同じ。tests/TestModernSf2Mods.cpp が確かめる)。
- `Sf2File` は imod/pmod とビブラート・モジュレーションの LFO、フィルターのジェネレーターを Zone (`modulators`、`vibLfo*`、`modLfo*`、`filterFcCents`、`filterQCb`) に持たせる。`Zone::modulators` は既定の 3 つ (ベロシティ→減衰、ピッチベンド、CC1→ビブラート) の上に、インストゥルメントの物 (置き換え) とプリセットの物 (量を足す) を重ねたもの。
- 入力は MML の `Xbend`、`Xbendrange`、`Xcc0`〜`Xcc127`。ModernParam の id は MODS 1060、BEND 1061、BENDRANGE 1062、CC は 1100 + 番号、ウェーブテーブルは 1050〜1054。
- `mods=on` は `rhythm` のトラックには付けられない (SongText がエラーにする)。パーカッションのチャンネル 9 は 1 本を共有するので、`drum=kit` のどれかのトラックの `mods=on` が、同じグループのパーカッションすべてに効く。
- 範囲の外の指定の変化: `@10`〜`@15` は以前 acid (`@9`) に丸められ、`Xwave=5` はノイズ (4) に丸められていたが、今はウェーブテーブルを選ぶ。
- 対応しない物: モジュレーターのリンク、チャンネルプレッシャーの入力 (常に 0)、リバーブとコーラスの送り、エンベロープの時間やサンプルの開始位置の宛先、モジュレーションエンベロープ。

## 質を落とす処理とテープの揺れ、逆再生リバーブ (`#group` の追加の項目。文法は MML_MODERN.md)
- `GroupSpec::lofi` (`GroupLofi`) に入る。何も書かなければ `GroupFx` は新しい段を作らず、`drive=` だけの曲は従来の `Saturator` を通る (`sat=tanh os=4` も同じ値)。ハッシュの既存の行は 1 つも変わらない。例のハッシュは tests/modern_hashes.txt の末尾の `example lofi_tape`。
- `GroupFx` の順は hpf、`WowFlutter`、サチュレーション (`Saturator` か `ShapedSaturator`)、`BitCrusher`、width。乱数 (ディザ、ランダムな揺れ) は `mixSeed(グループの番号, …)` のシード固定で、`render()` と `ModernSongStream` が同じ番号を渡す。
- `WowFlutter` は遅れを負にできないので、揺れの中心を振幅の合計 + 3 フレーム遅らせる (`latencyFrames()`)。グループの音がその分遅れる。
- 逆再生リバーブは `GroupFx` の中ではなく、グループのゲインとダッキングのあと、`GroupFx` の前の音 (送りと同じ入力点) を左右平均して `ReverseTail` に渡し、戻りを送りの戻りのあと、マスターのゲインの前に足す。ステムは `send_reverse` (予約名)。`ReverseTail` は入力の渡し方に依らない (区間の位置が絶対フレーム)。`ModernSongStream` は、ミックスの音を `m_dry` にためて、尾が出せるところまでを足してマスターへ送る (`emitAligned()`)。取り出しの遅れは `latencyFrames()`。
- `SongLint::checkGroupDirective` は `#group` の新しい項目の値を、読めない語の列に Error で、知らない項目名を Warning で報告する。値の読み取りは `applyGroupLofiWord` で、ModernSongScript と共有。
- 見送り: 音符単位の逆再生 sampler (`Xrev=on`。WP3 のブランチと同じファイルを触るため)、マルチバンドのコンプレッサー。

## ミックス段 (ステレオの送り、グループとマスターの処理)
- 指示 `#reverb`、`#delay`、`#eq`、`#compressor`、`#master monolow= drive=`、`#group ... hpf= drive= width=` は、書いたものだけが効く。1 つも書かない曲 (既存の `send=` のリバーブを含む) は、今までと 1 ビットも違わない PCM になる。`Options::stereoReverb`、`stereoDelay`、`masterFx` と `GroupSpec` の `hpfHz`、`driveDb`、`width` は、空 (`std::optional`) か `hpfHz` が 0 のとき通らない。0 dB の EQ や 1:1 のような「中立の値」では切り替えない。
- `#reverb` の行を書くと、`send=reverb:` の戻りがステレオになる (`SendBus` が `StereoReverb::Stream` を使い、`returnsRight()` に右が残る)。`stereo=off` は従来のモノラルのまま room、damp、wet だけを変える。`#delay` も同じ。
- 順序は、グループのゲイン、ダッキング、グループの処理 (hpf、drive、width)、ステム、送りの戻りを足す、マスターのゲイン、幅、monolow、EQ、サチュレーション、バスコンプレッサー、リミッター、ディザ。グループの処理は送りのタップに掛けない。
- 処理は `MixFx.hpp` のクラスが 1 サンプルずつ状態を進める。`ModernSong::render()` は `processFrames()` でバッファ全体に、`ModernSongStream::processBlock()` は塊ごとに、同じクラスを呼ぶ。バッチ用とストリーム用の別の実装は無いので、塊の切り方によらずビットが一致する (tests/TestMixFx.cpp の最後の検査)。ストリームのグループの処理は、ダッキングのあと、層のゲインの手前。
- サチュレーションは半帯域の IIR でオーバーサンプリングするので、全体を遅らせない (FIR だとグループごとに時間がずれる)。係数は 2 段分を最小最大の最適化で求めた定数 (Saturator.hpp)。
- `monolow` は side だけを 4 次のハイパスに通すので L+R は変わらないが、120 Hz 以下の左右差が完全に 0 にはならない (30 Hz で -48 dB、60 Hz で -24.6 dB)。
- SongLint は低域の警告を 2 つ持つ (音の中央値が O1 E より低いトラック、C3 より下に音を置くグループの組で `#duck` も `hpf=` も無いもの)。
- 例のハッシュは tests/modern_hashes.txt の末尾の `example stereo_space` と `example mix_chain` (Debug と Release で同じ)。

## 畳み込みリバーブと名前付きリバーブ
- `#reverb name=<名前> type=conv preset=hall|plate|room|spring|box` (合成 IR) か `ir=<WAV>` (ファイルの IR)。`type=room|hall|plate` に名前を付けると、Freeverb 系も名前付きになる。`hpf`、`lpf`、`predelay`、`wet`、`width`、`duck=<dB>` (入力が鳴っている間は戻りを下げる) が付く。名前を付けない `#reverb` と `send=reverb:` は従来のまま。
- 送り先は、トラックの `send=<名前>:量` と、`#group <名前> send=<名前>:量` (グループの全トラック。トラックが同じ名前を書けばトラックが優先)。戻りは `send_<名前>` のステムで、`send_chorus` のあとに名前を書いた順に並ぶ。名前付きを書かない曲は、出力が 1 ビットも変わらない (`SendBus` と従来の `#reverb` の読み取りは触っていない)。
- 実装は `ModernSong::Options::namedReverbs` と `TrackSpec::namedSends`。`ModernSong::render()` と `ModernSongStream` が同じ `NamedReverbBus` を呼ぶ。`NamedReverbStream` の中は 1 サンプルずつで、FFT の段の境目も内部のカウンターで決まるので、塊の切り方によらずビットが一致する (tests/TestNamedReverb.cpp)。
- 読み取りは `ReverbDirectiveParser::parse` の 1 本。語ごとのメッセージ (語の番号つき) を、`ModernSongScript` は行だけ、`SongLint` は行と列で報告する。`send=` の名前は `SongText` が全部読んでから照合する (名前を曲のどこで定義してもよい)。
- 数字と書き方の全部は MML_MODERN.md の「畳み込みリバーブと名前付きリバーブ」。例は `examples/conv_space.mml`。

## 発音のタイミングとベロシティの揺れ
- `#humanize time=<ms> vel=<%> seed=<n>` と `#track ... humanize=time:<ms>,vel:<%>,bias:<ms>` (`off` で曲全体の揺れを外す)。synth、sampler、drums のトラックだけ。チップ音源は対象外。書き方と決まりは MML_MODERN.md の「人間らしい演奏」。
- 実装は Humanize.hpp の `humanizeEvents` (純関数)。`ModernSong::prepare()` が、トラックのイベントを作ったあと、`shared` を作る前に `humanizeTracks` で掛ける。揺らした時刻は、イベントの tick と `SeqEvent::sampleOffset` (tick の先頭からのサンプル数、出力レート) に直す。揺れの幅の外へは出ず、0 より前、最初の LoopPoint をまたぐ位置、1 周の最後の tick より後ろには動かない。
- 音ごとのゲインは NoteOn の `SeqEvent::c` (1000 が 1 倍、0 は 1 倍)。`applySeqEvent` が `ChipDriver::noteOnScaled` を呼び、SynthDriver、SamplerDriver、DrumSynthDriver だけが受ける。レジスタの発音の value の 16 ビット目から上がゲイン。
- tick の途中でイベントを受けるのは `playTimelineOffsets` と `TimelineCursor::stepWithOffsets` (Timeline.hpp)。受けるチップ (`isDelayedFor`) だけが、その tick の `generate()` をイベントの位置で区切る。ほかのチップと、揺れの無い曲の `generate()` の区切りは変わらない (区切りが変わると、16 サンプルごとの制御ブロックの境目が動いて PCM が変わるため)。`playTimeline`、`TimelineCursor::step` は変えていない。MultiChipSequencer と OpnaSequencer は従来の `playTimeline`。
- 揺れの指定が無い曲は、`modern_hashes.txt`、BaselineHashes.hpp、ChipHashes.hpp の既存の行と 1 ビットも違わない。新しい出力の記録 (`synth_human`、`drum_human`、`sampler_human`、`example humanize_groove`) は末尾に足してある。検査は tests/TestModernHuman.cpp。

## ダブリング
- `#track ... double=<遅れ ms>,<デチューン cent>,<音量 dB>,<定位 -100〜100>[,<lowcut Hz>]` (`double=on` は 12,7,-6,60,0)。synth と旋律の sampler だけ。ドラム、リズム、パーカッション、チップ音源は SongText がエラー (行と列つき)、API は `ModernSong::validate()` が `std::invalid_argument`。書き方と低域の痩せの避け方は MML_MODERN.md の「ダブリング」。
- `ModernSong::addTrack` が、`TrackSpec::doubling.enabled` のトラックの直後に複製のトラック (名前は `<元>.double`、`doubleOf` が元の番号) を足す。複製のイベントは `buildEvents` が元のトラックのイベントから `makeDoubleEvents` で作る (MML は読み直さない)。先頭に離調 (`Xtune`)、定位 (`Xpan`)、`Xhpf` を置き、元の `Xtune` はずらし、`P` と `Xpan` は捨てる。
- 複製の遅れは humanize の `bias` (`humanizeParamsOf` が足す)、音量は NoteOn のゲイン (`gainScale`)。トラック番号が違うので、揺れは元と別のシード。`triggerPositions` は複製を合図に数えない。
- チャンネルが足りないときは、`planTracks` のエラーが複製の本数を書く。SongLint の `checkDoubleChannels` が複製を含めた本数を数える。
- `Xhpf` (`modern_param::HPF`、1071) は synth と sampler の高域通過フィルター。0 のときは通さないので、既存の音は変わらない (sampler は発音ごとに、その時点の値で決まる)。
- 検査は tests/TestModernDouble.cpp。例の曲は examples/double_lead.mml で、`example double_lead` の記録は `modern_hashes.txt` の末尾にある。

## 繰り返す音のばらつき
- `Xvary=<%>` (`modern_param::VARY`、1070、0〜100)。書き方と量は MML_MODERN.md の「繰り返す音のばらつき」。MML の中のコマンドで、Param イベントとして Driver に届き、チャンネルごとに保たれる。
- 乱数は発音ごとに `ModernRng(mixSeed(チャンネルか種類, 通し番号, 定数))` を別に作る。voice の `v.rng` (ノイズ、ユニゾンの位相) は使わない (使うと `Xvary` で音色まで変わる)。`vary` が 0 のチャンネルは分岐に入らないので、既存の音は 1 ビットも変わらない。
- sampler の `noteOnVaried`: 鍵、ベロシティに合うゾーンを集め、`alternatives()` (鍵域、ベロシティ域、定位、排他クラスが同じ) の組ごとに、発音の通し番号で 1 つを選ぶ。定位や範囲が違うゾーン (ステレオの左右、重ねた音) は別の組で、全部鳴る。音程と開始位置のずれは 1 回の発音で 1 つ。レジスタは `REG_VARY` (0x0C)。
- drums は `DrumSynthDevice::trigger` が音程、減衰、`tone`、`snap` を発音ごとにずらす。synth は `SynthDevice::noteOn` が発音ごとのずれとゆっくりした揺れの速さと位相を決め、`renderVoice` が音程とカットオフに足す。
- 検査は tests/TestModernVary.cpp (範囲、決定性、`Xvary=0` が従来と同じこと、ステレオの左右が残ること、ストリーミング)。実物の SF2 の検査は `MITIRU_MML_TEST_SF2` があるときだけ動く。例の曲は examples/vary_kit.mml。

## synth の表現 (グライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先)
- 書き方と量は MML_MODERN.md の「synth の表現」。X は `Xglide`、`Xglidecurve`、`Xretrig`、`Xpenv`、`Xpenvtime`、`Xpenvcurve`、`Xlfo2*`、`Xlfosmooth`、`Xvelcutsemi`、`Xvelamp`。id は 1075、1076、1081〜1096、1098、1099 (`modernSynthExprParamTable`。1080 は `Xrate`、1072〜1074 は sampler の `Xpedal`、`Xvelcut`、`Xmodenv` が使うので避けた。sampler の `Xvelcut` はセント、synth のは半音なので、名前を分けて `Xvelcutsemi` にした)。1097 (`TEMPO`) は MML では書けず、ModernSong が内部で送る。
- 全部、既定が「掛けない」で、使わない曲の出力は 1 ビットも変わらない (`SynthDevice::renderVoice` は、値が 0 のときは式を通らない)。`modern_hashes.txt` の既存の行は同じで、新しい記録 (`synth_glide`、`synth_penv`、`synth_lfo2`、`synth_velcut`、`example synth_expr`) は末尾に足した。
- グライド: 音のつなぎ (`&`、`~`、`_`) を音程の移動で表す。`ChannelCaps::glideParam` が true のチャンネル (SynthDriver、ModernSong の synth のトラック) で、`ModernTrackState::glideOn()` (Xglide > 0) のときだけ、`MmlEventBuilder::fromMelodic` の別の枝が、単音をつなぐ。NoteOn は先頭の 1 つ、続く音は `SeqEventType::Pitch`、NoteOff は最後だけ。`pitchSlide` は synth では false のまま (従来の OPNA などのレガートの枝は変えていない)。デバイスは `SynthDevice::REG_LEGATO` (0x03) で、離していない最後の音の音程を、`Xglide` の時間でセントの足し算として動かす。
- `Humanize.hpp` は、Pitch を NoteOn と同じ「音を始めるイベント」として扱う (`soundsNote`)。つないだ音の頭が同じ揺れを受け、続く NoteOff が同じだけずれる。Pitch は Xglide を使う synth のトラックにしか出ないので、既存の曲は変わらない。
- ピッチエンベロープは発音ごとに `Voice` が持ち、グライドと足し算 (セント)。時間は 16 サンプルのブロックの真ん中で測る。
- 2 つ目の LFO は `SynthDevice::stepLfo2`。S&H の乱数は `v.rng` と別の `lfo2Rng` (ノイズと 1 つ目の LFO の列を変えないため)。テンポ同期 (`Xlfo2sync`) は、`ModernSong::sendTempoForLfoSync` が、使う synth のトラックのイベントに、最初のテンポと全トラックの T を Param (`TEMPO`) として足す。一括の描画もストリームも同じイベントを使うので、ビットが一致する。
- `MmlParser::parse(mml, &problems)` は、読み捨てた X の理由を返す。SongLint はそれを Error にする (行と列つき)。synth だけの X をほかのチップに書くと警告、`Xglide` が 0 のときの `_` も警告する。
- 検査は tests/TestModernSynthExpr.cpp。CPU 時間は tests/SynthExprBench.cpp (`mml_synth_bench`、Release) で測る。例の曲は examples/synth_expr.mml。

## ストリーミングと層の切り替え
- 一括の render() と別に、小さな塊 (512 フレームなど) ずつ取り出す口がある。`MultiChipStream(MultiChipSequencer&, loopCount)` と `ModernSongStream(const ModernSong&)`。使い方は MML_REFERENCE.md の「Streaming and adaptive layers」。
- 約束: 塊の切り方を変えても、取り出した float が一括の render() の mix とビットまで同じ。主な検査は tests/TestStreamMulti.cpp と TestStreamModern.cpp (1 フレームずつから曲全体まで、ばらばらの大きさ、全例の曲、テンポの変化、ループ、効いているリミッター)。
- 同じにする仕組み: チップへの generate() を一括と同じ 1 tick ごとの塊で呼び、箱型フィルターへの流し込みも同じ区切りにする。引き出す塊の大きさは、内部の FIFO から取り出す量にしか効かない。`BoxDecimatorStereo::finalizedFrames()` までしか外へ渡さない (finish() に捨てられる最後の 1 フレームを出さないため)。
- `TimelineCursor` は playTimeline を 1 tick ずつ進められる版。playTimeline 自体は変えていない。
- 層 (レイヤー): ModernSongStream はグループ、MultiChipStream はチップ。外しても鳴らし続け、出口のゲインだけを出力のフレーム番号で動かす (`scheduleLayerGain`、`scheduleLayerGainAtBar`)。実時間も乱数も使わない。ダッキングのあと、グループを足す手前で掛かる。
- 処理済みのフレームより前を指す命令は次のフレームから始まる (`processedFrames()`)。その場合だけ、結果が塊の切り方に依存する。
- 一括の render() が使う private の準備 (チャンネルの割り当て、イベント、Driver の生成) は ModernSong の `prepare()` と `makeGroupDrivers()` に切り出して、ModernSongStream (friend) と共有している。
- OpnaDevice、OpmDevice、OplDevice の reset() は ymfm のチップを作り直す。ymfm の reset() だけではエンベロープと LFO のカウンターが残り、同じシーケンサーの 2 回目の再生が 1 回目と違う PCM になったため。1 回目の PCM は変わらない。
- send= の送りも一括と同じ `SendBus` で処理する (`ModernSongStream::SendSource` が、送りのあるトラックごとのチップ 1 組と ChipMixStream を持つ)。層を外すと、そのグループの送りも止まる。検査は tests/TestStreamModern.cpp の `sendCoverageSong`。
- 未対応: OpnaSequencer::renderStereo() (旧方式のミックスバス)、ModernSong のステム別の取り出し。

## Known Issues
- ADPCM ROMデータ未搭載（FMドラム合成で代替）
- SSGハードウェアエンベロープの活用が限定的
- 自動作曲(PhraseComposer)は品質に限界あり。Claude手書きMMLを推奨

## Coding Standards
- CLAUDE.md は ShiggyGameCore の規則に準拠
- ファイル: UTF-8 BOM付き
- インデント: タブ
- ブレース: Allman style
- コメント: 日本語Doxygen
- TEST_CASE名: ASCII限定
