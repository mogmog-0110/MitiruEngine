#pragma once

/// @file ModuleApi.hpp
/// @brief Engine ↔ Game DLL の C ABI 契約 (v0.2.0 hot reload foundation)
/// @details
/// Game DLL は **純関数** に近い形で実装される:
///
/// @code
///   (memory_in, input_snapshot, dt) → (memory_out, render, intents)
/// @endcode
///
/// **3 つの不変条件**:
/// 1. Game DLL は host (engine) の object pointer を一切持たない
/// 2. Host が必要データを毎フレーム POD で push する (InputSnapshot)
/// 3. Game の side effect は intent field 経由で「お願い」する (FrameIntents)
///
/// 詳細: `docs/adr/0005-host-game-c-abi-signal-flow.md`
///
/// ## 境界跨ぎ規約
///
/// - 境界では **POD のみ** (`std::string` / `std::function` / C++ class
///   pointer は禁止)
/// - 文字列は `char[N]` 固定長 + null-terminated
/// - 可変長は `int32_t count` + `Item items[MAX]` で bounded
/// - 境界 struct のフィールド追加は ABI break → `kCurrentApiVersion` を bump
///
/// ## DLL 側の最小実装
///
/// @code
///   extern "C" __declspec(dllexport)
///   void mitiru_module_load(mitiru::module::ModuleApi* api, void** memory);
/// @endcode
///
/// engine host (`mitiru_host.exe`) が `LoadLibrary` で DLL を読み、
/// `GetProcAddress("mitiru_module_load")` でこの関数を解決し、
/// 自分の管理する `ModuleApi` 構造体 + `void**` の永続 state slot を渡す。

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <mitiru/module/BoundaryTypes.hpp>

#if defined(_MSC_VER)
#  include <yvals.h>  // _ITERATOR_DEBUG_LEVEL を確定させる (build fingerprint 用)
#endif

// header を軽くするため、engine の型は前方宣言だけにする。具体的な定義は、DLL が
// `Mitiru::mitiru` にリンクしたときに engine 側から来る。
namespace mitiru { class Screen; }
namespace mitiru::module { struct DrawContext; struct DrawCommandBuffer; }

namespace mitiru::module
{

/// @brief 現在の ABI version。breaking change で bump する。
/// @details 1 version = 1 行の台帳。詳細は各 field の vNN コメント。
///   - v1: on_init / on_update / on_draw / on_shutdown
///   - v2: InputSnapshot / FrameIntents 追加、on_update sig 変更
///   - v3: StatePushItem::strVal 160 → 3968
///   - v4: FrameIntents に soundIntents
///   - v5: InputSnapshot に gamepad
///   - v6: SoundIntent に pitchScale / fadeInSec / fadeOutSec
///   - v7: FrameIntents に visualIntents
///   - v8: InputSnapshot に rngSeed
///   - v9: ModuleApi に memorySize
///   - v10: FrameIntents に toolRequests
///   - v11: ModuleApi に seriesProbes
///   - v12: ModuleApi に reflectFields / reflectSchemas
///   - v13: InputSnapshot に audioTimeSec
///   - v14: Screen に AI 観測用 draw log (/api/ai/frame)
///   - v15: Screen に SW ラスタライズ gating
///   - v16: Screen に sprite resolver (s.sprite(id))
///   - v17: FrameIntents に save / load
///   - v18: Screen に 3D facade (s.camera3D / s.drawMesh)
///   - v19: audioLatencySec + SoundIntent transport / seekSec / scheduleSec
///   - v20: weave intent (v21 内で撤去)
///   - v21: effectiveDt / paused / logicalW / logicalH + 明示 pad + sizeof/offset static_assert
///   - v22: Screen::drawModel + IRenderer3D 末尾 virtual
///   - v23: InputSnapshot に mouseDeltaX/Y、FrameIntents に wantMouseLock (FPS 視線)
///   - v24: Screen::drawModel(clip,time) / drawModelBlend + IRenderer3D 末尾 virtual
///          drawSkinnedModel
///   - v25: Screen::camera3D(eye, target, fov, rollDeg) + Screen 末尾メンバ m_cam3DUp
///   - v26: Screen::drawModel(path, pos, rotDeg, scale) + IRenderer3D 末尾 virtual drawModelRot
///   - v27: Screen::toon3D / outline3D + Screen 末尾メンバ 4 個 + IRenderer3D 末尾 virtual
///          setOutlineParams
///   - v28: Screen::fog3D + Screen 末尾メンバ 4 個 + IRenderer3D 末尾 virtual setFog
///   - v29: Screen::shadowCaster3D + IRenderer3D 末尾 virtual setShadowCaster
///   - v30: InputSnapshot に dtByLayer[8]（layer 別時間倍率、§1-2）、FrameIntents に
///          debugDrawCount/debugDraws[256]（ゲーム内 3D デバッグ描画 intent、§9-1）
///   - v33: InputSnapshot に lastSaveResult/lastLoadResult（Hud::save/load の成否、D1）
///          + fadeProgress01（fadeOut/fadeIn の覆い alpha、D2）
///   - v34: InputSnapshot に textInput[32]/textInputLen（このフレームに確定した UTF-8 テキスト入力、IME 確定含む。J5）
///   - v35: Screen::sceneLook3D(const render::SceneLook&) + Screen 末尾メンバ 9 個（§1-12）。
///          `render/SceneLook.hpp` の 1 POD に exposure/gamma/ambient/outline/shadow/fog を
///          集約し、ISceneFx の既存 setter 群 (v22〜v29 で個別追加されたもの) へまとめて流す。
///          `ISceneFx`/`IRenderer3D` に新しい virtual は 1 つも足していない (既存 setter を
///          呼ぶだけ)。POD 末尾の `reserved[64]` を名前付きフィールドへ差し替えるだけの追加は
///          sizeof(SceneLook) を保つ限り以後 kCurrentApiVersion を上げる理由にならない
///          (vtable も Screen のメンバー構成も増えないため)。詳細: ADR 0036。
///   - v36: reflectFields を 64 → 128 に拡張。struct 配列 (敵 6 体 × 5 field 等) を持つ小さな
///          example でも 64 を使い切り、MsgQueue の待ちフレーム数 1 個で末尾 field が気づかないうちに
///          落ちていた。InputSnapshot/FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0037。
///   - v37: 物理問い合わせ job (HE2 の PhysicsQueryJob / PhysicsRaycastJob 相当)。FrameIntents 末尾に
///          physicsQueryCount/physicsQueries[64]、InputSnapshot 末尾に physicsResultCount/physicsResults[64]。
///          要求は intent、結果は次フレームの InputSnapshot に乗る (= 録画に乗り、リプレイでは host の
///          物理を回さなくても同じ結果が返る)。sizeof(InputSnapshot) が変わるので .mtrr は全部再録。ADR 0038。
///   - v38: SceneLook の reserved から shadowCascadeAutoFit / shadowDistance / shadowCascadeCount を名前付きにし
///          (sizeof 140 は不変)、ISceneFx 末尾に virtual setCascadedShadowAutoFit / setShadowCascadeCount、
///          Screen 末尾メンバ 3 個。3 カスケード (近/中/遠、遠側 2 段は 1 枚のアトラス) と、カスケードの
///          分割距離と ortho の大きさをカメラ視錐台から決める (Shadow.hpp fitCascadesToCamera)。ADR 0039。
///          非 POD の game の入口 `MITIRU_GAME_OBJECTS(Game, Progress)` のために ModuleApi 末尾へ
///          `stateFlags` (kModuleStatePartial) と `on_rebuild` を追記。ADR 0040。
///   - v39: 描画単位で輪郭線の検出から外す (GAME_REQUESTS #66)。SceneLook の reserved から outlineCaster を
///          名前付きに (sizeof 140 不変)、ISceneFx / IRenderer3D 末尾に virtual setOutlineCaster、
///          Screen::outlineCaster3D。Screen のメンバー 1 個は末尾 uint8 の詰め物に収まり layout 不変。
///          InputSnapshot / FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0041。
///   - v40: 商業トゥーン寄せ (GAME_REQUESTS #67)。SceneLook の reserved から ao / aoRadius / aoStrength /
///          toonBands / toonSoftness / toonMidTint[3] / toonSpecular / toonSpecularPower を名前付きに
///          (sizeof 140 不変、reserved 54 → 20)、ISceneFx / IRenderer3D 末尾に virtual setAmbientOcclusion /
///          setToonRamp / setToonSpecular、Screen 末尾メンバ 8 個。DX12 は SSAO (深度 + 法線 RT → 半球 16 本 →
///          深度重みの分離ぼかし → tonemap 前の HDR 色に乗算)、トゥーンの段数 1..4 と中間色、段付き Blinn-Phong。
///          InputSnapshot / FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0042。
///   - v41: 商業トゥーン寄せの残り (GAME_REQUESTS #68)。SceneLook の reserved 20 byte を bloomThreshold / bloomStrength /
///          shadowSoftness / saturation / contrast の float 5 個で使い切り、bool bloom は shadowCascadeAutoFit の後ろの
///          詰め物 (offset 77) に置く (sizeof 140 不変、既存 offset 不変)。ISceneFx / IRenderer3D 末尾に virtual setBloom /
///          setShadowSoftness / setColorGrade、Screen 末尾メンバ 6 個。DX12 は bloom (1/2 → 1/4 解像の縮小 + tent で戻して
///          tonemap 前の HDR 色に加算)、影の PCF 3x3 のタップ間隔 (CbShadow の詰め物で渡す)、ACES 後の彩度 / コントラスト。
///          InputSnapshot / FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0043。
///   - v42: 輪郭線の距離減衰 (GAME_REQUESTS #73)。**v35 以来はじめて sizeof(SceneLook) が動く** (140 → 172)。
///          v41 で reserved を使い切り、outlineFadeNear / outlineFadeFar / outlineFadeMin を入れる詰め物が
///          1 byte も残っていなかったため、末尾に float 3 個 + 新しい reserved[20] を積んだ。既存
///          フィールドの offset は全部そのまま (末尾追記のみ)。ISceneFx / IRenderer3D 末尾に virtual
///          setOutlineFade、Screen 末尾メンバ 3 個。DX12 の DepthSobel outline PS が中心画素の線形深度で
///          線の**不透明度**を落とす (太さは変えない)。InputSnapshot / FrameIntents は無変更
///          (録画の frameSize も同じ)。ADR 0044。
///   - v43: 3D ソニック寄せの絵づくり (GAME_REQUESTS #74)。`sizeof(SceneLook)` 172 → 220
///          (reserved[20] に 48 byte は入らないので伸ばし、reserved[20] をまた積み直した)。
///          追加は ambientSky / ambientGround / rimStrength / rimPower / rimColor / outlineDarken。
///          既存フィールドの offset は全部そのまま (末尾追記のみ)。ISceneFx / IRenderer3D 末尾に
///          virtual setHemisphereAmbient / setRimLight / setOutlineDarken、Screen 末尾メンバ 6 個。
///          `toonBands` は 0 を「段なし = wrap lambert の滑らかな陰」として受けるようになった (1..4 は据え置き)。
///          DX12 の toon PS が半球アンビエントと縁光を加え、段付きハイライトの色と指数を
///          材質の metallic/roughness から引く。InputSnapshot / FrameIntents は無変更
///          (録画の frameSize も同じ)。ADR 0045。
///   - v44: 遠景のぼけと影の余白 (KaeruCrepe TODO L2 / L4)。SceneLook の reserved 20 byte のうち 16 を
///          dofStart / dofEnd / dofStrength / shadowBias に使った (sizeof 220 不変、既存 offset 不変、reserved[4])。
///          ISceneFx / IRenderer3D 末尾に virtual setDepthOfField / setShadowBias、Screen 末尾メンバ 4 個。
///          DX12 は tonemap・outline の後 / FXAA の前に被写界深度のパス (深度からビュー距離でぼけ半径、
///          黄金角 16 タップ、手前の物は自分の半径が届かないので奥へ滲まない) を足し、影の比較の余白を
///          ワールド単位 + 受ける面の傾き (tan) で取れるようにした (CbShadow の詰め物で渡す)。既定 0 はどちらも
///          従来の絵。InputSnapshot / FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0046。
///   - v45: reflectFields[128] / reflectSchemas[8] を ModuleApi から削除。反射は別 export
///          (`mitiru_module_reflect_fields` / `_schemas` / `mitiru_module_layout_hash`) だけで渡し、
///          静的リンクは `linkedReflectionExports()` で同じ 3 関数を引く (ModuleReflection.hpp)。
///          InputSnapshot 末尾に mouseWheel / mouseWheelH / mouseXButtons* (X1・X2) / gamepads[4]
///          (パッドを 1 台ずつ、既存の gamepad* は全台の合成)、imeComposition[64] / imeCursor (変換中の文字列)。
///          FrameIntents 末尾に textInputActive / textInputRect (ADR 0048 段階 1: 立てないフレームは IME を切る)。
///          sizeof(InputSnapshot) 8648 → 8896 なので .mtrr は録り直し。
///          SoundIntent 末尾に handle (ゲームが決める再生の番号) / bus / spatial / pan / position[3]
///          (104 → 128 byte、FrameIntents の soundIntents より後ろの offset が 192 ずれる)、FrameIntents 末尾に
///          聞き手 (listener*) とバス音量 (busVolumeMask / busVolume[8])。ENGINE_REQUESTS #14 / #15。
///   - v46: FrameIntents から jsToExecute[2048] / jsToExecuteLen と paletteToggle を削除 (UI に JS も
///          HTML のコマンドパレットも無い)。soundIntents 以降の offset が 2048 前へずれる。InputSnapshot は
///          無変更。ADR 0053。
///   - v47: GameMemory の外に持つ状態の窓口 (SideStateChannel、Jolt の world 等)。保存と復元の C 関数の組を
///          別 export `mitiru_module_side_states` で渡す (v45 の反射と同じく ModuleApi の形は変えない)。
///          host は GameMemory と一緒に記録・復元・セーブし、replay で食い違いを照合する。窓口を持つ DLL を
///          知らない host で動かすと黙って半分だけ巻き戻るので、番号を上げて古い host には読ませない。
///          InputSnapshot / FrameIntents は無変更 (録画の frameSize も同じ)。ADR 0054。
///   - v48: 境界をまとめて開いた (ADR 0056)。InputSnapshot 末尾に gamepadsExt[4] (機種・電池・ジャイロ・タッチ)、
///          actionsDown/Pressed/Released (manifest の i 番目 = bit i)、settingsChangedMask / language、
///          セーブスロットの一覧 (slots[8])、曲の拍 (music)。sizeof 8896 → 10120 なので .mtrr は録り直し。
///          FrameIntents 末尾に cameraCut、スロットの章名・削除・一覧の依頼、曲の強さ、残響の場所、padOut[4]、
///          achievements[4]、marks[8]。SoundIntent の詰め物 2 byte を occlusion / priority にした (配置は同じ)。
///          Screen 末尾メンバと IRenderer3D 末尾 virtual (局所光、行列 + 色 + 姿勢のモデル描画、インスタンス、
///          剣筋、AA / 動きのぼけ / AO の方式)。SceneLook は詰め物と reserved に aaMode / aoMethod / shadingModel /
///          motionBlur を入れた (sizeof 220 不変)。別 export `mitiru_module_action_manifest` / `mitiru_module_migrate`。
///   - v49: 描画の入口を開いた (ADR 0062)。IRenderer3D 末尾 virtual にデカール・粒・VFX テクスチャ・当たりの演出、
///          屋外の描画 (OutdoorDrawPod 160 byte)、副ビューの slot (View3DPod 32 byte)、モデルの解放。world.json は
///          drawModel では描かず drawOutdoor だけで描く。別 export `mitiru_module_inspect_assets` (InspectAsset 64 byte)
///          で木の JSON とナビメッシュをツール窓へ渡す。InputSnapshot / FrameIntents / SceneLook は無変更
///          (録画の frameSize も同じ)。
///   - v50: 3D アクションに要る残りの入口を開いた (ADR 0067)。InputSnapshot 末尾に preloadPending / preloadFailed
///          (先読み)、netPlayerCount と人ごとの操作 (actions*ByPlayer[4])、inputDevice / padFamily (ボタンの絵)。
///          sizeof 10120 → 10232 なので .mtrr は録り直し。FrameIntents 末尾に preloads[16]、netRequest、
///          cinematicActive、timelineMarkers[4]。DrawContext 末尾と Screen の末尾メンバに NetView (描画だけが読む
///          オンラインの様子)。Screen::skinnedLod と IRenderer3D 末尾 virtual setSkinnedLodLook。View3DPod の flags に
///          bit2..5 (NoTemporal / NoAmbientOcclusion / NoBloom / NoAntiAlias)、reserved を shadowMapSize に (32 byte 不変)。
///   - v51: オンラインの方式・物理の演出・間接光の入口を開いた (ADR 0071)。FrameIntents の末尾の詰め物に netModeRequest
///          (大きさ 324392 は不変)。DrawContext 末尾と Screen の末尾メンバに NetModeView (20 → 28 byte)。別 export
///          `mitiru_module_net_predict` (host 権威の参加者が自分の分を先に進める)。SceneLook 末尾に IndirectLightLook
///          (296 → 312)。IRenderer3D 末尾 virtual に updateGameMesh / drawMeshPieces / setIndirectLightLook /
///          requestLightingBake。InputSnapshot は無変更 (録画の frameSize も同じ)。
///   - v52: 書いた人の誤りを黙って通さない口をまとめた (ADR 0072)。InputSnapshot 末尾に saveResultSerial /
///          loadResultSerial (sizeof 10232 → 10240 なので .mtrr は録り直し)。Screen / Canvas の角度を受ける関数に
///          mitiru::Deg / Rad のバージョンを足し、float のバージョンは [[deprecated]]。別 export `mitiru_module_float_offsets` /
///          `mitiru_module_padding_bytes` (反射の無い game の NaN と詰め物の見張り)。registerGame が多重定義の無い
///          update / draw の引数の型を確かめる。オンラインで予測が外れて正した組
///          (NetCorrectionsView、ADR 0073) を Screen 末尾メンバと DrawContext 末尾 (28 → 40) で描画へ渡す。FrameIntents は無変更。
///   - v53: IRenderer3D 末尾 virtual に drawMeshTinted / drawMeshInstancesTinted (ADR 0075)。登録したメッシュと組み込みの形に、
///          照明と影の後に足す光 (DrawTint::add) を渡す。Screen はメンバを増やさず、同じ名前の関数を足しただけ。
///          InputSnapshot / FrameIntents / SceneLook / DrawContext は無変更 (録画の frameSize も同じ)。
///   - v54: 頂点の数と並びが毎フレーム変わるメッシュを、頂点ごとの前の位置つきで送る口 (ADR 0076)。IRenderer3D 末尾 virtual
///          updateGameMeshTopology と、それを呼ぶ Screen::updateMesh3D の 6 引数のバージョン。InputSnapshot / FrameIntents /
///          DrawContext / Screen のメンバは無変更 (録画はそのまま使える)。
///          同じ v54 に、的を隠す面を網点で透かす口 (ADR 0077) も入る。IRenderer3D 末尾 virtual setOccluderFade /
///          setFadeTarget と、それを呼ぶ Screen::fadeOccluders3D / fadeTarget3D。
///          さらに描画ごとのトゥーンと止め絵と 2 色の粒 (ADR 0079)。IRenderer3D 末尾 virtual setToonStyle / setImpactFrame /
///          submitParticlesShaded と、それを呼ぶ Screen::toonStyle3D / impactFrame3D / particles3D の 3 引数のバージョン。
///          ParticleBlend::Opaque と ParticleShape::HardDisc は既存の 1 byte の列挙に値を足しただけで、ParticleEmitterDesc の形は同じ。
///   - v55: 商用の出荷に要る口 (ADR 0080)。InputSnapshot の v50 の詰め物に memoryReplaced (読み込みで GameMemory が
///          差し替わった後の最初の update だけ 1) と sessionId (起動ごとに変わる番号) を置いた (sizeof 10240 は不変なので
///          .mtrr はそのまま使える)。FrameIntents 末尾にバスの高さと low-pass (busPitch* / busLowPass*、傾きの秒つき) と
///          曲の層の名前付きの軸 (musicParams[8])、入りきらない音の続き (soundIntentsMore[24] と捨てた数)、
///          窓口の形が合わない記録を GameMemory だけ読む印 (loadSideOptional)。
///          ParticleEmitterDesc の末尾に nearFadeStart / nearFadeEnd (180 → 188 byte)。
///   - v56: 窓の形をゲームから頼む口 (ADR 0081)。FrameIntents の末尾の詰め物に windowModeRequest と
///          windowKeepAspectMilli を置いた (sizeof 327840 は不変)。
///   - v57: 描画ごとのトゥーンに金属の指定を足した (ADR 0083)。ToonStyle の末尾に ToonMetal を置き、sizeof 160 → 224。
///          Screen と IRenderer3D の関数は増えない。InputSnapshot / FrameIntents / SceneLook / DrawContext は無変更。
///   - v58: 直前の tick から次の tick までの進み具合 (ADR 0084)。Screen の末尾メンバに tickAlpha (float)、DrawContext の詰め物 (offset 28)
///          に同じ値。InputSnapshot / FrameIntents / SceneLook は無変更 (録画はそのまま使える)。
///   - v59: デバッグメニューの項目の申告 (ADR 0085)。別 export `mitiru_module_debug_menu` (DebugMenuItem 128 byte) で、
///          ゲームが今の項目 (ボタン・トグル・数値・選択肢) を host へ渡す。選ばれた項目は "debug.menu" の操作として届く。
///          InputSnapshot / FrameIntents / SceneLook / DrawContext は無変更 (録画の frameSize も同じ)。
///   - v60: 窓の題名をゲームのデータから決める口 (ADR 0086)。FrameIntents の末尾に windowTitleSet と windowTitle[96] を置いた
///          (sizeof 327840 → 327944)。ToonStyle の reserved[3] を glossStrength / glossSoftness / rimSoftness にした (sizeof 224 は不変)。
///          InputSnapshot / SceneLook / DrawContext は無変更 (録画の frameSize も同じ)。
///   - v61: 2D の積み方 (ADR 0092)。軸に平行な四角形 (画像・矩形・文字) を 1 枚 48 バイトのレコードで積み、GPU が 4 隅に広げる。
///          Screen が持つ SpriteBatch に m_quadMode・m_quads・m_segments を足し、RenderPipeline2D の末尾に四角形用の PSO と
///          upload バッファを足した (どちらも ModuleApi の境界 struct ではなく、ゲーム DLL が inline で持つ Screen の配置が変わる)。
///          InputSnapshot / FrameIntents / SceneLook / DrawContext は無変更 (録画の frameSize も同じ)。
///   - v62: 後続の機能担当が並列に作れるよう、境界の追加をまとめて入れた (ADR 0099)。どれも入口だけで、host は受けて既定の動きをし、
///          未実装は 1 度だけ知らせる。InputSnapshot は詰め物に名前を付けただけ (sizeof 10240 は不変で、.mtrr はそのまま使える):
///          入力の秒数 (inputHoldMs など 4 つ、0 = ゲームの既定)、OS のアクセシビリティの bit、表示の情報 (refreshMilliHz /
///          hdrCapable)、モニタと音の機器の数。FrameIntents 末尾にモニタと音の機器を名前で頼む欄と予約 1 KiB (327944 → 329104)。
///          PadOutIntent の _tail に playerIndex。DrawContext 末尾に HostView の pointer (40 → 48)。HostView は描画だけが読む
///          host 所有の値 (揺れの倍率、キーの刻印、モニタと音の機器の名前の一覧)。DrawCmdKind に Video / Light2D / Ambient2D、
///          文字の flags に縦書き。SceneLook の詰め物に wetness / cloudCover / colorLut を置き、末尾に予約 (312 → 376)。
///          IRenderer3D 末尾 virtual に registerMaterial3D / setUserMaterial / drawModelMorph / setEnvironmentHdr /
///          applySceneLookExtras / invokeExtension。Screen に末尾メンバ (HostView、SceneLook の写し、2D ライト、予約)。
///   - v63: 境界を触る物をまとめて入れた (ADR 0112)。ModuleApi 末尾に boundaryLayoutHash (境界の型の sizeof の指紋。同じバージョンの途中で
///          組んだ DLL が黙って載るのを明示のエラーにする。Screen を引かない最小の DLL は kBoundaryLayoutUnchecked を書く)。文字の flags に bit 7 (横書きのルビ)、Canvas / Screen に drawTextRuby。
///          Screen の v62 の予約から組版の口 (m_typesetFont / m_typesetFunc。on_draw(Screen&) の経路でも host の書体で縦書きとルビを組む)
///          と 3D の光のレイヤー (m_lightLayers3D) を切り出した。LocalLight::reserved を layers (光が当たる物のレイヤーの bit) に。
///          HostView の予約から音のスペクトラム (audioSpectrum / audioPeak / audioSpectrumValid) を切り出した (sizeof 3216 は不変)。
///          IRenderer3D 末尾 virtual に setObjectLightLayers。InputSnapshot / FrameIntents / SceneLook / DrawCommandBuffer は無変更
///          (録画の frameSize も同じ)。
///   - v64: Pyxel との比較から残った 4 件 (ADR 0164)。既存の型の sizeof と offset は動かさない (InputSnapshot 10240、FrameIntents 329104、
///          DrawCommand 96 のまま。録画 .mtrr はそのまま読める)。DrawCmdKind に Tiles / PixelGrid / ColorReplace (31..33)。DrawCommandBuffer の
///          reservedV62 の後ろへ bulkPoolUsed と bulkPool[65536] を追記 (417872 → 680024)。命令 1 つで大量のタイル (またはピクセル列) を積む。
///          FrameIntents の reservedV62 から MML を鳴らす依頼 (mmlCount、MmlIntent[3]) とドロップの受け付けの依頼 (dropFilesRequest) を切り出した。
///          ドロップされたファイルのパスは InputSnapshot::actionEvents の "mitiru.file_dropped" で届く (sizeof を動かさない)。
///          **v63 の DLL を載せる** (kAcceptedPredecessorApi)。v64 が v63 の DLL の触る場所を動かさないため。
///
/// @note **host は version の完全一致を要求する** (Engine_Module_Loader、D1)。例外は直前のバージョン 1 つだけ (kAcceptedPredecessorApi、ADR 0164)。
///       末尾追記で既存 offset は保たれるが、古い DLL の runtime 受理はしない。
///       配列要素が大きくなると後続 field の offset がずれ、気づかないうちにデータがおかしくなるため、
///       version != host は load/reload とも明示エラーで拒否する (= ABI bump は要再ビルド)。
///       同じバージョンの途中で境界の型が動いた DLL は `ModuleApi::boundaryLayoutHash` の不一致で拒否する (v63、detail/BoundaryLayout.hpp)。
constexpr std::uint32_t kCurrentApiVersion = 64;

// ── build fingerprint (H-1/H-4 短期対策) ─────────────────────
// Screen* (STL 内包 class) が境界を渡り、GameMemory の new/delete も DLL 世代を跨ぐため、
// 数値 version が一致しても Debug/Release CRT・/MD//MT・toolset 系列の混成は silent な
// heap/layout 破損になる。そこで ModuleApi::version の上位 bit へ「自分がどう
// コンパイルされたか」を焼き、loader が数値 + 指紋の完全一致を検査する。
//
// bit 配置 (32bit version field):
//   [ 0..15] ABI 番号 (kCurrentApiVersion)
//   [16..17] _ITERATOR_DEBUG_LEVEL (0/1/2。未定義なら _DEBUG→2 / それ以外→0)
//   [18]     CRT 種別 (1 = DLL CRT /MD 系 (_DLL 定義)、0 = static CRT /MT 系)
//   [19..24] _MSC_VER / 100 (VC toolset 系列。非 MSVC = 0)
//   [25..31] 予約 (0)

/// @brief 自ビルドの build 指紋 bit 群。DLL / host が各自のコンパイル時に計算する。
[[nodiscard]] constexpr std::uint32_t buildFingerprintBits() noexcept
{
	std::uint32_t idl = 0;
#if defined(_ITERATOR_DEBUG_LEVEL)
	idl = static_cast<std::uint32_t>(_ITERATOR_DEBUG_LEVEL) & 0x3u;
#elif defined(_DEBUG)
	idl = 2u;  // MSVC 既定 (/MDd, /MTd)
#endif
	std::uint32_t crtDll = 0;
#if defined(_DLL)
	crtDll = 1u;  // /MD or /MDd
#endif
	std::uint32_t msc = 0;
#if defined(_MSC_VER)
	msc = static_cast<std::uint32_t>(_MSC_VER / 100) & 0x3Fu;
#endif
	return (idl << 16) | (crtDll << 18) | (msc << 19);
}

/// @brief 数値 ABI 番号 + 自ビルド指紋の合成。ModuleApi::version にはこの値が入る。
[[nodiscard]] constexpr std::uint32_t makeWireVersion(std::uint32_t abiNumber) noexcept
{
	return (abiNumber & 0xFFFFu) | buildFingerprintBits();
}

/// @brief 自ビルド構成での wire version (DLL 側は registerGame が、host 側は loader が使う)。
///        loader は **この値の完全一致のみ受理** する。数値一致でもビルド構成が違えば拒否。
constexpr std::uint32_t kWireApiVersion = makeWireVersion(kCurrentApiVersion);

/// @brief 完全一致の例外として載せる直前のバージョン (ADR 0164)。0 なら完全一致のみ。
/// @details そのバージョンの DLL が触る場所 (InputSnapshot、FrameIntents、DrawCommand、DrawCommandBuffer の先頭、Screen など) を
///          今のバージョンが 1 byte も動かさないときだけ、次のバージョンへ引き継ぐ。動かす変更を入れるときは 0 にする。
///          境界の型のハッシュ (boundaryLayoutHash) は、BoundaryLayout.hpp の kBoundaryLayoutHashPredecessor と合う場合だけ受け入れる。
constexpr std::uint32_t kAcceptedPredecessorApi = 63;

/// @brief 直前のバージョンの wire version (ビルドの構成のビットは今のバージョンと同じ)
constexpr std::uint32_t kPredecessorWireApiVersion = makeWireVersion(kAcceptedPredecessorApi);

/// @brief DLL の wire version が直前のバージョンのものか
[[nodiscard]] constexpr bool wireVersionIsPredecessor(std::uint32_t v) noexcept
{
	return kAcceptedPredecessorApi != 0 && v == kPredecessorWireApiVersion;
}

/// @brief host が受け入れる wire version か (今のバージョンの完全一致か、直前のバージョン)
[[nodiscard]] constexpr bool wireVersionAccepted(std::uint32_t v) noexcept
{
	return v == kWireApiVersion || wireVersionIsPredecessor(v);
}

/// @brief `ModuleApi::boundaryLayoutHash` に書く「比べない」印 (v63)。Screen や DrawCommand を引かない最小の DLL (試験の fixture) だけが使う。
///        境界の型の sizeof の指紋は Screen.hpp を引かないと計算できないため。実際のゲームは `registerGame` が本物の指紋を書く
constexpr std::uint32_t kBoundaryLayoutUnchecked = 0xFFFFFFFFu;

// wire version の分解 (loader の拒否メッセージ / .mtrr 診断表示用)
[[nodiscard]] constexpr std::uint32_t wireAbiNumber(std::uint32_t v) noexcept { return v & 0xFFFFu; }
[[nodiscard]] constexpr std::uint32_t wireIdl(std::uint32_t v)       noexcept { return (v >> 16) & 0x3u; }
[[nodiscard]] constexpr bool          wireCrtIsDll(std::uint32_t v)  noexcept { return ((v >> 18) & 0x1u) != 0; }
[[nodiscard]] constexpr std::uint32_t wireMscSeries(std::uint32_t v) noexcept { return (v >> 19) & 0x3Fu; }

/// @brief load 時のエントリ関数名。host が `GetProcAddress` で探す symbol
constexpr const char* kLoadSymbol = "mitiru_module_load";

/// @brief unload 時のエントリ関数名 (optional。無くてもよい)
constexpr const char* kUnloadSymbol = "mitiru_module_unload";

/// @brief DLL が持つバックグラウンドのスレッドを止める関数名 (optional。MITIRU_GAME 系のマクロが自動で export する)。
/// @details host が ModuleHost::unload() の FreeLibrary の直前に呼ぶ。状態を引き継ぐホットリロードは旧 DLL の on_shutdown も
///          mitiru_module_unload も呼ばないので、スレッドを持つ DLL (FluidWorkers など) はこの口でしか止まれない。
///          GameMemory を受け取らない (引き継ぐ GameMemory は新しい DLL が使う)。無い DLL は何も止めず、今までどおり外れる。
///          ModuleApi の形は変えない別 export なので kCurrentApiVersion は上げず、v63 の DLL も host も互いにそのまま動く
///          (古い host は呼ばず、古い DLL には口が無い。どちらも今までの動き)。
constexpr const char* kStopWorkersSymbol = "mitiru_module_stop_workers";

/// @brief write-blame 問い合わせ関数名 (optional。`mitiru why` に opt-in する game だけが export)。
/// @details host が GetProcAddress で解決し、分岐 byte offset を渡して「最後に書いた phase 名」を
///          引く (host→DLL pull、ABI/ModuleApi は不変)。
constexpr const char* kWhyBlameSymbol = "mitiru_why_blame_at";

/// @brief 「これまでに一度でも書いた phase」問い合わせ関数名 (optional。`mitiru_why_blame_at` と
///        同じ game が追加で export する)。「なぜ変わらないのか」に答えるための逆引き (4-4)。
/// @details host が GetProcAddress で解決し、byte offset を渡してカンマ区切りの phase 名一覧
///          (game 所有の静的文字列) を引く。未対応 game は symbol 自体が無い。
constexpr const char* kEverWroteSymbol = "mitiru_why_everwrote_at";

/// @brief 巻き戻しバッファ長 (フレーム数) を返す関数名 (optional。MITIRU_REWIND_BUFFER で export)。
/// @details host が GetProcAddress で解決し、リングバッファをこのフレーム数で作る。不在なら既定 300。
///          (host→DLL pull。ModuleApi struct は不変 = 別 export なので後方互換)。
constexpr const char* kRewindBufferSymbol = "mitiru_module_rewind_buffer_frames";

/// @brief game が「巻き戻しで何フレーム前まで戻れるか」を宣言する (optional)。MITIRU_GAME と併記する。
/// @details host が起動時にこの値でリングバッファを作る (host の `--rewind-frames N` が指定されればそちら優先)。
/// @code
///   MITIRU_GAME(MyGame);
///   MITIRU_REWIND_BUFFER(900);   // 60fps で 15 秒分さかのぼれる
/// @endcode
#define MITIRU_REWIND_BUFFER(frames)                                           \
	extern "C" MITIRU_GAME_EXPORT                                              \
	std::uint32_t mitiru_module_rewind_buffer_frames()                        \
	{                                                                         \
		return static_cast<std::uint32_t>(frames);                            \
	}

// ── POD wire format ──────────────────────────────────────────────────────

/// @brief UI から DLL に届く action event (例: button click)
/// @details
///   - UI 側: RML の `data-event-click="dispatch('game.restart')"` で発火
///   - Engine が queue に enqueue
///   - 翌フレーム頭の InputSnapshot.actionEvents に詰めて DLL に渡す
struct ActionEvent
{
	char name[64];          ///< action 名、null 終端 (例: "game.restart")
	char payloadJson[256];  ///< JSON payload 文字列、null 終端
};

/// @brief ゲームパッドのボタンビット (InputSnapshot::gamepadButtons* 用)。
/// @details 値は XInput の wButtons と一致。DLL は ModuleApi.hpp だけ include すれば
///          `if (input->gamepadButtonsDown & mitiru::module::gamepad::A) ...` と読める。
namespace gamepad
{
	constexpr std::uint32_t DPadUp    = 0x0001;
	constexpr std::uint32_t DPadDown  = 0x0002;
	constexpr std::uint32_t DPadLeft  = 0x0004;
	constexpr std::uint32_t DPadRight = 0x0008;
	constexpr std::uint32_t Start     = 0x0010;
	constexpr std::uint32_t Back      = 0x0020;
	constexpr std::uint32_t LS        = 0x0040; ///< 左スティック押し込み
	constexpr std::uint32_t RS        = 0x0080; ///< 右スティック押し込み
	constexpr std::uint32_t LB        = 0x0100; ///< 左バンパー
	constexpr std::uint32_t RB        = 0x0200; ///< 右バンパー
	constexpr std::uint32_t A         = 0x1000;
	constexpr std::uint32_t B         = 0x2000;
	constexpr std::uint32_t X         = 0x4000;
	constexpr std::uint32_t Y         = 0x8000;

	/// @brief gamepadAxes[] の添字。stick は [-1,1]、trigger は [0,1]（デッドゾーン適用済）。
	enum Axis : int
	{
		LeftStickX = 0, LeftStickY = 1,
		RightStickX = 2, RightStickY = 3,
		LeftTrigger = 4, RightTrigger = 5,
		AxisCount = 6,
	};
}

/// @brief パッド 1 台分 (InputSnapshot::gamepads、v45)。未接続の枠は全 0。
struct GamepadState
{
	std::uint8_t  connected;            ///< 1 = 接続中
	std::uint8_t  _pad[3];
	std::uint32_t buttonsDown;          ///< gamepad:: ビットマスク (押下中)
	std::uint32_t buttonsJustPressed;
	std::uint32_t buttonsJustReleased;
	float         axes[6];              ///< gamepad::Axis 添字。stick [-1,1] / trigger [0,1]
};

/// @brief 物理問い合わせ 1 件 (DLL → host の intent、v37)。結果は次フレームの `InputSnapshot::physicsResults`
///        に `tag` で対応付いて返る。host の body id は渡さない (game は `tag` だけで照合する)。
struct PhysicsQuery
{
	std::uint8_t  kind;      ///< kPhysicsQuery* (下の定数)
	std::uint8_t  _pad[3];
	float         a[3];      ///< Raycast: 始点 / OverlapSphere: 中心
	float         b[3];      ///< Raycast: 方向 (正規化推奨) / OverlapSphere: 未使用
	float         radius;    ///< Raycast: 最大距離 (0 以下なら無制限) / OverlapSphere: 半径
	std::uint32_t mask;      ///< 対象レイヤーの bit mask (0 は全レイヤー)
	std::uint32_t tag;       ///< game が付ける照合キー
};

constexpr std::uint8_t kPhysicsQueryNone          = 0;
constexpr std::uint8_t kPhysicsQueryRaycast       = 1;  ///< 最も近いヒット 1 件
constexpr std::uint8_t kPhysicsQueryOverlapSphere = 2;  ///< 球に重なる body があるか (t = 件数)

/// @brief 物理問い合わせの結果 1 件 (host → DLL、v37)。
struct PhysicsResult
{
	std::uint32_t tag;        ///< 対応する PhysicsQuery::tag
	std::uint8_t  hit;        ///< kPhysicsHit* (下の定数)
	std::uint8_t  _pad[3];
	float         point[3];   ///< Raycast: ヒット座標 (hit=1 のとき)
	float         normal[3];  ///< Raycast: ヒット面の法線 (hit=1 のとき)
	float         t;          ///< Raycast: 始点からの距離 / OverlapSphere: 重なった件数
	std::uint32_t bodyLayer;  ///< Raycast: ヒットした collider のレイヤー
};

constexpr std::uint8_t kPhysicsHitNone        = 0;  ///< 当たらなかった
constexpr std::uint8_t kPhysicsHitYes         = 1;
constexpr std::uint8_t kPhysicsHitUnsupported = 2;  ///< host が物理 world を持たない (--collision 無し等)。「当たらない」と区別する

/// @brief InputSnapshot::osAccessibility の bit (v62、ADR 0099)。OS の設定が立っていると立つ。ゲームの既定を変えるのは
///        ゲームの仕事で、host は利用者の保存値を上書きしない
inline constexpr std::uint8_t kOsA11yHighContrast       = 1u << 0;
inline constexpr std::uint8_t kOsA11yReduceMotion       = 1u << 1;
inline constexpr std::uint8_t kOsA11yReduceTransparency = 1u << 2;

/// @brief 1 フレーム分の input 状態 (host → DLL の push)
/// @details 全 256 VK code 対応。エッジは host が前フレーム diff から組み立て、DLL は
/// stateless view として受け取る。replay 時は snapshot 全体が記録値で置換される
/// (= bit-exact 再現の構造保証)。新 field は末尾へ追記 (既存 offset 不変)。
/// field 先頭の vNN = その field が入った ABI version。
struct InputSnapshot
{
	std::uint8_t keysDown[256];           ///< 1 = 現在押下中
	std::uint8_t keysJustPressed[256];    ///< 1 = このフレームで押された
	std::uint8_t keysJustReleased[256];   ///< 1 = このフレームで離された
	float        mouseX;                  ///< 論理スクリーン座標
	float        mouseY;
	std::uint8_t mouseButtonsDown[3];           ///< L=0, R=1, M=2
	std::uint8_t mouseButtonsJustPressed[3];
	std::uint8_t mouseButtonsJustReleased[3];
	std::uint8_t _pad[3];                 ///< 4B align

	/// このフレームに溜まった UI と host からの action event
	std::int32_t actionEventCount;
	ActionEvent  actionEvents[16];

	// v5: gamepad。v45 からは繋がっている全台の合成 (ボタンは OR、軸は最初の 1 台)。1 人用の既定の読み口で、
	// 台ごとは末尾の gamepads[4]。非対応 platform / 未接続時は全 0
	std::int32_t  gamepadConnected;            ///< 1 = 接続中
	std::uint32_t gamepadButtonsDown;          ///< gamepad:: ビットマスク (押下中)
	std::uint32_t gamepadButtonsJustPressed;   ///< このフレームで押された
	std::uint32_t gamepadButtonsJustReleased;  ///< このフレームで離された
	float         gamepadAxes[6];              ///< gamepad::Axis 添字。stick [-1,1] / trigger [0,1]

	/// v8: 決定論 seed。`mitiru::Random rng(input->rngSeed)` で使う。0 = 未供給
	std::uint64_t rngSeed;

	/// v13: 音声クロック (秒) = backend が再生したサンプル位置。0 = 非対応 → dt 積算へ
	/// フォールバック。非ゼロ後は単調非減少を engine が保証する
	double audioTimeSec;

	/// v19: 音声出力レイテンシ (秒)。耳基準の判定は earTime = audioTimeSec - この値。0 = 不明
	double audioLatencySec;

	/// v21: host が on_update へ渡す実効 dt。pause / hitStop 中は 0
	float effectiveDt;

	/// v21: 論理解像度 (Screen logical size)。0 = 未供給
	std::uint16_t logicalW;
	std::uint16_t logicalH;

	/// v21: 1 = cfg.paused。effectiveDt=0 の理由の区別用 (step 実行は paused=1 かつ dt>0)
	std::uint8_t paused;
	/// v62 (ADR 0099): v21 の詰め物 7 byte に名前を付けた (sizeof も他の offset も不変)。OS のアクセシビリティの bit
	/// (kOsA11y*)。0 = 無い、または host がまだ読んでいない
	std::uint8_t osAccessibility;
	/// v62: 利用者が設定した入力の秒数 (ミリ秒)。0 = 設定が無い、またはオンライン中。0 のときはゲームの既定の秒数を使う。
	/// host は設定の変化と同じフレームに settingsChangedMask の kChangeInput を立てる
	std::uint16_t inputHoldMs;            ///< 長押しとみなす秒数
	std::uint16_t inputTapWindowMs;       ///< ダブルタップで 2 回目を待つ秒数
	std::uint16_t inputRepeatDelayMs;     ///< 押し続けてから最初のリピートまで

	/// v23: このフレームのカーソル移動量 (px、右/下が正)。ロック中も生の移動量が入る
	float mouseDeltaX;
	float mouseDeltaY;

	/// v30: layer 別の実効 dt (§1-2)。layer 0 = gameplay (= effectiveDt と同値)、
	/// layer 1 = UI（既定では hitStop で止まらない）、2..7 は予約。host が
	/// `EngineConfig::layerTimeScale` / `layerFrozenByHitStop` を適用して書く。
	/// pause の gating は全 layer 共通 (effectiveDt と同じ扱い)。
	float dtByLayer[8];

	/// v33: 直前の Hud::save()/load() 結果 (D1)。0=未実行 / 1=成功 / 2=失敗。
	/// host (drainModuleFrameIntents) が処理直後に書き、次フレームの
	/// Input::saveSucceeded()/loadSucceeded() で読める (= 1 フレーム遅れて分かる。
	/// intent → 結果は元々非同期なのでゲームは on_update の外側で状態確認する設計)。
	std::uint8_t lastSaveResult;
	std::uint8_t lastLoadResult;
	std::uint16_t inputRepeatIntervalMs;   ///< v62: v33 の詰め物 2 byte。リピートの間隔 (ミリ秒、0 = ゲームの既定)

	/// v33: fadeOut/fadeIn の覆い alpha (0=覆い無し / 1=完全に覆う、D2)。host
	/// (VisualIntentFx::overlay().a) をそのまま供給する。fadeOut 完了は 1.0 到達、
	/// fadeIn 完了は 0.0 到達で判定する (tint/shake/hitStop/letterbox はここに乗らない)。
	float fadeProgress01;

	/// v34: このフレームに確定した UTF-8 テキスト入力 (IME 確定含む、J5)。本命は UI の
	/// 入力欄 (RmlUi)。ここはゲーム内の簡易テキスト入力 (プレイヤー名等) 用の
	/// 最小手段。null 終端、収まらない分は切り捨て (warnOnce なし。長文入力は UI の入力欄へ)。
	char textInput[32];
	std::uint8_t textInputLen;   ///< textInput の有効バイト数 (null 終端を含まない)
	/// v62 (ADR 0099): v34 の詰め物 7 byte に名前を付けた。この PC の表示の情報で、0 = 分からない。
	/// オンラインでは PC ごとに違う値なので、host は 0 を入れる (language と違い、席ごとに変えて GameMemory に写すと食い違う)
	std::uint8_t  hdrCapable;         ///< 1 = 今のモニタが HDR を出せる
	std::uint8_t  monitorCount;       ///< HostView::monitorNames の数 (kHostListMax 以下)。選ぶ画面の項目の数に使う。同じフレームの HostView と同じ値
	std::uint8_t  audioDeviceCount;   ///< HostView::audioDeviceNames の数 (kHostListMax 以下)
	std::uint32_t refreshMilliHz;     ///< 今のモニタのリフレッシュレート (60 Hz = 60000)

	/// v37: 前フレームの `FrameIntents::physicsQueries` に対する結果 (要求と同じ順、tag で照合)。
	/// host が物理 world を持たなければ件数はそのままで hit=kPhysicsHitUnsupported。
	std::int32_t  physicsResultCount;
	PhysicsResult physicsResults[64];
	std::uint8_t  _padPhysics[4];  ///< 8B align

	/// v45: このフレームのホイールの回転 (ノッチ数。+ = 奥 / 右)。高精度ホイールは端数になる。
	float mouseWheel;
	float mouseWheelH;
	/// v45: 拡張ボタン。添字 0 = X1 (戻る)、1 = X2 (進む)
	std::uint8_t mouseXButtonsDown[2];
	std::uint8_t mouseXButtonsJustPressed[2];
	std::uint8_t mouseXButtonsJustReleased[2];
	std::uint8_t _padMouseX[2];

	/// v45: パッドを 1 台ずつ。枠は繋いだ順に埋まり、抜いても他の台の枠は動かない (input::GamepadSlotTable)。
	GamepadState gamepads[4];

	/// v45: IME で変換中の文字列 (UTF-8、null 終端、収まらない分は文字の切れ目で切る) と、キャレットの位置
	/// (imeComposition の先頭からの byte 数)。確定した文字は textInput に来る。録画に乗るので、再生でも
	/// 変換中の表示まで同じになる。FrameIntents::textInputActive を立てていないフレームは IME が切れていて空。
	std::uint8_t imeCompositionLen;  ///< imeComposition の有効 byte 数 (null 終端を含まない)
	std::uint8_t imeCursor;
	char         imeComposition[64];
	std::uint8_t _padIme[6];         ///< 8B align

	/// v48: パッドの拡張 (機種・電池・ジャイロ・タッチパッド)。枠は gamepads[] と同じ。
	GamepadExt    gamepadsExt[4];
	/// v48: 入力のアクション。bit i = ゲームが export した manifest の i 番目 (MITIRU_ACTIONS)。利用者のキー割り当て後。
	std::uint64_t actionsDown;
	std::uint64_t actionsPressed;
	std::uint64_t actionsReleased;
	/// v48: 利用者の設定が変わったフレームだけ立つ bit (settings::SettingsChange と同じ番号)。
	std::uint32_t settingsChangedMask;
	char          language[8];       ///< v48: 表示言語 (例 "ja")。null 終端
	std::uint8_t  lastDeleteResult;  ///< v48: 直前の hud.deleteSlot。0=未実行 / 1=成功 / 2=失敗
	std::uint8_t  slotCount;         ///< v48: slots の有効数
	std::uint8_t  _padSlots[2];
	std::uint32_t slotListSerial;    ///< v48: hud.listSlots() に答えるたびに 1 増える (0 = まだ答えていない)
	std::uint8_t  _padSlots2[4];     ///< 8B align
	SlotSummary   slots[kMaxSlotSummaries];  ///< v48: 新しい順。次に答えるまで残る
	MusicClock    music;             ///< v48: 曲の拍 (music.json の区間を鳴らしている間)

	/// v50: 頼んだ先読みのうち、まだ描けない資産の数 (音の展開を含む)。0 になったらロード画面を外せる。録画に乗るので、
	/// 再生では読み込みの速さに依らず同じフレームで 0 になる。headless と撮影では頼んだ次のフレームに 0 になる。
	std::uint32_t preloadPending;
	std::uint32_t preloadFailed;     ///< v50: 今のステージで読めなかった資産の数
	std::uint8_t  netPlayerCount;    ///< v50: オンラインの人数 2..4。オフラインは 0 (全員の PC で同じ値)
	std::uint8_t  inputDevice;       ///< v50: 最後に触った機器 (input::InputDevice)。HUD のボタンの絵を選ぶ
	std::uint8_t  padFamily;         ///< v50: 繋がっている最初のパッドの書き方 (input::PadFamily)
	/// v55: 1 = 直前に host が hud.load で GameMemory と窓口を書き戻した。2 = GameMemory だけを書き戻し、窓口は読み込む前の
	/// まま (hud.load の SideOnLoad::SkipIfMismatched で、記録の窓口が今の形と合わなかった)。読み込んだ後の最初の update でだけ立つ。
	/// 巻き戻しや --synctest が GameMemory を戻しても立たない。録画に乗るので、再生と計算し直しでは記録したフレームで立つ。
	std::uint8_t  memoryReplaced;
	/// v55: 起動ごとに変わる番号 (0 にはならない)。セーブの前に GameMemory へ写しておけば、読み込んだ後に今の値と
	/// 比べて別の起動のセーブだと分かる。録画には録った起動の値が乗る。
	std::uint32_t sessionId;
	/// v50: 人ごとの操作 (bit i = manifest の i 番目)。オンラインは席ごと、オフラインは [0] が actionsDown と同じ。
	std::uint64_t actionsDownByPlayer[kMaxNetPlayers];
	std::uint64_t actionsPressedByPlayer[kMaxNetPlayers];
	std::uint64_t actionsReleasedByPlayer[kMaxNetPlayers];
	/// v52: host が hud.save / hud.load を片付けるたびに 1 増える。lastSaveResult / lastLoadResult と同じ snapshot で
	/// 進むので、2 回目のセーブが終わったフレームも、セーブした時点の GameMemory に戻ったフレームも見分けられる。
	std::uint32_t saveResultSerial;
	std::uint32_t loadResultSerial;
};

/// @brief state push の 1 件 (DLL → host の intent)
/// @details
///   kind の意味:
///     0 = null      (state を消す)
///     1 = int       (intVal 使う)
///     2 = float     (floatVal 使う)
///     3 = bool      (intVal 使う; 0/1)
///     4 = string    (strVal 使う)
///
/// host が UI (RmlUi) の data model と `engine.moduleStateStore()` に写す。
/// RML 側は `<body data-model="view">` の中で `{{ key の view. より後ろ }}` として読む。
struct StatePushItem
{
	char         key[96];       ///< state key、null 終端 (例: "view.hud.hp")
	std::int32_t kind;          ///< 型タグ (上記参照)
	std::int32_t intVal;        ///< kind=1, 3 用
	float        floatVal;      ///< kind=2 用
	char         strVal[3968];  ///< kind=4 用、null 終端。JSON-encoded な複合 state
	                            ///< (例: project リスト) を収めるのに十分な大きさ。
	                            ///< v0.2.0 launcher は 160 bytes で truncation に当たった。
};

/// @brief 1 つの inspectable の export (DLL → host の intent)
/// @details
/// 既存 InspectableRegistry の lambda ベース API は DLL-unsafe なので、
/// DLL は毎フレーム自分の inspectables を **pre-serialized JSON** で push する。
/// Engine が SharedSnapshot (%TEMP%) に書き出し、inspector の窓が読む。
/// JSON が json[] buffer を超える時は **truncate** され `jsonLen` がその旨を示す。
struct InspectableExport
{
	char         name[64];   ///< 一意 id、null 終端
	char         title[64];  ///< 人間向けラベル、null 終端
	std::int32_t jsonLen;    ///< バイト数 (末尾 null を除く); 0 でも可
	char         json[3968]; ///< serialize した JSON、null 終端
};

/// @brief 「この音を鳴らして」という DLL → host の intent
/// @details ゲームは mixer / AudioEngine pointer を持たず、id を
///          書くだけ。host が所有する audio engine が再生する。id は host が
///          assets/audio/ からロードした論理名 (拡張子抜きファイル名)。
/// @brief 「この画面演出をやって」という DLL → host の intent (#33、v7 追加)。
/// @details kind = 0:None / 1:Tint / 2:FadeOut / 3:FadeIn / 4:Shake / 5:HitStop / 6:Letterbox / 7:Rumble。
///          フィールドは kind ごとに読み替える (定数の下の表を参照)。
///          struct レイアウトは v7 から不変。kind 追加は ABI 安全 (旧 host は未知 kind を無視)。
struct VisualIntent
{
	std::uint8_t kind;       ///< kVisualIntent* (下の定数)
	std::uint8_t _pad[3];
	float        r, g, b, a; ///< 意味は kind 依存 (Tint=色+初期alpha / Fade=色 / Shake=a が振幅px)
	float        durSec;     ///< 効果尺 (秒)
	float        _reserved;  ///< 8byte 境界 padding + 将来用
};

constexpr std::uint8_t kVisualIntentNone    = 0;
constexpr std::uint8_t kVisualIntentTint    = 1;  ///< 色フラッシュ (r,g,b,a=初期alpha、durSec で減衰)
constexpr std::uint8_t kVisualIntentFadeOut = 2;  ///< 画面を r,g,b へ durSec かけて覆う
constexpr std::uint8_t kVisualIntentFadeIn  = 3;  ///< r,g,b の覆いを durSec かけて晴らす
constexpr std::uint8_t kVisualIntentShake   = 4;  ///< 画面揺れ (a=振幅px、durSec で減衰。host が決定論オフセット生成)
constexpr std::uint8_t kVisualIntentHitStop = 5;  ///< durSec 秒だけ更新停止 (dt=0 で update が呼ばれ続ける)
constexpr std::uint8_t kVisualIntentLetterbox = 6;  ///< レターボックス帯 (a=目標量 0..1、durSec で遷移。イベント演出)
constexpr std::uint8_t kVisualIntentRumble    = 7;  ///< パッド振動 (r=左モータ 0..1、g=右モータ 0..1、durSec で線形減衰。未接続/headless は no-op)

struct SoundIntent
{
	char         id[64];      ///< 論理サウンド id (例: "hit")。null 終端。
	std::uint8_t category;    ///< 0=SE, 1=BGM, 2=Voice
	std::uint8_t loop;        ///< 1 = ループ再生
	std::uint8_t stop;        ///< 1 = 鳴らすのでなく停止
	std::uint8_t _pad;
	float        volume;      ///< 0.0–1.0
	// v6 で末尾に追加 (#19/#20、後方安全: 既存 offset 不変、host が zero-init)。
	float        pitchScale;  ///< 0=未指定→1.0、0.5..2.0 程度。SE 用 (BGM は無視可)。
	float        fadeInSec;   ///< > 0 で再生開始時に 0→volume へ fade-in (BGM/SE 両用)。
	float        fadeOutSec;  ///< stop=1 のとき > 0 で volume→0 fade-out してから停止。
	// v19 で末尾に追加 (後方安全: 既存 offset 不変、host が zero-init)。
	std::uint8_t transport;   ///< BGM transport: 0=なし / 1=pause / 2=resume / 3=seek (category=1 のみ)。
	std::uint8_t _pad2[3];
	float        seekSec;     ///< transport=3 (seek) の目標位置 (秒)。
	std::uint8_t _pad3[4];    ///< 明示的 padding (次の double の 8B align。v21 で暗黙 4B を明示化)
	double       scheduleSec; ///< > 0 で「この音声クロック時刻 (Input::audioTime と同基準) に鳴らす」
	                          ///< サンプル精度予約 (SE 用)。0 = 即時再生。
	// v45 で末尾に追加 (ENGINE_REQUESTS #15)。
	std::uint32_t handle;     ///< 0 = 番号なし (id で扱う)。1 以上はゲームが決める再生の番号で、同じ id を何本も
	                          ///< 鳴らし、1 本ずつ止められる (SE のみ)。host は番号を作らない (録画再生でも同じ番号)
	std::uint8_t  bus;        ///< kSoundBus*。0 = category から決める (SE=Sfx / BGM=Music / Voice=Voice)
	std::uint8_t  spatial;    ///< 1 = position を FrameIntents の聞き手から見て減衰とパンを掛ける / 0 = pan を使う
	// v48 で v45 の詰め物 2 byte に名前を付けた (配置は同じ。0 なら従来どおり)
	std::uint8_t  occlusion;  ///< 遮られている量 0..255 (255 = 完全に遮られて sounds.json の occlusionDb まで下がる)
	std::uint8_t  priority;   ///< 声の優先度 1..255。0 = sounds.json の priority (既定 128) を使う
	float         pan;        ///< -1 (左) .. 1 (右)。spatial=0 のとき
	float         position[3];///< spatial=1 のときの world 座標 (1 単位 = 1m)
};

/// @brief SoundIntent::bus と FrameIntents::busVolume の番号。6, 7 はゲームが自由に使ってよい。
constexpr std::uint8_t kSoundBusMaster  = 0;  ///< busVolume[0] は全部に掛かる。SoundIntent::bus の 0 は「category から」
constexpr std::uint8_t kSoundBusMusic   = 1;
constexpr std::uint8_t kSoundBusSfx     = 2;
constexpr std::uint8_t kSoundBusVoice   = 3;
constexpr std::uint8_t kSoundBusUi      = 4;
constexpr std::uint8_t kSoundBusAmbient = 5;
constexpr int          kSoundBusCount   = 8;

/// @brief 「このツール窓を開いて」という DLL → host の intent (v10 追加)。
/// @details game は Engine* を持てないので、独立ウィンドウのツール
///          (inspector / input monitor / rewind など) を自分では開けない。代わりに
///          tool 名を書いて「開いて」と頼み、host が別 exe (mitiru_<tool>.exe) を spawn する。
///          必要なときだけ呼ぶ。既定では何も開かない (pulled UI、アトミックツール哲学)。
struct RequestToolWindow
{
	char tool[64];   ///< ツール名 (例: "inspector")。host が mitiru_<tool>.exe を探す。null 終端。
	char args[128];  ///< 追加 CLI 引数 (例: "--inspectable input")。null 終端。
};

/// @brief ゲーム内 3D デバッグ描画 1 件 (DLL → host の intent、v30、§9-1)。
/// @details kind = 1:線分 / 2:箱 / 3:球 / 4:文字。フィールドは kind ごとに読み替える
///          (1=線分: a=始点・b=終点 / 2=箱: a=中心・b=半径ベクトル / 3=球: a=中心・b[0]=半径 /
///          4=文字: a=位置・text 使用)。POD で snapshot でなく intent 側にあるため、
///          **録画に入るのはこのフレームの入力だけで、この intent 自体は録画されない**
///          (ModuleApi.hpp 冒頭の 3 不変条件どおり)。durationSec > 0 は host (Adapter) が
///          固定長リストで持って複数フレーム描き続けるが、リプレイ再生時にゲーム DLL が
///          毎フレーム出し直さない限りその減衰は再現されない (Hud::debugLine 等のコメント参照)。
struct DebugDrawIntent
{
	std::uint8_t kind;        ///< 1=線分 2=箱 3=球 4=文字
	std::uint8_t _pad[3];
	float        a[3];        ///< kind 毎の意味は上表参照
	float        b[3];        ///< kind 毎の意味は上表参照
	float        color[4];    ///< r,g,b,a
	float        durationSec; ///< 0 = このフレームのみ、> 0 = host が減衰させながら描き続ける
	char         text[32];    ///< kind=4 のみ使用、null 終端
};

/// @brief MML の文字列を鳴らす依頼 1 件 (v64、ADR 0164)。host が文字列から PCM を作って鳴らす。音はゲームの状態に入らない。
struct MmlIntent
{
	char          text[240];   ///< MML。UTF-8、終端つき。239 byte に収まらないものは Hud::mml が送らない。stop のときは空でよい
	float         volume;      ///< 0..1。0 は無音
	std::uint32_t handle;      ///< 0 = 番号なし。1 以上はゲームが決める再生の番号で、stop で 1 本だけ止められる
	std::uint8_t  loop;        ///< 1 = 終わったら先頭から繰り返す。鳴っている間の同じ依頼は鳴らし直さない
	std::uint8_t  stop;        ///< 1 = handle の音を止める (handle 0 は MML で鳴らした音を全部止める)
	std::uint8_t  _pad[2];
	std::uint32_t _reserved;   ///< 必ず 0
};

/// @brief 1 フレームに積める MML の依頼の数 (FrameIntents::mml)
inline constexpr int kMaxMmlIntents = 3;

/// @brief MmlIntent::text に収められる最大の byte 数 (終端を除く)
inline constexpr std::size_t kMmlTextMaxBytes = 239;

/// @brief ドロップされたファイル 1 件を運ぶ InputSnapshot::actionEvents の name。payloadJson に JSON ではなくパスの文字列をそのまま入れる (ADR 0164)。
///        パスが 255 byte に収まらないものは host が捨てる
inline constexpr const char* kActionFileDropped = "mitiru.file_dropped";

/// @brief FrameIntents::dropFilesRequest の値
inline constexpr std::uint8_t kDropFilesNoChange = 0;
inline constexpr std::uint8_t kDropFilesAccept   = 1;
inline constexpr std::uint8_t kDropFilesReject   = 2;

/// @brief 1 フレーム分の DLL → host への要求 (intent)
/// @details
/// host が毎フレーム頭で `FrameIntents::reset()` する。DLL は helper (pushInt /
/// playSound / requestSave …) で必要な intent だけを積み、helper が count を進める。
/// reader (host) は各配列を [0, count) しか読まない。新 field は末尾へ追記
/// (既存 offset 不変)。field 先頭の vNN = その field が入った ABI version。
struct FrameIntents
{
	std::uint8_t requestStop;       ///< 1 = engine.requestStop() を呼ぶ
	std::uint8_t requestScreenshot; ///< 1 = engine が PNG を保存
	std::uint8_t _pad0[6];

	/// @brief UI への state push queue (HUD 更新等)
	std::int32_t  statePushCount;
	StatePushItem statePushes[64];

	/// @brief Inspectable registry の per-frame snapshot
	std::int32_t      exportedInspectableCount;
	InspectableExport exportedInspectables[8];

	/// v4: sound 再生要求
	std::int32_t soundIntentCount;
	std::uint8_t _padSound[4];  ///< 8B align (SoundIntent は double を含む)
	SoundIntent  soundIntents[8];

	/// v7: 画面演出要求 (Tint / Fade / Shake / HitStop)
	std::int32_t visualIntentCount;
	VisualIntent visualIntents[8];

	/// v10: ツール窓 spawn 要求
	std::int32_t      toolRequestCount;
	RequestToolWindow toolRequests[4];

	// v17: セーブ/ロード。save = GameMemory bytes → セーブスロット (<saveDir>/<slot>.mslot)、
	// load = ファイル → GameMemory memcpy。replay 中の load は記録済み state で代用される
	std::uint8_t saveRequest;     ///< 1 = このフレームで save
	std::uint8_t loadRequest;     ///< 1 = このフレームで load
	std::uint8_t _padSave[2];
	char         saveSlot[28];    ///< slot 名 ([a-zA-Z0-9_-]、null 終端)
	char         loadSlot[28];

	/// v21: 1 = GameMemory を unload なしで初期状態から再構築するよう頼む (§8-4)。
	/// host は on_update 直後・ring 記録前に memset 0 → on_init を適用する
	std::uint8_t restartRequest;
	std::uint8_t _padRestart[3];  ///< 8B align

	/// v23: 1 = カーソルロックを望む (毎フレーム宣言、立てないフレームで解除)
	std::uint8_t wantMouseLock;
	std::uint8_t _padMouseLock[7];  ///< 8B align 維持

	/// v30: ゲーム内 3D デバッグ描画要求 (§9-1)。host が Screen 経由で重ねて描く。
	std::int32_t    debugDrawCount;
	DebugDrawIntent debugDraws[256];
	std::uint8_t    _padDebugTail[4];  ///< 8B align (double を含む SoundIntent が同居するため)

	/// v37: 物理問い合わせ (HE2 の PhysicsQueryJob 相当)。host が次フレームの InputSnapshot::physicsResults へ答える。
	std::int32_t physicsQueryCount;
	PhysicsQuery physicsQueries[64];
	std::uint8_t _padPhysicsTail[4];  ///< 8B align

	/// v45: 1 = このフレームはテキストを受けたい (毎フレーム宣言する。立てないフレームは host が IME を切り、
	/// 遊んでいる間に変換窓が出ない)。textInputRect は入力欄 (ゲームの画面座標の x, y, w, h)。host は
	/// IME の変換窓と候補窓をそこへ置く。
	std::uint8_t textInputActive;
	std::uint8_t _padTextInput[3];
	float        textInputRect[4];
	std::uint8_t _padTextInputTail[4];  ///< 8B align

	/// v45: 3D の音を聞く位置と向き (ふつうはカメラ)。listenerSet = 1 のフレームだけ host が取り込み、
	/// 次に立つまで保持する。SoundIntent::spatial = 1 の音はここから見た距離で小さくなり、左右に振れる。
	std::uint8_t listenerSet;
	std::uint8_t _padListener[3];
	float        listenerPosition[3];
	float        listenerForward[3];
	float        listenerUp[3];

	/// v45: バスの音量 (0..1、kSoundBus* 添字、0 は全体)。busVolumeMask の bit i が立った busVolume[i] だけ host が
	/// 取り込み、保持する (オプション画面の「効果音の音量」等)。鳴っているループ音と BGM にも掛け直す。
	std::uint8_t busVolumeMask;
	std::uint8_t _padBus[3];
	float        busVolume[kSoundBusCount];
	std::uint8_t _padSoundTail[4];  ///< 8B align

	/// v48: 1 = このフレームでカメラが切り替わった。host は TAA と動きのぼけの履歴を捨てる。
	std::uint8_t cameraCut;
	std::uint8_t deleteSlotRequest;  ///< v48: 1 = deleteSlot を消す (結果は次フレームの lastDeleteResult)
	std::uint8_t slotListRequest;    ///< v48: 1 = スロットの一覧を次フレームの InputSnapshot::slots へ
	std::uint8_t musicIntensitySet;  ///< v48: 1 = musicIntensity を取り込む (次に立つまで保つ)
	float        musicIntensity;     ///< 曲の強さ 0..1 (music.json の層の強さの曲線を動かす)
	char         saveChapter[64];    ///< v48: saveRequest と一緒に読む章の名前 (UTF-8)。空ならスロットに章名を付けない
	char         deleteSlot[28];
	std::uint8_t reverbZoneSet;      ///< v48: 1 = reverbZone を取り込む。空文字は聞き手の位置で選ぶ既定に戻す
	std::uint8_t _padReverb[3];
	char         reverbZone[32];     ///< mix.json の残響の場所の id
	PadOutIntent padOut[4];          ///< v48: パッドへの出力 (ライトバー・トリガー・振動・ジャイロの有効化)
	std::int32_t achievementCount;   ///< v48
	AchievementIntent achievements[kMaxAchievementIntents];
	/// v48: 検証用の印 (例 "hit")。host が --state-trace の行と音の記録 (events.jsonl) に書く。録画には乗らない。
	std::int32_t markCount;
	char         marks[kMaxFrameMarks][kFrameMarkLen];

	/// v50: 資産の先読み・手放し・ステージの切り替え (ADR 0064)。結果は次のフレームからの InputSnapshot::preloadPending。
	std::uint32_t preloadCount;
	std::uint8_t  _padPreload[4];
	PreloadIntent preloads[kMaxPreloadIntents];
	NetRequest    netRequest;        ///< v50: オンライン協力プレイの依頼 (ADR 0066)。kind = 0 は無し
	/// v50: 1 = カットシーン中。host は pause / コマ送り / 速さの切り替えの F キーを止め、UI へ view.cinematic を送る。
	std::uint8_t  cinematicActive;
	std::uint8_t  _padCinematic[3];
	std::int32_t  timelineMarkerCount;   ///< v50
	TimelineMarker timelineMarkers[kMaxTimelineMarkers];   ///< v50: Rewind 窓のバーに出すカットシーンの区間
	/// v51: 部屋を作る時の方式 (ADR 0068)。v50 の 8B 境界の詰め物に置いたので大きさは変わらない。netRequest が
	/// kNetRequestHost のフレームだけ読む
	NetModeRequest netModeRequest;

	/// v55: バスの高さ (倍率) と low-pass (Hz、0 で外す)。mask の bit i が立った [i] だけ host が取り込み、次に立つまで
	/// 保つ。rampSec をかけて今の値から動かす (高さは直線、周波数は対数で)。鳴っている音にもその場で効く。
	std::uint8_t busPitchMask;
	std::uint8_t busLowPassMask;
	std::uint8_t _padBusFx[2];
	float        busPitch[kSoundBusCount];
	float        busPitchRampSec[kSoundBusCount];
	float        busLowPassHz[kSoundBusCount];
	float        busLowPassRampSec[kSoundBusCount];
	/// v55: 曲の層の音量を決める名前付きの軸 (music.json の層の curve の鍵)。host は次に送られるまで保つ。
	std::int32_t     musicParamCount;
	MusicParamIntent musicParams[kMaxMusicParamIntents];
	/// v55: soundIntents[8] に入りきらない音の続き (合わせて 32 本)。全部埋まった後は、止めと小さな音から捨てて大きな音を
	/// 入れ、捨てた数を soundIntentsDropped に数える (host は端末へ 1 度警告する)。
	/// 読むときは soundIntentTotal() / soundIntentAt(i) で 2 つの配列を続けて読む。
	std::int32_t  soundIntentMoreCount;
	std::uint32_t soundIntentsDropped;
	SoundIntent   soundIntentsMore[kMoreSoundIntents];
	/// v55: 1 = loadRequest の記録の MITIRU_SIDE_STATE が今の窓口と合わないとき (部品を足した後の古いセーブなど)、窓口は
	/// 今のまま残して GameMemory だけを (移し替えを通して) 読む。読んだ後の最初の update の InputSnapshot::memoryReplaced が 2 になる
	std::uint8_t  loadSideOptional;
	std::uint8_t  windowModeRequest;         ///< v56: 0=頼まない 1=ウィンドウ 2=枠なし全画面
	std::uint16_t windowKeepAspectMilli;     ///< v56: 全画面の幅/高さ×1000、0=モニター全域
	std::uint8_t  _padLoadSide[4];           ///< v56: 8B align 維持
	/// v60: 1 = windowTitle を窓の題名にする。host は今の題名と違うときだけ付け替えるので、変わったときだけ立てればよい
	std::uint8_t  windowTitleSet;
	std::uint8_t  _padWindowTitle[7];
	char          windowTitle[96];           ///< v60: UTF-8、終端つき。入りきらない分は切る

	/// v62 (ADR 0099): 1 = windowMonitorName のモニタへ窓を移す (全画面の時はそのモニタで全画面)。名前は HostView::monitorNames
	/// から選ぶ。空の名前は主モニタ。見つからなければ host は今のモニタのまま、1 度知らせる。変わったときだけ立てればよい
	std::uint8_t  windowMonitorSet;
	/// v62: 1 = audioDeviceName の出力機器へ切り替える。名前は HostView::audioDeviceNames から選ぶ。空の名前は OS の既定
	std::uint8_t  audioDeviceSet;
	/// 時間の倍率 (0..1) の申告。0 は「申告なし」で、1..65535 が倍率 0..1 に直線で対応する。reset で 0 に戻るので、
	/// 古い DLL は 0 のまま (v62 のパディングの 2 byte を使ったので sizeof も offset も動かない)。読み書きは setTimeFlow / declaredTimeFlow
	std::uint16_t timeFlowQ;
	std::uint8_t  _padV62[4];
	char          windowMonitorName[64];
	char          audioDeviceName[64];
	/// v64 (ADR 0164): v62 の予約 (1024 byte、offset 328080) の先頭から切り出した。v63 の DLL はここを書かないので、host から見ると 0 のまま
	std::uint8_t  mmlCount;          ///< v64: mml の有効な件数 (0..kMaxMmlIntents)。reset で 0
	std::uint8_t  dropFilesRequest;  ///< v64: kDropFilesAccept = ウィンドウへのドロップを受ける、kDropFilesReject = 受けない、0 = 頼まない (host が覚える)。reset で 0
	std::uint8_t  _padV64[6];
	MmlIntent     mml[kMaxMmlIntents];   ///< v64: MML を鳴らす依頼
	/// v64: 後続の追加を同じバージョンのまま入れるための予約 (必ず 0)。使うときは名前を付け、sizeof と offset を static_assert で固定する
	std::uint32_t reservedV64[62];

	/// host が毎フレーム頭で呼ぶ。counter / flag / 文字列バッファ先頭を 0 に戻す。
	/// 配列本体はクリアしない (reader は各配列を [0, count) しか読まないため)。
	void reset() noexcept
	{
		requestStop = 0;
		requestScreenshot = 0;
		statePushCount = 0;
		exportedInspectableCount = 0;
		soundIntentCount = 0;
		visualIntentCount = 0;
		toolRequestCount = 0;
		saveRequest = 0;
		loadRequest = 0;
		saveSlot[0] = '\0';
		loadSlot[0] = '\0';
		restartRequest = 0;
		wantMouseLock = 0;
		debugDrawCount = 0;
		physicsQueryCount = 0;
		textInputActive = 0;
		listenerSet = 0;
		busVolumeMask = 0;
		cameraCut = 0;
		deleteSlotRequest = 0;
		slotListRequest = 0;
		musicIntensitySet = 0;
		saveChapter[0] = '\0';
		reverbZoneSet = 0;
		for (PadOutIntent& p : padOut) { p.set = 0; }
		achievementCount = 0;
		markCount = 0;
		preloadCount = 0;
		netRequest.kind = kNetRequestNone;
		netModeRequest = NetModeRequest{};
		cinematicActive = 0;
		timelineMarkerCount = 0;
		busPitchMask = 0;
		busLowPassMask = 0;
		musicParamCount = 0;
		soundIntentMoreCount = 0;
		soundIntentsDropped = 0;
		loadSideOptional = 0;
		windowModeRequest = 0;
		windowKeepAspectMilli = 0;
		windowTitleSet = 0;
		windowMonitorSet = 0;
		audioDeviceSet = 0;
		timeFlowQ = 0;
		mmlCount = 0;
		dropFilesRequest = 0;
	}

	/// このフレームに積んだ音の数 (soundIntents と soundIntentsMore を合わせて)
	[[nodiscard]] int soundIntentTotal() const noexcept
	{
		const int base = static_cast<int>(sizeof(soundIntents) / sizeof(soundIntents[0]));
		const int a = (soundIntentCount < 0) ? 0 : (soundIntentCount > base ? base : soundIntentCount);
		const int b = (soundIntentMoreCount < 0) ? 0 : (soundIntentMoreCount > kMoreSoundIntents ? kMoreSoundIntents : soundIntentMoreCount);
		return a + b;
	}
	/// i 番目の音 (0 <= i < soundIntentTotal())
	[[nodiscard]] const SoundIntent& soundIntentAt(int i) const noexcept
	{
		const int base = static_cast<int>(sizeof(soundIntents) / sizeof(soundIntents[0]));
		return (i < base) ? soundIntents[i] : soundIntentsMore[i - base];
	}
	/// 満杯の時に捨てる順。止めがいちばん先で、効果音は音量の小さい順。曲・ボイス・曲の操作は効果音より後
	[[nodiscard]] static float soundIntentImportance(const SoundIntent& s) noexcept
	{
		if (s.stop != 0) { return 0.0f; }
		const float volume = (s.volume > 0.0f) ? s.volume : 1.0f;
		return (s.category == 0) ? volume : 2.0f + volume;
	}

	// ── 便利メソッド (game 作者向け) ──────────────────────────────────────
	/// GameMemory をスロットへセーブするよう host に頼む。
	void requestSave(const char* slot) noexcept
	{
		saveRequest = 1;
		copyStr(saveSlot, slot, sizeof(saveSlot));
	}
	/// スロットから GameMemory を復元するよう host に頼む。
	void requestLoad(const char* slot, bool sideOptional = false) noexcept
	{
		loadRequest = 1;
		loadSideOptional = sideOptional ? 1 : 0;
		copyStr(loadSlot, slot, sizeof(loadSlot));
	}
	/// GameMemory を初期状態から fresh 再構築するよう host に頼む (§8-4)。
	/// unload なしで memset 0 → on_init が走る (`*this = T{}` の手運びが不要になる)。
	void requestRestart() noexcept { restartRequest = 1; }
	/// カーソルロックを頼む (FPS 視線)。毎フレーム呼ぶ。呼ばないフレームで解除される。
	void requestMouseLock() noexcept { wantMouseLock = 1; }
	/// 窓の形を頼む。fullscreen=false では keepAspectMilli を使わない。
	void requestWindowMode(bool fullscreen, std::uint16_t keepAspectMilli = 0) noexcept
	{
		windowModeRequest = fullscreen ? 2 : 1;
		windowKeepAspectMilli = fullscreen ? keepAspectMilli : 0;
	}
	/// 窓の題名を頼む。UTF-8 で 95 byte まで (超えた分は切る)。空の題名は頼まなかったことにする
	void requestWindowTitle(const char* title) noexcept
	{
		if (title == nullptr || title[0] == '\0') { return; }
		windowTitleSet = 1;
		copyStr(windowTitle, title, sizeof(windowTitle));
	}
	/// 窓を name のモニタへ頼む (v62)。名前は HostView::monitorNames にある物。空は主モニタ。63 byte まで
	void requestWindowMonitor(const char* name) noexcept
	{
		windowMonitorSet = 1;
		copyStr(windowMonitorName, name != nullptr ? name : "", sizeof(windowMonitorName));
	}
	/// 音の出力機器を name へ頼む (v62)。名前は HostView::audioDeviceNames にある物。空は OS の既定。63 byte まで
	void requestAudioDevice(const char* name) noexcept
	{
		audioDeviceSet = 1;
		copyStr(audioDeviceName, name != nullptr ? name : "", sizeof(audioDeviceName));
	}
	/// MML の文字列を鳴らすよう頼む (v64)。239 byte に収まらないとき、または 1 フレームに 3 件を超えるときは false を返して何もしない。
	/// loop = true は、鳴っている間の同じ依頼 (handle が同じ、handle 0 なら文字列が同じ) を鳴らし直さない。
	bool playMml(const char* text, float volume = 1.0f, bool loop = false, std::uint32_t handle = 0) noexcept
	{
		if (text == nullptr || mmlCount >= kMaxMmlIntents) { return false; }
		std::size_t n = 0;
		while (text[n] != '\0') { ++n; if (n > kMmlTextMaxBytes) { return false; } }
		MmlIntent& m = mml[mmlCount++];
		copyStr(m.text, text, sizeof(m.text));
		m.volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
		m.handle = handle; m.loop = loop ? 1 : 0; m.stop = 0; m._pad[0] = 0; m._pad[1] = 0; m._reserved = 0;
		return true;
	}
	/// playMml で鳴らした音を止める (v64)。handle 0 は MML で鳴らした音を全部止める。1 フレームに 3 件を超えるときは何もしない
	void stopMml(std::uint32_t handle = 0) noexcept
	{
		if (mmlCount >= kMaxMmlIntents) { return; }
		MmlIntent& m = mml[mmlCount++];
		m.text[0] = '\0'; m.volume = 0.0f; m.handle = handle; m.loop = 0; m.stop = 1; m._pad[0] = 0; m._pad[1] = 0; m._reserved = 0;
	}
	/// ウィンドウへのファイルのドロップを受けるか (v64)。host が覚えるので、変えるときだけ呼べばよい。既定は受けない
	void requestDroppedFiles(bool accept) noexcept { dropFilesRequest = accept ? kDropFilesAccept : kDropFilesReject; }
	/// テキストを受けたいと頼む (入力欄は画面座標の x, y, w, h)。毎フレーム呼ぶ。呼ばないフレームで IME が切れる。
	void requestTextInput(float x, float y, float w, float h) noexcept
	{
		textInputActive = 1;
		textInputRect[0] = x; textInputRect[1] = y; textInputRect[2] = w; textInputRect[3] = h;
	}

	// HUD へ値を送る / 音を鳴らす、を 1 行で書くためのヘルパ。中の固定長スロット詰め
	// (空き探し・上限チェック・null 終端) はここに隠す。これが無いと game 側が毎回
	// memset / strncpy で手書きする羽目になり、初心者には厳しい。
	//
	// これらは inline メソッドで、呼んだ game DLL 側にだけ展開される。struct の
	// メモリ配置 (= DLL 境界の wire format) は一切変えない (下の static_assert で保証)。
	//
	// 使い方:
	//   intents->pushInt("view.score", score);       // assets/ui/main.rml の {{ score }} へ
	//   intents->playSound("brick", 0.6f);           // assets/audio/brick.wav を再生

	/// HUD に int を送る (RML の {{ xxx }} が "view.xxx" を受け取る)。
	void pushInt(const char* key, int value) noexcept
	{
		if (StatePushItem* s = nextStatePush()) { s->kind = 1; s->intVal = value; setKey(s, key); }
	}
	/// HUD に float を送る。
	void pushFloat(const char* key, float value) noexcept
	{
		if (StatePushItem* s = nextStatePush()) { s->kind = 2; s->floatVal = value; setKey(s, key); }
	}
	/// HUD に bool を送る (RML の data-if / data-class-* の条件に使える)。
	void pushBool(const char* key, bool value) noexcept
	{
		if (StatePushItem* s = nextStatePush()) { s->kind = 3; s->intVal = value ? 1 : 0; setKey(s, key); }
	}
	/// HUD に文字列を送る (勝敗テキスト等)。
	void pushString(const char* key, const char* value) noexcept
	{
		if (StatePushItem* s = nextStatePush()) { s->kind = 4; setKey(s, key); copyStr(s->strVal, value, sizeof(s->strVal)); }
	}
	/// 効果音を鳴らす。host が assets/audio/<id>.wav (.ogg/.mp3) を再生する。
	/// 返り値は積んだ intent (位置・バス・番号を続けて書ける)。32 本の上限で積めなければ nullptr。
	SoundIntent* playSound(const char* id, float volume = 1.0f) noexcept
	{
		return playSound(id, volume, 1.0f);
	}
	/// 効果音をピッチ指定で鳴らす (pitch 0.5..2.0 程度、1.0=原音)。1 つの SE を音階で鳴らす
	/// リズムゲーム等で使う。pitch は再生レート変更 (= 音程と長さが同時に変わる)。
	SoundIntent* playSound(const char* id, float volume, float pitch) noexcept
	{
		SoundIntent* s = nextSoundIntent((volume > 0.0f) ? volume : 1.0f);
		if (s == nullptr) { return nullptr; }
		copyStr(s->id, id, sizeof(s->id));
		s->category = 0; s->volume = volume; s->pitchScale = (pitch > 0.0f) ? pitch : 1.0f;
		return s;
	}
	/// 番号 handle で鳴らした効果音 (playSound / loopSound の handle) を 1 本だけ止める (v45)。
	void stopSoundHandle(std::uint32_t handle, float fadeOutSec = 0.0f) noexcept
	{
		if (handle == 0) { return; }
		SoundIntent* s = nextSoundIntent(0.0f);
		if (s == nullptr) { return; }
		s->category = 0; s->stop = 1; s->handle = handle; s->fadeOutSec = fadeOutSec;
	}
	/// 3D の音を聞く位置と向きを決める (v45)。host は次に呼ばれるまで保持する。
	void setListener(const float position[3], const float forward[3], const float up[3]) noexcept
	{
		listenerSet = 1;
		for (int i = 0; i < 3; ++i)
		{
			listenerPosition[i] = position[i]; listenerForward[i] = forward[i]; listenerUp[i] = up[i];
		}
	}
	/// バス bus (kSoundBus*、0 は全体) の音量を 0..1 で決める (v45)。host は次に呼ばれるまで保持する。
	void setBusVolume(std::uint8_t bus, float volume) noexcept
	{
		if (bus >= kSoundBusCount) { return; }
		busVolumeMask = static_cast<std::uint8_t>(busVolumeMask | (1u << bus));
		busVolume[bus] = volume;
	}
	/// バス bus の高さの倍率を rampSec かけて pitch へ動かす (v55)。host は次に呼ばれるまで保持する。
	void setBusPitch(std::uint8_t bus, float pitch, float rampSec) noexcept
	{
		if (bus >= kSoundBusCount) { return; }
		busPitchMask = static_cast<std::uint8_t>(busPitchMask | (1u << bus));
		busPitch[bus] = pitch;
		busPitchRampSec[bus] = rampSec;
	}
	/// バス bus の low-pass の周波数を rampSec かけて hz へ動かす (v55、0 以下で外す)。host は次に呼ばれるまで保持する。
	void setBusLowPass(std::uint8_t bus, float hz, float rampSec) noexcept
	{
		if (bus >= kSoundBusCount) { return; }
		busLowPassMask = static_cast<std::uint8_t>(busLowPassMask | (1u << bus));
		busLowPassHz[bus] = hz;
		busLowPassRampSec[bus] = rampSec;
	}
	/// ゲームが自分で縮めた時間の倍率 (1 = 等速、0 = 止まり) を申告する。0..1 に丸め、非数と無限大は捨てる (計算の事故で止まりにしない)。
	/// 量子化は 1/65534 刻みで、host が見る値は declaredTimeFlow()。その tick の分だけ効く (呼ばない tick は等速)
	void setTimeFlow(float flow) noexcept
	{
		if (!(flow - flow == 0.0f)) { return; }
		const float c = flow < 0.0f ? 0.0f : (flow > 1.0f ? 1.0f : flow);
		timeFlowQ = static_cast<std::uint16_t>(1.0f + c * 65534.0f + 0.5f);
	}
	/// 申告が無ければ false。あれば flow に 0..1 の倍率を入れる
	[[nodiscard]] bool declaredTimeFlow(float& flow) const noexcept
	{
		if (timeFlowQ == 0) { return false; }
		flow = static_cast<float>(timeFlowQ - 1u) / 65534.0f;
		return true;
	}
	/// 曲の層の軸 name を value にする (v55)。同じフレームに同じ名前を 2 度送ると後のものが効く。満杯 (8 件) なら捨てる。
	void setMusicParam(const char* name, float value) noexcept
	{
		if (name == nullptr || name[0] == '\0' || musicParamCount >= kMaxMusicParamIntents) { return; }
		MusicParamIntent& m = musicParams[musicParamCount++];
		copyStr(m.name, name, sizeof(m.name));
		m.value = value;
	}

	/// 画面を一瞬色フラッシュさせる (被弾演出など)。host が Screen::pushTint に渡す。
	/// BGM を再生する (category=1)。host が assets/audio/<id>.wav をストリーム再生する。
	/// loop=true でループ。連続トラックなので 1 回呼べばよい (毎フレーム呼ばない)。
	void playMusic(const char* id, float volume = 1.0f, bool loop = true,
	               float crossfadeSec = 0.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(2.0f + ((volume > 0.0f) ? volume : 1.0f));
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		copyStr(s.id, id, sizeof(s.id));
		s.category = 1; s.volume = volume; s.loop = loop ? 1 : 0; s.pitchScale = 1.0f;
		// crossfade: 新曲側の fade-in 秒。旧曲のフェードアウトは host (SoundIntentRouter) が
		// 「別 id へ切り替わった」ことを検知して同じ秒数で自動発行する。
		s.fadeInSec = crossfadeSec;
	}
	/// 再生中の BGM を停止する (fadeOutSec > 0 でフェードアウト)。
	void stopMusic(float fadeOutSec = 0.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(0.0f);
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		s.category = 1; s.stop = 1; s.fadeOutSec = fadeOutSec;
	}

	/// 再生中の BGM を一時停止する (再生位置を保持。停止とは違い resume で続きから鳴る、v19)。
	/// 会話形式チュートリアルで BGM を止めて間を取る等。
	void pauseMusic() noexcept { pushTransport(1, 0.0f); }
	/// pauseMusic で止めた BGM を続きから再開する (v19)。
	void resumeMusic() noexcept { pushTransport(2, 0.0f); }
	/// 再生中の BGM を指定位置 (秒) へシークする (v19)。
	void seekMusic(float positionSec) noexcept { pushTransport(3, positionSec); }

	/// 効果音をループ再生する (v22)。stopSoundId (番号を付けたら stopSoundHandle) で止めるまで鳴り続ける。
	/// 返り値は積んだ intent。32 本の上限で積めなければ nullptr。
	SoundIntent* loopSound(const char* id, float volume = 1.0f, float pitch = 1.0f,
	                       float fadeInSec = 0.0f) noexcept
	{
		SoundIntent* s = nextSoundIntent((volume > 0.0f) ? volume : 1.0f);
		if (s == nullptr) { return nullptr; }
		copyStr(s->id, id, sizeof(s->id));
		s->category = 0; s->loop = 1; s->volume = volume;
		s->pitchScale = (pitch > 0.0f) ? pitch : 1.0f;
		s->fadeInSec = fadeInSec;
		return s;
	}

	/// 鳴っている効果音を id で止める (v22)。fadeOutSec > 0 で減衰させてから止める。
	void stopSoundId(const char* id, float fadeOutSec = 0.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(0.0f);
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		copyStr(s.id, id, sizeof(s.id));
		s.category = 0; s.stop = 1; s.fadeOutSec = fadeOutSec;
	}

	/// このフレームに積んだ効果音 (category 0) の id の頭に prefix を付ける。音の組 (時代や場所で替える 2 組など) を、
	/// 鳴らす所ごとに id を書き分けずに替えられる。番号だけで止める音 (id が空)、もう prefix で始まる id、付けると
	/// id の長さを超える音には付けない
	void prefixSoundIds(const char* prefix) noexcept
	{
		int n = 0;
		while (prefix != nullptr && prefix[n] != '\0') { ++n; }
		if (n == 0) { return; }
		for (int i = 0; i < soundIntentTotal(); ++i)
		{
			SoundIntent& s = const_cast<SoundIntent&>(soundIntentAt(i));
			int len = 0;
			while (len < static_cast<int>(sizeof(s.id)) && s.id[len] != '\0') { ++len; }
			int same = 0;
			while (same < n && same < len && s.id[same] == prefix[same]) { ++same; }
			if (s.category != 0 || len == 0 || same == n || n + len >= static_cast<int>(sizeof(s.id))) { continue; }
			for (int k = len; k >= 0; --k) { s.id[k + n] = s.id[k]; }
			for (int k = 0; k < n; ++k) { s.id[k] = prefix[k]; }
		}
	}

	/// ボイスを鳴らす (category=2)。host 側は BGM / SE と独立した 1 本のスロットで再生し、
	/// 前のボイスが鳴っていれば頭出しせず差し替える (台詞は重ねない)。
	void playVoice(const char* id, float volume = 1.0f, float fadeInSec = 0.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(2.0f + ((volume > 0.0f) ? volume : 1.0f));
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		copyStr(s.id, id, sizeof(s.id));
		s.category = 2; s.volume = volume; s.pitchScale = 1.0f; s.fadeInSec = fadeInSec;
	}

	/// 鳴っているボイスを止める (category=2、id 不要)。fadeOutSec > 0 で減衰させてから止める。
	void stopVoice(float fadeOutSec = 0.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(0.0f);
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		s.category = 2; s.stop = 1; s.fadeOutSec = fadeOutSec;
	}

	/// 効果音を「音声クロック上の時刻 atSec」にサンプル精度で鳴らす予約 (v19)。
	/// atSec は Input::audioTime() と同じ音声クロック基準の絶対時刻。毎フレーム clock>=t を
	/// 見て発火するとフレーム量子化 (~16ms) のジッタが乗るが、これは host が audio backend の
	/// サンプル単位で発火させるので低ジッタ。リズムゲームの「次の拍でこの音」に使う。
	void scheduleSound(const char* id, double atSec, float volume = 1.0f, float pitch = 1.0f) noexcept
	{
		SoundIntent* const slot = nextSoundIntent((volume > 0.0f) ? volume : 1.0f);
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		copyStr(s.id, id, sizeof(s.id));
		s.category = 0; s.volume = volume; s.pitchScale = (pitch > 0.0f) ? pitch : 1.0f;
		s.scheduleSec = (atSec > 0.0) ? atSec : 0.0;
	}

	/// 画面を一瞬色フラッシュさせる (被弾演出など)。host が Screen::pushTint に渡す。
	void pushTint(float r, float g, float b, float a, float durationSec) noexcept
	{
		pushVisual(kVisualIntentTint, r, g, b, a, durationSec);
	}

	/// 任意 kind の視覚演出 intent を積む (フィールドの意味は kVisualIntent* の表を参照)。
	void pushVisual(std::uint8_t kind, float r, float g, float b, float a,
	                float durationSec) noexcept
	{
		const int cap = static_cast<int>(sizeof(visualIntents) / sizeof(visualIntents[0]));
		if (visualIntentCount >= cap) { return; }
		VisualIntent& v = visualIntents[visualIntentCount++];
		v = VisualIntent{};
		v.kind = kind;
		v.r = r; v.g = g; v.b = b; v.a = a; v.durSec = durationSec;
	}

	/// このフレームの PNG 保存を要求する。
	void requestScreenshotNow() noexcept { requestScreenshot = 1; }

	/// inspector (別窓のデバッグツール) に観察データ (JSON 文字列) を送る。
	/// 必要なときだけ呼べばよい。inspector が開いている時にだけ映る (pulled UI)。
	void pushInspectable(const char* name, const char* title, const char* json) noexcept
	{
		const int cap = static_cast<int>(sizeof(exportedInspectables) / sizeof(exportedInspectables[0]));
		if (exportedInspectableCount >= cap) { return; }
		InspectableExport& e = exportedInspectables[exportedInspectableCount++];
		e = InspectableExport{};
		copyStr(e.name,  name,  sizeof(e.name));
		copyStr(e.title, title, sizeof(e.title));
		std::size_t i = 0;
		const std::size_t cap2 = sizeof(e.json);
		if (json != nullptr) { for (; json[i] != '\0' && i + 1 < cap2; ++i) { e.json[i] = json[i]; } }
		e.json[i] = '\0';
		e.jsonLen = static_cast<std::int32_t>(i);
	}

	/// 独立ウィンドウのツール (inspector 等) を開くよう host に頼む。必要なときだけ呼ぶ。
	/// host は mitiru_<tool>.exe を別窓で spawn する。
	void requestToolWindow(const char* tool, const char* args = "") noexcept
	{
		const int cap = static_cast<int>(sizeof(toolRequests) / sizeof(toolRequests[0]));
		if (toolRequestCount >= cap) { return; }
		RequestToolWindow& r = toolRequests[toolRequestCount++];
		r = RequestToolWindow{};
		copyStr(r.tool, tool, sizeof(r.tool));
		copyStr(r.args, args ? args : "", sizeof(r.args));
	}

	/// 線分のデバッグ描画を積む (§9-1)。durationSec=0 はこのフレームのみ。
	void pushDebugLine(const float a[3], const float b[3], const float color[4],
	                    float durationSec = 0.0f) noexcept
	{
		if (DebugDrawIntent* d = nextDebugDraw())
		{
			d->kind = 1;
			for (int i = 0; i < 3; ++i) { d->a[i] = a[i]; d->b[i] = b[i]; }
			for (int i = 0; i < 4; ++i) { d->color[i] = color[i]; }
			d->durationSec = durationSec;
		}
	}
	/// 箱 (中心 + 半径ベクトル) のデバッグ描画を積む。
	void pushDebugBox(const float center[3], const float halfExtents[3], const float color[4],
	                   float durationSec = 0.0f) noexcept
	{
		if (DebugDrawIntent* d = nextDebugDraw())
		{
			d->kind = 2;
			for (int i = 0; i < 3; ++i) { d->a[i] = center[i]; d->b[i] = halfExtents[i]; }
			for (int i = 0; i < 4; ++i) { d->color[i] = color[i]; }
			d->durationSec = durationSec;
		}
	}
	/// 球のデバッグ描画を積む。
	void pushDebugSphere(const float center[3], float radius, const float color[4],
	                      float durationSec = 0.0f) noexcept
	{
		if (DebugDrawIntent* d = nextDebugDraw())
		{
			d->kind = 3;
			for (int i = 0; i < 3; ++i) { d->a[i] = center[i]; }
			d->b[0] = radius; d->b[1] = 0.0f; d->b[2] = 0.0f;
			for (int i = 0; i < 4; ++i) { d->color[i] = color[i]; }
			d->durationSec = durationSec;
		}
	}
	/// 文字のデバッグ描画を積む (world 座標に投影して描く)。
	void pushDebugText(const float pos[3], const char* text, const float color[4],
	                    float durationSec = 0.0f) noexcept
	{
		if (DebugDrawIntent* d = nextDebugDraw())
		{
			d->kind = 4;
			for (int i = 0; i < 3; ++i) { d->a[i] = pos[i]; }
			for (int i = 0; i < 4; ++i) { d->color[i] = color[i]; }
			d->durationSec = durationSec;
			copyStr(d->text, text, sizeof(d->text));
		}
	}

	/// 空き物理問い合わせスロットを 1 つ確保する。満杯 (64 件) なら nullptr。結果は次フレーム。
	PhysicsQuery* nextPhysicsQuery() noexcept
	{
		const int cap = static_cast<int>(sizeof(physicsQueries) / sizeof(physicsQueries[0]));
		if (physicsQueryCount >= cap) { return nullptr; }
		PhysicsQuery& q = physicsQueries[physicsQueryCount++];
		q = PhysicsQuery{};
		return &q;
	}
	/// セーブに章の名前を付ける (v48)。requestSave と同じフレームに呼ぶ。
	void setSaveChapter(const char* chapter) noexcept { copyStr(saveChapter, chapter, sizeof(saveChapter)); }
	/// スロットを消すよう頼む (v48)。
	void requestDeleteSlot(const char* slot) noexcept
	{
		deleteSlotRequest = 1;
		copyStr(deleteSlot, slot, sizeof(deleteSlot));
	}
	/// 残響の場所を mix.json の id で決める (v48)。空文字か nullptr で聞き手の位置から選ぶ既定に戻す。
	void setReverbZone(const char* id) noexcept
	{
		reverbZoneSet = 1;
		copyStr(reverbZone, id, sizeof(reverbZone));
	}
	/// 実績の依頼を 1 件積む (v48)。満杯 (4 件) なら nullptr。
	AchievementIntent* pushAchievement(std::uint8_t kind, const char* id, const char* text = nullptr) noexcept
	{
		if (achievementCount >= kMaxAchievementIntents) { return nullptr; }
		AchievementIntent& a = achievements[achievementCount++];
		a = AchievementIntent{};
		a.kind = kind;
		copyStr(a.id, id, sizeof(a.id));
		copyStr(a.text, text, sizeof(a.text));
		return &a;
	}
	/// 検証用の印を 1 件積む (v48)。満杯 (8 件) なら捨てる。
	void pushMark(const char* name) noexcept
	{
		if (markCount >= kMaxFrameMarks) { return; }
		copyStr(marks[markCount++], name, kFrameMarkLen);
	}
	/// 先読みの依頼を 1 件積む (v50、op は kPreload*)。満杯 (16 件) なら false。空の path は kPreloadStage だけが受け、
	/// 「何も無いステージ」(全部を手放す) を表す。
	bool pushPreload(std::uint8_t op, const char* path) noexcept
	{
		const bool empty = path == nullptr || path[0] == '\0';
		if ((empty && op != kPreloadStage) || preloadCount >= static_cast<std::uint32_t>(kMaxPreloadIntents)) { return false; }
		PreloadIntent& p = preloads[preloadCount++];
		p = PreloadIntent{};
		p.op = op;
		copyStr(p.path, path, sizeof(p.path));
		return true;
	}
	/// オンラインの依頼を書く (v50)。同じフレームに 2 度呼ぶと後のものが残る。
	void setNetRequest(std::uint8_t kind, std::uint8_t player, std::uint8_t players = 0, std::uint8_t ready = 0,
	                   const char* code = nullptr) noexcept
	{
		netRequest = NetRequest{};
		netRequest.kind = kind;
		netRequest.player = player;
		netRequest.players = players;
		netRequest.ready = ready;
		copyStr(netRequest.code, code, sizeof(netRequest.code));
	}
	/// 部屋を作る時の方式を書く (v51、mode は kNetMode*)。setNetRequest(kNetRequestHost, ...) と同じフレームに呼ぶ
	void setNetModeRequest(std::uint8_t mode, std::uint8_t snapshotHz) noexcept
	{
		netModeRequest = NetModeRequest{};
		netModeRequest.mode = mode;
		netModeRequest.snapshotHz = snapshotHz;
	}
	/// カットシーンの区間を 1 件積む (v50)。満杯 (4 件) なら捨てる。
	void pushTimelineMarker(const char* name, float timeSec, float durationSec) noexcept
	{
		if (timelineMarkerCount >= kMaxTimelineMarkers) { return; }
		TimelineMarker& m = timelineMarkers[timelineMarkerCount++];
		m = TimelineMarker{};
		copyStr(m.name, name, sizeof(m.name));
		m.timeSec = timeSec;
		m.durationSec = durationSec;
	}
private:
	/// 空き sound intent スロットを 1 つ確保して 0 で初期化する。32 本が埋まっていれば、importance より小さい中で
	/// いちばん小さい音を捨てて場所を空ける。どれも importance 以上なら新しい方を捨てて nullptr。捨てた数は数える
	SoundIntent* nextSoundIntent(float importance) noexcept
	{
		const int base = static_cast<int>(sizeof(soundIntents) / sizeof(soundIntents[0]));
		SoundIntent* slot = nullptr;
		if (soundIntentCount < base) { slot = &soundIntents[soundIntentCount++]; }
		else if (soundIntentMoreCount < kMoreSoundIntents) { slot = &soundIntentsMore[soundIntentMoreCount++]; }
		else
		{
			++soundIntentsDropped;
			slot = weakestSoundIntent(importance);
			if (slot == nullptr) { return nullptr; }
		}
		*slot = SoundIntent{};
		return slot;
	}
	/// importance より小さい中でいちばん小さい音。無ければ nullptr
	SoundIntent* weakestSoundIntent(float importance) noexcept
	{
		SoundIntent* weakest = nullptr;
		float lowest = importance;
		for (int i = 0; i < soundIntentTotal(); ++i)
		{
			SoundIntent& s = const_cast<SoundIntent&>(soundIntentAt(i));
			const float v = soundIntentImportance(s);
			if (v < lowest) { lowest = v; weakest = &s; }
		}
		return weakest;
	}
	/// BGM transport intent (pause/resume/seek) を 1 件積む。id 不要 (現 BGM に作用)。
	void pushTransport(std::uint8_t transportKind, float seekSec) noexcept
	{
		SoundIntent* const slot = nextSoundIntent(3.0f);
		if (slot == nullptr) { return; }
		SoundIntent& s = *slot;
		s.category = 1; s.transport = transportKind; s.seekSec = seekSec;
	}
	/// 空き state-push スロットを 1 つ確保して key を書く。満杯なら nullptr。
	StatePushItem* nextStatePush() noexcept
	{
		const int cap = static_cast<int>(sizeof(statePushes) / sizeof(statePushes[0]));
		if (statePushCount >= cap) { return nullptr; }
		StatePushItem& s = statePushes[statePushCount++];
		s = StatePushItem{};
		return &s;
	}
	/// 空きデバッグ描画スロットを 1 つ確保する。満杯なら nullptr。
	DebugDrawIntent* nextDebugDraw() noexcept
	{
		const int cap = static_cast<int>(sizeof(debugDraws) / sizeof(debugDraws[0]));
		if (debugDrawCount >= cap) { return nullptr; }
		DebugDrawIntent& d = debugDraws[debugDrawCount++];
		d = DebugDrawIntent{};
		return &d;
	}
	static void setKey(StatePushItem* s, const char* key) noexcept { copyStr(s->key, key, sizeof(s->key)); }
	/// 固定長バッファへの null 終端コピー (src が長ければ切り詰める)。
	static void copyStr(char* dst, const char* src, std::size_t cap) noexcept
	{
		if (cap == 0) { return; }
		std::size_t i = 0;
		if (src != nullptr) { for (; src[i] != '\0' && i + 1 < cap; ++i) { dst[i] = src[i]; } }
		dst[i] = '\0';
	}
};

// 便利メソッドを足しても DLL 境界の wire format (= メモリ配置) は不変であることを
// 構造で保証する。これが崩れたら host と game で解釈がズレる。
static_assert(std::is_trivially_copyable_v<FrameIntents>,
              "FrameIntents は DLL 境界を memcpy で渡るので trivially copyable を保つこと");
static_assert(std::is_standard_layout_v<FrameIntents>,
              "FrameIntents は C ABI wire format なので standard layout を保つこと");
static_assert(std::is_trivially_copyable_v<InputSnapshot>,
              "InputSnapshot も同上 (host → game の POD push)");

// ── wire format のピン留め (v21) ─────────────────────────────────────────
// sizeof / offsetof を数値で固定する。game 側の /Zp・#pragma pack 等で layout が
// 変わると version が一致したまま、気づかないうちにデータがおかしくなるため、コンパイル時に検出する。
// (fn pointer を含む ModuleApi / SeriesProbe は memcpy wire ではないため対象外。)
// これらの数値を変える変更は ABI break。kCurrentApiVersion の bump と、
// .mtrr 録画 (header frameSize = sizeof(InputSnapshot)) の録り直しが必要。
static_assert(sizeof(ActionEvent)       == 320,  "ActionEvent wire size 固定");
static_assert(sizeof(PhysicsQuery)      == 40,   "PhysicsQuery wire size 固定 (v37)");
static_assert(sizeof(PhysicsResult)     == 40,   "PhysicsResult wire size 固定 (v37)");
static_assert(sizeof(GamepadState)      == 40,   "GamepadState wire size 固定 (v45)");
static_assert(sizeof(InputSnapshot)     == 10240, "InputSnapshot wire size 固定 (v52: セーブとロードの結果の番号を追記)");
static_assert(sizeof(StatePushItem)     == 4076, "StatePushItem wire size 固定");
static_assert(sizeof(InspectableExport) == 4100, "InspectableExport wire size 固定");
static_assert(sizeof(VisualIntent)      == 28,   "VisualIntent wire size 固定");
static_assert(sizeof(SoundIntent)       == 128,  "SoundIntent wire size 固定 (v45: handle / bus / spatial / pan / position 追記)");
static_assert(sizeof(RequestToolWindow) == 192,  "RequestToolWindow wire size 固定");
static_assert(sizeof(DebugDrawIntent)   == 80,   "DebugDrawIntent wire size 固定");
static_assert(sizeof(FrameIntents)      == 329104, "FrameIntents wire size 固定 (v62: モニタと音の機器の依頼と予約を追記。v60: 窓の題名。v55: バスの高さと low-pass、曲の軸、音の続き、読み込みの窓口の扱い)");

static_assert(offsetof(InputSnapshot, mouseX)           == 768,  "InputSnapshot layout");
static_assert(offsetof(InputSnapshot, actionEventCount) == 788,  "InputSnapshot layout (明示 pad 786-788)");
static_assert(offsetof(InputSnapshot, gamepadConnected) == 5912, "InputSnapshot layout");
static_assert(offsetof(InputSnapshot, rngSeed)          == 5952, "InputSnapshot layout");
static_assert(offsetof(InputSnapshot, audioTimeSec)     == 5960, "InputSnapshot layout");
static_assert(offsetof(InputSnapshot, effectiveDt)      == 5976, "InputSnapshot layout (v21)");
static_assert(offsetof(InputSnapshot, logicalW)         == 5980, "InputSnapshot layout (v21)");
static_assert(offsetof(InputSnapshot, paused)           == 5984, "InputSnapshot layout (v21)");
static_assert(offsetof(InputSnapshot, mouseDeltaX)      == 5992, "InputSnapshot layout (v23)");
static_assert(offsetof(InputSnapshot, dtByLayer)        == 6000, "InputSnapshot layout (v30)");
static_assert(offsetof(InputSnapshot, lastSaveResult)   == 6032, "InputSnapshot layout (v33)");
static_assert(offsetof(InputSnapshot, fadeProgress01)   == 6036, "InputSnapshot layout (v33)");
static_assert(offsetof(InputSnapshot, textInput)        == 6040, "InputSnapshot layout (v34)");
static_assert(offsetof(InputSnapshot, textInputLen)     == 6072, "InputSnapshot layout (v34)");
static_assert(offsetof(InputSnapshot, physicsResultCount) == 6080, "InputSnapshot layout (v37)");
static_assert(offsetof(InputSnapshot, mouseWheel)       == 8648, "InputSnapshot layout (v45)");
static_assert(offsetof(InputSnapshot, mouseXButtonsDown) == 8656, "InputSnapshot layout (v45)");
static_assert(offsetof(InputSnapshot, gamepads)         == 8664, "InputSnapshot layout (v45)");
static_assert(offsetof(InputSnapshot, imeCompositionLen) == 8824, "InputSnapshot layout (v45)");
static_assert(offsetof(InputSnapshot, imeComposition)   == 8826, "InputSnapshot layout (v45)");
static_assert(offsetof(InputSnapshot, gamepadsExt)      == 8896,  "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, actionsDown)      == 9152,  "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, settingsChangedMask) == 9176, "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, language)         == 9180,  "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, slotListSerial)   == 9192,  "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, slots)            == 9200,  "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, music)            == 10096, "InputSnapshot layout (v48)");
static_assert(offsetof(InputSnapshot, preloadPending)   == 10120, "InputSnapshot layout (v50)");
static_assert(offsetof(InputSnapshot, netPlayerCount)   == 10128, "InputSnapshot layout (v50)");
static_assert(offsetof(InputSnapshot, padFamily)        == 10130, "InputSnapshot layout (v50)");
static_assert(offsetof(InputSnapshot, actionsDownByPlayer)     == 10136, "InputSnapshot layout (v50)");
static_assert(offsetof(InputSnapshot, actionsReleasedByPlayer) == 10200, "InputSnapshot layout (v50)");
static_assert(offsetof(InputSnapshot, osAccessibility)  == 5985, "InputSnapshot layout (v62: v21 の詰め物)");
static_assert(offsetof(InputSnapshot, inputHoldMs)      == 5986, "InputSnapshot layout (v62: v21 の詰め物)");
static_assert(offsetof(InputSnapshot, inputTapWindowMs) == 5988, "InputSnapshot layout (v62: v21 の詰め物)");
static_assert(offsetof(InputSnapshot, inputRepeatDelayMs) == 5990, "InputSnapshot layout (v62: v21 の詰め物)");
static_assert(offsetof(InputSnapshot, inputRepeatIntervalMs) == 6034, "InputSnapshot layout (v62: v33 の詰め物)");
static_assert(offsetof(InputSnapshot, hdrCapable)       == 6073, "InputSnapshot layout (v62: v34 の詰め物)");
static_assert(offsetof(InputSnapshot, monitorCount)     == 6074, "InputSnapshot layout (v62: v34 の詰め物)");
static_assert(offsetof(InputSnapshot, audioDeviceCount) == 6075, "InputSnapshot layout (v62: v34 の詰め物)");
static_assert(offsetof(InputSnapshot, refreshMilliHz)   == 6076, "InputSnapshot layout (v62: v34 の詰め物)");
static_assert(offsetof(InputSnapshot, saveResultSerial) == 10232, "InputSnapshot layout (v52)");
static_assert(offsetof(InputSnapshot, loadResultSerial) == 10236, "InputSnapshot layout (v52)");
static_assert(offsetof(InputSnapshot, memoryReplaced)   == 10131, "InputSnapshot layout (v55: v50 の詰め物)");
static_assert(offsetof(InputSnapshot, sessionId)        == 10132, "InputSnapshot layout (v55: v50 の詰め物)");
static_assert(offsetof(FrameIntents, preloadCount)      == 320000, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, preloads)          == 320008, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, netRequest)        == 324232, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, cinematicActive)   == 324252, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, timelineMarkerCount) == 324256, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, timelineMarkers)   == 324260, "FrameIntents layout (v50)");
static_assert(offsetof(FrameIntents, netModeRequest)    == 324388, "FrameIntents layout (v51: v50 の末尾の詰め物)");
static_assert(offsetof(FrameIntents, busPitch)          == 324396, "FrameIntents layout (v55)");
static_assert(offsetof(FrameIntents, musicParamCount)   == 324524, "FrameIntents layout (v55)");
static_assert(offsetof(FrameIntents, soundIntentMoreCount) == 324752, "FrameIntents layout (v55)");
static_assert(offsetof(FrameIntents, soundIntentsMore)  == 324760, "FrameIntents layout (v55)");
static_assert(offsetof(FrameIntents, loadSideOptional)  == 327832, "FrameIntents layout (v55)");
static_assert(offsetof(FrameIntents, windowModeRequest) == 327833, "FrameIntents layout (v56)");
static_assert(offsetof(FrameIntents, windowKeepAspectMilli) == 327834, "FrameIntents layout (v56)");
static_assert(offsetof(FrameIntents, windowTitleSet)    == 327840, "FrameIntents layout (v60)");
static_assert(offsetof(FrameIntents, windowTitle)       == 327848, "FrameIntents layout (v60)");
static_assert(offsetof(FrameIntents, windowMonitorSet)  == 327944, "FrameIntents layout (v62)");
static_assert(offsetof(FrameIntents, audioDeviceSet)    == 327945, "FrameIntents layout (v62)");
static_assert(offsetof(FrameIntents, windowMonitorName) == 327952, "FrameIntents layout (v62)");
static_assert(offsetof(FrameIntents, audioDeviceName)   == 328016, "FrameIntents layout (v62)");
static_assert(offsetof(FrameIntents, timeFlowQ)         == 327946, "FrameIntents layout (v62 padding)");
static_assert(offsetof(FrameIntents, mmlCount)          == 328080, "FrameIntents layout (v64: v62 の予約の先頭から切り出した)");
static_assert(offsetof(FrameIntents, dropFilesRequest)  == 328081, "FrameIntents layout (v64)");
static_assert(offsetof(FrameIntents, mml)               == 328088, "FrameIntents layout (v64)");
static_assert(offsetof(FrameIntents, reservedV64)       == 328856, "FrameIntents layout (v64)");
static_assert(sizeof(MmlIntent) == 256 && offsetof(MmlIntent, volume) == 240 && offsetof(MmlIntent, loop) == 248,
              "MmlIntent wire size 固定 (v64)");
static_assert(offsetof(FrameIntents, cameraCut)         == 318944, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, musicIntensity)    == 318948, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, saveChapter)       == 318952, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, deleteSlot)        == 319016, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, reverbZone)        == 319048, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, padOut)            == 319080, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, achievementCount)  == 319240, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, achievements)      == 319244, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, markCount)         == 319804, "FrameIntents layout (v48)");
static_assert(offsetof(FrameIntents, marks)             == 319808, "FrameIntents layout (v48)");
static_assert(offsetof(SoundIntent, occlusion)          == 110,  "SoundIntent layout (v48: v45 の詰め物に名前)");
static_assert(offsetof(FrameIntents, textInputActive)   == 318840, "FrameIntents layout (v45)");
static_assert(offsetof(FrameIntents, textInputRect)     == 318844, "FrameIntents layout (v45)");
static_assert(offsetof(FrameIntents, listenerSet)       == 318864, "FrameIntents layout (v45)");
static_assert(offsetof(FrameIntents, busVolumeMask)     == 318904, "FrameIntents layout (v45)");
static_assert(offsetof(FrameIntents, physicsQueryCount)   == 316272, "FrameIntents layout (v37)");
static_assert(offsetof(SoundIntent, seekSec)            == 88,   "SoundIntent layout");
static_assert(offsetof(SoundIntent, scheduleSec)        == 96,   "SoundIntent layout (明示 pad 92-96)");
static_assert(offsetof(SoundIntent, handle)             == 104,  "SoundIntent layout (v45)");
static_assert(offsetof(SoundIntent, pan)                == 112,  "SoundIntent layout (v45)");
static_assert(offsetof(DebugDrawIntent, a)              == 4,    "DebugDrawIntent layout");
static_assert(offsetof(DebugDrawIntent, b)              == 16,   "DebugDrawIntent layout");
static_assert(offsetof(DebugDrawIntent, color)          == 28,   "DebugDrawIntent layout");
static_assert(offsetof(DebugDrawIntent, text)           == 48,   "DebugDrawIntent layout");
static_assert(offsetof(FrameIntents, statePushes)       == 12,     "FrameIntents layout");
static_assert(offsetof(FrameIntents, soundIntents)      == 293688, "FrameIntents layout (v46)");
static_assert(offsetof(FrameIntents, restartRequest)    == 295772, "FrameIntents layout (v21 restart)");
static_assert(offsetof(FrameIntents, wantMouseLock)     == 295776, "FrameIntents layout (v23)");
static_assert(offsetof(FrameIntents, debugDrawCount)    == 295784, "FrameIntents layout (v30)");
static_assert(offsetof(FrameIntents, debugDraws)        == 295788, "FrameIntents layout (v30)");

// ── 観測 probe (ABI v11) ───────────────────────────────────────

/// @brief GameMemory から追跡スカラーを引く純関数 (C 生関数ポインタなので POD)
/// @details host が GameMemory bytes へのポインタを渡して呼ぶ。読むのは GameMemory のみ
///          (static / 外部状態を読むと replay 非再現になる)。capture を持たない lambda は
///          暗黙変換可、capture ありは変換不可でコンパイル拒否される (footgun 防止)。
using SeriesProbeFn = double (*)(const void* gameMemory);

/// @brief 「GameMemory のこの値を rewind graph で追って」という DLL → host の宣言 (v11)。
/// @details DLL が load 時に申告する (毎フレーム不要)。host が GameMemoryRing の各フレームに
///          accessor を適用して系列を作り、SeriesMarkers で節目を抽出して inspector に出す。
struct SeriesProbe
{
	char          name[32];      ///< 系列 id (例: "hp")、null 終端
	char          title[48];     ///< 人間向けラベル (例: "HP")、null 終端
	SeriesProbeFn accessor;      ///< GameMemory → double。null = 無効スロット
	double        threshold;     ///< hasThreshold=1 のとき danger ライン跨ぎを marker に
	std::uint8_t  hasThreshold;  ///< 1 = threshold 跨ぎ判定を行う
	std::uint8_t  _pad[7];
};

// ── GameMemory の外に持つ状態 (ABI v47、ADR 0054) ──────────────────────────

/// @brief 状態を dst へ書き、必要な byte 数を返す。cap が足りなければ書かずに必要量だけ返し、host が
///        広げて呼び直す。memory は対になる GameMemory (候補の並走では live 以外の写しも来る)。
using SideStateSaveFn = std::uint64_t (*)(void* ctx, const void* memory, void* dst, std::uint64_t cap);

/// @brief save が書いた bytes から状態を戻す。1 = 戻せた / 0 = 戻せない (host は操作を断って知らせる)。
///        host は先に GameMemory を書き戻してから呼ぶので、memory から作り直す物があれば読んでよい。
using SideStateRestoreFn = std::int32_t (*)(void* ctx, void* memory, const void* src, std::uint64_t size);

/// @brief 状態の要約 hash (replay の照合に使う)。null なら host が save の bytes から計算する。
using SideStateHashFn = std::uint64_t (*)(void* ctx, const void* memory);

/// @brief GameMemory に置けない状態 1 つ分の窓口 (Jolt の world、群衆の agent 等)。
/// @details 中身は host から見て不透明な bytes。version は bytes の形の番号で、host は記録と一緒に持ち、
///          形の違う bytes を戻さない。ctx は DLL が持つ物を指し、host は呼び出しに渡し返すだけ
///          (ホットリロードで DLL が変わると表も ctx も取り直す)。
struct SideStateChannel
{
	char               name[32];   ///< 識別名、null 終端 (例: "jolt")。表の中で重複させない
	std::uint32_t      version;    ///< bytes の形の番号。形を変えたら上げる
	std::uint32_t      flags;      ///< kSideState* の bit
	void*              ctx;
	SideStateSaveFn    save;
	SideStateRestoreFn restore;
	SideStateHashFn    hash;       ///< null 可
};

/// @brief `SideStateChannel::flags`: この窓口が MITIRU_GAME_OBJECTS の場面の中身を丸ごと持つ。
///        立っていれば host は部分状態 (kModuleStatePartial) の game でも GameMemory + 窓口を全状態とみなす。
inline constexpr std::uint32_t kSideStateCoversScene = 1u << 0;

/// @brief `SideStateChannel::flags`: save した bytes を restore すると、この窓口が持つ状態が全部戻る。
/// @details host は遊んでいる途中の状態を写して戻す操作 (決定論の見張り・分岐・候補) を、全部の窓口がこれを
///          立てている時だけする。立っていない窓口の外に残る状態 (登録していない部品など) は、写して戻すと消えるため。
///          bit を足しただけで struct の形は同じ (古い host は読まない、古い DLL は立てないので見張りが止まるだけ)。
///          窓口は実行中に bit を落としてよく、host は戻す操作の前に表を読み直す。
inline constexpr std::uint32_t kSideStateExact = 1u << 1;

/// @brief 1 つの game が申告できる窓口の数。
inline constexpr int kMaxSideStateChannels = 8;

/// @brief 窓口の表を返す export 名 (optional、ABI v47)。`MITIRU_SIDE_STATE` を使う DLL だけが出す。
constexpr const char* kSideStatesSymbol = "mitiru_module_side_states";

/// @brief 窓口を out へ最大 cap 個写し、全件数を返す。out == nullptr なら数えるだけ。
using ModuleSideStatesFn = std::int32_t (*)(SideStateChannel* out, std::int32_t cap);

// ── チャンネルの部品ごとの hash (ADR 0165。ABI は上げない) ──────────────────────

/// @brief チャンネルの中身を部品に分けたときの 1 つ分 (EnTT の registry なら部品の型 1 つ)。境界の指紋には入れない。
struct SideStatePart
{
	char          name[56];  ///< 部品の名前、null 終端。長ければ後ろ (型自身の名前) を残す
	std::uint64_t hash;      ///< その部品の bytes の hash
};
static_assert(sizeof(SideStatePart) == 64, "SideStatePart は録画 (.mtrr) には入らず、host と DLL の間だけで渡す");

/// @brief 1 つのチャンネルが返せる部品の数
inline constexpr std::int32_t kMaxSideStateParts = 256;

/// @brief チャンネルの部品ごとの hash を返す export 名 (optional)。無い DLL は今までどおりチャンネルの名前までしか出ない。
constexpr const char* kSideStatePartsSymbol = "mitiru_module_side_state_parts";

/// @brief ctx のチャンネル (SideStateChannel::ctx) の部品を out へ最大 cap 個写し、全部の数を返す。チャンネルが部品を持たなければ 0
using ModuleSideStatePartsFn = std::int32_t (*)(void* ctx, SideStatePart* out, std::int32_t cap);

// ── ModuleApi callback table ─────────────────────────────────────────────

/// @brief DLL → host へ届ける callback table
/// @details すべて nullable。DLL は自分が使う slot だけ埋める。
struct ModuleApi
{
	/// @brief wire version = ABI 番号 + build 指紋 (kWireApiVersion)。engine が自分の
	///        kWireApiVersion を初期値で埋めて DLL に渡し、DLL (MITIRU_GAME の registerGame)
	///        は自分がコンパイルされた時点の kWireApiVersion で上書きする。host は
	///        **完全一致のみ受理** する (kCurrentApiVersion の @note、D1)。数値一致でも
	///        CRT 種別 / IDL / toolset 系列の混成 (H-1/H-4) は拒否。不一致 = 要再ビルド。
	std::uint32_t version;

	/// @brief 初回 load 直後、メインループが回り始める前に呼ばれる。
	///        memory は user_memory (DLL が *memory にセットしたもの)。
	void (*on_init)(void* memory);

	/// @brief 毎フレーム呼ばれる (固定 timestep)。
	/// @details
	///   - input は host が組み立てた現フレームの input スナップショット (read-only)
	///   - intents は zero-init された buffer。DLL は要求を書き込む。
	///     host が next-tick 頭で intents を drain して該当 engine 操作を実行する。
	void (*on_update)(void* memory, float dt,
	                  const InputSnapshot* input,
	                  FrameIntents* intents);

	/// @brief 毎フレーム描画タイミングで呼ばれる
	/// @details screen は per-frame 引数。DLL は保持しない。
	void (*on_draw)(void* memory, mitiru::Screen* screen);

	/// @brief DLL がもうすぐ unload される直前に呼ばれる (reload 含む)。
	void (*on_shutdown)(void* memory);

	/// @brief GameMemory (DLL が *memory にセットした state) のバイト数 (ABI v9)。
	/// @details DLL は `api->memorySize = sizeof(自分の GameMemory)` を申告する。0 = 未申告で、
	///          host は GameMemory を記録せず観測 view.* にフォールバックする。host は replay
	///          記録時にこのサイズだけ opaque に memcpy する (中身は parse しない)。
	std::uint32_t memorySize;

	/// @brief 観測 probe テーブル (ABI v11)。末尾追記なので v≤10 module は後方安全
	///        (zero-init で seriesProbeCount=0 = 観測なし)。`MITIRU_GAME_SERIES` が埋める。
	std::int32_t seriesProbeCount;
	SeriesProbe  seriesProbes[8];

	/// @brief `on_draw` の代わりに POD コマンドバッファへ積む経路 (ABI v31、ADR 0025)。
	/// null なら未対応 (`registerGame` は game が `draw(Canvas&)` を持つ時だけ埋める)。
	/// 両方 non-null な module では host がこちらを優先し、`on_draw` は呼ばない。
	/// ctx / out は per-frame 引数。DLL は保持しない。末尾追記なので v≤30 module は後方安全
	/// (zero-init で nullptr = 旧経路のまま)。
	void (*on_draw_commands)(void* memory, const module::DrawContext* ctx,
	                          module::DrawCommandBuffer* out) = nullptr;

	/// @brief GameMemory の性質 (ABI v38、ADR 0040)。`kModuleStatePartial` が立っていれば、GameMemory は
	/// 進行データだけで、場面の中身 (オブジェクトの木) は DLL 内に非 POD で持っている。host は
	/// 「GameMemory = 全状態」を前提にした操作 (rewind の scrub / resim / 分岐 / 候補の並走) を断り、
	/// セーブ・ロード・録画の blob は進行データに対して働かせる。0 = 従来どおり全状態が flat POD。
	std::uint32_t stateFlags = 0;
	std::uint32_t _padStateFlags = 0;

	/// @brief host が GameMemory を外から書き換えた直後に呼ぶ (ロード、replay 中のロード代用)。
	/// DLL は GameMemory (進行データ) から場面を組み立て直す。null = 不要 (全状態 POD の game)。
	/// reason は `kModuleRebuild*`。HE2 の「配置データから作り直す」(Restart / RespawnByObjectId) に当たる。
	void (*on_rebuild)(void* memory, std::uint32_t reason) = nullptr;

	/// @brief 境界の型の sizeof の指紋 (ABI v63、`module::detail::kBoundaryLayoutHash`)。DLL は registerGame で自分の値を書き、
	/// host は自分の値との完全一致を要求する。バージョンの番号が同じでも、途中で Screen や HostView の配置が動いた DLL を黙って載せない
	/// `kBoundaryLayoutUnchecked` は「Screen も DrawCommand も持たない DLL が、指紋を計算できない (ヘッダーを引かない) と明示する」値で、host は比べない
	std::uint32_t boundaryLayoutHash = 0;
	std::uint32_t _padLayoutHash = 0;
};

/// @brief `ModuleApi::stateFlags`: GameMemory は状態の一部 (進行データ) だけを持つ。
inline constexpr std::uint32_t kModuleStatePartial = 1u << 0;

/// @brief `ModuleApi::on_rebuild` の reason。
inline constexpr std::uint32_t kModuleRebuildRestore = 1;  ///< host が GameMemory を書き戻した (ロード等)

/// @brief DLL が export すべき load 関数のシグネチャ
using ModuleLoadFn = void (*)(ModuleApi* api, void** memory);

/// @brief DLL が export すべき unload 関数のシグネチャ (optional)
using ModuleUnloadFn = void (*)(void* memory);

/// @brief スレッドを止める関数のシグネチャ (optional、`kStopWorkersSymbol`)。何度呼んでも安全で、呼び手のスレッドから呼ぶ
using ModuleStopWorkersFn = void (*)();

/// @brief write-blame 問い合わせ関数のシグネチャ (optional、`mitiru why` 用)。
/// @details 引数 = GameMemory 内の byte offset。返り値 = その byte を当該フレームで最後に書いた
///          phase 名 (game 所有の静的文字列、host は即読みする)。未対応 game は symbol 自体が無い。
using ModuleWhyBlameFn = const char* (*)(std::uint32_t offset);

/// @brief everWrote 問い合わせ関数のシグネチャ (optional、`mitiru_why_blame_at` と対の export)。
/// @details 引数 = GameMemory 内の byte offset。返り値 = これまでに一度でもその byte を書いた
///          phase 名をカンマ区切りにしたもの (game 所有の静的文字列)。未対応 game は symbol 自体が無い。
using ModuleWhyEverWroteFn = const char* (*)(std::uint32_t offset);

/// @brief 巻き戻しバッファ長を返す関数のシグネチャ (optional、MITIRU_REWIND_BUFFER 用)。
/// @details 返り値 = リングに保持するフレーム数 (0 なら既定)。未宣言 game は symbol 自体が無い。
using ModuleRewindBufferFn = std::uint32_t (*)();

}  // namespace mitiru::module
