# MitiruMML 現代的な音源と制作の機能

OPNA の FM と SSG に加えて、現代的な曲 (シンセ、ドラム、サンプルのピアノやベース、サイドチェーン、ステム) を書くための音源と文法。
すべて 1 つの tick の時間軸 (四分音符 48 tick) の上で動くので、OPNA と同じ曲に混ぜられる。
同じ MML から、同じバイナリで毎回同じ PCM (16bit、ディザ込み) になる。

## 音源 (チップ)

| チップ | 中身 | 使うヘッダー |
|---|---|---|
| `synth` | 減算シンセ。オシレーター 2 つ (ノコギリ、矩形、三角、正弦、ノイズ、ウェーブテーブル)、ユニゾン 7 本 (supersaw)、サブ、フィルター (LP、HP、BP)、エンベロープ 2 つ、LFO。16 チャンネル × 8 声 | `SynthDriver.hpp`、`Wavetable.hpp` |
| `drums` | サンプルなしのドラム。キック、スネア、クローズドとオープンのハイハット、タム、シンバル、リムショット、クラップ | `DrumSynthDriver.hpp` |
| `sampler` | SF2 の GM の音色とドラム。16 チャンネル (9 番がパーカッション) × 12 声。`mods=on` で SF2 のモジュレーターと LFO も効かせる | `SamplerDriver.hpp`、`Sf2Modulators.hpp` |

3 つとも `ChipDevice` と `ChipDriver` の組で、`MultiChipSequencer::addChip` に足せる。OPNA と同じ曲で鳴らすときは、同じ `MultiChipSequencer` に両方を足す。

```cpp
MultiChipSequencer seq;
const int opna = seq.addChip(std::make_unique<OpnaDriver>());
auto sampler = std::make_unique<SamplerDriver>();
sampler->setSoundFont(sf2);
const int drums = seq.addChip(std::move(sampler));
seq.addTrack(opna, 0, "T120 O4 L4 CDEF", 0);
seq.addTrack(drums, 9, "T120 O2 [C R D R]4", 0);   // 9 番 = パーカッション。C = 36 = バスドラム、D = 38 = スネア
```

## MML の文法の拡張

拡張は、チャンネルが `ChannelCaps::extendedSyntax` を持つとき (上の 3 つ) だけ効く。OPNA のトラックでは今までと同じ。

| 書き方 | 意味 |
|---|---|
| `@n` | 音色を選ぶ。synth は組み込みの音色の番号、sampler は GM のプログラム番号 (0〜127) |
| `Xname=値` | パラメーターを設定する (下の表) |
| `Xname=a>b/長さ` | a から b まで、音長 (L と同じ書き方。`8` は八分音符、`4.` は付点四分) の間に動かす。時間は進まない |
| `Xname=>b/長さ` | 直前の値から動かす |
| `Xwave=saw` | 名前で選ぶ項目は名前でも書ける |
| `'CEG'4` | 和音。音は上へ向かって並べる。`'CEG>C'` のように `>` `<` でオクターブを動かせる |
| `Q1`〜`Q8` | 音を鳴らす長さの割合 (Q8 が最長、Q4 は半分) |

カットオフのように対数で聞こえる項目 (`cutoff`) は、ランプも対数で動く。ランプは 1 tick ごとの値になり、Driver が 8 ミリ秒の時定数でなめらかにつなぐ。

### アルペジエーター

`Xarp=up` (`off`、`up`、`down`、`updown`、`random`)、`Xarprate=16` (1 音の長さ。音長の値)、`Xarpoct=2` (使うオクターブ数)、`Xarpgate=70` (1 音の長さのうち鳴らす %)。
和音 `'CEG'` を書くと、その長さのあいだ、順番に 1 音ずつ鳴る。`random` はシードが (トラック、位置、音) で決まるので、毎回同じ並びになる。

### パラメーター (X)

| 名前 | 単位と範囲 | 意味 |
|---|---|---|
| `cutoff` | Hz 20〜20000 | フィルターのカットオフ |
| `res` | 0〜100 | レゾナンス |
| `fenv` | 半音 -96〜96 | フィルターエンベロープの量 |
| `fkey` | % 0〜100 | キートラッキング |
| `ftype` | `lp` `hp` `bp` `ladder` `diode` | フィルターの種類。`ladder` と `diode` は非線形 (「非線形のフィルターとアクセント」) |
| `wave` `wave2` | `saw` `square` `tri` `sine` `noise` `wt` | オシレーター 1、2 の波形。`wt` はウェーブテーブル (下の「ウェーブテーブル」) |
| `mix2` | % 0〜100 | オシレーター 2 の量 |
| `detune` | セント -100〜100 | オシレーター 2 の離調 (うなり) |
| `tune2` | 半音 -24〜24 | オシレーター 2 の移調 |
| `unison` `udetune` `spread` | 本数 1〜7、セント 0〜100、% 0〜100 | supersaw: 重ねる本数、離調の幅、左右の広がり |
| `pw` | % 1〜99 | 矩形波のパルス幅 |
| `sub` `noise` | % 0〜100 | サブオシレーター (1 オクターブ下の正弦波)、ノイズの量 |
| `atk` `dec` `sus` `rel` | ミリ秒、%、ミリ秒 | アンプのエンベロープ (dec と rel は 60 dB 下がる時間) |
| `fatk` `fdec` `fsus` `frel` | 同上 | フィルターのエンベロープ |
| `lfor` `lfowave` | 0.1 Hz 単位、`sine` `tri` `saw` `square` `sh` | LFO の速さ、波形 |
| `lfop` `lfof` `lfoa` `lfopw` | セント、半音、%、% | LFO がピッチ、カットオフ、音量、パルス幅を揺らす深さ |
| `lfodelay` | ミリ秒 | LFO が全開になるまでの時間 |
| `gain` `vol` `pan` `tune` | %、0〜127、0〜127 (64 が中央)、セント | 音色の音量、チャンネルの音量 (V より細かい)、定位、音程 |
| `dec` `tune` `tone` `snap` | ミリ秒、セント、% 0〜100、% 0〜100 | ドラム: 減衰の長さ、音程、明るさ (スネアはノイズの量、ハイハットはフィルター、キックは歪み)、アタックの鋭さ |
| `rel` | ミリ秒 | sampler: リリースの長さ (0 なら SF2 の値) |
| `arp` `arprate` `arpoct` `arpgate` | 上のとおり | アルペジエーター |
| `table` | `basic` `vowel` `pwm` `organ` `digital` `fold` (または 0〜5) | ウェーブテーブルの表 (発音の時点で決まる) |
| `wtpos` | % 0〜100 | 表の位置 |
| `wtlfo` `wtenv` `wtvel` | % -100〜100 | LFO、フィルターエンベロープ、ベロシティ (V / 15) が位置を動かす深さ |
| `mods` `bend` `bendrange` | `off` `on`、-8192〜8191、半音 0〜24 | sampler: モジュレーターの入り切り、ピッチベンド、ベンド感度 (下の「SF2 のモジュレーター」) |
| `cc0`〜`cc127` | 0〜127 | sampler: MIDI の CC (`cc1` がモジュレーションホイール) |
| `hpf` | Hz 0〜8000 (0 は掛けない) | synth と sampler: 高域通過フィルター。sampler は次の発音から効く。`double=` が複製の低域を切るのに使う |
| `vel` `hpcut` `lpcut` | `off` `on`、Hz 0〜16000、Hz 0〜20000 | drums: ベロシティを音色にも効かせる、ハイハットとシンバルの高域通過、低域通過 (下の「ドラム: ベロシティと帯域」) |
| `vary` | % 0〜100 | 発音ごとの変化の大きさ。synth は音程のずれとゆっくりした揺れ、drums は音色、sampler は音程と開始位置とゾーンの順番 (下の「繰り返す音のばらつき」) |
| `glide` `glidecurve` `retrig` | ミリ秒 0〜5000、`lin` `exp`、`off` `on` | synth: 音をつなぐ (`&`、`_`) ときの音程の動き。時間、曲線、エンベロープを鳴らし直すか (「synth の表現」) |
| `penv` `penvtime` `penvcurve` | セント -4800〜4800、ミリ秒 1〜10000、`lin` `exp` | synth: 発音の瞬間のずれが 0 に戻るピッチエンベロープ |
| `lfo2r` `lfo2wave` `lfo2sync` | 0.1 Hz 単位、`sine` `tri` `saw` `square` `sh`、音長の値 0〜96 | synth: 2 つ目の LFO の速さ、波形、テンポ同期 |
| `lfo2delay` `lfo2fade` `lfo2smooth` | ミリ秒 | synth: 2 つ目の LFO が動き出すまで、全開になるまで、出力をならす時定数 |
| `lfo2p` `lfo2f` `lfo2a` `lfo2pan` `lfo2wt` | セント、半音、%、%、% | synth: 2 つ目の LFO がピッチ、カットオフ、音量、定位、ウェーブテーブルの位置を揺らす深さ |
| `lfosmooth` | ミリ秒 0〜2000 | synth: 1 つ目の LFO の出力をならす時定数 |
| `velcutsemi` `velamp` | 半音 -96〜96、% 0〜300 | synth: ベロシティ (V) がカットオフ、音量を動かす量 |

チップが知らないパラメーターは無視される。名前を打ち間違えたときは、警告を出してそのコマンドを捨てる (音符として読まれない)。SongLint (`MmlValidator::validateSong`) は、捨てられた X を行と列つきの Error にする。

### 組み込みの synth の音色

`@0` saw-bass、`@1` square-lead、`@2` supersaw、`@3` pad、`@4` pluck、`@5` sub-bass、`@6` tri-lead、`@7` wobble、`@8` riser、`@9` acid。
`@10`〜`@15` はウェーブテーブルの音色: `@10` wt-pad, `@11` wt-bass, `@12` wt-lead, `@13` wt-pluck, `@14` wt-organ, `@15` wt-sweep。`#track` では `voice=wt-pad` のように名前でも選べる。

### ウェーブテーブル

`Xwave=wt` (または `Xwave2=wt`、音色 10〜15) にすると、オシレーターが単サイクルの波形の表を読む。表は 24 枚のフレームからなり、位置 (0〜100%) で隣り合うフレームを混ぜて読む。
フレームは高調波の式から作り (外部のデータは使わない。`digital` の乱数だけは固定のシード)、ピーク 1 にそろえ、高調波の上限を 1 つずつ半分にした 10 段の版を持つ。音の高さに合わせて版を選ぶので、高い音でも折り返さない。読みは 4 点の 3 次補間。

位置 = `wtpos` + `wtvel` × ベロシティ + `wtlfo` × LFO + `wtenv` × フィルターエンベロープ (0〜100% に丸める)。LFO の分は 1 サンプルごとに補間するので、ジッパー音は出ない。LFO は既存の `lfor`、`lfowave`、`lfodelay` を使う。フィルターエンベロープは `fatk` `fdec` `fsus` `frel` で、カットオフは `fenv` で別に動かす。ベロシティはその音の V (0〜15) を 15 で割った値。

| 表 | 中身 |
|---|---|
| `basic` | 正弦波、三角波、矩形波、ノコギリ波を順につなぐ |
| `vowel` | あ、え、い、お、う のフォルマント。基音 110 Hz の高調波の番号に置いてあるので、音が高いほどフォルマントも上がる |
| `pwm` | パルス幅 50% から 5% |
| `organ` | ドローバーの混ぜ方 4 種 (笛、全部、リード、明るい) |
| `digital` | 固定のシードで作った、倍音の強さと位相がばらばらの 4 種 |
| `fold` | 正弦波の折り返し。位置が進むほど倍音が増える |

```
#track pad chip=synth voice=wt-pad group=pad
O3 L1 'ACE' Xwtlfo=70 'FAC'
#track lead chip=synth voice=wt-lead group=lead
O5 L8 V15 E V8 A V12 >C Xtable=vowel Xwtpos=0>100/2 L2 E
```

C++ からは `SynthPatch::wave1 = SynthPatch::Wave::Wavetable` に `table`、`wtPos` を渡すか、2 の冪の長さのフレームから `WavetableBank::fromFrames` で作った表を `SynthPatch::customTable` に入れる。
音色 0〜9、既存のパラメーターの既定の動きと記録のハッシュは変わらない。ただし、範囲の外の指定は今までと違う音になる: `@10`〜`@15` (と `voice=10`〜`15`) は `@9` の acid に丸められていたが、ウェーブテーブルの音色になる。`Xwave=5` も 4 (ノイズ) に丸められていた。例は `examples/wavetable_motion.mml`。


### synth の表現 (グライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先)

どれも synth のトラックだけに効き、書かない曲の出力は 1 ビットも変わらない (`modern_hashes.txt` の既存の行は同じ)。値は MML の中の X で、曲の途中でも変えられる。`@n` で音色を替えると、ほかの X と同じく既定の値に戻る。

```
#track bass chip=synth voice=saw-bass group=bass
Xglide=90 Xglidecurve=exp O2 L8 C C _G C _E- C _G >_C<
#track lead chip=synth voice=square-lead group=lead
Xglide=60 Xretrig=on O4 L4 V15 E&G&>C< V6 B&G
#track kick chip=synth voice=sub-bass group=kick
Xwave=sine Xdec=260 Xsus=0 Xpenv=1500 Xpenvtime=70 O2 L4 [C R C R]4
#track pad chip=synth voice=pad group=pad
Xlfo2wave=tri Xlfo2sync=4 Xlfo2pan=70 Xlfo2f=10 Xlfo2fade=400 O3 L1 'CEG' 'AC>E<'
```

#### レガートのグライド (`Xglide`)

| 名前 | 範囲 | 意味 |
|---|---|---|
| `glide` | ミリ秒 0〜5000 | 音と音をつなぐとき、音程が次の音へ動く時間。0 (既定) は動かさない (今までと同じ、別々の音) |
| `glidecurve` | `lin` `exp` | `lin` はセントで直線 (既定)。`exp` は初めに速く、終わりにゆっくり近づく。どちらも時間の終わりにちょうど目標に着く |
| `retrig` | `off` `on` | つないだ音で、エンベロープ (アンプとフィルター) とピッチエンベロープを鳴らし直すか。既定は `off` (1 つの音として続く) |

- つなぐ書き方は 2 つ。`C&E` (タイ。違う音程のタイ。`~` も同じ) と、`C _E` (`_` を、つなぎ先の音符の直前に置く)。どちらも同じ音になり、`&` と `_` を混ぜてもよい。オクターブの記号は間に置ける (`A&>E`。`_` は `A >_E` のように、オクターブの記号のあとの音符の直前)。 `Xglide` が 0 のときの `A&>E` は、今までの処理が `&` のあとの `>` を読み捨てるので、E4 が鳴る (従来の出力を変えないため、直していない)。`Xglide` を書くと、`>` が効いて E5 へ動く。
- つないだ音の間は 1 つのボイスが鳴り続ける。2 つ目以降の音の頭で、キーオフもキーオンもせず、音程だけが `Xglide` の時間をかけて動く。音の長さは Q の影響を受けず、最後の音だけが Q で切れる。つなぎ先が動いている途中で次の音が来たときは、いまの音程から続けて次の音へ動く (逆戻りしない)。
- つながるのは、隣り合う単音だけ。間に休符、グレースノート、和音、アルペジエーター (`Xarp`) があると、つながらず、別々の音になる (`_` が和音の前にあるときは SongLint が警告する)。同じ音程のタイ (`C&C`) は、今までどおり 1 つの長い音。
- フィルターのキートラッキング (`Xfkey`) は、動いている音程に従う。
- ModernSong の `humanize=` は、つないだ音の頭の揺れを、キーオンと同じように受ける。
- 動かす量とタイミングは、`ModernSong` では `Pitch` イベントと `SynthDevice::REG_LEGATO` (0x03) で表される。`MultiChipSequencer` に `SynthDriver` を足して直接書くときも、同じ文法で使える (`ChannelCaps::glideParam`)。

#### ピッチエンベロープ (`Xpenv`)

| 名前 | 範囲 | 意味 |
|---|---|---|
| `penv` | セント -4800〜4800 | 発音の瞬間の音程のずれ。0 (既定) は掛けない。正は目標より上から、負は下から始まる |
| `penvtime` | ミリ秒 1〜10000 | ずれが 0 に戻るまでの時間 (既定 100) |
| `penvcurve` | `lin` `exp` | 戻り方。既定は `exp` |

- 発音ごとに始まる (ノートごとの細工なので、チャンネル全体に効く `Xtune` のランプと違い、和音の全部の声と、重ねて鳴っている音に、それぞれの発音の時刻から効く)。`Xretrig=on` のレガートでは、つないだ音でもやり直す。
- `exp` の曲線は、残りが `(e^(-5x) - e^-5) / (1 - e^-5)` (x は 0〜1 の経過の割合) で、時定数は時間の 1/5。終わりでちょうど 0 になる。`lin` は `1 - x`。
- キックの落下 (`Xpenv=1500 Xpenvtime=70`)、泡のようなグリッサンド (`Xpenv=-400 Xpenvtime=60 Xpenvcurve=lin`) に使う。`Xtune` のランプの代用だった `Xtune=-55>0/32` の、1 音ごとの手書きは要らなくなる。時間はミリ秒で、テンポに依存しない。
- グライドも、ピッチエンベロープも、ブロック (16 サンプル) の真ん中の時刻の値を使い、1 ブロックごとに音程を更新する。

#### 2 つ目の LFO (`Xlfo2*`)

今ある LFO (`Xlfor` など) に加え、もう 1 つ。送り先ごとに深さを書くので、書いた先だけが動き、同時に複数へ送れる。

| 名前 | 範囲 | 意味 |
|---|---|---|
| `lfo2r` | 0.1 Hz 単位、0〜2000 | 速さ (既定 50 = 5 Hz) |
| `lfo2wave` | `sine` `tri` `saw` `square` `sh` | 波形 |
| `lfo2sync` | 音長の値 0〜96 | 0 より大きいと `lfo2r` の代わりに、曲のテンポに合わせて、この音長で 1 周する。`4` は 1 拍に 1 回、`8` は 1 拍に 2 回、`12` (三連符の八分) は 1 拍に 3 回、`1` は 4 拍に 1 回。周期は `192 / 値` tick |
| `lfo2delay` | ミリ秒 0〜5000 | 動き出すまでの時間 (この間は 0 のまま。動き出すときの位相は 0) |
| `lfo2fade` | ミリ秒 0〜5000 | 動き出してから全開になるまでの時間 |
| `lfo2smooth` | ミリ秒 0〜2000 | 出力を 1 次のフィルター (時定数) でならす。`sh` の段や `square` の角が出すクリックを避ける。0 は、ならさない |
| `lfo2p` | セント -1200〜1200 | 音程を揺らす深さ |
| `lfo2f` | 半音 -96〜96 | カットオフを揺らす深さ |
| `lfo2a` | % 0〜100 | 音量を揺らす深さ (トレモロ。波形の下側へ下げる) |
| `lfo2pan` | % -100〜100 | 定位を揺らす深さ (100 で左右いっぱい) |
| `lfo2wt` | % -100〜100 | ウェーブテーブルの位置を動かす深さ (1 つ目の LFO の `wtlfo` に足される) |

- LFO は発音ごとに、位相 0 から始まる。レガートでつないだ音は続く。
- テンポ同期の周期は、`ModernSong` が曲のテンポ (`#tempo` と、全トラックの `T`) を、`Xlfo2sync` を書いた synth のトラックへ内部の Param で送って決める。`T` が途中で変わると、次のブロックから新しい周期になる。`#tempo` と `T` が無い曲は 120 BPM。`MultiChipSequencer` で直接鳴らすときは、テンポを送らないので 120 BPM になる。
- `Xlfosmooth=<ms>` (0〜2000) は、1 つ目の LFO の出力にも同じならしを掛ける。`pad_glint` で S&H の LFO が縞を出したときの手当てになる。
- `lfo2` の `sh` の乱数は、1 つ目の LFO やノイズとは別の列。`lfo2*` を書いても、ノイズとユニゾンの位相は変わらない。

#### ベロシティの送り先 (`Xvelcutsemi`、`Xvelamp`、`Xwtvel`)

synth のベロシティは、その音の `V` (1〜15。0 は 15 として扱う) を 15 で割った値。`v` (小文字) はベロシティではなくチャンネルの音量なので、これらに効かない。

| 名前 | 範囲 | 意味 |
|---|---|---|
| `velcutsemi` | 半音 -96〜96 | カットオフに `velcutsemi × (ベロシティ - 1)` 半音を足す。ベロシティが最大 (V15) なら 0、弱いほど下がる (正の値)。負なら逆に、弱いほど開く。0 (既定) は掛けない |
| `velamp` | % 0〜300 | 発音の音量に (ベロシティ)^(velamp / 100) を掛ける。100 で直線、200 で 2 乗。V がチャンネルの音量にも効くので、それに上乗せされる。0 (既定) と V15 は掛からない |
| `wtvel` | % -100〜100 | (既存) ウェーブテーブルの位置に、ベロシティ × この値を足す |

sampler にも `Xvelcut` (セント、0〜4800。「サンプラーの質と表現」) がある。単位が違うので、synth のほうは `Xvelcutsemi` と名前を分けてある。

#### 非線形のフィルターとアクセント (`Xftype=ladder`、`Xftype=diode`、`Xfdrive`、`Xaccent`)

`lp`、`hp`、`bp` は線形の状態変数フィルターで、レゾナンスを上げても入力を強くしても歪まない。アナログのフィルターは入力の段と帰還の経路で飽和し、その倍音と、強い音ほどレゾナンスが押される挙動が太さになる。`ladder` と `diode` はその 2 つを持つ。どちらも 2 倍のレートで回して、半帯域の IIR (Saturator と同じ係数) で戻す。カットオフは 4 サンプルごとに、フィルターエンベロープとアクセントの掃き上げを読み直す (`lp` などはブロックの頭で 1 回なので、速い減衰が階段になる)。

| X | 範囲 | 意味 |
|---|---|---|
| `ftype=ladder` | | ZDF (TPT) の 4 極ラダー (Moog 型、-24 dB/oct)。帰還を足した入力を tanh で丸める。レゾナンス 100 で k = 3.9 (自己発振の手前)。低域の痩せは出力に (1 + k/4) を掛けて戻す |
| `ftype=diode` | | TB-303 型のダイオードラダー。Open303 (Robin Schmidt、MIT) の TeeBeeFilter の TB_303 の型の係数と段の更新を写した。帰還の経路に 150 Hz の 1 次のハイパスがあり、低いカットオフでレゾナンスが弱まる。カットオフは 200 Hz より下に行かない |
| `fdrive` | dB 0〜36 | `ladder` と `diode` の入力の利得。tanh の前に掛け、出力で戻す (小さな音の音量は変わらず、大きい音ほど丸まる)。0 (既定) でも tanh は通る |
| `accent` | 0〜15 | この V 以上で始めた音をアクセントにする。0 (既定) は使わない。アクセントは `lp` などのフィルターでも減衰と音量に効く |
| `accdec` | ミリ秒 1〜5000 | アクセントの音のフィルターエンベロープのディケイ (既定 200。TB-303 は普通の音 1000 ms に対してアクセントで最短になる) |
| `accamt` | 半音 0〜48 | アクセントの掃き上げがカットオフを上げる量。`ladder` と `diode` だけ |
| `accamp` | % 0〜200 | アクセントの音の音量の上乗せ |
| `acctau` | ミリ秒 1〜2000 | 掃き上げのコンデンサの時定数 (既定 30)。アクセントの音の間だけフィルターエンベロープへ向かって充電し、それ以外は 0 へ放電する。長いほど、続くアクセントで積み上がって前より高く上がる (TB-303 の 1 uF とダイオードの回路)。掃き上げは、アクセントの音のエンベロープの半分をすぐに足した分とコンデンサの和に `accamt` を掛ける |

```
Xwave=saw Xftype=diode Xcutoff=1500 Xres=90 Xfenv=72 Xfdec=1500 Xfdrive=6 Xaccent=14 Xaccamt=18 Xaccamp=40 Xacctau=60 Xglide=60
L16 O2 V14 E V9 E V14 >E< V9 _E V14 G
```

- コンデンサはチャンネルに 1 つで、次の音へ受け継ぐ (303 の回路は 1 本)。
- 書かない曲は、今までと 1 ビットも変わらない (`ftype` が 0〜2 で `accent` が 0 なら、新しい処理を通らない)。
- 調べた原文 (Open303 の数、Whittle の回路の説明) と、作った 303 の音を録音の 303 風のフレーズと比べた数は、ゲーム側の docs (OOZE DRIVE の DESIGN_NOTES.md) にある。

#### SongLint と読み取りの誤り

- 範囲の外の値は、ほかの X と同じく、丸めると警告する (行と列つき)。
- 名前の打ち間違い (`Xglid=100`)、`=` と値が無い (`Xpenv`)、読めない値 (`Xglidecurve=cubic`、`Xlfo2wave=zigzag`) は、読み捨てられるので、**Error** として行と列つきで報告する。`lin,exp` など選べる名前も添える。この報告は、synth の X に限らず、すべての X に出る (今までは標準エラーへの警告だけだった。`MmlParser::parse(mml, &problems)` で理由を受け取れる)。
- synth だけの X (`glide`、`penv`、`lfo2*`、`velcutsemi`、`velamp` ほか) を sampler や drums のトラックに書くと、何も起きないので警告する。
- synth のトラックで、`Xglide` が 0 のまま `_` を書くと、音程が動かないので警告する。`Xglide` が 0 より大きいとき、和音の前の `_` も警告する (和音は別々の音として鳴る)。

#### 数字で確かめたこと

聴けないので、tests/TestModernSynthExpr.cpp が、純音のゼロ交差から 1 周期ごとの周波数を求めて測る: グライドの音程が時間とともに直線 (`lin`) と指数 (`exp`) の式に ±8〜12 セントで合い、終点で ±2 セント以内に着くこと。ピッチエンベロープの開始と終了と曲線。2 つ目の LFO の深さ (±100 セントに対して ±8 セント)、周期 (±2%)、delay と fade、`sh` のならし、テンポ同期 (120 BPM と 60 BPM、途中の `T60`、三連符)、定位、カットオフ、ウェーブテーブルの位置。ベロシティで弱い音のスペクトル重心が下がること。使わない X が 1 ビットも音を変えないこと。ストリームと一括の描画のビット一致。例は `examples/synth_expr.mml`。

### ドラムの割り当て

- `drums` のチャンネル 0〜7 は種類 (0 キック、1 スネア、2 クローズドハイハット、3 タム、4 シンバル、5 リムショット、6 クラップ、7 オープンハイハット)。既存のリズム MML (`B S H F Y I`) は `addRhythmTrack(chip, 0, ...)` で鳴る。
- チャンネル 8 は GM の割り当て。O2 の C = 36 キック、D = 38 スネア、D# = 39 クラップ、F+ = 42 クローズドハイハット、A+ = 46 オープンハイハット、タムは 41〜50、シンバルは 49。
- `sampler` のチャンネル 9 は GM のパーカッション。鍵 (O2 の C = 36 など) が SF2 のドラムの種類。16〜21 は既存のリズム MML 用。

### SF2 のモジュレーター

`Sf2File` は `imod` と `pmod`、ビブラートとモジュレーションの LFO、フィルターのジェネレーターを、ゾーンごとに読んで持つ。鳴らすのは `mods=on` (`#track` の行、または MML の `Xmods=on`) のトラックだけで、書かなければ従来と 1 ビットも変わらない (API は `ModernSong::TrackSpec::samplerMods`)。

`mods=on` で効く物:

- SF2 2.01 の既定のモジュレーターのうち、ベロシティ→減衰 (960 cB、凹、負)、ピッチベンド→音程 (12700 セント × 感度。既定の 2 半音で ±198 セント)、モジュレーションホイール (CC1)→ビブラートの深さ (50 セント)。CC7、CC10、CC11 は、サンプラーがすでに持つチャンネルの音量と定位 (`V`、`vol=`、`P`、`pan=`) に任せる。ベロシティ→カットオフの既定は付けない。
- ファイルに書かれたモジュレーター (インストゥルメントとプリセット)。同じソース、宛先、量のソースの物は、インストゥルメント側では置き換え (フォントは量 0 で既定を消せる)、プリセット側では量を足す。ソースは、No Controller (値 1 の定数)、ベロシティ、鍵、チャンネルプレッシャー (常に 0)、ピッチベンド、ベンド感度、CC。曲線は直線、凹、凸、スイッチ。単極か両極、正か負。変換は直線と絶対値。別のモジュレーターへのリンクは読み飛ばす。
- 宛先は、減衰、カットオフ、Q、定位、coarse と fine の音程、ビブラート LFO の音程、モジュレーション LFO の音程、カットオフ、音量。リバーブとコーラスの送り、エンベロープの時間、サンプルの開始位置などは無視する。
- LFO は三角波で、待ちのあとの 0 から始まる。周波数は絶対セント (0 が 8.176 Hz)。
- ベロシティはその音の V (0〜15 を 1〜127 に直した値)。V はチャンネルの音量にも効くので、小さい音は両方で小さくなる。モジュレーターの減衰は SF2 の値のまま掛ける (`initialAttenuation` に掛けている 0.4 倍は掛けない)。

入力は X のパラメーター (音が鳴っている間は時定数 4 ミリ秒でなめらかにつなぐ)。

```
#track keys chip=sampler voice=0 mods=on group=keys
O4 L4 V15 'CEG' V8 'CEG' Xbend=0>8191/2 L2 'CEG' Xbend=0
#track strings chip=sampler voice=48 mods=on group=keys
O3 L1 Xcc1=0>100/1 'ACE' Xcc1=0
```

`bend` は -8192〜8191 (0 が中央。ランプも書ける)、`bendrange` は半音 (既定 2)、`cc0`〜`cc127` は 0〜127。`mods=on` でないトラックでは、これらは受け取るだけで音に効かない。`mods=on` は `chip=sampler` にだけ書け、`rhythm` のトラックには付けられない。パーカッションのチャンネル (9) は 1 本を共有するので、`drum=kit` のトラックのどれかに `mods=on` を付けると、同じグループのパーカッションのトラックすべてで効き、`Xbend` と `Xcc*` も全部に届く。
本物のフォント (GeneralUser GS) は、ベロシティ→減衰 (800 cB)、ベロシティ→カットオフ、ベロシティ→エンベロープの時間のモジュレーターを自分で持っているので、`mods=on` では小さい音が静かになるだけでなく暗くもなる。例は `examples/sampler_mods.mml`。

## サンプラーの質と表現

ここに書く機能は、書かなければ従来と 1 ビットも変わらない (`modern_hashes.txt`、`BaselineHashes.hpp`、`ChipHashes.hpp` の既存の行は同じで、新しい行は末尾に足した)。

### 読み込める音源

- **SF2**: 24bit (`sdta` の `sm24`) があれば、16bit の上に下位 8 ビットを足して float に直す (丸めない)。`sm24` が無い、または `smpl` より短ければ、従来どおり 16bit。
- **SF3** (サンプルが Ogg Vorbis の SF2): `shdr` の種類に 0x10 が立ったサンプルを、ロード時に 16bit のモノラルへ展開して 1 本の PCM に並べ直す。圧縮したサンプルの `start`、`end` はバイト位置 (FluidSynth の `fluid_sffile.c` が同じ扱い)、ループは展開後のサンプルの先頭からの位置 (MuseScore の sf3 の作り。本物の SF3 では未確認)。圧縮していないサンプルが混ざっていてもよい。
  展開後の大きさに上限がある (既定 1 GiB。`Sf2File::setMaxDecodedBytes`)。超える、Vorbis が壊れている、のどちらも `loadFile` が false を返し、`error()` に理由が入る (`#sf2` の行では「SF2 '...' を読めません (理由)」)。デコーダーは stb_vorbis v1.25 (パブリックドメイン、または MIT のどちらかを選べる)。`external/stb_vorbis` を、CMake の静的ライブラリ `stb_vorbis` として C++ でコンパイルし、`mitiru_mml::mitiru_mml` にリンクされる (`THIRD_PARTY_NOTICES` の 5)。
- **SFZ**: `#sfz` と `sfz=` で曲から使える (下)。

### SFZ (`#sfz`、`sfz=`)

```
#sfz name=timpani path=samples/Timpani.sfz
#sfz path=samples/Piano.sfz                      ; name を省くと、拡張子を除いたファイル名 (Piano)
#track drum chip=sampler sfz=timpani group=perc
O2 L4 C C D C
#track keys chip=sampler sfz=Piano group=keys
O4 L1 'CEG'
```

- `#sfz [name=<名前>] path=<パス>`。`path=` は最後に書き、行末までがパス (空白を含んでよい。前後の `"` は外す)。パスは `#sf2` と同じく、実行時のカレントフォルダーからの相対か絶対。SFZ の中の `sample=` は、SFZ のあるフォルダーからの相対。名前は英字か `_` で始まり、英数字と `_` と `-` が続く。
- `sfz=<名前>` は `chip=sampler` のトラックだけに書ける。`voice=` とは同時に書けず (SFZ は 1 つの楽器)、`rhythm` のトラックには付けられない。`drum=kit` や `percussion=on` と組み合わせると、SFZ はパーカッションのチャンネル (9) で鳴る (鍵が割り当て)。`#sf2` と `#sfz` は同じ曲で一緒に使える。同じ SFZ を複数のトラックで使うと、サンプルは 1 つを共有する。
- SFZ の region は、SF2 の既定のモジュレーターのうちピッチベンド (12700 セント × 感度) だけを持つ。`mods=on` のトラックで `Xbend` と `Xbendrange` が効く。ベロシティ→減衰は持たない (SFZ では `V` のチャンネルの音量がすでに受けている)。
- API は `ModernSong::setSfz(名前, std::shared_ptr<const SfzFile>)` と `TrackSpec::sfz`。名前が無いまま描くと `std::invalid_argument`。
- エラーは行と列つき (`1 行目 11 列: SFZ 'a.sfz' を読めません (...)`)。`MmlValidator::validateSong` (SongLint) はファイルを開かずに、`#sfz` の書き方、名前の重なり、宣言の無い `sfz=`、使われない `#sfz` を報告する。対応しない opcode は `ModernSongScript::ParseResult::warnings` に「N 行目 M 列: SFZ 'timpani': opcode 'lfo01_freq' は対応していないので無視します (3 か所)」の形で入る (`SfzFile::warnings()` と同じ内容)。

対応する opcode (`<global>`、`<master>`、`<group>`、`<region>` の順に上書き。`<control>` の `default_path` も):

| 分類 | opcode |
|---|---|
| サンプル | `sample`、`default_path`、`offset`、`end` (WAV の PCM 16/24/32 bit と float 32/64 bit、OGG。ステレオは平均してモノラル) |
| 範囲 | `lokey`、`hikey`、`key`、`lovel`、`hivel` (鍵はノート名 `c#4` も可) |
| 音程 | `pitch_keycenter`、`pitch_keytrack`、`tune`、`transpose` |
| ループ | `loop_mode` (`no_loop`、`one_shot`、`loop_continuous`、`loop_sustain`)、`loop_start`、`loop_end` |
| エンベロープ | `ampeg_delay`、`ampeg_attack`、`ampeg_hold`、`ampeg_decay`、`ampeg_sustain`、`ampeg_release` |
| フィルター | `cutoff` (Hz)、`resonance` (dB)、`fil_type` (`lpf_1p`、`lpf_2p` だけ。別の種類は警告して掛けない) |
| 音量と定位 | `volume` (dB。0 dB を超える分は丸める)、`pan` |
| ラウンドロビン | `seq_length`、`seq_position`: region ごとに、鍵とベロシティが合った発音を数え、`(数 mod seq_length) + 1 == seq_position` の発音で鳴る (sfizz と同じ。チャンネルごと。プログラムを選び直すと数え直し) |
| 排他 | `group`、`off_by`: `group=N` の region が鳴ると、`off_by=N` の region の音を 6 ミリ秒で止める |
| トリガー | `trigger=attack` だけ。`release`、`first`、`legato` の region は鳴らさず警告 |
| 前処理 | `#define $名前 値`、`#include "ファイル"` |

`loop_mode=one_shot` は、消音を受けず、ループせずに最後まで鳴る。上にない opcode (`amp_veltrack`、LFO、`lorand`、キースイッチ、`<curve>` など) は無視して警告する。VCSL (CC0) の SFZ の実物では確かめていない。

### sampler の X パラメーター

synth と同じ名前を、サンプラーのチャンネルに使える (次の発音から効く。ランプも書ける)。

| X | 範囲 | 意味 |
|---|---|---|
| `Xatk` | 0〜10000 ms | アンプのアタック。SF2 (SFZ) の値の代わりに使う |
| `Xdec` | 0〜10000 ms | ディケイ (SF2 と同じ、100 dB 下がるまでの時間) |
| `Xsus` | 0〜100 % | サステインの音量 (線形) |
| `Xrel` | 0〜10000 ms | リリース (従来どおり。0 は SF2 の値) |
| `Xcutoff` | 20〜20000 Hz | チャンネルの低域通過フィルター。20000 で外れる。**鳴っている音にも効く** (時定数 4 ミリ秒でなめらかに動く)。SF2 のゾーンのフィルターの後ろに足す |
| `Xres` | 0〜100 | `Xcutoff` のレゾナンス (synth と同じ式。既定 10) |
| `Xpedal` | `off`、`on` | サステインペダル。`on` の間に来た消音 (音符の終わり) は、リリースに入らず、`off` にした時刻にリリースへ入る。パーカッションのチャンネル、`one_shot` の region には効かない |
| `Xvelcut` | 0〜4800 セント | ベロシティによるカットオフの下げ幅。ベロシティ v の音は、ゾーンのカットオフから `Xvelcut × (1 - v/128)` セント下がる (発音の時点で決まる)。`2400` が SF2 2.01 の既定のモジュレーター (ソースはベロシティ、負の直線、量 -2400) と同じ。`mods=on` の有無によらず効く |
| `Xmodenv` | `off`、`on` | モジュレーションエンベロープ。`mods=on` のチャンネルだけ。SF2 のジェネレーター 7、11、25〜32 と、宛先がカットオフか音程のモジュレーターを効かせる。アタック、ディケイ、リリースは直線 |
| `Xglide` | 0〜5000 ms | レガート。0 より大きいと、`_` (と違う音へのタイ) の音を鳴らし直さず、鳴っている音の読み出しの速さだけを、この時間で次の音の高さへ直線 (セント) で動かす。ゾーンは選び直さないので、同じ録音のまま音程だけが動く。鳴っている音が無ければ新しく鳴らす |

```
#track piano chip=sampler voice=0 mods=on group=keys
Xmodenv=on Xvelcut=2400 Xpedal=on O3 L8 V6 C E G V12 >C< Xpedal=off R2 Xatk=250 L1 'CEG'
```

`Xpedal=on` のあと、音符が終わるたびに消音が来ても、音は鳴り続ける。`Xpedal=off` の時刻にまとめてリリースへ入る。同じトラックの音だけが対象。

### ベロシティと音色

以前の `mods=on` の既定のモジュレーターは、ベロシティ→減衰だけだった。SF2 2.01 の仕様にある、ベロシティ→初期フィルターカットオフ (-2400 セント、負の直線) は入っていなかったので、弱く弾いても暗くならなかった。`Xvelcut` はそれをオプトインで足す。MuseScore General は、この既定を自分のモジュレーターで量 0 に打ち消し、ベロシティによる明るさをモジュレーションエンベロープ (ジェネレーター 11 と、ベロシティを源にする pmod) で作っているため、そのフォントには `Xmodenv=on` が要る。測った数字は、side-session-notes の mml_feat_sampler_2026_11_21.md にある。

## 曲の文書 (`ModernSongScript`)

`#` で始まる行が曲の指示で、そのほかの行は直前の `#track` の MML。`;` で始まる行はコメント。

```
#tempo 124                               曲の最初のテンポ (MML の T は、その上に重なる)。小数も書ける (#tempo 159.9744)
#meter 7/8*2 5/4*1 3/4                   拍子 (小節の長さの並び)。「時間の扱い」の節
#dots 2                                  付点を 2 つまで数える。「時間の扱い」の節
#swing 0.54 grid=8                       表拍が周期に占める割合 (0.5 でなし、0.667 で 3 連符の跳ね)。grid は 4、8、16
#limiter ceiling=-1 release=90           マスターのリミッター。#limiter off で切る
#master gain=-1 width=1.15               マスターのゲイン (dB) とステレオ幅
#tail 2.0                                最後のイベントのあとに描く秒数 (`#loop` が 2 以上なら、最後の周の末尾の休符のあと)
#loop 2                                 曲を流す回数 (2 以上なら、1 周の長さを全グループで揃え、末尾の休符も数える。MML_REFERENCE.md の「`#loop` の周期」)
#loop forever                           ストリームが終わらずに繰り返す (docs/ADAPTIVE_MUSIC.md)。render() は 1 回
#segment battle start=9 end=17 next=battle,explore layers=drums,lead fade=2   区間。ゲームの状態でストリームが小節や拍の頭に遷移する
#transition from=explore to=battle at=bar mode=cut   区間のあいだの遷移の規則 (at は immediate、beat、bar、end。mode は cut か crossfade)
#dither on                               16bit にするときのディザ (既定は on)
#rate 48000                              サンプルレート (既定は 44100)
#sf2 path/to/file.sf2                    SF2 の読み込み (API では ModernSong::setSoundFont)
#group bass gain=-2                      グループのゲイン (dB)
#duck target=bass,pad by=kick depth=-9 attack=3 release=170
#duck target=pad by=drums mode=signal threshold=-34 ratio=10 lowpass=160 attack=2 release=140
#humanize time=6 vel=10 seed=1           発音の時刻 (±ミリ秒) と音量 (±%) を揺らす。#humanize off で切る
#track lead chip=synth voice=supersaw group=lead
#track kick chip=drums drum=kick group=drums
#track beat chip=drums rhythm group=drums
#track keys chip=sampler voice=0 group=keys
#track hat chip=drums drum=hat group=drums noswing
#track lead2 chip=opm voice=lead pan=left vol=12 group=retro
```

`#track` の行は ChipSong と同じ読み取り (SongText.hpp) で、古いチップ (opna、opm、opl、opl2、opl3、sn76489、ay8910、nes、gb、scc、sid、sid8580) も同じ行で選べる。`ch=`、`pan=`、`vol=` も使える。書き方の全部は MML_REFERENCE.md の「Song text」。`chip=` を省くと OPNA の FM になる。

- トラックは `group` に属する。グループはバス: 自分のチップを持ち、別のグループとは何も共有しない。グループごとに別の WAV (ステム) で書き出せる (`ModernSong::exportStems`)。
- ステムは、グループのゲインとダッキングを掛けたあと、マスターのゲイン、幅、リミッターの手前の音。すべてのステムの和が、マスターが中立 (ゲイン 0 dB、幅 1、リミッターなし) のときのミックスになる。`send=` を使うと、エフェクトの戻りも `send_reverb`、`send_delay`、`send_chorus` のステムとして最後に並ぶ。
- `#duck` の `mode=event` (既定) は、`by` のトラック (またはグループの全トラック) の発音の時刻に合わせて、`depth` dB まで `attack` ミリ秒で下げ、`release` ミリ秒で 90% 戻す。検出がないので、深さと時刻が楽譜だけで決まる。`mode=signal` は `by` のグループの音を検出に使うサイドチェーン (`lowpass` でキックだけに反応させる)。
- テンポは全グループで共通。どのトラックの `T` も全グループに効き、同じ tick に別のテンポがあれば、トラックの並びが後ろのものが効く。
- ほかのプログラムが同じ文書を読む場合のために、知らない `#` の行は `ParseResult::unknownDirectives` に残る。
- `#let` (変数) と `#macro` (マクロ) は読み取りの前半 (SongText) が先に読んで MML に展開するので、`unknownDirectives` には残らない。`#track` の行の `send=reverb:30,delay:10,chorus:20` (量は % の 0〜100) は、リバーブ、ディレイ、コーラスの送りバスに効く (post-fader。`ModernSong::Options::sendReverb` などで送り先の設定を変えられる)。マクロの引数 (`#macro riff(o, len) = ...`、`!riff(4, 8)`) と整数の式 (`%a+1`、`%{a*2}`) も含めて、書き方は MML_REFERENCE.md の「変数、マクロ、エフェクトの送り」。

## 時間の扱い (音長、テンポ、拍子、トラックごとの速さ)

3 連符、小数のテンポとテンポのランプ、小節ごとに長さの違う拍子、トラックごとの速さ (わずかに速く進む声)。どれも MML と曲の文書だけで書ける。
時間軸は今までどおり四分音符 48 tick の整数で、tick からサンプルへの変換は 64bit の整数で行う (浮動小数点の丸めは使わない)。
使わない曲の出力は 1 ビットも変わらない (`tests/modern_hashes.txt` の既存の行と同じ PCM)。変わるのは、今までは警告して捨てていた入力だけ: 音長 3、6、12、24、48、64、96、192、`L4.` の付点、`T120.5`、`T120>150:4`、`M7/8`、`Xrate=`。

### 音長 (3 連符)

音長 n は全音符 192 tick を n で割った tick。**192 を割り切る n** が書ける: 1、2、3、4、6、8、12、16、24、32、48、64、96、192。

| 書き方 | tick | 意味 |
|---|---|---|
| `C3` | 64 | 二分音符の 3 連符 (3 つで全音符) |
| `C6` | 32 | 四分音符の 3 連符 (3 つで二分音符) |
| `C12` | 16 | 八分音符の 3 連符 (3 つで四分音符。1 拍 48 tick に 3 つ) |
| `C24` | 8 | 十六分音符の 3 連符 |
| `C48` | 4 | 三十二分音符の 3 連符 |
| `C64`、`C96`、`C192` | 3、2、1 | |

`L12 C D E` のように `L` にも書ける。`C12&C12&C12` のタイは、1 つの 48 tick の音になる。5、7、9、10、11 などの音長 (5 連符、7 連符) は、整数 tick に割れないので書けない。
書くと、読み取りは警告 (標準エラー出力。`MITIRU_MML_QUIET=1` で止まる) を出して既定の音長で鳴らし、`MmlValidator::validateSong` は行と列つきのエラーにする
(`3 行目 9 列: 音長 5 は、全音符 192 tick を割り切れる整数 tick になりません。使える音長は ...`)。

### 付点

- `C4.` は 3/2 倍 (72 tick)。`L2.` のように `L` に付けた付点は、音長を書かない音符と休符に付く (`L2. C` は 144 tick)。今までは `L` の付点が読まれずに落ちていた。
  音長を書いた音符には付かない (`L2. C4` の C4 は 48 tick)。音符の付点は、`L` の付点の上に重なる (`L4. C.` は付点 2 つ)。
- `C4..` (付点 2 つ) は 7/4 倍 (84 tick)。**数えるのは `#dots 2` を書いた曲だけ**。書かない曲では、今までどおり 2 つ目の付点を数えない (`B-2..` を書いた既存の曲の PCM を変えないため)。
  `#dots 2` を書かずに `..` を書くと、`SongLint` が警告する。付点 3 つ以降は読み飛ばす。API では `ModernSong::Options::doubleDots` と `TrackTarget::doubleDots`。
- 付点で割り切れないとき (`C64.` は 4.5 tick) は切り捨てる。

### テンポ: 小数とランプ

```
T120.5                  小数のテンポ。小数点以下は 6 桁まで読む (T159.9744)。範囲は今までどおり 20〜300 (外は丸める)
T120>150:4              4 拍かけて 120 から 150 へ。BPM は拍の位置に対して直線で上がる。拍は小数も書ける (:2.5)
T>150:4                 同じトラックの直前の T から (無ければ曲の最初のテンポ)
T90>150:60s             60 秒かけて。BPM は時間に対して直線 (1 拍ごとに値を替える近似を 1 行にできる)
#tempo 159.9744         曲の最初のテンポも小数でよい
```

- ランプは、1 tick ごとの Tempo のイベントの並びになる。1 tick の長さはその tick の中で一定で、値は、その tick の真ん中の位置の直線上の値にしてある (ランプ全体の時間が、直線の積分に近くなる)。ランプの終わりの tick で目標の値を置く。
  `T120>150:4` の 4 拍は、BPM が拍に対して直線のときの積分 60 ÷ (30 ÷ 4) × ln(150 ÷ 120) = 1.785 秒に 0.01% 以内で合う (`TestTimeAxis.cpp`)。
- `T>` の次が `数>数:長さ` の形でなければ、`>` は今までどおりオクターブ上げとして残る (`T120>C` など)。目標が 1〜2000 BPM の外、長さが 1/48 拍未満のランプは、警告してランプなしの T として読む。
- テンポの端数は `SeqEvent::b` (百万分の 1 BPM 単位) に入り、`TickClock` は端数が 0 のとき従来の整数の式のまま計算する (整数のテンポの曲は 1 ビットも変わらない)。端数があると、分母を 100 万倍にして割り切る。
- 秒で書いたランプ (`:60s`) は、各 tick の真ん中の時刻が指定の秒数に最も近い tick の境目で終わる (半 tick、約 2 ms 以内)。
- テンポは全グループで共通。ランプ中に別のトラックが T を書けば、その tick からは後ろのものが効く。

### 拍子 (小節の表)

小節線は音に影響しない (MML は tick の合計で書く)。拍子は、**小節の頭に層の切り替えを合わせる**ためのマーカーで、小節の表 (`BarInfo`) の元になる。指定しなければ 4/4 (192 tick)。

```
#meter 7/8*2 5/4*1 3/4      7/8 が 2 小節 (168 tick ずつ)、5/4 が 1 小節 (240 tick)、3/4 がそのあとずっと (144 tick)。* の数は最後の拍子では省ける
#meter 7/8                  全体が 7/8
M7/8                        MML の中: ここから 1 小節が 168 tick。どのトラックに書いてもよい (全体に効く)
```

- `M7/8` の分子と分母は、1 小節が整数 tick になるもの (n/d × 192 が整数)。`M7/5` などは読み捨て (警告)、`SongLint` はエラーにする。ビブラートの `M5,30` は今までどおり (`M` の次が `数/数` の形のときだけ拍子)。
- 拍子の変更は、そこから新しい小節が始まるマーカーで、前の小節が途中でも切れる (`SongLint` は、前の小節の途中に置いた `M` を警告する)。同じ tick に `#meter` と `M` があれば `M` が、`M` どうしは後ろのトラックが効く。
- `ModernSongStream::barTable()` (描かずに作る。`ModernSong::barTable()` も同じ) が、小節ごとに `tick` (曲の中の tick)、`ticks` (長さ)、`frame` と `frames` (出力フレーム)、`pass` と `index` (ループの何周目の何小節目か) を返す。
  tick と出力フレームの対応は `frameOfTick(tick, pass)` と `tickAtFrame(frame)`。テンポの変化とループもたどった値で、120 BPM では tick n の位置が floor(n × 459.375) フレームになる。
- `scheduleLayerGainAtBar` と `nextBarFrame` の `ticksPerBar` の既定は `TickGrid::SONG_METER` (0) に変わり、曲の拍子 (`#meter`、`M`) の小節の頭を使う。指定が無い曲は 4/4 のままで従来と同じ。固定の長さ (192 や `TickGrid::TICKS_PER_BEAT`) を渡せば、曲の拍子と関係なく、その tick の倍数の位置になる (従来の動き)。
- `MultiChipStream` (`ChipSong` の曲) は拍子の表を持たず、既定は従来どおり 192 tick。
- `ModernSong::loopPeriod()` は、ループの 1 周の長さ (tick とフレーム) を描かずに返す。MML の音符と休符の合計 (`SongLint` の `totalTicks`) より 1 tick 長いことがある: 最後の tick に置いたイベント (音の終わりと同じ長さの X のランプの終わりの値など) も 1 周に入るため (`MML_REFERENCE.md` の「`#loop` の周期」)。ループの継ぎ目を切り出すときは、こちらの値を使う。

### トラックごとの速さ (`Xrate=`)

```
#track a chip=synth voice=0 group=a
O4 [C8 D8 E8 G8]64
#track b chip=synth voice=0 group=b
Xrate=1.0143 O4 [C8 D8 E8 G8]64        b だけ 1.43% 速く進む (a と少しずつずれて、70 周期あとに 1 周期ぶん先へ)
```

- 速さ r のトラックの tick t は、全体の t ÷ r tick にあたる。tick の途中になる位置は、`SeqEvent::sampleOffset` (tick の先頭からのサンプル数。`humanize` と同じ) にするので、**サンプル精度**で置ける (整数の計算。1 サンプル以下の誤差は、tick と tick 内の位置の切り捨て)。
- 範囲は 0.1〜10 倍、小数 6 桁まで。`Xrate=` はランプ (`a>b`) も長さ (`/n`) も書けない。トラックの途中でも書けて、その tick から先の速さが変わる (変わる点の位置は飛ばない)。
- トラックの長さ (`#loop` の周期を決める末尾) も速さで割る。`Tempo`、`LoopPoint`、`M` は全体の時間軸のマーカーなので、速さを掛けない。`humanize=` と `double=` とは組み合わせられる (揺れは、速さを掛けた位置を基準にする)。
- synth、sampler、drums のトラックだけに効く。古いチップ (opna、opm など) では効かず、`SongLint` が警告する (`sampleOffset` が出力レートの時刻のため)。
- 1.0143 倍の声は、`#loop` の 1 周の中で先に終わり、残りは無音になる。位相のずれを毎周ゼロに戻したいときは、周期の長さを 1 周に合わせる。
- 同じ音型を少しだけ速く動かす用途で、`bias=` を 5 トラックに分けて近似していた書き方を、1 トラックに置き換えられる (`examples/time_meter_rate.mml`)。

### 例の曲

- `examples/time_triplets.mml`: 八分と四分の 3 連符、十六分の 3 連符 (`L24`)、3 連符のタイ、付点四分 (`L4.`)。
- `examples/time_meter_rate.mml`: `#meter 7/8*2 5/4 3/4*2`、`T120.5>150:6`、`Xrate=1.0143`。

## ミックス段の処理 (ステレオの送り、グループとマスターの処理)

次の指示は、書いたものだけが効く。1 つも書かない曲 (既存の `send=` のリバーブとディレイを含む) の出力は、1 ビットも変わらない。

```
#reverb type=hall room=0.72 damp=0.35 predelay=25 hpf=120 wet=0.28 width=1
#delay time=250 beats=0.75 feedback=0.4 damp=0.3 hpf=120 wet=0.3 pingpong=on
#group bass gain=-2 hpf=30 drive=6 width=0.8
#master gain=0 width=1.1 monolow=120 drive=2
#eq low=2 mid=-1 high=1.5 lowfreq=120 midfreq=1000 midq=0.8 highfreq=6000
#compressor threshold=-18 ratio=2 knee=6 attack=30 release=auto beats=0.5 makeup=0
```

処理の順序は、グループのゲイン、ダッキング、グループの処理 (hpf、drive、width) まででステムになり、ステムの和に送りの戻りを足す。そのあと、マスターのゲイン、幅、`monolow`、EQ、サチュレーション、バスコンプレッサー、リミッター、ディザの順。`ModernSongStream` も同じクラスを 1 フレームずつ呼ぶので、塊の切り方によらず、一括の `render()` とビットまで同じになる。

### ステレオのリバーブ (`#reverb`)

`#reverb` の行を書くと、`send=reverb:` の戻りが左右別のステレオになる (Freeverb 系を左右 1 本ずつ。右は左よりコムとオールパスが少し長い)。`stereo=off` を書くと、従来のモノラルのまま `room`、`damp`、`wet` だけを変える。`#reverb off` で書く前 (モノラルの既定) に戻す。`ModernSong::render()` は、`hpf` などの周波数がサンプルレートの 0.45 倍を超えると `std::invalid_argument` を投げる (EQ は 0 dB でないバンドだけ)。

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `type` | room、hall、plate | コムとオールパスの長さの組と、下の初期値の組。省くと room |
| `room` | 0〜1 | 大きいほど残響が長い (型の初期値: room 0.55、hall 0.72、plate 0.65) |
| `damp` | 0〜1 | 大きいほど高域が早く消える (room 0.5、hall 0.35、plate 0.2) |
| `predelay` | 0〜500 ms | 残響が始まるまでの遅れ (room 0、hall 25、plate 0) |
| `hpf` | 0〜2000 Hz | 送る信号の低域カット。0 で切る。既定は 120 |
| `wet` | 0〜1 | 戻りの量 (既定 0.28) |
| `width` | 0〜1 | 0 でモノラル、1 で左右が別の残響 |

モノラルの入力に対して、左右の戻りの相関は -0.19 (hall、`send=reverb:80` の曲で測定。従来のモノラルは 1.0)。同じ `room`、`damp`、`wet` で、インパルス応答の大きさは従来のリバーブと 0.05 dB の差。残響の長さは hall、plate、room の順。

### ステレオのディレイ (`#delay`)

`#delay` の行を書くと、`send=delay:` の戻りがステレオになる。`pingpong=on` は、入力が左の線に入り、左の反復が右、右の反復が左へ交互に戻る。off なら左右が同じ音 (モノラルのディレイに `damp` と `hpf` を足したもの)。`stereo=off` は従来のモノラルのまま `time`、`feedback`、`wet` だけを変える。

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `time` | 1〜4000 ms | 反復の間隔 (既定 250) |
| `beats` | 0〜16 | 書くと `time` の代わりに、曲の最初のテンポの四分音符の何個分かで決める (テンポ 120 で 0.75 なら 375 ms) |
| `feedback` | 0〜0.95 | 反復が戻る量 |
| `damp` | 0〜1 | 帰還のたびに高域が落ちる量 (既定 0.25) |
| `hpf` | 0〜2000 Hz | 入力の低域カット。0 で切る (既定) |
| `wet` | 0〜1 | 戻りの量 (既定 0.3) |
| `pingpong` | on、off | 既定は off |

### グループの処理 (`#group`)

`#group 名前 gain= hpf= drive= width=`。`hpf` (Hz) は 2 次のハイパス、`drive` (dB) は tanh 型のサチュレーション (y = tanh(g·x) / g、g は drive から決まる)、`width` はステレオ幅 (0 でモノラル、1 より大きいと広がる。マスターの `width` と同じ式)。通る順は hpf、drive、width。書かない項目は通らない (`width=1` と書いたときは、幅の式を通る)。同じグループを何行かに分けて書いたときは、`hpf`、`drive`、`width` はあとの行が書いた項目だけを変える。`gain` は従来どおり、書かない行で 0 dB に戻る。`ModernSong::addGroup` は同名のグループを設定ごと置き換える。

- サチュレーションは 4 倍にオーバーサンプリングする (アップとダウンは、2 本のオールパスの並列でできた半帯域の IIR フィルター、2 段)。IIR なので、FIR のようにグループ全体を遅らせず、ほかのグループとの時間ずれは起きない。小さな音の音量は変わらず、大きな音だけが丸まる。1 kHz、振幅 0.5、drive 12 dB で 3 次倍音が基音の -15.5 dB、5 次が -28.4 dB、偶数次は -150 dB。9 kHz の 3 次倍音 (27 kHz) が 17.1 kHz に折り返す量は、オーバーサンプリングなしより 54 dB 小さい。
- グループの処理は、送りには掛からない。送りには `#reverb` と `#delay` の `hpf=` を使う。層のゲイン (`ModernSongStream::scheduleLayerGain`) は、グループの処理のあとに掛かる。

### マスターの処理 (`#master`、`#eq`、`#compressor`)

- `#master monolow=120`: 120 Hz より下の左右差を減らす。mid (L+R) はそのままで、side だけを 4 次 (Linkwitz-Riley) のハイパスに通すので、モノラルに畳んでも低域は痩せない。side の下がり方は、30 Hz で 48 dB、60 Hz で 24.6 dB、120 Hz で 6.0 dB。IIR なので、120 Hz 以下の左右差が完全に 0 にはならない。`#master drive=3` はマスターのサチュレーション (dB)。
- `#eq`: 3 バンド (ローシェルフ、ピーキング、ハイシェルフ。RBJ の式で、Biquad.hpp を使う)。`low`、`mid`、`high` は dB (-24〜24)、`lowfreq` (既定 120)、`midfreq` (1000)、`midq` (0.8)、`highfreq` (6000) は設計の周波数。0 dB のバンドは通さない。`#eq off` で切る。
- `#compressor`: リミッターの前の軽いバスコンプレッサー。検出は左右の大きい方の RMS (10 ms)、左右に同じゲインを掛ける。`threshold` (dB)、`ratio` (1〜20)、`knee` (dB、ソフトニー)、`attack` (ms、下げ量の時定数)、`release` (ms か `auto`)、`makeup` (dB)。`release=auto` は、曲の最初のテンポの `beats` 拍 (既定 0.5 拍。テンポ 120 で 250 ms) を時定数にする。`#compressor off` で切る。最大の下げ量は `ModernSong::Result::compressorReductionDb` (0 以下) と `ModernSongStream::compressorReductionDb()` で読む。

### SongLint の低域の警告

- 音の中央値が O1 E (41 Hz) より低いトラック (音が 4 つ以上のとき)。小さなスピーカーでは基音が鳴らない。
- 2 つ以上のグループが C3 (130 Hz) より下に音を置いていて、`#duck` でつながっていないか、`#group` の `hpf=` (80 Hz 以上) で切っていないとき。音の半分以上が C3 より下のトラックと、キックを含むドラム (`drum=kick`、`drum=kit`、リズムの B) を数える。ドラムのノイズやパーカッションは数えない。

### 数字で確かめたこと

聴けないので、tests/TestStereoSend.cpp と tests/TestMixFx.cpp が次を測る。リバーブの左右の相関、型ごとの残響の長さ、プリディレイの遅れ、hpf による低域の減り、ピンポンの左右の交代、EQ の周波数特性 (インパルス応答の DFT。シェルフの折れ点はゲインの半分、ピーキングの中心はゲインどおり、3 バンドを重ねた特性は 1 つずつの dB の和)、サチュレーションの倍音とエイリアス、コンプレッサーの下げ量 (しきい値より 12 dB 上の正弦波を 2:1 で 6 dB、3:1 で 8 dB、ソフトニーの中心で 0.375 dB)、アタックの時定数、テンポに合わせたリリース (下げ量が時定数で 1/e)、`monolow` の side の減り方、ストリーミングとのビット一致。例は `examples/stereo_space.mml` と `examples/mix_chain.mml` (ハッシュは tests/modern_hashes.txt の example の行)。

## 畳み込みリバーブと名前付きリバーブ

`#reverb` に `name=` を付けると、名前付きのリバーブになる。名前付きは何個でも書け、トラックの `send=<名前>:量` と `#group` の `send=<名前>:量` で選ぶ。名前を付けない `#reverb` と `send=reverb:` は、前の節のまま (互換。出力は 1 ビットも変わらない)。名前付きのリバーブを書かない曲も、同じく 1 ビットも変わらない。

```
#reverb name=hall2 type=conv preset=hall rt60=2.4 predelay=20 hpf=160 lpf=9000 wet=0.32 duck=-6
#reverb name=room1 type=conv ir=ir/studio.wav predelay=4 hpf=200 wet=0.25
#reverb name=plate1 type=plate predelay=8 hpf=220 lpf=12000
#group drums send=room1:22
#track lead chip=synth voice=pluck group=lead send=plate1:40,hall2:20
```

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `name` | 英小文字で始まる英小文字、数字、`_` の 32 文字まで | `send=` で選ぶ名前。大文字は小文字にして読む。`reverb`、`delay`、`chorus` は使えない。同じ名前は 1 度だけ。新しい項目を 1 つでも書く行は、名前が要る |
| `type` | room、hall、plate、conv | room、hall、plate は従来の Freeverb 系 (`room=`、`damp=` も使える)。conv は IR の畳み込み。`ir=` か `preset=` だけを書いて `type` を省くと conv |
| `ir` | WAV のパス | conv の IR。空白を含まないパス。相対パスは `#sf2` と同じく、プログラムの作業フォルダから。`preset=` とは同時に書けない |
| `preset` | hall、plate、room、spring、box | conv の IR を、ファイル無しで合成する (次の節) |
| `norm` | on、off | IR のエネルギー (左右の平均) を 1 にそろえる。既定は on |
| `predelay` | 0〜500 ms | 残響が始まるまでの遅れ。0 のとき、合成 IR も WAV の IR も、入力と同じ時刻から鳴る (レイテンシは無い) |
| `hpf`、`lpf` | hpf 0〜2000 Hz、lpf 0 か 200〜19000 Hz | 戻りの低域と高域のカット (2 次のバターワース。0 で切る)。既定は 0 |
| `wet` | 0〜1 (conv は 0〜2) | 戻りの量。conv の既定は 0.3、Freeverb 系は型の既定 |
| `width` | 0〜1 | 0 で戻りが左右同じ (モノラル)、1 で IR か Freeverb のままの左右 |
| `duck`、`duckthresh`、`duckattack`、`duckrelease` | duck -48〜0 dB、thresh -80〜0 dB、attack 0.1〜500 ms、release 5〜5000 ms | ダッキング。下の節 |

### 畳み込み (`type=conv`)

- 作りは、IR の先頭 64 タップを時間領域の FIR で畳み、残りを、ブロック長が 4 倍ずつ増える (64、256、1024、4096) overlap-save の FFT の段で畳む (`PartitionedConvolver`)。各段の担当範囲の先頭がその段のブロック長以上なので、入力が揃うのを待たずに出力が決まり、**レイテンシは 0** (1 サンプル目の入力に、IR の先頭のタップが同じサンプルで出る)。FFT は自前の基数 2 の実数 FFT (`RealFft`。外部のソースは使わない。THIRD_PARTY_NOTICES の 5)。
- 段の境目は、`process()` に渡したフレーム数ではなく、1 サンプルずつ進める内部のカウンターで決まる。そのため、一括の `render()` と、`ModernSongStream` の 1024 フレームずつの描画は、塊の切り方によらずビットまで同じになる。
- 入力は、送りのトラックを足した 1 本のモノラル (従来の送りと同じ)。ステレオの IR は、左の IR を左の戻り、右の IR を右の戻りにする (入力が左右別の「真のステレオ」の 4 経路ではない)。モノラルの IR は左右同じ戻りになる (`width` は効かない)。
- WAV の IR は、PCM の 8、16、24、32 bit と、float の 32、64 bit (WAVE_FORMAT_EXTENSIBLE を含む)。3 チャンネル以上は最初の 2 本だけを使う。5,760,000 フレーム (192 kHz で 30 秒) を超えると読み込みを断る。曲のサンプルレートと違う IR は、曲のレートに変換する (カイザーウィンドウ β=9、片側 32 のゼロ交差の sinc。下げるときは新しいナイキストで遮断する。孤立したインパルスの高さは、下げるときだけ遮断の分 (新しいレート / 古いレート) だけ小さくなる)。変換は、`ModernSong` を描く (またはストリームを作る) たびに、曲のレートで 1 回だけ行う。
- `norm=on` なら、IR の左右の平均のエネルギー (二乗の和) を 1 にそろえる。そのため `wet=1` の戻りは、白色ノイズの入力と同じ大きさになり、IR の録音の音量に左右されない。既定の `wet=0.3` で、単位インパルスの戻りのエネルギーは Freeverb の hall の既定 (`wet=0.28`) の +0.87 dB (測定。下の数字)。
- IR の長さが曲の `#tail` (最後のイベントのあとに描く秒数) より長いと、尾が途中で切れる。SongLint は、`preset=` の残響時間 (3 つの帯域のうち最長) が `#tail` より長いと警告する (WAV の IR の長さは読まないので、警告しない)。
- IR の準備 (合成とパーティションの FFT) は、リバーブを作るときに 1 度だけ、2 秒のステレオの IR で約 9 ms、4 秒で約 19 ms (測定)。

### 合成 IR (`preset=`)

著作権のある IR は同梱しない。`preset=` は、シード固定の乱数と式だけで IR を作る (同じ設定、同じサンプルレートなら、同じ IR。Debug と Release でも同じ)。作り方は、(1) 7 つの帯域 (中心 125 Hz から 8 kHz の 1 オクターブごと) のノイズを、それぞれの残響時間で指数減衰させて足す。残響時間は 125 Hz、1 kHz、8 kHz の 3 点 (`rtlow`、`rt60`、`rthigh`) から、周波数の対数で直線に補間する。(2) 尾の反射の密度を、時間の 2 乗で増やし、`diffuse` ミリ秒で満杯にする (それまではまばらな反射で、エネルギーは同じ)。(3) 初期反射のタップを足す (`early` のエネルギー比 dB、個数は型ごと)。左右は別のシード (同じ `seed` でも別のノイズ) で作る。

| preset | rt60 / rtlow / rthigh (秒) | diffuse (ms) | 初期反射 | 特徴 |
| --- | --- | --- | --- | --- |
| hall | 2.2 / 2.8 / 1.2 | 90 | 18 個、6〜90 ms、-6 dB | 長い尾、ゆっくり密になる |
| plate | 1.6 / 1.8 / 1.5 | 6 | 無し | すぐ密になる。高域が長く残る |
| room | 0.7 / 0.8 / 0.45 | 30 | 12 個、2.5〜35 ms、-3 dB | 短い部屋 |
| spring | 2.0 / 2.2 / 0.8 | 40 | 無し | 38 ms ごと (左) と 41 ms ごと (右) に、3.5 kHz から 250 Hz へ下降する 12 ms のチャープが繰り返す。繰り返しの減衰は、ほかの型と同じ帯域ごとの残響時間。尾のノイズは -16 dB。チャープの外の帯域 (500 Hz 以下、4 kHz 以上) は指定どおりに減衰しない (下の「数字で確かめたこと」) |
| box | 0.25 / 0.3 / 0.15 | 10 | 10 個、3.7 ms 間隔 | 小さな箱。等間隔の反射がくし形の色付けになる |

`rt60=` を書くと、`rtlow` と `rthigh` は、`rt60` に比例して動く (低域と高域の比は保たれる)。`rtlow=` と `rthigh=` は、それを上書きする。`early=<dB>` は初期反射の量 (尾に対するエネルギー比。-40〜12。初期反射の無い型に書くと 12 個を足す)、`early=off` は無し。`length=<秒>` は IR の長さ (既定は最長の残響時間の 1.2 倍、上限 12 秒。最後の 10% は 0 へ落とす)。`diffuse=<ms>` (0〜500)、`seed=<整数>`。

### 戻りの処理

流れは、入力 → hpf → lpf → プリディレイ → リバーブ本体 → 幅 → wet → ダッキング。hpf、lpf、プリディレイは時間に依らない処理なので、本体の前に置いても戻りに置いても同じ音になり、入力 1 本の側で済ませるほうが安い。Freeverb 系 (`type=room、hall、plate`) は、`StereoReverb::Stream` が hpf、プリディレイ、wet、幅を持つので、`lpf` とダッキングだけを足す。この 2 つを書かない名前付きの Freeverb 系は、従来の `StereoReverb::Stream` と同じ値を返す (試験で確認)。

ダッキングは、`duck=-6` のように負の dB を書くと有効になる。リバーブに入る信号 (フィルターの前) の絶対値を、アタック `duckattack` (既定 10 ms)、リリース `duckrelease` (既定 250 ms) の 1 次の追従で検出する。検出値が `duckthresh` (既定 -40 dB) を超えたぶんの 1/12 (dB) だけ、`duck` の深さに近づけて戻りを下げる (しきい値より 12 dB 以上高ければ、`duck` の全部)。入力が止まれば、`duckrelease` で元に戻る。トラックの音を直接検出するのではなく、バスに足した送りの和を検出する。

### 送り先の選び方

- トラックに `send=hall2:35`。複数なら `send=reverb:10,hall2:35,room1:20`。名前は `#reverb name=` で付けたもので、曲のどこに書いてもよい (全部読んでから照合する)。量は % (0〜100)。
- `#group drums send=room1:22` は、そのグループの全トラックに足される。トラックが同じ名前を `send=` に書いていれば、トラックの量が使われる (0 を書けば、そのトラックだけ送らない)。`reverb`、`delay`、`chorus` にも使える。同じグループを何行かに分けて書いたときは、あとの行が同じ名前を置き換え、違う名前は足される。
- 名前付きの戻りは、`send_<名前>` のステムとして、`send_reverb`、`send_delay`、`send_chorus` のあとに、名前を書いた順に並ぶ。ステムの和がミックスになる関係は保たれる。戻りの足し算の順は、従来の 3 つ、名前付きの順。
- どのトラックも送らない名前付きのリバーブは、状態も IR も作らず、ステムも出ない。
- `ModernSong` を API で使うときは、`Options::namedReverbs` に `NamedReverbSettings` を足し、`TrackSpec::namedSends` に `{名前, 0〜1}` を足す。名前の重なり、予約の名前 (`reverb`、`delay`、`chorus`)、`send_<名前>` と同じ名前のグループ、存在しない送り先、範囲外の量は、`render()` と `ModernSongStream` が `std::invalid_argument` を投げる。`NamedReverbStream` は 1 つのリバーブを 1 サンプルずつ流す部品で、曲の外でも使える。

### 検査 (SongLint と ModernSongScript)

行と列つきで報告する (SongLint は列、`ModernSongScript::parse` は行)。

- Error: `type=conv` に `ir=` も `preset=` も無い、両方ある、`preset` の名前が違う、範囲の外 (`rt60=99`)、数でない、`type` に合わない項目 (`room=` を conv に、`rt60=` を Freeverb 系に)、`ir=` の IR に合成の項目 (`rt60=` など)、`duck=` を書かずに `duckattack=` だけ、項目にない語 (`bogus=1`)、名前が無い、予約の名前、名前の形が違う、同じ名前が 2 回、`send=` と `#group` の `send=` の送り先が未定義 (定義済みの名前を一覧に出す)。
- Warning: `preset=` の残響時間が `#tail` より長い。
- `ir=` のファイルが読めない (開けない、WAV でない、読めない形式) は、`ModernSongScript::parse` が行つきで報告する。SongLint は書き方だけを調べ、ファイルは読まない。

### 数字で確かめたこと

聴けないので、時間、周波数、ビット、エネルギーだけを測った (tests/TestReverbConvolver.cpp、TestReverbSynthIr.cpp、TestNamedReverb.cpp)。

- FFT 畳み込みと直接の畳み込み (double) の差: IR の長さ 1〜12000、4 秒のステレオまでで、誤差の rms は基準の rms に対して -130 dB から -152 dB (要求は -100 dB 以下。float の FFT の誤差)。IR の長さが 1、64 の境、段の数が 0〜5 のどれでも一致する。
- レイテンシ: 単位インパルスを入れた同じサンプルに IR の先頭 (`h[0]`) がそのまま出る。
- 残響時間 (シュレーダーの後ろ向き積分の -5 〜 -35 dB の傾きから、-60 dB に伸ばした値 T30): hall の指定 125 Hz / 1 kHz / 8 kHz が 2.8 / 2.2 / 1.2 秒に対して、1 オクターブ帯域の T30 は 2.81 / 2.22 / 1.29 秒。plate の 1.8 / 1.6 / 1.5 に対して 1.84 / 1.57 / 1.49。room の 0.8 / 0.7 / 0.45 に対して 0.74 / 0.67 / 0.44。box の 0.3 / 0.25 / 0.15 に対して 0.29 / 0.23 / 0.14。spring は全体の T30 が 1.90 秒 (指定 2.0。試験の許容は ±20%) で、チャープのある 1 kHz から 4 kHz の帯域は指定の ±10% (全帯域を 2.0 秒にしたとき 2.05、2.01、2.02 秒)。500 Hz 以下の低域は、チャープにエネルギーが少なく指定より遅く減衰する (同じ指定で、スペクトルを切った帯域の T30 が 125、250、500 Hz で 3.88、2.92、2.39 秒)。`rtlow` と `rthigh` は spring には指定どおりには効かない (rthigh=0.3 でも 8 kHz の帯域は 1.3 秒)。1 kHz は指定の ±10%、125 Hz と 8 kHz は ±15% の許容で、全体の T30 は 3 つの指定の最小と最大の間に入る (hall の全体は 1.95 秒)。1 オクターブ帯域の測定は、隣の帯域の漏れで、中心から離れた帯域ほど指定からずれる
- 平坦な残響時間 (3 つの帯域が同じ) を 0.4、1.0、2.5 秒に指定すると、全体の T30 は指定の ±6% 以内、250 Hz、1 kHz、4 kHz の 1 オクターブ帯域は ±10% 以内。22050、44100、48000、96000 Hz でも同じ。
- Freeverb 系との比較 (全体の T30 を Freeverb の値に合わせた合成 IR と、シュレーダー積分の曲線を -5〜-40 dB の範囲で比べた最大の差): room は Freeverb の T30 0.685 秒に合う rt60 = 0.862 秒の合成 IR で、曲線の差が最大 1.44 dB。hall は T30 2.345 秒、rt60 = 2.677 秒で 2.09 dB。plate は T30 1.209 秒、rt60 = 1.278 秒で 2.17 dB (どれも合成 IR の T30 は Freeverb と 0.05% 以内)。立ち上がりは違う。hall の 0.1 秒の時点の残りエネルギーは Freeverb が -1.4 dB、合成 IR が -4.6 dB (Freeverb はコムの反復で、最初の 0.1 秒にほとんど減衰しない)
- 48 kHz の IR を 44.1 kHz に変換: 1 kHz の正弦波は振幅 0.5 を ±0.005、波形の位置の誤差 0.002 以内。インパルスの位置は 44100/48000 倍で ±0.5 サンプル以内。48 kHz の 20 kHz の正弦波を 32 kHz に下げると、-60 dB 以下に消える。合成 IR の T30 は、変換の前と後で 2% 以内。
- 戻りの hpf、lpf は 2 次のバターワース: 遮断周波数で -3 dB (±0.3 dB)、1 オクターブ外で約 -12 dB (±1 dB)。プリディレイは指定の遅れ (サンプルに丸めた値) ちょうどで出る。
- ダッキング (`duck=-12`、しきい値より 12 dB 以上高い入力): 入力の途中で戻りが 12 dB 下がり (±0.6 dB)、入力が止まって 1 秒あとには戻っている (±0.5 dB)。しきい値より小さな入力は 1 ビットも下がらない。
- 一括の `render()` と `ModernSongStream` のビット一致: 塊が 1、63、511、1024、4097、不揃い (最大 3000)、曲全体のどれでも一致 (畳み込み 3 種、Freeverb 系の名前付き、ダッキング、グループの送り、従来の送りを全部使う曲)。同じ曲を 2 回描いても、読み直しても同じビット。
- 例は `examples/conv_space.mml` (ハッシュは tests/modern_hashes.txt の `example conv_space`)。

### CPU 時間 (Release、tests/ReverbBench.cpp で測定)

Release (`/O2`)、この PC でほかの作業を止めた状態 (build ロックを通した `mml_reverb_bench`) で、44.1 kHz のモノラル入力を 7 回流した最小。`PartitionedConvolver` はステレオの IR、先頭 64 タップ (既定)。512 フレームの予算は 11.6 ms。

| IR の長さ | 1 秒の音を処理する時間 | 1 コアに占める割合 | 512 フレーム 1 回の平均 | 512 フレーム 1 回の最悪 (7 回の中央値) |
| --- | --- | --- | --- | --- |
| 2 秒 | 7.9 ms | 0.8% | 0.09 ms | 0.65 ms |
| 4 秒 | 9.6 ms | 1.0% | 0.11 ms | 0.89 ms |

`read()` の塊の大きさごと (先頭 64 タップ、1 秒の音を処理する時間 / 1 回の最悪):

| IR の長さ | 64 | 128 | 256 | 512 | 1024 | 2048 フレーム |
| --- | --- | --- | --- | --- | --- | --- |
| 2 秒 | 7.4 ms / 0.54 ms | 7.3 / 0.54 | 7.4 / 0.46 | 7.3 / 0.58 | 7.3 / 0.70 | 7.0 / 0.72 |
| 4 秒 | 9.6 ms / 1.02 ms | 9.4 / 0.84 | 9.3 / 0.76 | 9.2 / 0.89 | 9.3 / 0.87 | 9.1 / 0.96 |

内部の処理は 1 サンプルずつなので、塊の大きさで合計の時間は変わらない。1 回の最悪は、ブロック長 4096 の段が動く塊 (4096 サンプルに 1 回) の時間。先頭のタップ数 (`PartitionedConvolver::Config::headTaps`) は 32、64、128、256 を測り、1 秒あたり 5.9〜8.9 ms で大きな差は無かった。最後の段のブロック長の上限 `maxBlock` は 4096 を既定にした (ほかの作業が動いている状態で測った比較では、8192 だと 1 回の最悪が約 2 倍、1024 だと平均が 1.3〜1.5 倍)。

返り全体 (`NamedReverbStream`: hpf、lpf、プリディレイ、畳み込み、ダッキング。512 フレームずつ):

| 設定 | 1 秒の音 | 512 フレーム 1 回の平均 | 最悪 |
| --- | --- | --- | --- |
| 畳み込み、2 秒の IR、追加の処理なし | 9.0 ms | 0.11 ms | 0.63 ms |
| 畳み込み、2 秒の IR、hpf + lpf + predelay + duck | 10.6 ms | 0.12 ms | 0.67 ms |
| 畳み込み、4 秒の IR、同上 | 12.9 ms | 0.15 ms | 0.92 ms |
| 名前付きの Freeverb 系 (hall) | 1.4 ms | 0.02 ms | 0.04 ms |
| 従来の `StereoReverb::Stream` (hall) | 1.3 ms | 0.02 ms | 0.04 ms |

畳み込みの返りは 1 つで、Freeverb 系の約 6〜9 倍の時間。送りの返りごとにこの時間が足される。IR の準備 (合成とパーティションの FFT) は、2 秒のステレオで約 9 ms、4 秒で約 19 ms (曲を描く前かストリームを作るときに 1 度)。数字は `mml_reverb_bench` (tests/ReverbBench.cpp) で測り直せる。

既存の曲の描画時間は変わらない (`examples/` の 4 曲を、足す前と後のヘッダーで 7 回測った最小。stereo_space 454 → 435 ms、mix_chain 1643 → 1523 ms、sends_and_macros 759 → 692 ms、double_lead 961 → 899 ms。ばらつきの範囲)。`examples/conv_space.mml` は 2.28 秒かかるが、増えた分は、送りのあるトラックをもう 1 度単独で描く分 (チップの描画) で、畳み込みの分ではない。

### 制限

- 戻りの入力はモノラル。IR の左右を別々に畳むので、ステレオの IR の左右の違いは戻りの左右の違いになるが、入力の定位は戻りの定位に残らない。
- 畳み込みの音が Freeverb 系より良いかは、まだ聴いて確かめていない。第 2 版と実験曲は同じ Freeverb 系で評価が分かれたので、効果は仮説。
- IR の長さは、`render()` が描く長さ (`#tail`) で切れる。IR を 8 秒以上にしても、描く長さが足りなければ尾は聞こえない。
- WAV の IR の権利は、曲を作る側の責任 (OpenAIR などの IR は個別の条件がある)。

## 質を落とす処理とテープの揺れ、逆再生リバーブ (`#group` の追加の項目)

ローファイ、グリッチ、逆再生の技法を、近似でなく本物の処理で書くための項目。どれも `#group` の行に書き、書いた項目だけが効く。1 つも書かない曲の出力は 1 ビットも変わらない (`drive=` だけの曲は、従来の `Saturator` をそのまま通る)。

```
#group lofi gain=-3 hpf=100 sat=tape drive=8 os=2 wow=12 wowrate=0.8 flutter=4 flutterrate=9 wander=3 bits=8 srate=11025 crushdither=on
#group pad revsend=40 revtime=1.2 revdamp=0.5
```

通る順は、hpf、テープの揺れ、サチュレーション、ビットクラッシャー、width。テープの揺れを先にするのは揺れたあとの音を歪ませるため、ビットクラッシャーを後ろにするのは粗さを最後に残すため。同じグループを何行かに分けて書くと、あとの行が書いた項目だけを変える。`bits=off`、`srate=off`、`wow=0`、`flutter=0`、`wander=0`、`revsend=0` でその処理を切る。

### ビットクラッシャーとサンプルレート低下 (`bits=` `srate=` `crushdither=`)

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `bits` | 1〜16 (小数も可)、`off` | 量子化のビット数。整数の -S から S-1 (S は 2^(bits-1)) に丸める PCM と同じ形で、無音は 0 のまま、段数は 2^bits。小数は S が小数になり、段数は 2^bits を超えない。±1 を超える入力は ±1 で切る。`bits=1` は -1 と 0 の 2 値になり直流がずれる |
| `srate` | 100〜96000 Hz、`off` | ゼロ次ホールド。補間も帯域制限もしないので、折り返しをそのまま残す。整数の Hz に丸め、位相は整数で数えるので、44100 に割り切れない値 (8000 など) でも 1 秒にちょうど 8000 回サンプリングする。サンプルレート以上の値は、描くときに `std::invalid_argument` |
| `crushdither` | on、off | 量子化の前に TPDF のディザ (±1 段) を足す。シード固定の乱数で、グループの番号と左右から決まる。既定は off |

`#dither` (16 bit への変換のディザ) とは別の項目。`bits` と `srate` を両方書くと、サンプリングした値を量子化して保持する。

### テープの揺れ (`wow=` `flutter=` `wander=`)

グループの音を、遅れが時間で変わる遅延線に通して、ピッチを揺らす。遅れの変化 d(t) の時間微分がピッチの変化なので、遅れを正弦にして、ピッチの最大の変化が指定の cent になるように振幅を決める (振幅 = (2^(cent/1200) - 1) fs / (2π f) フレーム)。読み出しは 4 点の 3 次補間 (Catmull-Rom)。左右には同じ遅れを使う。

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `wow` / `wowrate` | 0〜100 cent / 0.1〜3 Hz (既定 0.8) | 遅い揺れの深さ (ピーク) と周波数 |
| `flutter` / `flutterrate` | 0〜50 cent / 3〜20 Hz (既定 9) | 速い揺れ |
| `wander` / `wanderrate` | 0〜50 cent / 0.2〜10 Hz (既定 2) | ランダムな揺れ。深さはピッチの変化の RMS。乱数の点を cos で滑らかにつないだ遅れで、シード固定 (グループの番号から決まる)。何度描いても同じ |

遅れは負にできないので、揺れの中心を、振幅の合計 + 3 フレームだけ遅らせる。曲の頭から、そのグループの音がその分だけ遅れる (`GroupFx::latencyFrames()`)。20 cent の wow を 0.5 Hz で書くと約 3.7 ms。ほかのグループと時間をそろえたいときは、遅れても困らないグループ (パッド、鍵盤) に使う。

### サチュレーションの型 (`sat=` `os=`)

`drive=` (dB) が入力の利得で、`sat=` が曲線の型。`drive` が無く `sat` か `os` だけを書いたときは、drive は 6 dB。すべて、小さな信号の利得は 1 (y = f(g x) / g)。

| `sat` | 性質 |
| --- | --- |
| `tanh` | 従来の `drive=` の曲線。奇数次 |
| `hard` | ±1 で切る。奇数次。折り返しが多い |
| `fold` | ±1 を超えた分が折り返す (三角波のフォールド)。奇数次 |
| `tube` | tanh(u + 0.5) を傾きで揃え直した非対称の曲線。偶数次 (2 次) が主 |
| `tape` | 軽い非対称の tanh に、直前の出力を 0.12 倍して戻す項 (行きと帰りで曲線がずれるヒステリシス風の傾き)。偶数次と奇数次の両方 |

`tube` と `tape` は上下非対称で直流が出るので、出力で 10 Hz のハイパスをかけて除く。`os` は 1 (なし)、2 (急峻な半帯域フィルター 1 段)、4 (2 段。既定)。`drive=` だけ、または `sat=tanh os=4` は、従来と同じ `Saturator` で、値も同じ。`os=1` は折り返しを残すので、粗い音にも使える。

既存の `drive` との関係: `drive=12` は `sat=tanh drive=12 os=4` と 1 ビットも違わない。`sat=hard` は、tanh の丸みの代わりに ±1 で切る (drive が深いほど矩形波に近づく)。`sat=tape` は小さな音を歪ませにくく、大きな音で偶数次の混じった丸みが出る。

### 逆再生リバーブ (`revsend=` `revtime=` `revdamp=`)

音の前に、残響の尾を逆向きにした膨らみを置く。リバーブの応答を時間の逆向きに流した w[t] = Σ h[k] x[t+k] (k は 0 以上の先の入力) を作るので、音の頭の手前で尾が膨らんでピークになり、その音のあとにはその音から出る wet が無い (厳密に 0)。

| 項目 | 範囲 | 意味 |
| --- | --- | --- |
| `revsend` | 0〜100 % | 入力の量。0 なら通らない。入力は送りと同じく、グループのゲインとダッキングのあと、グループの処理 (hpf など) の前の音の、左右の平均 |
| `revtime` | 0.2〜2 秒 (既定 1) | 尾が 60 dB 下がるまでの長さ。先読みの長さでもある |
| `revdamp` | 0〜1 (既定 0.4) | 尾の高域の減衰 |

戻りは左右別 (Freeverb 系のコムを左右で 23 サンプルずらして、その核を逆向きに通す) で、ステム `send_reverse` になり、送りの戻りのあと、マスターのゲインの前に mix へ足される。グループ名 `send_reverse` は予約。

- 先読み: 出力のフレーム i を出すには、入力が i + 1.25 × revtime 秒ほど先まで要る。入力を hop = revtime / 4 (最低 256 フレーム) ごとの区間に切り、各区間を (hop + revtime) 先まで取って逆順にし、状態を空にした核に通して逆順に戻す。区間の位置は曲の頭からの絶対フレームなので、入力をどう細切れに渡しても同じ float になる。
- 曲の頭から revtime 未満の所にある音は、膨らみが曲の頭で切れる (一括の `render()` もストリームも同じ)。
- ストリーム: `ModernSongStream` は、尾を出せるところまでミックスの音をためて待たせるので、`read()` が返す音は一括の `render()` の続きとビットまで同じ。代わりに、取り出しが `latencyFrames()` フレームほど遅れる (ゲームの層の切り替えなどの命令が、音になって返るまでの遅れの目安)。層のゲインは、先へ進めた入力の位置で掛かり、尾の入力にも掛かる。
- CPU: 区間ごとに (hop + revtime) 分を流し直すので、(hop + revtime) / hop 倍の長さを核に流す。実測は下の「測ったこと」。

### 測ったこと (tests/TestLofiFx.cpp)

聴けないので、tests/TestLofiFx.cpp が次を数字で測る (Debug と Release で同じ値)。

- 量子化: ゆっくりした上りを通して、`bits` 2、3、4、8、12 の段数が 2^bits 以下 (上限の 3/4 以上)。`bits=4.5` は 23 以下。無音は 0 のまま。誤差は半段以内。TPDF のディザは、振幅 0.3 の正弦の 3 次の歪みを -43.6 dB から -76.3 dB へ散らす。
- サンプルレート低下: 3 kHz の正弦を `srate=11025` に通すと、4 サンプルごとの階段になり、像が 8025 Hz (基音に対して -8.1 dB) と 14025 Hz (-12.0 dB) に出て、その間の 6000 Hz は -191 dB。`srate=8000` は 1 秒にちょうど 8000 回サンプリングする。
- テープの揺れ: 正の向きの零交差の間隔から作ったピッチの軌跡で、`wow=20 wowrate=1` は深さ 20.11 cent、周波数 1.0 Hz。`flutter=6 flutterrate=9` は 6.00 cent、9.0 Hz。`wander=4` は 30 秒で RMS 4.07 cent。中心の遅れはインパルスで確かめ (`wow=20 flutter=4` で 87 フレームに対し 88 に出る)、10 kHz の正弦の RMS は flutter 4 cent で -0.41 dB (15 kHz で -1.67 dB)。
- サチュレーション (1102.5 Hz、振幅 0.5、drive 12 dB、4 倍): 基音に対する 2 次 / 3 次は、tanh が -209 / -15.5 dB、hard が -206 / -12.9 dB、fold が -214 / +1.8 dB、tube が -14.9 / -17.7 dB (偶数次が主)、tape が -24.9 / -16.7 dB (両方)。tube と tape の直流は 2e-3 未満。小さな信号 (振幅 0.005) の利得は全部 ±0.01 dB。9.5 kHz、振幅 0.8、hard、drive 18 dB の 3 次の折り返し (15.6 kHz) は、`os=1` が -25.8 dB、`os=2` が -98.3 dB、`os=4` が -102.9 dB。
- 逆再生リバーブ: 3 秒の位置の 50 ms の雑音に対して、尾の RMS (10 ms のウィンドウ) のピークは音の頭の 40 ms 手前 (コムの最短の遅れ 25 ms とウィンドウの幅の分)。音の 1.0 秒前から 0.06 秒前へ、-73、-47、-26.5、-12.4 dB と膨らむ (0.9、0.5、0.2、0.06 秒前)。1.4 秒前 (revtime の外) は厳密に 0。音のあとは厳密に 0。入力を 1 フレーム、777 フレーム、ばらばらに渡しても出力はビットまで同じ。キックの曲 (`revsend=100 revtime=1`) でも、ピークは頭の 40 ms 手前。
- ストリーミング: 全項目を使う 4 グループの曲 (`#loop 2`、ダッキング、送り、`revsend` 2 グループ) を、塊 1、512、1000、ばらばら、曲全体で取り出して、一括の `render()` の mix とビットまで同じ。16 bit の `readPcm16` も `toPcm16(true)` と同じ。層のゲインを 1 にした `scheduleLayerGain` を足しても同じ。
- CPU (Release、44100 Hz、ステレオ 1 グループ、20 秒の音を通した時間。他の担当の作業が動いている PC で 1 回測った値で、目安): hpf だけのグループ 0.004 %、`sat=tanh os=4` (従来の Saturator) 0.38 %、`sat=tape os=4` 0.77 %、`sat=hard os=2` 0.16 %、`sat=fold os=1` 0.13 %、`wow+flutter+wander` 0.17 %、`bits=8 srate=11025` 0.016 %、逆再生リバーブ 0.51 % (revtime 0.5 秒)、0.52 % (1 秒)、0.55 % (2 秒)。いずれも 1 コアに対する割合。`[.lofi_bench]` のテスト (`mml_modern_tests "[.lofi_bench]"`) で測れる。
- 例 `examples/lofi_tape.mml` は SongLint に何も出さず、記録した PCM のハッシュ (tests/modern_hashes.txt の `example lofi_tape`) と一致し、ストリームもビットまで同じ。

### 見送ったもの

音符単位で逆向きに再生する sampler のサンプル (`Xrev=on`) は、WP3 (サンプラー) のブランチが `SamplerDevice.hpp`、`SamplerDriver.hpp`、`MmlExtensions.hpp` を大きく変えていて、パラメーターの番号と声の構造が衝突するので、このブランチでは実装していない。マルチバンドのコンプレッサーとステレオ幅の改良 (任意の項目) も入れていない。

## 人間らしい演奏

打ち込みの正確さを崩す指定。どれも、書かない曲の出力は 1 ビットも変わらない (`modern_hashes.txt` の既存の行は同じ)。

### 発音の揺れ (`#humanize`、`humanize=`)

```
#humanize time=6 vel=10 seed=1
#track bass chip=synth voice=saw-bass humanize=bias:12
#track kick chip=drums drum=kick humanize=off
#track lead chip=synth voice=square-lead humanize=time:8,vel:15,bias:-8
```

- `time` は発音の時刻の揺れの幅 (±ミリ秒、0〜100)。中心に寄った三角の分布で、幅の外には出ない。`vel` は音量の揺れの幅 (±%、0〜100)。音ごとのゲインを 1 ± vel% の一様な値にする (V の 16 段とは別に掛かる)。`bias` はトラックを一定の量だけ遅らせる (ミリ秒、-200〜200。負なら先に出す。ベースを遅らせ、リードを先に出すのに使う)。`seed` は曲全体の揺れの種。
- トラックの `humanize=` は、書いた項目だけ曲全体の `#humanize` を置き換える。`off` はそのトラックに曲全体の揺れを掛けない (`bias` は効く)。キックを揺らさず拍の軸にして、ほかを揺らす使い方ができる。
- 対象は synth、sampler、drums のトラックだけ。チップ音源 (opna、opm、nes ...) は揺らさない。機械の正確さをそのまま芸にする、という近藤浩治の考え方に合わせた。SongLint は、チップのトラックの `humanize=` を警告する。
- 揺れは (`seed`、トラック、tick、和音の最初の音名) だけで決まる。何度描いても同じ PCM で、`ModernSongStream` は塊の切り方によらず一括の `render()` とビットまで同じ。
- 時刻は tick の整数でなく、tick の先頭からのサンプル数 (`SeqEvent::sampleOffset`) で持つ。120 BPM で 1 tick が約 10 ミリ秒なので、tick 単位では ±1 の 3 段しか作れない。音ごとのゲインは `SeqEvent::c` (NoteOn のとき 1000 が 1 倍。0 は 1 倍) に入り、synth、sampler、drums が `ChipDriver::noteOnScaled` で受ける。
- 音が壊れないための決まり: 和音は 1 つの揺れを持つ。音の前の音量、定位、音色、X の変更は、その音といっしょに動く。切る時刻は、鳴らし始めた音と同じ量だけ動くので、音の長さは変わらない。同じチャンネルのイベントの順序は入れ替わらない (前の音の切りを、次の音の発音が追い越さない。追い越しそうなときは次の音が遅れる)。時刻は 0 より前にならず、最初のループ点をまたがず、1 周の最後の tick を越えない。Tempo、LoopPoint、End は動かさない。
- ダッキング (`#duck by=`) の合図の位置は、揺れた発音の時刻に合う。

### ダブリング (`double=`)

```
#track bass chip=synth voice=sub-bass group=bass double=12,7,-8,50,150
#track lead chip=synth voice=square-lead group=lead double=18,-9,-7,-70
#track pad chip=synth voice=pad group=pad double=on
```

`double=<遅れ ms>,<デチューン cent>,<音量 dB>,<定位>[,<lowcut Hz>]` は、そのトラックの複製を元のトラックの直後に作る。同じ旋律をもう 1 つの声で少しずらして重ねると、1 本の音が厚くなる (植松伸夫のベースと旋律、古代祐三の Super Saw)。

| 項目 | 範囲 | 意味 | `on` の値 |
|---|---|---|---|
| 遅れ | ミリ秒 0〜100 | 複製の発音を遅らせる。サンプル精度で、humanize の `bias` と同じ仕組み | 12 |
| デチューン | セント -100〜100 | 複製の音程のずれ。元の `Xtune` にも足される | +7 |
| 音量 | dB -60〜12 | 複製の音量。音ごとのゲインで掛かる | -6 |
| 定位 | -100 が左、100 が右 | 複製の定位。複製の MML の `P` と `Xpan` は捨てて、ここに固定する | 60 |
| lowcut | Hz 0 または 20〜2000 | 複製の低域を切る高域通過フィルター。0 は切らない | 0 |

- 数は左から書き、後ろの項目は省ける (省いた項目は `on` の値)。
- 複製は synth と、旋律の sampler (パーカッション以外) のトラックだけ。ドラムは種類ごとにチャンネルが 1 つで、複製のデチューンと定位が元にも掛かるので、`chip=drums`、`drum=`、`rhythm` とチップ音源 (opna、opm ...) の `double=` はエラー (行と列つき)。
- 複製は元のトラックが作ったイベントの写しで、MML は読み直さない (`Xarp=random` のような乱数が、トラック番号で変わらない)。Tempo、ループ点は元のトラックにあるので写さない。名前は `<元の名前>.double`、グループと `send=`、`humanize=` は元と同じ。複製には元と別のシードの揺れが掛かるので、2 つの声が別々に揺れる。
- 複製もチャンネルを 1 つ使う。足りなくなると、`ModernSong::render()` は、複製が何本で 1 本ごとに 1 チャンネル要ることを書いたエラーを投げる。SongLint は、同じことを複製を含めた本数で、溢れるトラックの `double=` の列に報告する (synth は 16、sampler は 15)。
- 複製は、ダッキング (`#duck by=`) の合図に数えない。
- **低域の痩せ**: 遅らせた複製を足すと、モノラルで聞いたときに、遅れの半周期にあたる低い音が打ち消し合う。12 ミリ秒の遅れは、41 Hz (E1) で逆位相に近い。ベースを複製するときは 5 つ目に `lowcut` を書いて、複製の低域を切る (複製だけが高域通過フィルターを通り、低域は元のトラックだけが受け持つ。切る周波数は、基音より上、150 Hz 前後)。tests/TestModernDouble.cpp は、41 Hz の音をモノラルで足したとき、切らないと基音が元の 35% 未満に痩せ、200 Hz で切ると元の 85% 以上が残ることを確かめる。SongLint は、`lowcut` なしで O3 の C 未満の音を複製したトラックを警告する。
- `double=` を書かない曲の出力は 1 ビットも変わらない。

### 繰り返す音のばらつき (`Xvary`)

```
#track hat chip=drums drum=hat group=drums
O4 Xvary=60 L16 [C C C C C C C C]32
#track bass chip=synth voice=saw-bass group=bass
O2 Xvary=35 L8 [C C >C< C]8
```

`Xvary=<%>` (0〜100) は、同じ音が繰り返されたときに、毎回少しずつ変える (清田のシェイカーのコピペしない工夫、Korb のランダムなピッチと複数のテイク、Kyd のアナログ機材の揺れ)。MML の中のコマンドなので、曲の途中で変えられる。% は変化の大きさで、100 が下の最大。

| 音源 | 発音ごとに変わるもの (100% のとき) |
|---|---|
| synth | 音程のずれ ±10 セント。発音のあいだ続く、音程 ±4 セントとカットオフ ±3 半音のゆっくりした揺れ (速さは 0.08〜0.45 Hz で、位相と合わせて発音ごとに違う) |
| drums | 音程 ±30 セント、減衰の長さ ±25%、明るさ (`tone`) ±20、アタックの鋭さ (`snap`) ±25 |
| sampler | 鍵域、ベロシティ域、定位、排他クラスが同じゾーンが複数あれば、発音ごとに順に選ぶ。音程 ±8 セントと、音の開始位置 (最大 2 ミリ秒。ループの始まりより手前まで) をずらす |

- 乱数は (チャンネル, 発音の通し番号) から作る。voice が元から持つ乱数 (ノイズ、ユニゾンの位相) は別なので、`Xvary` を付けても、ノイズとユニゾンの位相は変わらない。
- sampler で順に選ぶのは、同じ音の代わりになるゾーンだけ。ステレオの左右 (定位が違う) と重ねた音 (鍵域やベロシティ域が違う) は、順に選ぶと片方が消えるので、毎回全部鳴らす。同じ発音のゾーンには同じ音程のずれを掛けるので、左右が別々にずれることはない。SF2 の作りで、2 つの別のサンプルを、鍵域、ベロシティ域、定位が全く同じ 2 ゾーンに重ねている音色は、代わりのゾーンと区別できないので、発音ごとに片方だけが鳴る (確かめた GeneralUser GS の音色にはなかった)。GeneralUser GS (`MITIRU_MML_TEST_SF2`) のピアノ、ストリングス、GM のドラムキットで、`Xvary=100` にしても左右のバランスと音量が 1.5 dB 以内で変わらないことを tests/TestModernVary.cpp が確かめる。
- `Xvary=0` と書かない曲は、従来と 1 ビットも変わらない。範囲 (0〜100) の外は SongLint が警告する。チップ音源のトラックでは X は使われない。

## FM 音色を書く (`#fmvoice`)

OPM、OPNA、OPL の音色は、プリセットのほかに、オペレーターごとのパラメーターを曲のテキストに書いて作れる。C++ の `setFmVoice` を呼ばなくてよい。

```
#fmvoice name=brass chip=opna algo=4 fb=5 pan=center pms=0 ams=0 vel=4 velmod=0 lfo=3
         op1=ar:31,d1r:5,d2r:2,rr:7,d1l:3,tl:20,ks:1,mul:1,dt1:3,am:off op2=tl:2,ar:22 op3=tl:30 op4=tl:2,mul:2

#track lead chip=opna voice=brass group=lead
O4 L4 V13 E G A >C< @brass B A G E
```

- `#fmvoice` は長くなるので、字下げした次の行が `項目=値` (`op1=` など `#fmvoice` の項目) で始まれば、その行を続きとして 1 行につなぐ (何行でも続けられる)。行と列つきのエラーは、続きの行の位置を指す。字下げした MML の行は、続きにならない。
- 名前は `name=` か、`#fmvoice` の直後の 1 語。`voice=名前` で `#track` の最初の音色に、MML の `@名前` で途中の切り替えに使う (どちらも同じ音色)。同じ名前のプリセット (`brass` など) より、書いた音色が先に選ばれる。名前は英字で始まる英数字と `_`。`fm` で始められない (`@FM0` の記法と区別が付かないため)。
- `@名前` は、読み取りの前半が `@@n` (n は、そのチップの系列で定義した順の番号) に書き直す。定義が無い名前や、別のチップ用の名前は、`@` の位置の行と列つきのエラー。`;` から行末の注釈の中は触らない。
- 音色は、チップの系列ごとに定義する: `chip=opna` (OPNA の FM チャンネル)、`chip=opm`、`chip=opl`、`opl2`、`opl3`。OPL の音色は、`chip=` と同じか新しいチップのトラックで使える (OPL2 の音色を OPL3 のトラックで鳴らせるが、逆は不可。OPL3 の音色は波形 8 種を使える)。OPNA は 6 チャンネルの FM 部分だけ (SSG とリズムは別)。
- オペレーターは `op1=項目:値,項目:値,...`。OPNA と OPM は op1〜op4 を全部書く。番号は FM のアルゴリズムの図と同じ (op1 にフィードバックがかかり、アルゴリズム 0 の出力は op4、アルゴリズム 4 の出力は op2 と op4)。レジスタのスロット順 (op1、op3、op2、op4) への並べ替えは読み取りがする。OPL は op1 が変調器、op2 が搬送波の 2 つだけ (4 オペレーターの結合は使えない)。
- 範囲の外、そのチップに無い項目、足りないオペレーターは、行と列つきのエラー (`SongText::parse` の `problems`、`MmlValidator::validateSong`、`ModernSongScript::ParseResult::errors`)。

| 項目 | OPNA | OPM | OPL、OPL2、OPL3 |
| --- | --- | --- | --- |
| `algo` | 0〜7 | 0〜7 | 0 (変調器が搬送波を変調) か 1 (2 つを足す) |
| `fb` | 0〜7 | 0〜7 | 0〜7 |
| `pan` | left center right | 同じ | OPL3 だけ |
| `pms` `ams` | 0〜7、0〜3 | 同じ | 無い (オペレーターの `am` と `vib`) |
| `lfo` | 0〜7 (速さ。書くと LFO を入れる) | 0〜255 (LFRQ) | 無い |
| `pmd` `amd` `lfowave` | 無い | 0〜127、0〜127、saw square tri noise | 無い |
| `deepam` `deepvib` | 無い | 無い | on off (トレモロとビブラートを深くする) |
| `vel` `velmod` | 0〜16 | 0〜16 | 0〜16 |

LFO は実機と同じく、チップ全体に 1 つ。音色を選ぶと、その音色の `lfo` の値がチップに入る (あとから選んだ音色が勝つ)。
OPM の `pmd` はビブラートの深さで、`pms` が 0 でなければ音程が揺れる。`amd` はトレモロの深さで、`ams` が 0 でなく、オペレーターが `am:on` のときだけ音量が揺れる。
音色の `pan` は、その音色を選んだ時点 (`voice=` か `@名前`) で掛かる。トラックの `pan=` は MML の先頭の `P` と同じなので、定位はあとに書いた方が勝つ。`voice=` のトラックの `pan=left` は、音色の `pan` のあとに掛かって左になる。途中の `@名前` の音色が `pan` を持てば、そこから音色の定位に変わり、`pan` を書かない音色は定位を変えない。その後の `P` は、また音色の `pan` を上書きする。

オペレーターの項目:

| 項目 | OPNA | OPM | OPL |
| --- | --- | --- | --- |
| `ar` | 0〜31 | 0〜31 | 0〜15 |
| `d1r` | 0〜31 | 0〜31 | 0〜15 (減衰) |
| `d2r` | 0〜31 | 0〜31 | 無い |
| `rr` | 0〜15 | 0〜15 | 0〜15 |
| `d1l` | 0〜15 | 0〜15 | 0〜15 (サステインレベル) |
| `tl` | 0〜127 | 0〜127 | 0〜63 |
| `ks` | 0〜3 | 0〜3 | 無い (`ksl` 0〜3 と `ksr` on off) |
| `mul` | 0〜15 | 0〜15 | 0〜15 |
| `dt1` | 0〜7 | 0〜7 | 無い |
| `dt2` | 無い | 0〜3 | 無い |
| `am` | on off | on off | on off (トレモロ) |
| `wave` | 無い | 無い | OPL は 0、OPL2 は 0〜3、OPL3 は 0〜7 |
| `vib` `egt` | 無い | 無い | on off (ビブラート、サステインを保つか) |

### ベロシティと TL

MML の `V` (と `v`) は、音色のキャリアの TL に、V が 15 から 1 段下がるごとに足される。足す段数は音色の `vel=` (既定 4 = 約 3 dB。従来のプリセットと同じ)。`velmod=` を書くと、モジュレーターの TL にも V が 1 段下がるごとにその段数が足されて、弱い音ほど変調が浅く (暗く) なる。OPNA の従来のプリセットは出力側の 1 つのオペレーターしか動かさないが、`#fmvoice` の音色は、アルゴリズムのキャリアを全部動かす。V の既定は 12 で、音色を選んだ直後は V12 の減衰が入る (V15 を書けば減衰なし)。

測った値 (tests/TestMiscFmVoice.cpp): V15 と V8 の音量の差は、OPM、OPNA、OPL3 のどれでも、既定の `vel=4` で 21.08 dB、`vel=8` で 42.24 dB、`vel=0` で 0 dB (理論値は 21、42、0。試験は ±2〜3 dB を許す)。OPM の 2 オペレーターの音色 (op1 が op2 を変調) を V8 で鳴らしたスペクトルの重心は、`velmod=0` で 2977 Hz、`velmod=8` で 1429 Hz。

## 微分音 (`#tuning`、`N<鍵>`)

12 平均律でない音階を、曲のテキストに書ける。音律は synth、sampler、OPM、OPNA (FM と SSG)、OPL に効く。ドラム (`chip=drums`、`rhythm`、サンプラーのパーカッション) には掛からない。SN76489、AY、NES、Game Boy、SCC、SID は、最も近い 12 平均律の音で鳴る (周波数のレジスタに端数を持たせていない)。

```
#tuning 0 204 386 551 702 841 969 1200     ; 度数の cent の表。先頭の 0 は度数 0。最後が周期 (1200)
#tuning 0 9/8 5/4 11/8 3/2 13/8 7/4 2/1 tonic=69   ; 比 (3/2 の形) も書ける。tonic=69 で、鍵 69 が度数 0
#tuning edo=19                              ; 1 オクターブを 19 等分
#tuning scl=file.scl kbm=file.kbm           ; Scala の音階と鍵盤の対応
#tuning edo=31 tonic=60 ref=69:440 first=0 last=127 period=1200
#tuning off                                 ; 使わない
#track pad chip=synth tuning=off            ; このトラックには音律を掛けない
```

- cent の表は、先頭が 0 なら全部が度数 (最後の値が 1200 cent 以上なら、それが周期)。`period=` を書けば、それが周期。先頭が 0 でない書き方は Scala と同じで、度数 1 から並べ、最後が周期。値は cent (数) か比 (`3/2` の形)。度数は前より大きく周期より小さく。`.scl` は小数点のある値が cent、ない値が比 (Scala の決まり)。
- 鍵 k の音高は、鍵盤の対応が決める。対応を書かなければ、`tonic` (既定 60) の鍵が度数 0 で、鍵が 1 つ上がるごとに度数が 1 つ上がり、度数の数ごとに 1 周期上がる。度数の数は 12 でなくてよい。`ref=鍵:周波数` (既定 69:440) の鍵が、その周波数になる。`.kbm` を読むと、対応の大きさ、最初と最後の鍵、中央の鍵 (度数 0)、基準の鍵と周波数、オクターブの度数、鍵ごとの度数 (`x` は鳴らさない鍵) を持つ。鳴らさない鍵の音符は、イベントにならない (休符のように時間だけ進む)。
- MML の音符 (`C` `D` ...、和音 `'CEG'`) は、従来どおり 12 平均律の鍵 (オクターブ 4 の C = 鍵 60) を作り、その鍵が音律の度数になる。度数が 12 個を超える音階 (19 等分など) のために、`N<鍵>` で鍵の番号を直接書ける: `N69` (L の音長)、`N69,8` (八分音符)、`N69,8.` (付点)。`N` はオクターブの指定を無視する。音律を書かない曲の `N69` は、鍵 69 の 12 平均律の音。
- 音律を掛けた音は、最も近い 12 平均律の鍵と、そこからの差 (1/100 cent) の 2 つになって、チップに渡る (`SeqEvent::detune100`、`ChipDriver::noteOnTuned`)。和音の声は、声ごとに別の差を持つ (声ごとに別のトラックにしなくてよい)。synth と sampler は、発音ごとの音程に足す。OPM は KC と KF (半音を 64 に分ける。1.56 cent 刻み)、OPNA と OPL は F-Number で作る (OPNA は約 1 cent、OPL は 1.7 cent 以内の丸め)。`Xtune` は、これとは別にチャンネル全体へ足される。
- `scl=` と `kbm=` の相対パスは、作業ディレクトリから探す。読めなければ、曲のファイルの置き場からも探す (置き場は、呼ぶ側が `ModernSongScript::parse(text, soundFont, 置き場)`、`ChipSong::parse(text, 置き場)`、`MmlValidator::validateSong(text, 置き場)` に渡す。`mml_modern_demo --script` は渡している)。どちらにも無ければ、行と列つきのエラー。絶対パスは、そのまま読む。`#sf2`、`#sfz`、`ir=` の相対パスは、今までどおり作業ディレクトリだけから探す。
- 12 平均律の音律 (`#tuning edo=12`) と、音律を書かない曲の出力は、ビットまで同じ (tests/TestMiscTuning.cpp が synth、OPM、OPNA、OPL、sampler、drums で確かめる)。
- 行と列つきのエラー: 度数が昇順でない、`edo=0`、cent の表と `edo=`、`scl=` の 2 つ以上、読めない `.scl` と `.kbm`、基準の鍵が鳴らさない鍵、`#tuning` が 2 つ。SongLint は、音律を使うトラックの音域の警告 (12 平均律の音域) を出さない。

測った値 (tests/TestMiscTuning.cpp。基音の周波数を FFT で測り、書いた周波数との差): 19 等分の synth (6 音) は最大 0.38 cent、倍音 8〜14 の純正律 (exp3 の動機の度数 0 3 5 3 1 -1。440、605、715、605、495、385 Hz) は最大 0.34 cent。正弦波の音色の 19 等分 (5 音) は、OPM が最大 2.11 cent (12 平均律の A4 の系統的なずれは -0.57 cent)、OPNA が 0.85 cent (+0.08)、OPL2 が 1.18 cent (-0.41)、OPL3 が 1.17 cent (-0.41)。和音の声ごと (19 等分の 'CEG' の 3 声) は 10 cent 以内。いずれも試験の許容は 10 cent。例は `examples/microtonal_scale.mml`。

## 変奏 (`#variant`、`#part`)

8 小節などの部品 (パート) の候補を並べ、種から決まる擬似乱数で選んでつなぐ。同じ種からは、何度描いても同じ並びと同じ PCM。

```
#variant seed=5 count=6 first=intro last=outro repeat=off
#part intro weight=0 next=a,b
#track lead chip=synth voice=tri-lead group=melody
O5 L4 C E G E D F A F
#track bass chip=synth voice=saw-bass group=bass
O3 L2 C C G G
#part a weight=3 next=b,c,outro
#track lead
O5 L4 E G >C< G F A >D< A
#track bass
O3 L2 C G F G
```

- `#variant` の項目: `seed` (種。0〜2000000000)、`count` (並べる部品の数。1〜100000。既定 8)、`first` (最初の部品)、`last` (最後の部品。途中には現れない)、`repeat=off` (ほかに選べる部品があるかぎり、同じ部品を続けない)。
- `#part 名前 [weight=N] [next=a,b,...]`: 部品の始まり。`weight` は選ばれやすさ (既定 1。0 なら `first` か `next` で名指しされたときだけ)。`next` は、この部品の次に選べる部品 (書かなければどれでも。`*` もどれでも)。V で終わる部品の次を I で始まる部品に限る、といったつなぎのルールを、これで書く。`last` に続けられない部品が選ばれたときは、並びを決めるときに `std::invalid_argument` (どの部品の次に何を選べなかったか)。
- 部品の中の `#track` は、同じ名前が 1 本のトラックにまとまる。最初の宣言が項目 (`chip=` `voice=` `group=` ...) を決め、2 つ目以降の部品では `#track 名前` だけでよい (項目を書くなら、最初と同じにする)。そのトラックが無い部品は休む。部品の長さは、その部品の全トラックのうち最も長い物で、全トラックが同じ長さを占める。
- 各部品の MML は、O4 L4 V12 の初期値から読み始める (前の部品の O、L、V、Q、X は引き継がない。シンセの X パラメーターは Driver の状態なので、前の部品の物が残る)。部品の外にトラックは書けない (#part があるとき)。
- 種は、曲に書く (`seed=`)。ゲームは `ModernSong::setVariantSeed(seed)` で、再生のたびに渡せる。選んだ並びは `ModernSong::variantOrder()` で読める。`ModernSongStream` は、選んだ並びを 1 つの曲として、一括の `render()` とビットまで同じに流す。
- 終わりなく続けるときは `VariantStream(song, seed, partsPerSegment)`。部品を `partsPerSegment` 個ずつの区間に分けて、区間ごとの ModernSongStream を、区間の最後の部品のあとに順に始める。前の区間の残響の尾は、次の区間に重ねて足す。部品の選び方は区間をまたいで続くので、`next` の規則は継ぎ目でも守られる。`read()` は止まらず、塊の切り方によらず同じビットを返す。**一括の `render()` とはビットまで同じにならない**: 区間ごとにリミッター、コンプレッサー、送りの残響が別で、継ぎ目より前の状態は次の区間に引き継がれない (尾の音だけが足される)。
- 行と列つきのエラー: `#part` があるのに `#variant` が無い、`#part` の外のトラック、`next` `first` `last` の未定義の部品名、2 つ目以降の宣言の項目の食い違い、同じ部品の中の同名のトラック、同名の部品、`weight` の範囲、`#variant` が 2 つ、名前の無い `#part`。ChipSong は `#variant` を使えない (エラー)。

例は `examples/variant_parts.mml`。

## ドラム: ベロシティと帯域 (`Xvel`、`Xhpcut`、`Xlpcut`)

| 名前 | 単位と範囲 | 意味 |
| --- | --- | --- |
| `vel` | `off` `on` | `on` で、ベロシティ (発音の velocity と、チャンネルの音量 V/v の小さい方) が音色にも効く。スネアのスナッピー (ノイズの量) は V15 の 1 倍から V1 の 0.3 倍まで、キックのクリック (頭の 2 ミリ秒のノイズ) は (V/15) の 2 乗倍。V15 は従来と同じ音 |
| `hpcut` | Hz 0〜16000 (0 は標準の配合) | ハイハットとシンバルのノイズと金属音に通す高域通過のカットオフ |
| `lpcut` | Hz 0〜20000 (0 は掛けない) | 1 発ぶんの音に掛ける低域通過のカットオフ (どの種類にも掛けられる) |

音量は従来どおり V と v が setVolume で決める。`Xvel=on` が足すゲインは、発音の velocity がチャンネルの音量より弱いとき (API で渡したとき) の差だけで、MML では V と velocity が同じなので足されない。

ハイハットとシンバルのエネルギーが 8 kHz 以上に偏る原因は、ノイズの高域通過 (カットオフ 7.5 kHz、シンバルは 5.5 kHz) と金属音の高域通過 (7 kHz、シンバルは 5 kHz) が、種類ごとに固定の配合で、白色雑音は周波数に比例してエネルギーが大きいためだった。`Xtone` は、この 2 つのカットオフを ×0.66〜×1.5 の範囲で動かすだけなので、重心は下がらなかった。`Xhpcut` で高域通過を替え、`Xlpcut` で上を落とすと、帯域を決められる。測った値 (tests/TestMiscDrums.cpp。先頭 186 ms のスペクトル): 既定のハイハットは `Xtone` が 0、25、60 で 8 kHz 以上が 87.5%、91.1%、95.3% (パワーの重心 14.2、14.8、15.7 kHz)、オープンハイハットは 86.9%、90.5%、94.8%、シンバルは 78.5%、83.0%、89.0% (重心 13.2〜14.8 kHz)。`Xtone` を動かしても 8 割前後から動かない。`Xhpcut=2500 Xlpcut=4000` にすると、重心はハイハット 3742 Hz (既定 15422 Hz)、オープンハイハット 3742 Hz (15489 Hz)、シンバル 3207 Hz (14499 Hz)、8 kHz 以上は 5.2%、5.1%、3.6%。`Xvel=on` の V6 では、スネアの 3 kHz 以上の割合が 68.0% から 40.1%、キックの頭 128 サンプルの 3 kHz 以上の割合が 0.52% から 0.074% に下がる。例は `examples/drums_velocity_tone.mml`。

## NES の直流 (`dcblock=`)

NES の APU は、何も鳴らさない間も一定の直流を出す。出力には 10 Hz の直流除去 (DcBlocker) が入っているが、最初のサンプルから 0 の状態で始まるので、その直流が曲の頭の減衰する段差になる (tests/TestMiscNesDc.cpp で測った、無音の NES の最初の 50 ms のピーク: 既定 0.369、`dcblock=4` は 0)。グループに hpf を付けると、この段差が低いパルスになる。

`#track ... chip=nes dcblock=4` (Hz。0.5〜50) と書くと、そのチップの直流除去を、その遮断周波数の物に置き換え、最初のサンプルが 0 になる状態から始める。書かない曲の出力は変わらない。例は `examples/nes_dcblock.mml`。

## 決定論

- 乱数 (ノイズ、ユニゾンの初期位相、S&H の LFO、ディザ、ランダムのアルペジオ) は、(チャンネルと発音の通し番号) などから作ったシードの xorshift だけを使う。`rand()` と時刻は使わない。
- チャンネルとグループは状態を共有しない。一部のトラックだけを描いても、残りの音は 1 サンプルも変わらない。
- 同じバイナリでは、スレッド数 (`parallelGroups`) にもよらず同じ PCM。ビルド環境をまたいだ一致は確かめていない (`sin`、`exp2`、`tan` を使う)。
