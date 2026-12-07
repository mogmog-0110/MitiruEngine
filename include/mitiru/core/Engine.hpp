#pragma once

#include <mitiru/core/InlineMacro.hpp>

/// @file Engine.hpp
/// @brief Mitiru エンジン本体
/// @details プラットフォーム・ウィンドウ・GPU デバイスを統合し、
///          ゲームループを実行するメインクラス。
///
/// @note platform 別の機能対応状況は次のとおり。
///
///   Windows のみ (DX11/DX12 backend 必須)
///     - PostProcess pipeline (PostProcessIntegration)
///     - DX12 Renderer3D (Renderer3D_DX12)
///     - Live2D Cubism SDK (ビルド済みの x64 ライブラリ)
///
///   Cross-platform (全 desktop + Emscripten)
///     - OpenGL backend (GlDevice): Windows は GLFW、他 OS は SDL2 または GLFW 必須
///     - Vulkan backend (VulkanDevice): GLFW 必須
///     - WebGL2 backend: Emscripten のみ
///     - Null backend (NullDevice): headless/test
///     - GLFW window (GlfwWindow): Linux/macOS/Windows
///     - SDL2 window (Sdl2Window): Linux/macOS (凍結、ADR 0047。SDL3 が無い時だけ)
///     - Gamepad (SdlGamepadInput): SDL3、全 desktop platform
///     - Software audio (SoftAudioEngine): 全 platform
///     - miniaudio (MiniaudioEngine / MiniaudioOutput): 全 desktop platform (Emscripten は WebAudioEngine)
///
///   Cross-platform 化を予定している差し替え対象
///     - NanoVG UI: editor UI
///     - OpenGL PostProcess: DX11 専用 pipeline を置き換える予定

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>
#include <fstream>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <mitiru/core/Clock.hpp>
#include <mitiru/core/FrameArena.hpp>
#include <mitiru/core/Config.hpp>

#include <nlohmann/json.hpp>
#include <mitiru/core/Game.hpp>
#include <mitiru/core/Screen.hpp>
#include <mitiru/debug/WarnOnce.hpp>
#include <mitiru/gfx/GfxFactory.hpp>
#include <mitiru/text/ScreenFont.hpp>
#include <mitiru/gfx/IDevice.hpp>
#include <mitiru/gfx/null/NullDevice.hpp>
#include <mitiru/render/Renderer3D.hpp>
#include <mitiru/render/RenderPipeline2D.hpp>
#ifdef _WIN32
#include <mitiru/gfx/dx12/Dx12LoFiTarget.hpp>
#include <mitiru/gfx/dx12/Dx12MsaaTarget.hpp>
#include <mitiru/gfx/dx12/Dx12ColorFilterPass.hpp>
#endif
#include <mitiru/asset/FileWatcher.hpp>
#include <mitiru/input/InputInjector.hpp>
#include <mitiru/input/InputState.hpp>
#include <mitiru/physics/IPhysicsWorld3D.hpp>
#include <mitiru/input/SdlGamepadInput.hpp>
#include <mitiru/render/SpriteCache.hpp>
#include <mitiru/render/HdrCapture.hpp>
#include <mitiru/render/UserMaterial.hpp>
#include <mitiru/video/VideoHost.hpp>
#include <mitiru/video/VideoOpen.hpp>
#include <mitiru/util/ImageWriter.hpp>
#include <mitiru/observe/Snapshot.hpp>
#include <mitiru/observe/SharedSnapshot.hpp>
#include <mitiru/observe/GameMemoryRing.hpp>
#include <mitiru/observe/SideStateRing.hpp>
#include <mitiru/module/SideStateHost.hpp>
#include <mitiru/observe/AudioLog.hpp>
#include <mitiru/module/ModuleApi.hpp>
#include <mitiru/module/detail/HostEnvironment62.hpp>
#include <mitiru/module/InspectAssetsHost.hpp>
#include <mitiru/module/detail/StateMachineLog.hpp>
#include <mitiru/input/InputDeviceKind.hpp>
#include <mitiru/observe/TimelineSpans.hpp>
#include <mitiru/module/ModuleReflection.hpp>
#include <mitiru/save/GameMemorySlots.hpp>
#include <mitiru/save/SlotThumbnail.hpp>
#include <mitiru/platform/WindowFactory.hpp>
#include <mitiru/ecs/MitiruWorld.hpp>
#include <mitiru/scene/MitiruScene.hpp>
#include <mitiru/platform/IPlatform.hpp>
#include <mitiru/platform/IWindow.hpp>
#include <mitiru/platform/headless/HeadlessPlatform.hpp>

// 前方宣言。raw/shared pointer で保持し、Engine からは method を呼ばない
namespace mitiru::validate { class TemporalInvariantChecker; }
namespace mitiru::observe { class CausalChain; class OracleRing; struct FrameLoadSignals; }
// ModuleHost は pimpl 方式で、完全型は mitiru/module/ModuleHost.hpp に置く
// (<windows.h> を引き込む)。WIN32 macro による汚染を実際の host code
// (Engine_Module.hpp + tests) だけに留めるため、Engine.hpp の consumer からは隠す。
namespace mitiru::module { class ModuleHost; }
// StateStore は mitiru/bridge/StateStore.hpp に置く (nlohmann/json を引き込む)。
// module-mode で Engine が 1 個所有する。前方宣言で Engine.hpp を軽く保つ。
namespace mitiru::bridge { class StateStore; }
// IAudioEngine は applyVolumes() で setVolume() を呼ぶため完全型が必要
#include <mitiru/audio/AudioEngine.hpp>
// SoundIntentRouter は member (m_soundIntentRouter) として保持するため完全型が必要
#include <mitiru/module/SoundIntentRouter.hpp>
// VisualIntentFx は member (m_moduleVisualFx) として保持するため完全型が必要
#include <mitiru/module/VisualIntentFx.hpp>
// ErrorBanner は member (m_errorBanner) として保持するため完全型が必要
#include <mitiru/debug/ErrorBanner.hpp>
#include <mitiru/debug/InspectorLauncher.hpp>
#include <mitiru/debug/ToolOpenNotice.hpp>
#include <mitiru/debug/ToolHttpDemand.hpp>
#include <mitiru/debug/ToolSpawnLedger.hpp>
#include <mitiru/module/ModuleFaultGuard.hpp>
namespace mitiru::render { class PostProcessManager; }

#include <mitiru/server/EngineHttpServer.hpp>
#include <mitiru/server/EngineHttpBridge.hpp>

#ifdef _WIN32
#include <mitiru/platform/win32/Win32Platform.hpp>
#include <mitiru/render/Renderer3D_DX12.hpp>
#include <mitiru/render/PostProcessIntegration.hpp>
#endif

// main window の UI (RmlUi)。RmlUi の型を出さない窓口だけを読む
#include <mitiru/ui_rml/RmlUiHost.hpp>

#ifdef MITIRU_HAS_OPENGL
#include <mitiru/platform/sdl2/Sdl2Window.hpp>
#endif

#include <mitiru/debug/RenderDocCapture.hpp>

#ifdef MITIRU_HAS_GLFW
#include <mitiru/platform/glfw/GlfwWindow.hpp>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <mitiru/platform/emscripten/EmscriptenPlatform.hpp>
#endif

namespace mitiru
{

/// @brief host / debug tool が gameplay コードを触らずに engine 進行に割り込むためのフック (1-6)。
/// @details 既定実装は no-op。呼び出し順序は登録順。onBeforeUpdate/onAfterUpdate は host frame
///          ごとに 1 回 (onFrameStart 相当のタイミング)、onPauseChanged は setPaused/togglePaused
///          で実際に値が変わった時、onRewind は setScrubHold で巻き戻し先が指定された時に呼ばれる。
struct IFrameListener
{
	virtual void onBeforeUpdate(Engine&) {}
	virtual void onAfterUpdate(Engine&) {}
	virtual void onPauseChanged(bool paused) { (void)paused; }
	virtual void onRewind(std::size_t offsetFromNewest) { (void)offsetFromNewest; }
	virtual ~IFrameListener() = default;
};

/// @brief Mitiru エンジン本体
/// @details ゲームループの実行・フレーム制御・スクリーンショット等を提供する。
///          メソッド本体は include/mitiru/core/detail/Engine_*.hpp に分割してある
///          (ヘッダー 800 行の上限を守るため)。
class Engine
{
public:
	/// @brief デフォルトコンストラクタ
	Engine() = default;

	/// @brief デストラクタ (HTTP サーバーのシャットダウンを保証する)
	~Engine();

	/// @brief エンジンを初期化しゲームループを実行する
	/// @param game ゲームインスタンス
	/// @param configIn エンジン設定
	void run(Game& game, const EngineConfig& configIn = {});

	/// @brief 指定フレーム数だけバッチ実行する (ヘッドレス用)
	/// @param game ゲームインスタンス
	/// @param frameCount 実行フレーム数
	/// @param config エンジン設定
	void stepFrames(Game& game, std::uint64_t frameCount,
	                const EngineConfig& config = {});

	/// @brief スクリーンショットを取得する
	/// @return RGBA8 形式のピクセルデータ
	/// @details ソフトウェアフレームバッファが有効な場合はそちらを優先して返す。
	[[nodiscard]] std::vector<std::uint8_t> capture() const;

	/// @brief capture() が返す pixel buffer の幅 (px)
	/// @details capture() と同じ分岐: software framebuffer 優先、次に window 実寸。
	///          論理 Screen サイズ ≠ ウィンドウ実寸のゲーム (縮小描画等) で必須。
	[[nodiscard]] int captureWidth() const noexcept
	{
		if (m_screen && m_screen->hasSoftwareFramebuffer()) { return m_screen->width(); }
		if (m_window) { return m_window->width(); }
		if (m_screen) { return m_screen->width(); }
		return 0;
	}

	/// @brief capture() が返す pixel buffer の高さ (px)
	[[nodiscard]] int captureHeight() const noexcept
	{
		if (m_screen && m_screen->hasSoftwareFramebuffer()) { return m_screen->height(); }
		if (m_window) { return m_window->height(); }
		if (m_screen) { return m_screen->height(); }
		return 0;
	}

	/// @brief ゲーム窓の画面上の矩形 (枠込みの外側) を取得する。取得できたら true。
	/// @details 別のツール窓をこの窓へ吸着・追従させる (ドッキング) ために host が使う。
	[[nodiscard]] bool gameWindowRect(int& x, int& y, int& w, int& h) const
	{
		return m_window ? m_window->getWindowRect(x, y, w, h) : false;
	}

	/// @brief ウィンドウ (非所有、null もあり得る)。ドックしたツール窓が自窓を動かすのに使う。
	[[nodiscard]] IWindow* window() noexcept { return m_window.get(); }

	/// @brief GPU 付きで N フレーム実行し、スクリーンショットをキャプチャする
	/// @param game ゲームインスタンス
	/// @param frameCount 実行フレーム数
	/// @param config エンジン設定 (headless=false で GPU を使う)
	/// @return キャプチャしたピクセルデータ (RGBA8)
	[[nodiscard]] std::vector<std::uint8_t> runAndCapture(
		Game& game, int frameCount, const EngineConfig& config = {});

	/// @brief ECS ワールドを設定する
	/// @param world MitiruWorld へのポインタ (nullptr で解除)
	void setWorld(ecs::MitiruWorld* world) noexcept;

	/// @brief シーンマネージャーを設定する
	/// @param mgr MitiruSceneManager へのポインタ (nullptr で解除)
	void setSceneManager(scene::MitiruSceneManager* mgr) noexcept;

	/// @brief オーディオエンジンを設定する
	/// @param engine オーディオエンジンの共有ポインタ
	void setAudioEngine(std::shared_ptr<audio::IAudioEngine> engine) noexcept;

	/// @brief オーディオエンジンを取得する
	/// @return オーディオエンジンへのポインタ (未設定なら nullptr)
	[[nodiscard]] audio::IAudioEngine* audioEngine() noexcept;

	/// @brief audio engine へ流した SoundIntent の記録 (/api/ai/audio と同じもの)
	[[nodiscard]] const observe::AudioLog& audioLog() const noexcept { return m_audioLog; }

	// ── Listener フック (1-6) ────────────────────────────────────
	// 固定長 8 本、malloc なし (hot path 準拠)。同一 listener の二重登録は無視する。
	/// @return 登録できたら true (満杯 / 既登録 / nullptr なら false)
	bool addFrameListener(IFrameListener* listener) noexcept
	{
		if (!listener) { return false; }
		for (auto* l : m_frameListeners) { if (l == listener) { return false; } }
		for (auto*& l : m_frameListeners)
		{
			if (!l) { l = listener; return true; }
		}
		return false;  // 満杯 (8 本)
	}
	/// @return 見つかって外せたら true
	bool removeFrameListener(IFrameListener* listener) noexcept
	{
		for (auto*& l : m_frameListeners)
		{
			if (l == listener) { l = nullptr; return true; }
		}
		return false;
	}
	/// @brief host frame の先頭 (onFrameStart 相当) で host が呼ぶ。全 listener の onBeforeUpdate を発火
	void dispatchBeforeUpdate() noexcept
	{
		for (auto* l : m_frameListeners) { if (l) { l->onBeforeUpdate(*this); } }
	}

	// ── commit listener (★1-9)。DLL 境界を跨がない host 内部専用の登録口なので、
	// IFrameListener の struct 実装ではなく std::function で軽く受ける ──
	using CommitListener = std::function<void(const char* const* fields, int count)>;

	/// @brief commit listener を登録する。fields は commit された dotted 名の列で、
	///        呼び出しの間だけ有効 (呼び出し先で必要なら複製する)。
	void addCommitListener(CommitListener fn) { m_commitListeners.push_back(std::move(fn)); }

	/// @brief host 側の出来事 (asset.reload 等) を次フレームの `InputSnapshot::actionEvents` へ積む。
	///        HUD の action と同じ経路を通るので録画に残り、リプレイでも同じフレームで game に届く。
	///        module 未ロード、または queue が 64 件で満杯なら false (捨てたことを呼び出し側が知れる)。
	bool pushModuleActionEvent(const std::string& name, const std::string& payloadJson)
	{
		if (!m_moduleActionEvents) { return false; }
		std::lock_guard lock(m_moduleActionEvents->mu);
		if (m_moduleActionEvents->events.size() >= 64) { return false; }
		m_moduleActionEvents->events.emplace_back(name, payloadJson);
		return true;
	}

	/// @brief ディスク上で書き換わったモデル (UTF-8 のパス) を、次の drawModel 系で読み直させる。
	/// @return 描画側が忘れた登録の数。3D をまだ描いていなければ 0
	int reloadModelAsset(const std::string& changedPathUtf8)
	{
		return m_renderer3D ? m_renderer3D->reloadModel(changedPathUtf8.c_str()) : 0;
	}

	/// @brief 映像の撮影用に、トーンマップの肩の前の線形の HDR (kind = render::kHdrCaptureScene) か、画面の動き (kHdrCaptureVelocity) を
	///        毎フレーム撮らせる (ADR 0148、0153)。描けない描画先では false
	bool setHdrCapture(bool on, std::uint32_t kind = render::kHdrCaptureScene)
	{
		if (!m_renderer3D) { return false; }
		render::HdrCaptureRequest req;
		req.kind = kind;
		req.on = on ? 1u : 0u;
		return m_renderer3D->invokeExtension(render::kExtHdrCaptureEnable, &req, sizeof(req)) == 0;
	}

	/// @brief 直前に描き終えたフレームの線形の HDR (または動き) を RGB の float (行 0 が上) で返す。撮っていなければ空。kind は setHdrCapture と同じ値。
	///        フレームの外で呼ぶ (GPU の完了を待つ)
	[[nodiscard]] std::vector<float> captureHdr(int& width, int& height, std::uint32_t kind = render::kHdrCaptureScene)
	{
		width = height = 0;
		if (!m_renderer3D) { return {}; }
		render::HdrCaptureRequest req;
		req.kind = kind;
		if (m_renderer3D->invokeExtension(render::kExtHdrCaptureRead, &req, sizeof(req)) != -2) { return {}; }   // 先に大きさだけ聞く
		std::vector<float> rgb(static_cast<std::size_t>(req.width) * req.height * 3u);
		req.rgb = rgb.data();
		req.capacityFloats = static_cast<std::uint32_t>(rgb.size());
		if (m_renderer3D->invokeExtension(render::kExtHdrCaptureRead, &req, sizeof(req)) < 0) { return {}; }
		width = static_cast<int>(req.width);
		height = static_cast<int>(req.height);
		return rgb;
	}

	/// @brief ディスク上で書き換わった自作の材質のファイル (UTF-8 のパス) を、描画側に作り替えさせる (ADR 0100)。
	/// @return 作り替えた材質の数。3D をまだ描いていなければ 0
	int reloadMaterialAsset(const std::string& changedPathUtf8)
	{
		if (!m_renderer3D) { return 0; }
		std::string buffer = changedPathUtf8;
		const std::int32_t n = m_renderer3D->invokeExtension(render::kExtReloadUserMaterial, buffer.data(),
		                                                     static_cast<std::uint32_t>(buffer.size() + 1));
		return n > 0 ? n : 0;
	}

	/// @brief 登録済み commit listener を全て呼ぶ (Engine_Http.hpp::cb.aiCommit から)。
	void dispatchCommit(const char* const* fields, int count)
	{
		for (auto& fn : m_commitListeners) { if (fn) { fn(fields, count); } }
	}
	/// @brief host frame の末尾で host が呼ぶ。全 listener の onAfterUpdate を発火
	void dispatchAfterUpdate() noexcept
	{
		for (auto* l : m_frameListeners) { if (l) { l->onAfterUpdate(*this); } }
	}

	// ── ランタイム時間制御 (debug toggle) ───────────────────────────
	// 内部状態は EngineConfig 側に置く。host が host hotkey で呼ぶ。
	void setPaused(bool p) noexcept
	{
		const bool changed = mutableConfig().paused != p;
		mutableConfig().paused = p;
		if (changed) { notifyPauseChanged(p); }
	}
	void togglePaused() noexcept { setPaused(!config().paused); }
	[[nodiscard]] bool isPaused() const noexcept { return config().paused; }
	/// pause の種類 (EngineConfig::kPauseKind*)。paused 中の InputSnapshot::paused の値になる。
	void setPauseKind(std::uint8_t kind) noexcept
	{
		mutableConfig().pauseKind = (kind >= 1 && kind <= 3) ? kind : EngineConfig::kPauseKindIngame;
	}
	[[nodiscard]] std::uint8_t pauseKind() const noexcept { return config().pauseKind; }
	/// 次の 1 フレームだけ通常 dt で進める (paused 中のステップ実行用)。
	void stepOneFrame() noexcept       { ++mutableConfig().stepFrames; }
	void setTimeScale(float s) noexcept { mutableConfig().timeScale = s; }
	[[nodiscard]] float timeScale() const noexcept { return config().timeScale; }
	/// ツール窓 (hud.open / RequestToolWindow) の spawn を無効化する。録画・CI・headless で
	/// 望まないツール窓がメイン画面に出るのを防ぐ。state は engine 所有。
	void setSuppressToolWindows(bool b) noexcept { m_suppressToolWindows = b; }
	/// @brief --renderdoc-capture。持ち主は host で、engine より長く生きる
	void setRenderDocCapture(debug::RenderDocCapture* capture) noexcept { m_renderDoc = capture; }
	[[nodiscard]] bool suppressToolWindows() const noexcept { return m_suppressToolWindows; }
	/// spawn するツール窓 (mitiru_tool) の初期座標を指定する。録画で観察窓を実画面に出さず
	/// 最初から負の X 等へ出すため。既定 INT_MIN は OS 任せ (従来どおり)。
	void setToolWindowPos(int x, int y) noexcept { m_toolWinX = x; m_toolWinY = y; }
	/// game の wantMouseLock (FPS 視線) を OS へ適用するかどうか。自動実行
	/// (input-script / replay / headless) では false にして実カーソルを掴まない。
	void setAllowCursorCapture(bool b) noexcept { m_allowCursorCapture = b; }

	// lo-fi post-FX (シーン毎の hi-res / lofi 切替)
	void setLofiEnabled(bool e) noexcept { mutableConfig().loFi.enabled = e; }
	void toggleLofi() noexcept           { auto& c = mutableConfig(); c.loFi.enabled = !c.loFi.enabled; }
	[[nodiscard]] bool isLofiEnabled() const noexcept { return config().loFi.enabled; }
	// lo-fi の拡大のしかた (ニアレスト / 滑らか)。毎フレーム読み直すので、実行中に切り替えられる
	void setSmoothUpscale(bool smooth) noexcept { mutableConfig().loFi.softUpscale = smooth; }
	void toggleSmoothUpscale() noexcept          { auto& c = mutableConfig(); c.loFi.softUpscale = !c.loFi.softUpscale; }
	[[nodiscard]] bool isSmoothUpscale() const noexcept { return config().loFi.softUpscale; }

	// -- 標準ゲーム音量 API --
	// マスター音量を変えると全体に反映される。BGM/SE/Voice は将来の bus 分離用
	// (現在は IAudioEngine が単一 bus のみ -> master * category を engine に渡す)

	/// @brief マスター音量を設定する (0.0-1.0)
	void setMasterVolume(float v) noexcept;
	void setBgmVolume(float v) noexcept;
	void setSeVolume(float v) noexcept;
	void setVoiceVolume(float v) noexcept;

	[[nodiscard]] float masterVolume() const noexcept;
	[[nodiscard]] float bgmVolume()    const noexcept;
	[[nodiscard]] float seVolume()     const noexcept;
	[[nodiscard]] float voiceVolume()  const noexcept;

	/// @brief 現在の EngineConfig を参照で取得する (settings UI からの読み書き用)
	[[nodiscard]] const EngineConfig& config() const noexcept;

	/// @brief 設定を変更可能な参照として取得する (host が設定画面の値を反映する時に使う)
	/// @details 毎フレーム読む値 (shakeScale / colorFilter など) は書けば次のフレームから効く。
	///          窓や描画先に関わる値は setVSync / resizeWindowClient などの専用の口を使う
	[[nodiscard]] EngineConfig& mutableConfig() noexcept;

	void setTemporalChecker(validate::TemporalInvariantChecker* checker) noexcept;
	void setCausalChain(observe::CausalChain* chain) noexcept;

	/// @brief ポストプロセスマネージャーを取得する
	/// @return PostProcessManager へのポインタ (未初期化時・非 Win32 では nullptr)
	[[nodiscard]] render::PostProcessManager* postProcess() noexcept;

	/// @brief ポストプロセスマネージャーを取得する (const オーバーロード)
	[[nodiscard]] const render::PostProcessManager* postProcess() const noexcept;

	/// @brief シーン状態の JSON スナップショットを取得する
	/// @return JSON 文字列
	[[nodiscard]] std::string snapshot() const;

	/// @brief エンジン停止を要求する
	void requestStop() noexcept;

	/// @brief フルスクリーン/ウィンドウを切り替える (Win32 のみ)
	void setFullscreen(bool enable, int keepAspectMilli = 0) noexcept;

	/// @brief ウィンドウアイコンを .ico ファイルで設定する (headless では no-op)
	void setWindowIcon(std::string_view icoPath) noexcept;

	/// @brief 現在フルスクリーンかどうか (Win32 のみ)
	[[nodiscard]] bool isFullscreen() const noexcept;

	/// @brief 垂直同期を切り替える。次の Present から効く
	void setVSync(bool enabled) noexcept;

	/// @brief HDR 出力 (scRGB) を望むか切り替える。DX12 でモニターが HDR のときだけ効く。Dawn は未対応で何もしない
	void setHdrOutput(bool wanted) noexcept;

	/// @brief 窓の描画領域を w x h にする (枠の分は今の窓から足す)。フルスクリーン中は何もしない
	void resizeWindowClient(int w, int h) noexcept;

	/// @brief 画質の上限 (設定画面のプリセット)。ゲームの SceneLook はこの上限の内側で効く
	void setQualityCaps(const render::QualityCaps& caps) noexcept;

	/// @brief キーを位置で束縛するか。窓がキーを受ける時に効く。Win32 の窓だけ (他は何もしない)
	void setKeyMode(input::KeyMode mode) noexcept;

	/// @brief パッドのスティックとトリガーの整形。次の入力の読みから効く
	void setStickShaping(const input::StickShaping& shaping) noexcept;

	/// @brief 利用者の設定のバス音量 (kSoundBus* 添字)。ゲームの hud.busVolume に掛け合わせる
	void setUserBusVolumes(const std::array<float, module::kSoundBusCount>& volumes);

	/// @brief main window の UI (RmlUi)。host が設定の値を data model へ写す時に使う
	[[nodiscard]] ui_rml::RmlUiHost& uiHost() noexcept { return m_rmlUi; }

	/// @brief 起動のときに UI の文書を持たなかった実行で、host が必要になった時点で UI を始める
	/// @details デバッグメニューのように「開くまで何も出さない」UI は、起動で RmlUi を始めると、使わない実行にも
	///          VRAM と書体の読み込みを払わせる。フレームの境目 (onFrameStart) で呼ぶこと。
	///          始まっていれば何もせず true。始められなければ 1 行知らせて false (UI なしで続ける)
	bool startUiOnDemand(const std::string& document);

	/// @brief 繋がっているパッド (機種を見てボタンの絵を選ぶ時などに読む)
	[[nodiscard]] const input::SdlGamepadInput& gamepads() const noexcept { return m_gamepads; }

	/// @brief 利用者の設定が変わったことをゲームへ知らせる (次の InputSnapshot::settingsChangedMask)
	void noteSettingsChanged(std::uint32_t mask) noexcept { m_pendingSettingsMask |= mask; }
	/// @brief この PC の持ち物 (モニタ・音の機器・表示・OS の設定・キーの刻印) の読みを渡す (ABI v62)。
	///        InputSnapshot と HostView の元になる。最初の読みの後で中身が変わると、次の snapshot の settingsChangedMask に
	///        kChangeEnvironment が立つ。読みは host が OS から取る。再生中も渡してよい (snapshot は記録の値に置き換わる)
	void setHostEnvironment(const module::detail::HostEnvironment& env);
	/// @brief 直前の on_update が積んだ intent (host の部品が実績や印を読む)。module を動かしていなければ nullptr
	[[nodiscard]] const module::FrameIntents* lastModuleIntents() const noexcept { return m_moduleFrameIntents.get(); }
	/// @brief ゲーム DLL が export したアクションの表 (JSON、ABI v48)。export が無ければ nullptr
	[[nodiscard]] const char* moduleActionManifestJson() const;
	/// @brief ゲーム DLL が export した資産 (ABI v49) をツール窓の snapshot の "assets" に載せる。DLL が替わった時と、
	///        asset.reloaded を受けた update の後に写し直す (ABI v50)
	void publishModuleInspectAssets(nlohmann::json& snapshotOut);
	/// @brief story の資産 (ABI v50) が指す GameMemory の範囲を、ツール窓の snapshot の "story" に bytes (16 進) で載せる
	void publishModuleStory(nlohmann::json& snapshotOut) const;
	/// @brief 状態機械の資産 (kind "statemachine") が指す GameMemory の範囲の今の値と、更新ごとに覚えた遷移を、
	///        ツール窓の snapshot の "statemachine" に載せる。資産が無ければ何も足さない
	void publishModuleStateMachines(nlohmann::json& snapshotOut) const;
	/// @brief 描画だけが読むオンラインの様子 (ABI v50)。host が毎フレーム描く前に書く。オフラインは書かなくてよい
	void setNetView(const module::NetView& view) noexcept { if (m_screen) { m_screen->setNetView(view); } }
	/// @brief 描画だけが読むオンラインの方式と遅れ (ABI v51)。host が毎フレーム描く前に書く
	void setNetModeView(const module::NetModeView& view) noexcept { if (m_screen) { m_screen->setNetModeView(view); } }
	void setNetCorrections(const module::NetCorrectionsView* view) noexcept { if (m_screen) { m_screen->setNetCorrections(view); } }
	/// @brief 描く時だけ GameMemory の代わりに読ませる写し (host 権威の参加者が自分の分を先に進めた物、ADR 0068)。
	///        nullptr で GameMemory に戻す。写しは次に書き換えるまで持ち主が生かしておく
	void setModuleDrawMemory(void* memory) noexcept { m_moduleDrawMemory = memory; }
	/// @brief ゲーム DLL の mitiru_module_net_predict (ABI v51) を呼ぶ (guardModuleCallback 経由)。export が無いか落ちたら false
	bool callModuleNetPredict(void* drawMemory, const module::InputSnapshot* local, std::uint8_t player);
	/// @brief ゲーム DLL が mitiru_module_net_predict を export しているか
	[[nodiscard]] bool moduleHasNetPredict() const;
	/// @brief ゲーム DLL の mitiru_module_debug_menu (ABI v59) を呼び、今の項目と flags (kDebugMenu*) を書く。
	///        export が無ければ false で何も書かない。落ちたら報告を書いて false (guardModuleCallback)
	bool pullModuleDebugMenu(std::vector<module::DebugMenuItem>& items, std::uint32_t& flags);
	/// @brief ゲーム DLL が mitiru_module_debug_menu を export しているか
	[[nodiscard]] bool moduleHasDebugMenu() const;
	/// @brief 直前の update がカットシーン中 (FrameIntents::cinematicActive) だったか。host の F キーの操作を止める目安
	[[nodiscard]] bool moduleCinematicActive() const noexcept { return m_moduleCinematic; }

	/// @brief 現在のフレーム番号を取得する
	[[nodiscard]] std::uint64_t frameNumber() const noexcept;

	/// @brief 入力インジェクターへの参照を取得する
	/// @return InputInjector への参照
	[[nodiscard]] InputInjector& inputInjector() noexcept;

	/// @brief 現在の入力状態を取得する
	[[nodiscard]] const InputState& inputState() const noexcept;

	/// @brief スクリーンへの参照を取得する (初期化後のみ有効)
	/// @return Screen へのポインタ (未初期化時は nullptr)
	[[nodiscard]] const Screen* screen() const noexcept;

	/// @brief HTTP API サーバーを取得する
	/// @return EngineHttpServer へのポインタ (未初期化時は nullptr)
	[[nodiscard]] server::EngineHttpServer* httpServer() noexcept;

	/// @brief HTTP API サーバーにコマンドシステムを接続する
	/// @param cmd CommandSystem へのポインタ
	void setCommandSystem(CommandSystem* cmd) noexcept;

	/// @brief ゲームフラグを設定する (HTTP API 経由で取得できる)
	/// @param key フラグ名
	/// @param value フラグ値
	void setGameFlag(const std::string& key, const std::string& value);

	/// @brief ゲームフラグを取得する
	/// @param key フラグ名
	/// @return フラグ値 (存在しない場合は空文字列)
	[[nodiscard]] std::string getGameFlag(const std::string& key) const;

	/// @brief スクリーンへの非 const 参照を取得する (テスト・デバッグ用)
	/// @return Screen へのポインタ (未初期化時は nullptr)
	[[nodiscard]] Screen* screen() noexcept;

	/// @brief クロックへの参照を取得する (初期化後のみ有効)
	/// @return Clock へのポインタ (未初期化時は nullptr)
	[[nodiscard]] const Clock* clock() const noexcept;

	// ── Module loading (v0.2.0 step 2 — game-as-DLL hot reload foundation) ──
	// Game DLL を host process に load して main loop から callback 駆動する。
	// 既存の `run(Game&, cfg)` 経路と並走する別エントリ。step 7 で exe-モードを
	// 廃止した時点で `runModule` が一級市民になる。

	/// @brief Game DLL を一度だけ load する。memory pointer は first-time のため null 渡し
	/// @param modulePath 元 DLL の path (rebuild される側)。実際に LoadLibrary するのは
	///        %TEMP% に copy された別 file
	/// @return 成功なら true。失敗時は内部 ModuleHost::lastError() を参照する
	/// @details
	///   - すでに module が load 済みなら false (先に `unloadModule()` を呼ぶこと)
	///   - 成功時、`mitiru_module_load` を invoke して ModuleApi + memory pointer を
	///     populate する。version mismatch は失敗扱い
	///   - 直後に `api.on_init` が non-null なら呼び出す
	bool loadModule(const std::filesystem::path& modulePath);

	/// @brief `EngineConfig::packPath` (または `MITIRU_PACK` 環境変数) が指す `.mtpak` から
	/// 固定名 "module.dll" を一時ファイルへ展開し、assets/recordings をグローバル VFS mount
	/// する (P12: 1 ファイル配布)。未設定なら空 path を返す (呼び出し側は modulePath 引数を
	/// そのまま使う)。展開先は `%TEMP%/mitiru_pack_<pack ファイル名>.dll`。module.dll を持たない
	/// pack (mitiru dist の assets.mtpak) も mount し、空 path を返す。
	[[nodiscard]] std::filesystem::path mountModulePackIfConfigured();

	/// @brief 現在 load 済みの module を unload する (最終終了用)。call safe (未 load なら no-op)
	/// @details on_shutdown → unloadFn (DLL 側が memory を delete) → FreeLibrary →
	///          memory pointer を null 化する。**memory はここで破棄される**。
	///          状態を保ったまま入れ替えるのは reloadModule の役目 (こちらは unloadFn を呼ばない)。
	void unloadModule() noexcept;

	/// @brief 新 DLL を先に load し、成功した時だけ現在の module と差し替える (hot reload)
	/// @param modulePath 新 DLL の path
	/// @return 成功なら true。**失敗時は旧 module がそのまま動き続ける** (理由は moduleLoadError())
	/// @details
	///   - 既存 memory pointer は新 DLL に渡される (state 維持)。旧 DLL の unloadFn /
	///     on_shutdown は呼ばない (呼ぶと memory が delete され UAF になる)
	///   - 新規確保時のみ on_init が走る (reload では走らない = init() で状態が戻らない)
	///   - 例外: 新 DLL の memorySize が旧と違う時は温存を放棄する (旧割当を越える
	///     read/write の防止)。旧 DLL を正規 unload → fresh 確保 + on_init。stderr に 1 行警告
	bool reloadModule(const std::filesystem::path& modulePath);

	/// @brief 直近の module load / reload 失敗の理由 (人間向け 1 行)。成功時は空
	[[nodiscard]] std::string moduleLoadError() const;

	/// @brief 直前の load / reload が「DLL がまだ書き込み中 (リンク中)」で断られたか。
	///        watch はこの間は同じバージョンを少し後に読み直せばよい。
	[[nodiscard]] bool moduleLoadBusy() const;

	/// @brief on_update を呼ぶ (guardModuleCallback 経由)。落ちたら false。reload 直後の猶予を 1 フレーム進める。
	bool callModuleUpdate(const module::InputSnapshot* snap, module::FrameIntents* intents);

	/// @brief on_draw_commands / on_draw を呼ぶ (guardModuleCallback 経由)。落ちたら false。
	bool callModuleDrawCommands(const module::DrawContext* ctx, module::DrawCommandBuffer* out);
	bool callModuleDraw(Screen* screen);

	/// @brief 差し替え前へ戻す。猶予が終わっている (旧 DLL が無い) なら何もせず false。
	bool rollbackModuleReload();

	/// @brief 差し替え前の DLL をまだ持っているか (猶予中か)。
	[[nodiscard]] bool reloadRollbackArmed() const noexcept;

	/// @brief module を load してから main loop を回す統合エントリ
	/// @param modulePath 元 DLL の path
	/// @param configIn engine 設定
	/// @details
	///   - 内部で stack-local Game adapter を立て、`run(adapter, config)` を呼ぶ
	///   - ループ終了後 `unloadModule()` を呼ぶ
	///   - module load 失敗時は stderr に理由を出して false を返す (engine は init しない)
	/// @return 成功で true。MITIRU_GAME 入口無し等の load 失敗で false → host は非ゼロ終了を。
	/// @brief 静的リンクされたゲームを module の信号フローで走らせる (web / 単一 exe 用)。
	/// @details DLL を経ない点以外は runModule と同じ: InputSnapshot 構築 →
	///          on_update → intents drain → on_draw。loadFn は MITIRU_GAME が
	///          生成する mitiru_module_load をそのまま渡す。
	///          DLL が無いので hot-reload / reloadModule は使えない。
	bool runModuleStatic(module::ModuleLoadFn loadFn, const EngineConfig& configIn = {});

	bool runModule(const std::filesystem::path& modulePath,
	               const EngineConfig& configIn = {});

	/// @brief game の callback を 1 回呼ぶ。中で落ちたら報告を書いて false を返す。
	/// @details 落ちた後の扱いは 2 通り。reload 直後の猶予中 (reloadRollbackArmed()) なら差し替え前の
	///          DLL と GameMemory へ戻して続ける。それ以外は game を止め (moduleFaulted())、止まっている間は
	///          一切呼ばずに停止の通知を出す。新しい DLL が reloadModule / loadModule に通ると解除される。
	template <class F>
	bool guardModuleCallback(const char* callback, F&& fn)
	{
		if (m_moduleFaulted) { return false; }
		if (module::callGuarded(callback, m_moduleFault, std::forward<F>(fn))) { return true; }
		handleModuleFault();
		return false;
	}

	/// @brief live の callback 以外で game のコード (読み込み・解放の入口、ghost、reload の戻り先) を呼ぶ。
	/// @details 落ちたら報告を書いて false を返すだけで、game は止めない。後始末は呼ぶ側が決める。
	template <class F>
	bool guardModuleCode(const char* entry, const module::ModuleHost* host, const char* action, F&& fn)
	{
		module::ModuleFault fault{};
		bool ok = false;
		try { ok = module::callGuarded(entry, fault, std::forward<F>(fn)); }
		catch (...)
		{
			fault.code     = 0xE06D7363u;
			fault.callback = entry;
		}
		if (!ok) { reportModuleCodeFault(fault, host, action); }
		return ok;
	}

	/// @brief game が落ちて止まっているか
	[[nodiscard]] bool moduleFaulted() const noexcept { return m_moduleFaulted; }

	/// @brief 直近に game が落ちた時の記録 (一度も落ちていなければ code=0)
	[[nodiscard]] const module::ModuleFault& moduleFault() const noexcept { return m_moduleFault; }

	/// @brief このプロセスで game が落ちた回数。host が新しい停止を 1 回だけ扱うのに使う
	[[nodiscard]] std::uint32_t moduleFaultCount() const noexcept { return m_moduleFaultCount; }

	/// @brief 直近の停止で書いた報告ファイル (書けなかったら空)
	[[nodiscard]] const std::filesystem::path& moduleCrashReportPath() const noexcept { return m_moduleCrashReport; }

	/// @brief 現在 module が load されているか
	[[nodiscard]] bool hasModule() const noexcept;

	/// @brief 現在 active な ModuleApi callback table (read-only)
	[[nodiscard]] const module::ModuleApi& moduleApi() const noexcept;

	/// @brief module の persistent memory pointer (DLL が自分で `new` したもの)
	[[nodiscard]] void* moduleMemory() const noexcept;

	/// @brief DLL が申告した GameMemory のバイト数 (0=未申告)
	[[nodiscard]] std::uint32_t moduleMemorySize() const noexcept;

	/// @brief rewind: ring に貯めた N フレーム前の GameMemory bytes を取得する
	/// @param offsetFromNewest 0 = 最新, 1 = 1 フレーム前,...。範囲外は nullptr。
	[[nodiscard]] const std::uint8_t* moduleMemoryRingAt(std::size_t offsetFromNewest) const noexcept;

	/// @brief rewind ring が現在保持しているフレーム数
	[[nodiscard]] std::size_t moduleMemoryRingSize() const noexcept;

	/// @brief 2 つの GameMemory blob を MITIRU_REFLECT 記述子で field 単位 diff し JSON 配列で返す。
	/// @details replay 回帰の divergence report 用。「どの field が録画値から変わったか」を出す。
	///          MITIRU_REFLECT 未宣言 / サイズ 0 なら "[]"。blob は moduleMemorySize() バイト前提。
	[[nodiscard]] std::string reflectDiffBlobs(const void* a, const void* b) const;

	/// @brief GameMemory blob を MITIRU_REFLECT 記述子で {field: value} JSON 化して返す。
	/// @details fuzz の不変条件チェック等、外から field 値を読むため。未宣言 / サイズ 0 なら "{}"。
	[[nodiscard]] std::string reflectBlobJson(const void* blob) const;

	/// @brief 分岐 byte offset を当該フレームで最後に書いた phase 名を game へ問い合わせる
	///        (`mitiru why` の causal 層、optional)。
	/// @details game が `mitiru_why_blame_at` を export していれば呼ぶ (host→DLL pull)。
	///          未対応 game / 未 load なら nullptr。返り値は game 所有の静的文字列で即読み前提。
	[[nodiscard]] const char* queryModuleWriteBlame(std::uint32_t offset) const;

	/// @brief byte offset をこれまでに一度でも書いた phase 名 (カンマ区切り) を game へ問い合わせる
	///        (「なぜ変わらないのか」に答える逆引き、optional)。
	/// @details game が `mitiru_why_everwrote_at` を export していれば呼ぶ (host→DLL pull)。
	///          未対応 game / 未 load なら nullptr。返り値は game 所有の静的文字列で即読み前提。
	[[nodiscard]] const char* queryModuleEverWrote(std::uint32_t offset) const;

	/// @brief rewind: live GameMemory を過去 bytes で memcpy 上書きする
	/// @details host が scrub command を受けて呼ぶ。size が GameMemory サイズと一致しない /
	///          live が無い場合は false (live を壊さない)。game DLL は rewind を知らない。
	///          GameMemory の外に状態を持つ game (ADR 0054) では、bytes は GameMemory の後ろに窓口の
	///          image (observe/SideStateImage.hpp) が続いたもので、GameMemory → on_rebuild → 窓口の順に戻す。
	///          GameMemory だけの bytes は半分だけ戻ることになるので断る。
	/// 次フレームの on_update は、復元された state を「現在」としてそのまま進める。
	/// @return 上書きに成功したら true
	bool rewindModuleMemory(const void* bytes, std::uint32_t size) noexcept;
	/// @brief GameMemory だけ (size は GameMemory の大きさ) を書き戻して on_rebuild を呼ぶ。MITIRU_SIDE_STATE の窓口は今のまま残す
	/// @details 部品を足して窓口の形が変わった後の古いセーブを、GameMemory の移し替えまで通すため (hud.load の
	///          SideOnLoad::SkipIfMismatched)。ゲームは in.memoryReplaced() と in.sideStateKeptOnLoad() を見て world を組み直す
	bool replaceModuleMemoryOnly(const void* bytes, std::uint32_t size) noexcept;

	/// @brief rewind ring の k フレーム前 (0 = 最新) を、GameMemory と窓口の両方そろえて live へ戻す。
	/// @return 戻せたら true。ring に無い / 窓口が戻せない / 部分状態の game は false + 理由を 1 度知らせる
	bool rewindModuleFramesAgo(std::size_t k) noexcept;

	/// @brief 今の game の窓口 (GameMemory の外に持つ状態、ADR 0054) の image を out に作る。
	/// @param withBytes false なら hash だけの形 (replay の毎フレームの照合用)
	/// @param deferHash true なら bytes を持つ窓口の hash を計算しない (SideStateHost::capture)
	/// @param withParts true なら部品ごとの hash も付ける (DLL が mitiru_module_side_state_parts を出し、チャンネルの物が partHashes を持つチャンネルだけ。ADR 0165)
	/// @return 窓口が無い game では out を空にして true。save が失敗したら false
	bool captureModuleSideState(std::vector<std::uint8_t>& out, bool withBytes, bool deferHash = false, bool withParts = false);

	/// @brief 名前が channelName のチャンネルの、今の部品ごとの hash (ADR 0165)。replay の食い違いを部品の名前で言うときに引く。
	///        DLL が部品を出さない・チャンネルが無い・チャンネルの物が partHashes を持たないときは空
	[[nodiscard]] std::vector<module::SideStatePart> moduleSideStateParts(std::string_view channelName);

	/// @brief GameMemory の外に状態を持つ game か (窓口を 1 つ以上申告している)。
	[[nodiscard]] bool moduleHasSideState() const noexcept { return !m_sideState.empty(); }

	/// @brief 今の game の窓口の表 (ロールバックの保存・復元が直接使う)。DLL を読み直すと中身が変わる
	[[nodiscard]] module::SideStateHost& moduleSideState() noexcept { return m_sideState; }

	/// @brief 窓口の image を積むリング (GameMemory のリングと同じフレームに 1 枚ずつ積む)。
	[[nodiscard]] const observe::SideStateRing& moduleSideStateRing() const noexcept { return m_sideStateRing; }
	[[nodiscard]] const observe::GameMemoryRing& moduleGameMemoryRing() const noexcept { return m_moduleMemoryRing; }

	/// @brief live の 1 フレームを画面なしで進める (runModule の 1 フレームと同じ手順: 入力 → on_update →
	///        restart → 記録 → 要求の処理)。scrub-hold 中は過去のフレームを戻すだけで進めない。
	/// @param input このフレームの入力。effectiveDt がそのまま dt になる
	/// @return on_update まで進んだら true (未 load / 停止中 / scrub-hold 中は false)
	bool stepModuleFrame(const module::InputSnapshot& input);

	/// @brief 決定論の見張りと同じ検査を今 1 回する (framesBack フレーム前から記録の入力でやり直して今と比べる)。
	///        遊んでいる状態は変えない。記録が足りないか、窓口が写して戻せない (kSideStateExact が無い) なら走らずに false
	bool runDeterminismCheck(std::uint32_t framesBack = 1);

	/// @brief 保存して戻すと状態が全部戻るとは申告していない窓口 (kSideStateExact が無い) の名前 (", " 区切り)。
	///        無ければ空。表は窓口が実行中に bit を落とせるので、呼ぶたびに読み直す
	[[nodiscard]] std::string inexactSideStateChannels();

	/// @brief load 中の game が「GameMemory は進行データだけ」と申告しているか (ADR 0040)。
	///        true の間、GameMemory を全状態とみなす操作 (scrub / resim / 分岐 / 候補) は断る。
	///        場面の中身を丸ごと持つ窓口 (kSideStateCoversScene) があれば全状態とみなす (ADR 0054)。
	[[nodiscard]] bool modulePartialState() const noexcept
	{
		return (m_moduleApi.stateFlags & module::kModuleStatePartial) != 0 && !m_sideState.coversScene();
	}

	/// @brief 過去フレームで静止する (scrub-hold)。offsetFromNewest は「何フレーム前か」(0=最新)。
	/// @details 別窓のシークバーをドラッグしている間、host がこれを呼ぶ。以降 applyScrubHold()
	///          が毎フレームそのフレームを復元し、ゲームの前進と記録を止める (静止して眺められる)。
	void setScrubHold(std::size_t offsetFromNewest) noexcept
	{
		m_scrubHold       = true;
		m_scrubHoldOffset = offsetFromNewest;
		m_inspectorDirty  = true;   // バーを動かしたらその過去の値を次のフレームで窓へ出す
		for (auto* l : m_frameListeners) { if (l) { l->onRewind(offsetFromNewest); } }
	}

	/// @brief scrub-hold を解除し、いま表示しているフレームから再生を再開する。
	void clearScrubHold() noexcept { m_scrubHold = false; }

	/// @brief scrub-hold 中か。
	[[nodiscard]] bool scrubHoldActive() const noexcept { return m_scrubHold; }

	/// @brief scrub-hold 中なら選択フレームを live GameMemory へ復元し true を返す。
	/// @details update() の先頭で呼ぶ。true の間は on_update と記録をスキップして静止させる。
	bool applyScrubHold() noexcept
	{
		if (!m_scrubHold) { return false; }
		if (modulePartialState())
		{
			m_scrubHold = false;  // 進行データだけ過去へ戻すと、場面の中身と食い違ったまま静止する
			debug::verboseOnce("scrub.partial-state",
				"このゲームは MITIRU_GAME_OBJECTS を使い、GameMemory に進行データだけを置いているので、"
				"rewind の scrub は使えません。");
			return false;
		}
		(void)rewindModuleFramesAgo(m_scrubHoldOffset);
		return true;
	}

	/// @brief replay 用の load 代用フック。host 内部 API。DLL 境界を跨がず ABI 影響なし。
	/// @details load intent の drain 直前に sanitize 済み slot 名で呼ばれる。true を返すと
	///          通常のファイル load をスキップする (replay 側が記録済み state blob を適用済みの意)。
	///          replay 中はセーブファイルを一切参照しない。録画後に上書きされても bit-exact が保たれる。
	void setSaveLoadOverride(std::function<bool(const char* slot)> fn)
	{
		m_saveLoadOverride = std::move(fn);
	}

	/// @brief hud.save / hud.load が使うスロットの置き場 (config.saveDir)。一覧・削除・サムネイルを読む口
	[[nodiscard]] save::SaveSlotStore saveSlotStore() const;
	/// @brief スロットの写し先 (Steam Cloud など)。nullptr で外す。所有はしない
	void setSaveMirror(save::ISaveMirror* mirror) noexcept { m_saveMirror = mirror; }
	/// @brief 層が変わったセーブを今の GameMemory へ移す関数。名前の一致で移すより先に試す
	void setSaveMigrator(save::MemoryMigrator fn) { m_saveMigrator = std::move(fn); }
	/// @brief 遊んだ時間 (秒、pause と hitStop を除く)。ロードでそのセーブの値に戻る
	[[nodiscard]] double playtimeSec() const noexcept { return m_playtimeSec; }

	// ── Rewind-Edit-Replay: 巻き戻して、直して、そこから再生 ──────
	/// @brief k フレーム前へ巻き戻し、そこから記録済み入力で再生する (resim)。
	/// @details GameMemory を ring の k フレーム前へ rewind し、以後 k フレームは
	///          ライブ入力の代わりに InputRing の記録を on_update へ供給する。
	///          コードをホットリロードしてから呼べば「同じ入力・新しいコード」で
	///          バグの瞬間をもう一度見られる。使い切ったらライブ入力へ復帰。
	/// @return 開始できたら true (ring 不足 / 非 flat POD は false + 一回警告)
	bool resimFromFramesAgo(std::uint32_t k) noexcept;
	/// @brief resim 再生中か (残りフレームがあるか)
	[[nodiscard]] bool resimActive() const noexcept { return m_resimCursor < m_resimQueue.size() / m_resimSnapSize && m_resimSnapSize != 0; }

	/// @brief 反実仮想フォーク: 現 GameMemory を保存 → 台本 input で on_update を
	///        frameCount 回 headless 実行 (draw / intents drain なし = 副作用ゼロ) → 結果を
	///        reflected JSON 文字列で返す → GameMemory を保存値へ復元する。
	/// @details AI の「この入力を続けたらどうなる?」を実際に試して比較できる。決定論は
	///          各 inputs[i].rngSeed で制御。GameMemory が単一 flat-POD + on_update が純関数
	///          だから副作用なく試行→復元できる。reflection 未宣言なら "{}"。
	/// @param inputs     frameCount 個の InputSnapshot 台本
	/// @param frameCount 進めるフレーム数
	[[nodiscard]] std::string branchModuleMemory(const module::InputSnapshot* inputs, int frameCount);

	/// @brief k フレーム前から、記録した入力で流し直して、指定した欄の値を毎フレーム返す (POST /api/ai/trace)。
	/// @details body は {"framesAgo":180,"frames":180,"overrides":{"欄":値,...},"probe":["欄",...]}。
	///          overrides は戻した直後の GameMemory に書く。終わったら live の GameMemory と窓口を元に戻す。
	///          失敗は {"error":"..."}。定義は detail/Engine_Module_Trace.hpp。
	[[nodiscard]] std::string traceFromRing(const std::string& bodyJson);

	/// @brief module-mode で engine 所有の、hud.set の値の写し
	/// @details module の最初のフレームから non-null。DLL は直接これに触らず、
	///          `FrameIntents::statePushes` 経由で host に push を依頼する。
	[[nodiscard]] bridge::StateStore* moduleStateStore() noexcept;

	/// @brief ツール窓 (SharedSnapshot の読み手) が今このゲームを見ているか。見ていない間は観察の書き出しを省く
	[[nodiscard]] bool toolsWatching() noexcept;

	// ── GPU のパスごとの時間 (EngineConfig::gpuPassTiming の間だけ埋まる) ─────────
	struct GpuPassTimes
	{
		static constexpr int kMaxPasses = 40;
		double totalMs = 0.0;   ///< メインと補助のリストの和 (計測できない環境では 0)
		int    count   = 0;     ///< ms の有効な数。名前は gpuPassNames() の同じ番号
		std::array<double, kMaxPasses> ms{};
	};
	/// @brief 読めた中で最も新しいフレームの GPU 時間。数フレーム遅れる
	[[nodiscard]] GpuPassTimes gpuPassTimes() const noexcept;
	/// @brief gpuPassTimes().ms の各番号のパスの名前
	[[nodiscard]] static std::vector<std::string> gpuPassNames();

	// ── 資産の読み込み (DX12 のみ、docs/STREAMING.md) ──────────────────────────
	/// @brief 読み込みの状態。ツール窓の perf が読む
	struct StreamingReport
	{
		std::uint32_t pending = 0;          ///< 頼んでまだ登録していない読み込み (音の展開を含む)
		std::uint64_t finished = 0;
		std::uint64_t failed = 0;
		double        maxFinishMs = 0.0;    ///< 登録 1 件にかかった最大の時間 (メインスレッド)
		std::uint64_t residentBytes = 0;    ///< 読み込んだモデルと world.json の GPU の大きさ
		std::uint64_t budgetBytes = 0;      ///< EngineConfig::streamingBudgetBytes。0 は無制限
		std::uint64_t vramUsageBytes = 0;
		std::uint64_t vramBudgetBytes = 0;
		int           cells = 0;            ///< region の区画の数
		int           cellsResident = 0;    ///< 目に近い区画
		int           cellsLoaded = 0;      ///< 描ける区画
		std::uint64_t budgetSkips = 0;      ///< 予算を越えて読まなかった区画の延べ数
	};
	[[nodiscard]] StreamingReport streamingReport() const;
	/// @brief 資産を描く前に読み始める。行の書き方 (`model:` / `clod:` / `sound:` の印) は resource/StagePlan.hpp
	/// @return 種類が分かり、頼んだか読み込み済みなら true
	bool preloadAsset(std::string_view entry);
	/// @brief 資産を手放す。次に使うと読み直す
	bool releaseAsset(std::string_view entry);
	/// @brief 読み込みを終えて使える資産か (音は展開を頼めたか)
	[[nodiscard]] bool assetReady(std::string_view entry);
	/// @brief 今のステージの資産を entries に切り替える。前のステージにだけある資産を手放し、新しい資産を読み始める。
	///        読み終わりは streamingReport().pending が 0 になるのを見る (ロード画面はその間に出す)
	/// @return 読み始めた数
	std::size_t switchStage(const std::vector<std::string>& entries);
	/// @brief 頼んだ読み込みを全部終えて登録する。asyncLoads が false のとき、Engine はフレームの頭でこれを呼ぶ
	void settleLoads();
	/// @brief 初めて使うフレームで作るパイプラインと資源を今作る
	/// @return 作れた数
	int prewarmPipelines();

	// ── フレームアリーナ (2-1) ────────────────────────────────────────────
	/// @brief フレーム単位の bump アロケータ。フレーム先頭 (tickOneFrame) で reset される。
	/// @details 容量は EngineConfig::frameArenaBytes (既定 4MB)。初回アクセスで遅延確保する。
	///          hot path の一時バッファ (JSON 文字列化・snapshot 退避等) に使う想定。
	[[nodiscard]] FrameArena& frameArena() noexcept;

	// ── ゴーストリプレイ (10-1) ───────────────────────────────────────────
	// `.mtrr` を live とは独立した 2 本目の GameMemory に食わせ、位置だけ半透明で描く
	// (タイムアタックのゴースト)。決定論があるので ghost の位置は録画時と一致する。
	// hot reload・rewind ring・HTTP は付けない (host 内部の観察専用)。ファイル I/O は
	// host 側 (`mitiru::replay::Player`) の責務のまま。Engine は 1 frame 分の
	// InputSnapshot を渡されて進めるだけ。live 側はゴーストの存在を一切知らない。

	/// @brief ghost 用に同じ Game DLL をもう一度 load する。既に ghost が load 済みなら false。
	/// @details 失敗理由は stderr に 1 行出す (ghost 専用の lastError API は持たない。
	///          失敗しても live の進行に影響させないため呼び出し側は結果の bool だけ見ればよい)。
	bool loadGhostModule(const std::filesystem::path& modulePath);

	/// @brief ghost を unload する (host 終了時の後始末。--ghost 未指定なら呼ばれない)。
	void unloadGhostModule() noexcept;

	/// @brief ghost の GameMemory を 1 InputSnapshot 分だけ進める。
	/// @details ghost 未 load なら no-op。on_update のみ呼び、intents は使い捨てで drain
	///          しない (ghost は観察専用、副作用を live や host state に及ぼさない)。
	void stepGhost(const module::InputSnapshot& snapshot) noexcept;

	/// @brief ghost の現在フレームを screen に描く。live の game.draw() の直後に呼ぶこと。
	/// @details ghost は live と同じ Game DLL なので on_draw が毎回全画面不透明の背景を
	///          描く。live と同じ Screen に直接描くと、どちらを先に描いても不透明背景が
	///          もう片方を完全に上書きしてしまうため、ghost 専用の独立 Screen
	///          (`m_ghostRenderScreen`, SW ラスタライズのみ) へ焼いてから、結果を alpha
	///          減衰した 1 枚のスプライトとして live へ合成する
	///          (alpha 既定 0.35 = ghost が薄く透けて見える濃さ)。
	void drawGhost(Screen& screen, float alpha = 0.35f) noexcept;

	/// @brief ghost が load 済みか
	[[nodiscard]] bool hasGhostModule() const noexcept;

	// ── 分岐候補 (O4、ADR 0035「候補レーン」) ─────────────────────────────
	// replay ghost (上) とは別系統: DLL を再 load せず、live で既に load 済みの
	// m_moduleApi (同じ on_update/on_draw 関数) を使い回し、GameMemory だけ複数枚
	// 複製して進める。「候補 = 現在メモリのコピー + 差分」(ブリーフの表現どおり)。
	// live GameMemory には一切書き込まない (branchModuleMemory と同じ副作用ゼロ契約)。

	/// @brief 分岐候補の最大並走数 (`POST /api/ai/candidates` の variants 上限と一致)。
	static constexpr std::size_t kMaxCandidateBranches = 4;

	/// @brief slot に分岐候補を作る/上書きする。
	/// @details live GameMemory を複製し、overridesJson ({"field": value, ...}、
	///          `PUT /api/ai/state` と同じ書式) を適用したうえで、inputs を frameCount 回
	///          on_update に通す。同じ入力列を渡せば毎回同じ結果になる (決定論)。
	/// @return 進めた後の GameMemory を reflected JSON にした文字列。module 未 load /
	///         reflection 未宣言 / slot 範囲外 / frameCount<=0 なら "{}"。
	[[nodiscard]] std::string stepCandidateBranch(std::size_t slot, const std::string& overridesJson,
		const module::InputSnapshot* inputs, int frameCount);

	/// @brief slot の分岐候補を破棄する (以後 drawCandidateBranches に描かれない)。
	void clearCandidateBranch(std::size_t slot) noexcept;

	/// @brief slot が有効な分岐候補を保持しているか。
	[[nodiscard]] bool hasCandidateBranch(std::size_t slot) const noexcept;

	/// @brief 保持中の分岐候補を全て live 画面へ半透明合成する (drawGhost と同じ合成方式)。
	/// @details live の game.draw() の直後に呼ぶこと。案ごとに固定 4 色パレットで色相を
	///          変え、どの候補がどのゴーストかを見分けられるようにする (HSV 変換はしない、
	///          debug 専用の近似)。
	void drawCandidateBranches(Screen& screen, float alpha = 0.35f) noexcept;

private:
	/// 一時停止中の BGM のカットオフ。止まっていることが耳で分かり、旋律はまだ聞き取れる程度。
	static constexpr float kPausedMusicLowPassHz = 700.0f;

	/// 音は GameMemory へ戻らないので、ここで BGM を変えても replay / rewind の結果は変わらない。
	void notifyPauseChanged(bool paused) noexcept
	{
		for (auto* l : m_frameListeners) { if (l) { l->onPauseChanged(paused); } }
		m_soundIntentRouter.setPausedMusicLowPass(m_audioEngine.get(), paused ? kPausedMusicLowPassHz : 0.0f);
	}

	// ── Module-mode per-frame helper 群 (runModule 内の ModuleAdapter が呼ぶ) ──
	// detail/Engine_Module.hpp で out-of-class 定義する。
	void ensureModuleBindings();           ///< StateStore + SharedSnapshot + action の列を遅延生成
	void buildModuleInputSnapshot(float dt); ///< m_inputState + action queue + 実効 dt/論理解像度 から m_moduleInputSnapshot を構築 (v21)
	void zeroModuleFrameIntents();         ///< 各 on_update 呼び出し前に m_moduleFrameIntents をクリア
	void applyModuleRestartIntent();       ///< on_update 直後・ring 記録前に restart intent を適用 (§8-4: memset 0 → on_init)
	void drainModuleFrameIntents();        ///< on_update 後に DLL が要求した side-effect を適用
	void publishToolSnapshot();            ///< ツール窓が読む snapshot を ~10Hz (変化があれば即) で書く。scrub-hold 中も呼ぶ
	nlohmann::json toolPerfSection();
	nlohmann::json toolAudioSection();
	nlohmann::json toolRewindSection();    ///< ring が 2 フレーム未満なら null
	nlohmann::json toolRewindMarkers(const module::SeriesProbe& probe, const std::vector<double>& series);
	nlohmann::json toolSceneViewSection(); ///< draw() が bbox を出していなければ null
	void recordModuleMemoryFrame();        ///< on_update 後に GameMemory bytes を rewind ring へ push
	void recordModuleInputFrame();         ///< on_update 後に InputSnapshot bytes を InputRing へ push
	void recordModuleSideStateFrame();     ///< recordModuleMemoryFrame と同じフレームの窓口 image を積む
	void recordModuleBugRingFrame();       ///< drain の後の状態と入力を常時バグリングへ積む
	bool runModuleFrameBody();             ///< snapshot 構築済みの 1 フレーム: on_update → restart → 記録 → drain
	bool runDeterminismResim(std::uint32_t k, std::uint32_t frameNo, observe::OracleRing& ring);  ///< k フレーム前から記録入力でやり直して今と比べる。ring が足りず走らなければ false
	void tickDeterminismSentinel(std::uint32_t frameNo, observe::OracleRing& ring);  ///< EngineConfig::determinismSentinelEveryFrames ごとに 1 フレームやり直す
	bool beginDrawWriteCheck(const void* memory);  ///< 見る番なら draw 前の GameMemory を控えて true
	void endDrawWriteCheck(const void* memory);    ///< draw 後に控えと比べ、違えば書いたフィールドを知らせる
	void bindModuleSideState();            ///< 読んだ DLL (静的リンクなら自 binary) の窓口の表を取り込む
	std::int32_t readModuleSideStateTable(module::SideStateChannel* out, std::int32_t cap);  ///< 窓口の表を DLL から写す
	/// 遊んでいる状態を写して戻す操作 (決定論の見張り・分岐・候補) をしてよいか。inexactSideStateChannels が空の時だけ
	/// true。false なら operation の名前で 1 度知らせる
	[[nodiscard]] bool liveSideStateRoundTripSafe(const char* operation, bool askedByUser);
	bool restoreModuleSideImage(const std::uint8_t* image, std::size_t n, const char* operation) noexcept;  ///< 窓口を image で戻す。失敗は操作名つきで知らせる
	bool carryModuleSideStateAcrossReload(const std::vector<std::uint8_t>& image);  ///< 差し替えた DLL へ窓口を引き継ぐ。引き継げなければ初期状態からやり直す
	void applyResimInputOverride();        ///< resim 中、構築済み snapshot を記録入力で上書きする
	void handleModuleFault();              ///< game が落ちた直後: 報告・停止表示・GameMemory を直前の記録へ戻す
	void clearModuleFault() noexcept;      ///< 新しい DLL が入ったので停止を解く
	void abandonGhostModule(const module::ModuleFault& fault) noexcept;  ///< ghost が落ちたら報告して ghost だけ外す
	void dropGhostModule() noexcept;       ///< 落ちた ghost の DLL を解放処理なしで外す
	void reportModuleCodeFault(const module::ModuleFault& fault, const module::ModuleHost* host,
	                           const char* action) noexcept;  ///< guardModuleCode が落ちた時の報告

	/// @brief 1 フレーム分のゲームループを実行する
	/// @details run() から呼ばれる。Emscripten では emscripten_set_main_loop_arg のコールバック。
	void tickOneFrame();
	void flushResizeDeferredFromFrameBody();

	/// @brief フレーム先頭で DX12 device-lost (DEVICE_HUNG/REMOVED/フェンス上限切れ) を見て、
	///        lost なら理由を出して終了する (#77)。定義は detail/Engine_Frame.hpp。
	void tickDeviceLossRecoveryPhase() noexcept;
	/// @brief フレーム時間の跳ねの検査が、重くて当然のフレームを見分ける材料
	[[nodiscard]] observe::FrameLoadSignals frameLoadSignals() const;

	/// @brief 入力ポーリングと注入入力の反映を行う
	/// @return ループ続行可能なら true、Emscripten で main loop が cancel されたら false
	/// @details false を返したら tickOneFrame() はすぐに return する想定。
	[[nodiscard]] bool tickInputPollPhase();

	/// @brief マウス座標を Screen 論理座標にスケーリングする
	/// @details Win32Window が保持する RAW 座標から毎フレーム再計算する。
	void tickMouseScalingPhase();

	/// @brief 固定タイムステップ更新ループを実行する
	/// @details clock->tick()、accumulator 加算、game.update / scene.onUpdate の固定回数実行。
	void tickFixedUpdatePhase();

	/// @brief 2D/3D 描画コマンドを Screen / Renderer3D に積み上げる
	/// @details Screen クリア、device->beginFrame / beginPostProcess、game.draw、scene.onDraw。
	void tickRenderPhase();

	/// @brief 2D を GPU へ送信し、PostFX 終端と 3D finalize を行う
	/// @details m_device 非保持時は何もしない。endFrame は本フェーズでは呼ばない。
	void tickPresentPhase();
	/// RenderDoc に渡すデバイス。DX12 なら ID3D12Device*、それ以外は nullptr (RenderDoc はどのデバイスでも撮る)
	[[nodiscard]] void* renderDocDevicePointer() const noexcept;

	/// @brief game に渡す InputSnapshot と同じマウスを UI (RmlUi) へ渡し、UI の操作を action 列へ積む
	/// @details 固定ステップごとに snapshot を組んだ直後に呼ぶ。操作は次のステップの snapshot で game に届く。
	///          --input-script や replay が上書きした snapshot を読むので、UI もその操作を受ける。
	void feedUiInput(const module::InputSnapshot& snap);

	/// @brief UI (RmlUi) の data model と時計を進め、ゲームの絵の上に重ねる。RML / RCSS の保存で読み直す
	void tickUiComposite();
	void tickColorFilter();

	/// @brief 自律テストキャプチャと device->endFrame() を実行する
	/// @return ループ続行可能なら true、autoTestExitAfter による早期終了なら false
	/// @details false を返したら tickOneFrame() はすぐに return する想定。
	[[nodiscard]] bool tickAutoCaptureAndEndFrame();

	/// @brief HTTP API サーバーをポーリングし、フレームレートキャップで sleep する
	/// @param frameStart このフレームの開始時刻 (tickOneFrame の先頭で取得した値)
	void tickHttpPollAndCap(const std::chrono::steady_clock::time_point& frameStart);

	/// 音量を [0,1] にクランプする
	[[nodiscard]] static float clampVol(float v) noexcept;

	/// audio engine に master*bgm を流す (最も一般的な BGM 音量)
	void applyVolumes() noexcept;
	void installAudioOcclusionProbe();   ///< 効果音の遮蔽の自動計算が使うレイ (sounds.json の autoOcclusion)

	/// 永続化が有効なら settings.json に書き出す
	[[nodiscard]] save::MemoryLayout moduleMemoryLayout() const noexcept;
	bool saveModuleMemory(const std::string& slot, std::string_view chapter = {});
	bool loadModuleMemory(const std::string& slot, bool sideOptional = false);
	/// @brief host の移行関数が無ければ、DLL の export (mitiru_module_migrate) を包んで返す
	[[nodiscard]] save::MemoryMigrator effectiveSaveMigrator() const;
	// ── ABI v48 の境界 (detail/Engine_Module_Boundary.hpp) ──
	void fillModuleSnapshotV48(module::InputSnapshot& snap);
	void fillModuleSnapshotV62(module::InputSnapshot& snap);
	void drainEnvironmentRequestsV62(const module::FrameIntents& intents);
	void drainModuleIntentsV48(const module::FrameIntents& intents);
	void applyPadOutIntents(const module::FrameIntents& intents);
	void answerSlotList(module::InputSnapshot& snap);
	// ── ABI v50 の境界 (detail/Engine_Module_Boundary50.hpp) ──
	void fillModuleSnapshotV50(module::InputSnapshot& snap);
	void finishModuleSnapshotV50(module::InputSnapshot& snap);
	void drainModuleIntentsV50(const module::FrameIntents& intents);
	void applyPreloadIntents(const module::FrameIntents& intents);
	/// @brief 頼んでまだ描けない資産の数と、読めなかった資産の延べ数 (failed)。perf の窓の集計より軽い
	[[nodiscard]] std::uint32_t pendingLoadCount(std::uint64_t& failed) const;
	void checkSaveRoundtripIfAsked(const save::SaveSlotStore& store, const std::string& slot);

	/// @brief エンジン内部を初期化する
	/// @param config 設定
	void initialize(const EngineConfig& config);

	/// @brief config.uiDocument の RML 文書で main window の UI (RmlUi) を始める (DX12 のみ)
	/// @details 失敗は stderr に 1 行出し、UI 無しで続行する。
	void initializeRmlUi(const EngineConfig& config);

	/// @brief initializeRmlUi の本体。document の RML で UI を始める
	bool startRmlUiDocument(const std::string& document);
	bool startRmlUiBackend(const std::string& document);

	/// @brief レンダリングパイプラインを構築して Screen に接続する
	/// @param screenWidth スクリーン幅
	/// @param screenHeight スクリーン高さ
	/// @details backend ごとの振り分けは
	///          render::createPipeline2DFor に任せる (Engine では dynamic_cast を使わない)。
	void createRenderPipeline(int screenWidth, int screenHeight);

	/// @brief ウィンドウリサイズ時のハンドラ
	/// @param w 新しいクライアント領域幅
	/// @param h 新しいクライアント領域高さ
	/// @details スワップチェーンの ResizeBuffers、Screen サイズの更新、
	///          RenderPipeline の再構築を行う。
	void onWindowResize(int w, int h);

	/// @brief 書体を自動検索・読み込みし、Screen の既定の文字描画にする
	/// @param userPath ユーザー指定パス (空の場合自動検索)
	void initFont(const std::string& userPath);

	/// @brief ビューポートをウィンドウ実サイズに同期する
	void syncViewport();

	/// @brief 3D レンダラーを初期化する (DX11/DX12 を検出したとき)
	/// @param screenWidth スクリーン幅
	/// @param screenHeight スクリーン高さ
	/// @details backend ごとの振り分けは
	///          render::createRenderer3DFor に任せる (Engine では dynamic_cast を使わない)。
	void create3DRenderer(int screenWidth, int screenHeight);

	/// @brief 動画の host (video::VideoHost) を作り、Screen::drawVideo の頼みを受ける口に繋ぐ (ADR 0104)。
	///        mitiru.toml の features に "video" が無い build では何も作らず、drawVideo は 1 度だけ知らせて描かない
	void installVideoHost();

	/// @brief ゲームの DLL が export した 3D 描画の機能の宣言 (ADR 0090)。export が無ければ nullptr で、何も宣言しないのと同じに扱う (ADR 0166)
	[[nodiscard]] const char* moduleRenderNeedsText() const;
	/// @brief hot reload の後に呼ぶ。新しい DLL の宣言が増えていれば、renderer にフレームの境目で作らせる
	void refreshRenderNeedsAfterReload();

	/// @brief HTTP API サーバーを初期化する
	/// @param port リッスンポート番号
	void initHttpServer(int port, Game& game);
	void openHttpForToolWindow();          ///< API を要るツール窓のために、空いているポートで API を開く (host が開いた印を残す)
	void closeToolHttpIfIdle();            ///< host が開いた API を、要る窓が全部閉じたら閉じる

	/// @brief 自律テストモード: スクリーンショットを PNG 形式でファイルに保存する
	/// @param outputDir 出力先ディレクトリ
	void saveAutoTestScreenshot(const std::string& outputDir);

	/// @brief 自律テストモード: テスト結果レポートを JSON ファイルに書き出す
	/// @param outputDir 出力先ディレクトリ
	/// @param config エンジン設定
	void saveAutoTestReport(const std::string& outputDir, const EngineConfig& config);

	/// @brief RGBA8 ピクセルデータを BMP ファイルとして保存する (外部依存なし)
	/// @param path ファイルパス
	/// @param pixels RGBA8 ピクセルデータ
	/// @param w 画像幅
	/// @param h 画像高さ
	static void saveBmp(const std::string& path, const std::vector<std::uint8_t>& pixels,
		int w, int h);

	/// @brief RGBA8 ピクセルデータを PNG ファイルとして保存する (外部依存なし・非圧縮 PNG)
	static void savePng(const std::string& path, const std::vector<std::uint8_t>& pixels,
		int w, int h);

	/// @brief 注入された入力コマンドを適用する
	void applyInjectedInput();

	EngineConfig m_config;                          ///< エンジン設定
	std::unique_ptr<IPlatform> m_platform;          ///< プラットフォーム
	std::unique_ptr<IWindow> m_window;              ///< ウィンドウ
	std::unique_ptr<gfx::IDevice> m_device;         ///< GPUデバイス
	std::unique_ptr<Clock> m_clock;                 ///< ゲームクロック
	std::unique_ptr<Screen> m_screen;               ///< 描画サーフェス
	std::unique_ptr<render::RenderPipeline2D> m_renderPipeline; ///< 2Dレンダリングパイプライン
#ifdef _WIN32
	std::unique_ptr<gfx::Dx12LoFiTarget> m_loFiTarget; ///< ローファイ・ポストFX（DX12のみ・config で opt-in）
	std::unique_ptr<gfx::Dx12MsaaTarget> m_msaaTarget; ///< 2D 4x MSAA 中間 RT（DX12のみ・config で既定 ON）
	std::unique_ptr<gfx::Dx12ColorFilterPass> m_colorFilterPass; ///< 色覚のフィルタ (config.colorFilter が有効な時だけ作る)
#endif
	bool m_prevFrame3DUsed = false;     ///< 前フレームで 3D を使ったか（2D MSAA の draw() 前 gate 用）
	int m_consecutive3DFrames = 0;
	static constexpr int kMsaa2dReleaseAfter3DFrames = 120;
	bool m_msaa2dActiveThisFrame = false; ///< 当フレームで 2D MSAA override を張ったか（resolve する目印）
	int m_logicalWidth = 0;                          ///< Screen論理幅 (layout()で決定、固定)
	int m_logicalHeight = 0;                         ///< Screen論理高さ (layout()で決定、固定)
	int m_fitLogicalWidth = 0;                       ///< windowFitScreenRatio で倍にした時の、倍にする前の幅 (0 = 倍にしていない)
	int m_fitLogicalHeight = 0;                      ///< 同じく高さ
	// Debug overlay 用データ
	float m_dbgWindowW = 0, m_dbgWindowH = 0;
	float m_dbgScreenW = 0, m_dbgScreenH = 0;
	float m_dbgRawMx = 0, m_dbgRawMy = 0;
	float m_dbgPostPollMx = 0, m_dbgPostPollMy = 0;
	float m_dbgScaledMx = 0, m_dbgScaledMy = 0;
	std::unique_ptr<text::ScreenFont> m_font;        ///< 既定の文字描画 (Screen に接続済み)
	std::unique_ptr<render::IRenderer3D> m_renderer3D;            ///< 3Dレンダラー (DX11/DX12統一)
	std::shared_ptr<render::PostProcessManager> m_postProcess;   ///< ポストプロセスマネージャー (Win32のみ生成)
	InputInjector m_inputInjector;                   ///< 入力インジェクター
	/// 同一フレームに来た inject の「押して離す」(tap) の離す側を 1 フレーム遅らせる退避。
	/// HTTP の action="press" は KeyDown+KeyUp を同時に積むため、そのまま適用すると
	/// 同フレームで打ち消し合い just-pressed エッジが出ない (ワープ等のタップが無効になる)。
	std::vector<int> m_deferredInjectKeyUps;         ///< 翌フレームで離す key (tap の遅延 release)
	std::vector<int> m_deferredInjectMouseUps;       ///< 翌フレームで離す mouse button (同上)
	InputState m_inputState;                         ///< 現在の入力状態
	input::SdlGamepadInput m_gamepads;               ///< パッド全機種 (SDL3)。SDL3 無しのビルドでは何もしない
	std::chrono::steady_clock::time_point m_lastPadPoll{};   ///< m_gamepads.update() を最後に呼んだ時刻
	std::chrono::steady_clock::time_point m_lastUiWatchPoll{};   ///< RML の保存監視を最後に見た時刻
	ecs::MitiruWorld* m_world = nullptr;             ///< ECSワールド (非所有)
	scene::MitiruSceneManager* m_sceneManager = nullptr; ///< シーンマネージャー (非所有)
	validate::TemporalInvariantChecker* m_temporalChecker = nullptr; ///< 時系列不変条件チェッカー (非所有)
	observe::CausalChain* m_causalChain = nullptr;      ///< 因果チェーン (非所有)
	std::unique_ptr<server::EngineHttpServer> m_httpServer; ///< 組み込みHTTP APIサーバー
	std::shared_ptr<audio::IAudioEngine> m_audioEngine;  ///< オーディオエンジン (オプション)
	std::vector<std::string> m_stageAssets;              ///< switchStage で今のステージにした資産の一覧

	/// 標準ゲーム音量 (0.0-1.0)
	float m_masterVolume = 1.0f;
	float m_bgmVolume    = 0.8f;
	float m_seVolume     = 1.0f;
	float m_voiceVolume  = 1.0f;
	ui_rml::RmlUiHost m_rmlUi;                            ///< main window の UI (RmlUi)。config.uiDocument がある時だけ動く
	std::map<std::string, std::string> m_gameFlags;  ///< ゲームフラグストア (HTTP API用)
	debug::ToolHttpDemand m_toolHttp;                         ///< ツール窓のために host が API を開いたか
	debug::ToolSpawnLedger<debug::ToolProcess> m_toolSpawns;  ///< 開いたツール窓 (tool|args)。重複 spawn を防ぎ、閉じたあとの選び直しは通す
	bool                  m_suppressToolWindows = false;  ///< true = tool 窓 spawn を全無効 (録画/CI、setSuppressToolWindows)
	bool                  m_allowCursorCapture  = true;   ///< false = wantMouseLock を無視 (自動実行)
	std::string           m_gameWindowTitle;              ///< ゲームが頼んで付けた題名 (v60)。同じ頼みを繰り返されても OS を呼ばない
	int                   m_toolWinX = (-2147483647 - 1); ///< spawn する tool 窓の初期 X (INT_MIN=OS任せ)
	int                   m_toolWinY = (-2147483647 - 1); ///< spawn する tool 窓の初期 Y
	// UI のホットリロード: RmlUi の文書のフォルダの .rml / .rcss を監視する
	std::unique_ptr<asset::FileWatcher> m_uiWatcher;       ///< 監視する UI のフォルダ (null=無効)
	bool                                m_uiWatchInit = false;  ///< 初回 init 済みか
	std::atomic<bool> m_shouldStop{false};            ///< 停止要求フラグ (スレッドセーフ)
	bool m_initialized = false;                      ///< 初期化済みフラグ
	int m_pendingResizeW = 0;                        ///< modal-loop drag 中の defer 先 (WM_EXITSIZEMOVE で flush)
	int m_pendingResizeH = 0;
	bool m_frameBodyActive = false;                  ///< 入力を汲んだ後から present まで。窓の tick が入れ子のフレームを始めない印 (#79)
	int m_autoTestFrameCount = 0;                    ///< 自律テストモード用フレームカウンタ
	bool m_autoTestCaptured = false;                 ///< 自律テスト用キャプチャ完了フラグ
	Game* m_loopGame = nullptr;                      ///< tickOneFrame()用ゲーム参照
	const EngineConfig* m_loopConfig = nullptr;      ///< tickOneFrame()用設定参照

	/// 固定タイムステップアキュムレータ
	static constexpr float kFixedDt = 1.0f / 60.0f;  ///< 固定タイムステップ (秒)
	static constexpr int kMaxFrameSkip = 5;           ///< 最大フレームスキップ数
	static constexpr float kMaxDelta = 0.1f;          ///< スパイラルオブデス防止キャップ
	float m_accumulator = 0.0f;                       ///< 固定タイムステップ用アキュムレータ

	// ── Module (game-as-DLL) state ──────────────────────────────────────────
	// Pimpl: ModuleHost は <windows.h> を include する。unique_ptr の裏に隠して
	// Engine.hpp の transitive include set から除外する。
	std::unique_ptr<module::ModuleHost>   m_moduleHost;
	bool                                  m_renderNeedsFromModule = false;   ///< EngineConfig::renderNeeds を DLL の export から入れた (reload で読み直す)
	module::ModuleApi                     m_moduleApi{};            ///< zero-init: load まで全 callback は null
	module::ModuleReflection              m_moduleReflection{};     ///< GameMemory の記述 (反射の全件と形の hash)。観測・移行・セーブはこれを読む
	void*                                 m_moduleMemory = nullptr; ///< DLL 所有の game state (engine は解放しない)
	void*                                 m_moduleDrawMemory = nullptr; ///< 描く時だけ使う写し (setModuleDrawMemory、非所有)
	std::uint32_t                         m_moduleMemorySize = 0;   ///< DLL 申告の GameMemory バイト数 (0=未申告)
	std::uint8_t                          m_pauseAlwaysLayersMask = 0; ///< game の MITIRU_PAUSE_ALWAYS_LAYERS 宣言 (2-1)。bit i = layer i は pause 中も dt を受け取る
	std::uint8_t                          m_pauseLayersByKind[4] = {}; ///< pause の種類 (1..3) ごとの mask。MITIRU_PAUSE_LAYERS_BY_KIND が無ければ全種類 m_pauseAlwaysLayersMask
	std::string                           m_spawnerTypesJson;       ///< game の型台帳 (MITIRU_SPAWNER_TYPES_EXPORT)。空 = 未対応。GET /api/ai/types が返す
	std::unique_ptr<physics3d::IPhysicsWorld3D> m_modulePhysics;       ///< 物理問い合わせ job (v37) が答える静的 world。EngineConfig::collisionPath から作る。無ければ nullptr
	std::vector<module::PhysicsQuery>     m_pendingPhysicsQueries; ///< 前フレームの physicsQueries。次の InputSnapshot で答える
	observe::GameMemoryRing               m_moduleMemoryRing;       ///< 過去フレームの GameMemory bytes (軸② rewind)
	module::SideStateHost                 m_sideState;              ///< 今の DLL の窓口 (GameMemory の外に持つ状態、ADR 0054)
	observe::SideStateRing                m_sideStateRing;          ///< m_moduleMemoryRing と同じフレームの窓口 image
	std::vector<std::uint8_t>             m_sideScratch;            ///< 毎フレームの capture 先 (使い回す)
	std::vector<std::uint8_t>             m_sideLiveScratch;        ///< 分岐・候補の間 live の窓口を退避する先
	std::vector<std::uint8_t>             m_bugRingSideScratch;     ///< バグリングの keyframe へ足す窓口 image の capture 先
	std::uint32_t                         m_sentinelTick = 0;       ///< 前の 1 フレームやり直しからのフレーム数
	std::uint32_t                         m_drawCheckTick = 0;      ///< 前の draw の書き込み検査からの draw 回数
	std::vector<std::uint8_t>             m_drawCheckBefore;        ///< 検査する draw の前の GameMemory
	bool                                  m_sideRestorePending = false; ///< 落ちた DLL の窓口は信じず、次の DLL へ ring の最新を戻す
	bool                                  m_scrubHold       = false; ///< 別窓のバーで過去フレームに静止中か
	std::size_t                           m_scrubHoldOffset = 0;     ///< 静止しているフレーム (何フレーム前か、0=最新)
	bool                                  m_publishedScrubHold = false; ///< ツール窓の snapshot に最後に書いた m_scrubHold

	// ── Listener フック (1-6) の登録先。固定長 8 本、allocation なし ──
	IFrameListener*                       m_frameListeners[8] = {};
	observe::GameMemoryRing               m_moduleInputRing;        ///< 過去フレームの InputSnapshot bytes (resim 用、同 ring を再利用)
	std::vector<std::uint8_t>             m_resimQueue;             ///< resim 開始時に ring から退避した入力列 (再生中の ring 上書きと無縁)
	std::size_t                           m_resimCursor   = 0;      ///< 次に供給する resim 入力の index
	std::size_t                           m_resimSnapSize = 0;      ///< 1 入力のバイト数 (0 = resim 非アクティブ)
	double                                m_lastAudioTimeSec = 0.0; ///< audioTime 単調非減少保証用 (R-03、backend の谷を clamp)
	std::function<bool(const char*)>      m_saveLoadOverride;       ///< replay の load 代用フック (host 内部)
	save::ISaveMirror*                    m_saveMirror = nullptr;
	save::MemoryMigrator                  m_saveMigrator;
	double                                m_playtimeSec = 0.0;
	std::uint8_t                          m_pendingSaveResult = 0;  ///< 次の snapshot の lastSaveResult (0 = 変えない)
	std::uint8_t                          m_pendingLoadResult = 0;
	bool                                  m_pendingLoadKeptSide = false;  ///< 直前のロードは GameMemory だけを書き戻した
	std::uint32_t                         m_sessionId = 0;          ///< InputSnapshot::sessionId (0 = まだ選んでいない)
	std::uint64_t                         m_soundIntentsDroppedTotal = 0;  ///< 1 フレームの上限を超えて鳴らさなかった音の数 (起動から)
	bool                                  m_startupSplashPending = false;  ///< 窓に起動の絵を出していて、まだ present していない
	void endStartupSplash() noexcept;   ///< 最初の present の後、窓の起動の絵を外す (Engine_Frame.hpp)
	std::uint8_t                          m_pendingDeleteResult = 0;  ///< 次の snapshot の lastDeleteResult (0 = 変えない)
	bool                                  m_pendingSlotList = false;  ///< 次の snapshot でスロットの一覧に答える
	std::uint32_t                         m_slotListSerial = 0;
	std::uint32_t                         m_pendingSettingsMask = 0;  ///< 次の snapshot の settingsChangedMask
	module::detail::HostEnvironmentCache  m_hostEnv;                  ///< host が渡した、この PC の持ち物の読み (v62)
	input::InputDevice                    m_inputDevice = input::InputDevice::KeyboardMouse;  ///< 最後に触った機器 (v50)
	std::uint64_t                         m_preloadFailedBase = 0;    ///< switchStage の時の読めなかった延べ数 (v50)
	std::uint32_t                         m_preloadRejected = 0;      ///< このステージで頼めなかった先読み (種類が分からない等)
	bool                                  m_moduleCinematic = false;  ///< 直前の update の cinematicActive (v50)
	std::int64_t                          m_timelineFrame = 0;        ///< カットシーンの帯の通し番号 (記録したフレームごとに 1)
	observe::TimelineSpans                m_timelineSpans;            ///< Rewind 窓のバーに出すカットシーンの帯
	std::vector<CommitListener>           m_commitListeners;        ///< ADR 0035「残す」直後に呼ぶ listener (★1-9)

	// host→DLL signal flow 用の per-frame POD scratch buffer。struct 合計が
	// ~50KB ある上、module を一切 load しない Engine instance まで肥大化させたく
	// ないので heap に (遅延) 確保する。
	std::unique_ptr<module::InputSnapshot> m_moduleInputSnapshot;
	std::unique_ptr<module::FrameIntents>  m_moduleFrameIntents;

	// Module-mode の StateStore + Inspector SharedSnapshot。DLL が host
	// object の pointer を一切持たないよう engine 所有とする。
	std::unique_ptr<bridge::StateStore>      m_moduleStateStore;
	std::unique_ptr<observe::SharedSnapshot> m_moduleInspectorSnapshot;
	std::unique_ptr<module::PublishedInspectAssets> m_inspectAssets;   ///< DLL の資産の写し (ABI v49)
	module::ModuleInspectAssetsFn            m_inspectAssetsFn = nullptr;  ///< m_inspectAssets を作った export (替わったら写し直す)
	std::uint32_t                            m_inspectAssetsGeneration = 0;  ///< asset.reloaded のたびに 1 進む (v50)
	std::uint32_t                            m_inspectAssetsPublished = 0;   ///< m_inspectAssets を写した時の generation
	std::vector<std::pair<std::uint32_t, std::uint32_t>> m_storySlots;    ///< story の資産が指す GameMemory の範囲 (offset, size)
	module::detail::StateMachineLog          m_machineLog;   ///< 状態機械の資産が指す範囲の遷移の記録
	observe::AudioLog                        m_audioLog; ///< AI 観測用 音イベントログ (/api/ai/audio)
	module::SoundIntentRouter                m_soundIntentRouter; ///< BGM 同 id 連打の冪等化 (直前 music を記憶)
	module::VisualIntentFx                   m_moduleVisualFx;    ///< fade/shake/hitstop/rumble の host 側演出状態 (kind 2-7)
	bool                                     m_rumbleSent = false; ///< 直前フレームに 0 以外の振動を送った (止めるとき 1 回だけ 0 を送るため)
	debug::ErrorBanner                       m_errorBanner;       ///< watch のビルドエラー帯 (errorBannerFile)
	debug::ToolOpenNotice                    m_toolOpenNotice;    ///< ツール窓を開けなかった時の 1 行
	module::ModuleFault                      m_moduleFault{};     ///< 直近に game が落ちた時の記録
	bool                                     m_moduleFaulted = false;  ///< true の間 game を呼ばない
	std::uint32_t                            m_moduleFaultCount = 0;
	std::filesystem::path                    m_moduleCrashReport; ///< 直近の停止で書いた報告
	std::vector<std::string>                 m_moduleFaultLines;  ///< 停止通知のカードに出す行
	render::SpriteCache                      m_spriteCache;       ///< sprite(id) 用 id→Texture キャッシュ (Screen へ resolver 注入、ABI v16)
	std::vector<sgc::Vec2f>                  m_polygonDrawScratch; ///< DrawCmd::Polygon 再生用 scratch (C2、毎フレーム vector 新規確保を回避)
	std::uint64_t                            m_spritePollCounter = 0; ///< sprite ホットリロードの poll 間引き用フレームカウンタ
	// 直近に書き出した inspector export 内容の FNV-1a hash。同一なら parse+rebuild+
	// disk-write を丸ごと省く (inspector は同じ内容を読み続けるので観測結果は不変)。
	std::uint64_t                            m_lastInspectorDigest = 0;

	// ── フレームアリーナ (2-1)。遅延確保 (EngineConfig を持たない default ctor があるため) ──
	std::unique_ptr<FrameArena>               m_frameArena;

	// ── ゴーストリプレイ (10-1)。live (m_moduleHost 系) とは完全独立の 2 本目の module。
	// hot reload / rewind ring / HTTP は付けない。
	// ── reload 直後の戻り先 (差し替え前の DLL と GameMemory)。猶予フレームの間だけ持つ。
	std::unique_ptr<module::ModuleHost>       m_rollbackHost;
	module::ModuleApi                         m_rollbackApi{};
	module::ModuleReflection                  m_rollbackReflection{};
	std::vector<std::uint8_t>                 m_rollbackMemory;
	std::uint32_t                             m_rollbackFramesLeft = 0;
	void releaseReloadRollback() noexcept;

	std::unique_ptr<module::ModuleHost>       m_ghostHost;
	module::ModuleApi                         m_ghostApi{};
	void*                                      m_ghostMemory = nullptr;
	std::uint32_t                              m_ghostMemorySize = 0;
	std::unique_ptr<module::FrameIntents>     m_ghostIntents;   ///< 使い捨て。drain しない
	std::unique_ptr<Screen>                   m_ghostRenderScreen;   ///< ghost 専用の SW ラスタライズ先 (live の Screen/pipeline と非共有)
	std::vector<std::uint8_t>                 m_ghostCompositeBuffer; ///< alpha 減衰後の RGBA8 (drawGhost 内で毎フレーム作り直す一時領域)

	// ── 分岐候補 (O4)。live の m_moduleApi を使い回すので DLL は持たない (ghost と違う点)。
	struct CandidateBranch
	{
		std::vector<std::uint8_t>             memory;          ///< live からの複製 + 上書き差分適用済み GameMemory
		std::vector<std::uint8_t>             side;            ///< 進めた後の窓口 image (窓口を持つ game だけ)
		std::unique_ptr<module::FrameIntents> intents;         ///< 使い捨て。drain しない
		std::unique_ptr<Screen>               renderScreen;    ///< 候補専用の SW ラスタライズ先
		std::vector<std::uint8_t>             compositeBuffer; ///< tint 適用後の RGBA8 一時領域
		bool                                  active = false;
	};
	std::array<CandidateBranch, kMaxCandidateBranches> m_candidateBranches;

	// game が export した inspectable だけの写し。host の節 (perf / rewind / gameMemory ...) は
	// publishToolSnapshot が書くたびに足すので、ここには入らない。
	nlohmann::json                           m_lastGameInspectables = nlohmann::json::object();
	bool                                     m_inspectorDirty = false;
	int                                      m_toolWriteAccum = 0;
	std::chrono::steady_clock::time_point    m_lastPerfTp{};
	bool                                     m_havePerfTp = false;
	float                                    m_emaFps = 0.0f;       ///< 平滑 update fps
	float                                    m_lastFrameMs = 0.0f;
	int                                      m_droppedFixedSteps = 0;   ///< 直近フレームで上限のため回せなかった固定ステップ数 (>0 = スローモーション)

	// 次の on_update 向けに queue した action event (UI の操作と host の出来事)。
	// pushModuleActionEvent は main thread 以外 (ファイル監視など) からも呼ばれるので mutex で守る。
	struct ModuleActionEventBuffer
	{
		std::mutex                                  mu;
		std::vector<std::pair<std::string, std::string>> events; // (name, payloadJson)
	};
	std::unique_ptr<ModuleActionEventBuffer> m_moduleActionEvents;
	debug::RenderDocCapture*                m_renderDoc = nullptr;
	std::unique_ptr<video::VideoHost>        m_videoHost;   ///< 動画 (ADR 0104)。features に video が無い build では作らない
};

} // namespace mitiru

// -- Detail headers (out-of-class method definitions) ----------------------
// header-only mode (MITIRU_HEADER_ONLY=1) ではここで include し、Engine.hpp を
// include する全 TU が inline 定義を得られるようにする。
// STATIC mode (MITIRU_HEADER_ONLY 未定義) では detail header を src/core/Engine.cpp
// 内で 1 度だけ compile する。ここで include すると ODR 違反になる。
#if defined(MITIRU_HEADER_ONLY)
#include <mitiru/core/detail/Engine_Accessors.hpp>
#include <mitiru/core/detail/Engine_Audio.hpp>
#include <mitiru/core/detail/Engine_Save.hpp>
#include <mitiru/core/detail/Engine_Init_Font.hpp>
#include <mitiru/core/detail/Engine_Init_Input.hpp>
#include <mitiru/core/detail/Engine_Init_Lifecycle.hpp>
#include <mitiru/core/detail/Engine_Init_Pipeline.hpp>
#include <mitiru/core/detail/Engine_Window.hpp>
#include <mitiru/core/detail/Engine_InputShaping.hpp>
#include <mitiru/core/detail/Engine_Snapshot.hpp>
#include <mitiru/core/detail/Engine_AutoTest.hpp>
#include <mitiru/core/detail/Engine_Http.hpp>
#include <mitiru/core/detail/Engine_Run.hpp>
#include <mitiru/core/detail/Engine_Frame.hpp>
#include <mitiru/core/detail/Engine_Streaming.hpp>
#include <mitiru/core/detail/Engine_RmlUi.hpp>
#include <mitiru/core/detail/Engine_ColorFilter.hpp>
// Module loader detail (loadModule / unloadModule / reloadModule / runModule)。
// Windows では <windows.h> を持ち込む ModuleHost.hpp を引き込むため、macro 汚染を
// この include の transitive set に閉じ込めるよう最後に置く。
#include <mitiru/core/detail/Engine_Module.hpp>
#endif // MITIRU_HEADER_ONLY
