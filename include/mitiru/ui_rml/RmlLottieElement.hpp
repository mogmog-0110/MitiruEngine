#pragma once
// <lottie src="anim/intro.json" loop/>: Lottie の動きを ThorVG で CPU に描き、同じ GPU テクスチャへ上書きして貼る要素。
// 時刻は RmlUi の時計 (決定論の実行ではフレーム数) を読むので、headless の撮影とリプレイでも同じ画素になる。
// 大きさは CSS の width / height (無ければ Lottie の大きさ) で、縦横比を保って中に収める。loop が無ければ最後で止まる。
// MITIRU_WITH_LOTTIE の build だけにある。

namespace mitiru::ui_rml
{

/// RmlUi の初期化の後に 1 度呼ぶ。ThorVG も初期化する
void registerLottieElement();

} // namespace mitiru::ui_rml
