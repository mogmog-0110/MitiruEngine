# 適応型音楽 (終わらないループ、区間の遷移、拍の通知、クロスフェード)

ゲームの状態に合わせて曲の側が動くための機能。`ModernSongStream`、`MultiChipStream`、`AdaptiveSongPlayer` が使う。
`#segment` を書かない曲、`#loop forever` を書かない曲は、出力が 1 ビットも変わらない。

## 最小の使い方

```
#tempo 120
#loop forever
#segment explore start=1 end=9  next=explore,battle layers=pad,bass fade=2
#segment battle  start=9 end=17 next=battle,explore layers=pad,bass,drums,lead fade=1
#segment victory start=17 end=19 next=return
#transition from=explore to=battle at=bar
#transition from=battle  to=explore at=end mode=crossfade beats=4
#track pad  chip=synth voice=pad group=pad
...
```

```cpp
auto parsed = mitiru_mml::ModernSongScript::parse(text);
mitiru_mml::ModernSongStream music(parsed.song);       // 最初の区間 (explore) から鳴る

// 音声コールバックの側 (1 回に 512 フレーム)
std::vector<mitiru_mml::BeatMarker> beats;
music.readWithBeats(out, 512, beats);                    // beats は、この塊に始まる拍。frame は position() と同じ数え方

// ゲームの側 (read() と同じスレッドから呼ぶ。ストリームはスレッドセーフではない)
const std::size_t battle = music.findSegment("battle");
mitiru_mml::TransitionTicket t = music.requestTransition(battle);   // #transition の規則どおり (explore から battle は at=bar)
// t.executeFrame: battle の最初の tick が鳴り始める出力フレーム。映像の切り替えをこの位置に合わせられる
```

クロスフェードは `AdaptiveSongPlayer` を使う (後述)。

## 文法

| 指示 | 意味 |
|---|---|
| `#loop forever` | ストリームが終わらずに繰り返す。API では `Options::loopCount` を 0 以下にしても同じ (`LOOP_FOREVER` = -1)。`render()` は終わりが無いので 1 回として描く |
| `#segment 名前 start=P end=P [next=名前,...] [layers=グループ,...] [fade=拍]` | 区間。`end` は含まない。P は小節 (`9`)、小節:拍 (`9:3`)、tick (`t1536`) |
| `#transition from=名前\|* to=名前 [at=...] [entry=...] [mode=...] [beats=N]` | 遷移の規則 |

`#segment` の項目:

- `next=` 区間が終わったあとの行き先を、`,` で区切って書く。先頭が既定。書かなければ自分の頭へ戻る (`self` と同じ)。`return` は、スティンガーとして割り込んだ位置へ戻る。ゲームは `setNextSegment()` で、ここに書いた行き先の中から選べる (書いていない行き先は選べない)
- `layers=` 区間に入ったとき、ここに書いたグループ (層) を 1、ほかを 0 にする。`fade=` の拍数の等パワーのフェード。曲の最初の区間は、フェードなしで始まる
- 区間は tick の範囲に付けた名前なので、`#loop` や `$` とは関係なく決まる。区間を使う曲では `$` の位置は無視する

`#transition` の項目:

- `at=` 実行する位置。`immediate` (実行できる最初の tick)、`beat` (次の拍の頭)、`bar` (次の小節の頭、既定)、`end` (今の区間の終わり)
- `entry=` `start` は遷移先の頭から (既定)。`position` は、今の区間の頭から数えた位置と同じ位置から (遷移先の長さで折り返す)
- `mode=` `cut` (既定) か `crossfade`。`crossfade` には `beats=` が要る
- 規則は `from` が一致する物を、`from=*` の物より先に探す。無ければ、次の小節の頭、遷移先の頭、cut

行と列つきの検査は `MmlValidator::validateSong()` が行う。読めない語は、その語の列を指す。無い区間の名前、重複、`end` が `start` 以前、`crossfade` に `beats=` が無い場合は、指示の行の頭を指す。無いグループを `layers=` に書いた場合は、ストリームを作るときに `std::invalid_argument` になる。

## ストリームの API

`ModernSongStream` (`MultiChipStream` は層以外の同じ関数を持つ。区間は `AdaptiveSpec` を引数で渡す):

```cpp
struct TransitionTicket { std::uint64_t executeFrame; std::int64_t targetTick; std::int32_t segment; };
struct BeatMarker { std::uint64_t frame; std::int64_t tick; std::int32_t segment; std::int64_t bar; std::int32_t beat;
                    std::uint64_t pass; bool barStart; bool segmentStart; };

ModernSongStream(const ModernSong&, const StartOptions& = {});          // StartOptions::initialSegment で最初の区間を選ぶ
TransitionTicket requestTransition(std::size_t segment, TransitionAt at, TransitionEntry entry = TransitionEntry::SegmentStart);
TransitionTicket requestTransition(std::size_t segment);                  // #transition の規則どおり
TransitionTicket predictTransition(...);                                  // 出さずに、実行される位置だけを返す
void setNextSegment(std::size_t segment, int next);                       // 区間 segment が終わったあとの行き先
std::size_t readWithBeats(float* out, std::size_t frames, std::vector<BeatMarker>& beats);
void setBeatCallback(std::function<void(const BeatMarker&)>);             // read() の中から呼ばれる
std::size_t currentSegment() const;  std::size_t findSegment(const std::string&) const;  std::size_t segmentCount() const;
std::uint64_t transitionLeadFrames() const;
```

### 遷移の時刻

遷移は「呼んだ時点の `position()` + `transitionLeadFrames()` 以降で、`at` に合う最初の tick」で実行される。

- 要求の時点で、チップはすでに `position()` より先まで進んでいる (処理のまとまり、リミッターの先読み、1 tick)。そこへは戻れないので、先に進んだ最大の量より後ろに実行を置く。この間隔 (`transitionLeadFrames()`、44.1 kHz で約 2700 フレーム = 60 ミリ秒) があるので、**遷移の時刻は `read()` の区切り方に依存しない**。同じ呼び出しの列 (どのフレームでどの要求を出したか) からは、同じ音が出る
- 呼んだ時刻から実行までの差は、`NextBar` なら最大で lead + 1 小節、`NextBeat` なら lead + 1 拍、`Immediate` なら lead + 1 tick。戻り値の `executeFrame` で確かめられる
- 要求は出した順に実行する。先の要求が実行されるまで、次の要求は待つ
- 実行の位置は、出力レートで数えた tick の頭のフレーム。チップは自分のレートで時間を数えるので、実際に音が鳴り始める位置は出力で 1 フレームほどずれることがある。遷移先の頭がドラムなら、`executeFrame` から 8 フレーム以内に最初の音が出る (試験で固定している)

### 遷移で何が起きるか

- 鳴っている音は離す。区間の終わりの tick にある NoteOff は実行されないので、これをしないと音が残る
- 遷移先より前の音量、定位、音色、パラメーターを順に当て直す。遷移先の区間だけを最初から鳴らしたときと同じ状態になる
- テンポは遷移先の位置で有効な値に合わせる
- 残響 (送り) は止めない。鳴り終わるまで続く
- 区間の終わりで自分の頭へ戻る折り返し (`next=` を書かない) は、`#loop` と同じ折り返しで、音の解放も状態の当て直しもしない。区間が曲全体なら、`#loop forever` と同じビット列になる (試験で確かめてある)

### 区間のつなぎのグラフ

`next=` と `setNextSegment()` で、ゲームの状態を使って行き先を選ぶ。

```
#segment a start=1 end=3 next=b,c      # 既定は b
#segment b start=3 end=5 next=a
#segment c start=5 end=7 next=a
```

```cpp
music.setNextSegment(music.findSegment("a"), static_cast<int>(music.findSegment("c")));   // a が終わったら c へ
```

選択は `position()` + lead 以降に終わる区間から効く。`next=` に書いていない区間を選ぶと `std::invalid_argument`。

### スティンガー

`next=return` の区間は、要求で割り込んだ区間へ戻る。戻る位置は、割り込んだ tick (小節の頭に合わせて割り込めば、その小節の頭)。

```
#segment field start=1 end=5
#segment hit   start=5 end=6 next=return
```

`requestTransition(hit, TransitionAt::NextBar)` で、次の小節の頭から 1 小節のスティンガーが鳴り、そのあと割り込まれた小節の頭へ戻る。

### 拍と小節の通知

`readWithBeats()` は、その塊に始まる拍を返す。`BeatMarker::frame` は出力フレーム番号 (`position()` と同じ数え方) で、そのフレームのサンプルから拍が始まる。
`bar` と `beat` は曲の拍子 (`#meter`、MML の `M`) の小節の表から出す (`bar` は曲の頭から数えた小節、`beat` は小節の中の拍。どちらも 0 から)。区間が自分の頭へ戻ると `pass` が増える。遷移でその区間に入った最初の拍には `segmentStart` が付く。

コールバックは、拍が始まる位置を通る `read()` のたびに、その拍を渡す。映像を音に合わせるときは、`frame - position()` が音が出るまでの遅れ (フレーム) になる。出力デバイスの遅れは含まれない。

### クロスフェード (`AdaptiveSongPlayer`)

```cpp
mitiru_mml::AdaptiveSongPlayer player(parsed.song);
player.requestTransition(player.findSegment("explore"));    // 規則が mode=crossfade なら、4 拍のクロスフェード
player.read(out, 512);
```

クロスフェードの間は、今の曲を鳴らしたまま、遷移先の区間から始まる 2 台目の `ModernSongStream` を同じ出力フレームで進め、`cos` と `sin` で混ぜる (二乗の和が常に 1)。2 台は別のチップ、別のリミッター、別の残響を持つ。
終わったら 2 台目が主になる。層のゲインの命令は、要求のあとに出した物なら両方に届く。要求の前に出した物は届かない (2 台目は遷移先の `layers=` から始まる)。
クロスフェードの途中は、次の要求を出せない (`std::logic_error`)。2 台目は要求の時点で作る (ドライバーの初期化の時間がかかる。ゲームのロードの途中などで、一度ならしておくとよい)。
`next=return` の区間へのクロスフェードは、戻り先を覚えないので自分の頭へ戻る。`MultiChipStream` にはクロスフェードが無い (cut だけ)。

## 層の切り替え (LayerGains) とゲームの状態

層は区間と別に、いつでも `scheduleLayerGain()` と `scheduleLayerGainAtBar()` で動かせる。状態との結び付けは、ゲーム側の表で足りる。

```cpp
enum class State { Safe, Battle, Boss };
const float mix[3][3] = {{1.0f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.7f}, {0.35f, 1.0f, 1.0f}};   // pad、drums、bass
void setState(mitiru_mml::ModernSongStream& s, State state)
{
    const char* names[3] = {"pad", "drums", "bass"};
    for (int i = 0; i < 3; ++i)
    {
        // 次の小節の頭から 2 拍 (120 BPM で 44100 フレーム) のフェード
        s.scheduleLayerGainAtBar(s.findLayer(names[i]), s.position() + s.transitionLeadFrames(), mix[static_cast<int>(state)][i], 44100);
    }
}
```

フェードは等パワーの曲線で、始まりと終わりの傾きが 0 なので、波形に段差が出ない (試験は、pad だけの曲で隣り合うフレームの差の最大値が、変化のない部分の最大値の 1.02 倍以下で、拍を使わない即時の切り替えでは 3 倍以上になることを確かめる)。

## 終わらないループ

- `#loop forever` の曲は、一括の描画の `#loop N` と先頭から同じビット列になる (`render()` の `#loop 3` の最後の周の手前までを、塊 1、512、不揃いの 3 通りで比べた)。残響の尾、ステム、ダッキング、層のゲインの状態は、周のあいだで止まらずにつながる
- 位相と時計は 64 bit の整数で数える (tick の時計、フレーム数、チップのクロック)。浮動小数点の累積はない。120 BPM で 2^32 フレームを超えた位置でも、拍の位置は整数のまま正確 (試験)
- メモリは増えない。再生位置の記録は 2 秒より前を捨て、ダッキングの合図、遷移の記録、チップの出力の FIFO も消費した分を捨てる

## 確かめたこと

`mml_modern_tests` の `[adaptive]` (18 件) が試験、`[.hour]` が 1 時間の実時間の描画、`[.adaptive-bench]` が CPU 時間を出す (Release、MSVC 17、44.1 kHz)。

- 1 時間 (158,760,448 フレーム) を 512 フレームずつ、361 回の遷移を挟んで回した: 154 から 158 秒 (約 23 倍の速さ)。作業メモリは 2 分後 9336 KiB、10 分後 9336 KiB、最後 9312 KiB。再生位置の記録は 276 件のまま
- 512 フレームの `read()` の平均 (6 トラックの曲、有限の `#loop 80`、60 秒分): 0.51 ms。`#loop forever` は 0.54 ms、1 つの区間が自分の頭へ戻る曲は 0.67 ms (遷移の記録とダッキングの合図を再生位置から受けるぶん)。区間も終わりも使わない従来の曲は、この変更の前後で 0.40 から 0.42 ms のまま
- 遷移の実行時刻: `NextBar` は小節の頭 (120 BPM で 88200 フレームの倍数)、`NextBeat` は拍の頭、`EndOfSegment` は区間の終わり。ドラムの最初の音は `executeFrame` から 8 フレーム以内
- クロスフェード: 全フレームで二乗の和が 1 (誤差 1e-6 以内)。出力は、遷移しない主のストリームと遷移先から始めたストリームに同じ式を掛けた値と、ビットまで同じ

## 制限

- 区間の位置 (小節、小節:拍) と `at=bar` は、曲の拍子の表 (`#meter`、`M`) に従う。区間の位置の空の範囲の検査は、`ModernSongScript::parse()` が `#meter` を見て、`MmlValidator::validateSong()` は 4/4 として行う (MML の中の `M` は、どちらも見ない。ストリームを作るときは `M` も使う)
- 終わらない曲と区間を使う曲では、`barTable()`、`frameOfTick()`、`tickAtFrame()` が見るのは、再生位置の 2 秒前から先の記録だけ。`passCount()`、`endFrame()` は 0
- `ModernSongStream` と `MultiChipStream` の遷移は cut (即座に切り替え)。クロスフェードは `ModernSongStream` を 2 台使う `AdaptiveSongPlayer` だけ
- 区間を使う曲は `$` を無視する。1 つの区間の中の状態は、`#loop` と同じで、折り返しでは当て直さない
- 音の良し悪しは判断していない。測れる値 (時刻、ビット一致、CPU 時間) だけを検査している
