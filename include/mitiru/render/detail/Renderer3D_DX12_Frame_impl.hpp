#pragma once

/// @file Renderer3D_DX12_Frame_impl.hpp
/// @brief Renderer3D_DX12 のフレーム描画・状態設定の実装本体（Renderer3D_DX12.hpp から機械的分割）

#include <mitiru/render/Renderer3D_DX12.hpp>

#ifdef _WIN32

namespace mitiru::render
{

/// @brief フレーム開始処理
/// @param clearColor バックバッファのクリア色
inline void Renderer3D_DX12::beginFrame(const sgc::Colorf& clearColor)
{
	MITIRU_ZONE_NAMED("Render::Dx12::BeginFrame");
	discardDrawRun();   // 前のフレームが endFrame まで進まなかった時の溜め (この時点のコマンドリストは閉じている)
	if (!m_initialized)
	{
		return;
	}
	// device が lost ならフレーム頭のフェンス待ちは済んでいない。GPU が読み残している
	// アロケータを Reset しないよう、このフレームは何も記録しない (#75)
	if (m_device == nullptr || m_device->isDeviceLost())
	{
		return;
	}

	{
		MITIRU_ZONE_NAMED("R3D::begin.prelude");
		applyPendingNeeds();
		applyRequestedQuality();
		(void)refreshDescriptorTables(dx12::RefreshPhase::FrameHead);
	}
	++m_frameCounter;

	m_drawCallCount = 0;
	m_runMerged = 0;
	m_culledCount = 0;
	m_occludedCount = 0;
	m_frameActive = true;
	m_transparentCommands.clear();
	m_waterQueue.clear();
	m_skyboxDrawnThisFrame = false;
	m_skinnedPoolCursor = 0;  // スキン描画 pool を巻き戻す
	{
		MITIRU_ZONE_NAMED("R3D::begin.collect");
		collectRetiredGameMeshes();
		collectRetiredModels();
		collectRetiredViews();
	}
	m_shadowCasterEnabled = true;
	m_outlineCasterEnabled = true;
	beginFrameOccluderFade();
	beginFrameToonStyle();
	beginFrameUserMaterial();
	beginFrameLightLayers();
	// 前フレームの shadow casters をスナップショットとして残し、当フレームの描画分をクリアする。
	// 入れ替えるので、両方の vector が前のフレームの容量を持ち越し、毎フレーム伸ばし直さない
	std::swap(m_shadowCommandsPrev, m_shadowCommands);
	m_shadowCommands.clear();
	std::swap(m_shadowInstancesPrev, m_shadowInstances);
	m_shadowInstances.clear();
	m_mainShadowPending = false;
	m_cameraSetInLastFrame = m_cameraSetInFrame;
	m_cameraSetInFrame = false;

	// windowless (G2) では m_device->getSwapChain() が null になる。フレーム番号も
	// バックバッファ取得も m_device 経由にすることで、以降はスワップチェーンの
	// 有無を意識せず同じコードパスで描ける。
	const uint32_t frameIndex = m_device->currentFrameIndex();
	m_frameCursor = frameIndex;   // clod パスの upload ring 用
	m_passTimeline.beginFrame(frameIndex);   // 最初のしるしより先に、このフレームのスロットへ切り替える
	{
		MITIRU_ZONE_NAMED("R3D::begin.temporal");
		beginTemporalFrame(frameIndex);
		clearTrails();
	}

	// このスロットのオクルージョン resolve 読み戻しを消費する。
	// Dx12Device::beginFrame() がこのスロットの GPU 完了をフェンス待機
	// 済みのため、追加の同期なしで安全に Map できる。
	consumeOcclusionReadback(frameIndex);
	consumeAutoExposureReadback(frameIndex);

	{
		MITIRU_ZONE_NAMED("R3D::begin.tables");
		// GPU は前フレームの ring を読み終えているので reset してよい
		m_uploadRing.beginFrame(frameIndex);
		// SRV の cursor を自 frame の partition の先頭へ置く (in-flight の前フレーム分の descriptor を上書きしない)
		beginFrameMaterialTables(frameIndex);
		// 前のフレームの局所光と描いた物は DDGI のレイの場面になるので、空にする前に移す
		beginFrameDynamicGi();
		beginFrameLocalLights();
		// N フレームのあいだ参照されていない mesh VB/IB を解放する
		evictStaleMeshBuffers();
	}

	/// Dx12Device::beginFrame() がすでにフェンス待機を済ませている。
	/// GPU 完了後に前フレームの一時リソースを解放する
	m_perFrameTempResources[frameIndex].clear();

	/// コマンドアロケータをリセットする
	HRESULT hr = S_OK;
	{
		MITIRU_ZONE_NAMED("R3D::begin.reset");
		hr = m_commandAllocators[frameIndex]->Reset();
		if (FAILED(hr))
		{
			return;
		}

		/// コマンドリストをリセットし、メイン PSO をバインドする
		hr = m_graphicsCmdList->Reset(
			m_commandAllocators[frameIndex].Get(),
			m_mainPSO.Get());
		if (FAILED(hr))
		{
			return;
		}
	}
	{
		MITIRU_ZONE_NAMED("R3D::begin.decalsStreaming");
		// デカールのビット集合を写す命令と VFX テクスチャの転送を、最初の描画より前に置く
		beginFrameDecals();
		beginFrameStreaming();
		uploadLightingBakeIfPending();
		// 影のマップが無い場所の代わりに場面の表が使う白。どの描画よりも前に作り、モデルを読んだ時に持ち越さない
		ensureDefaultWhiteTexture();
	}

	/// バックバッファを取得する (存在確認のみ)。
	/// Present↔RenderTarget の遷移は Dx12Device::beginFrame/endFrame が一元管理する。
	/// ここで再度 Present→RenderTarget バリアを張ると、同じ backbuffer に二重の遷移が
	/// 記録され (device がフレーム頭で既に RENDER_TARGET にしている)、debug layer が
	/// コマンドリストを丸ごと破棄して clear 色しか出なくなる。3D の描画は、すでに
	/// RENDER_TARGET 状態のバックバッファへ resolve/tonemap/overlay するだけでよい。
	auto* backBuffer = m_device->currentBackBuffer();
	if (!backBuffer)
	{
		return;
	}

	markPass3D(dx12::Pass3D::Begin);
	m_frameTimer.beginFrame(frameIndex);
	m_frameTimer.begin(m_graphicsCmdList.Get(), kFrameTimerMain);

	// 動く光の GI。このフレームの描画が引く格子を、最初の描画より前に更新する
	markPass3D(dx12::Pass3D::DynamicGi);
	{
		MITIRU_ZONE_NAMED("R3D::begin.dgi");
		updateDynamicGi();
	}

	/// 影の深度は endFrame で別のリストに焼き、ここでは描画が読む CbShadow だけを決める。
	/// カスケードはカメラの視錐台に合わせるので、カメラを beginFrame の後で決める呼び手 (Screen) には
	/// setCamera まで待って決める
	if (m_cameraSetInLastFrame) { m_mainShadowPending = true; }
	else { MITIRU_ZONE_NAMED("R3D::begin.shadowCb"); prepareMainShadowCb(); }

	/// メインパスは 4x MSAA color + 4x MSAA normal + 4x MSAA depth に描画する (ENG-105 v2)。
	/// outline / FXAA / overlay2D の前に ResolveSubresource で backbuffer へ書き込む。
	/// HDR は線形なので、書いた clear 色を線形にして塗る。backbuffer は Resolve が上書きするのでクリアしない
	markPass3D(dx12::Pass3D::Opaque);
	MITIRU_ZONE_NAMED("R3D::begin.clears");
	const sgc::Colorf clearLinear = linearColor(clearColor);
	const float cc[4] = {clearLinear.r, clearLinear.g, clearLinear.b, clearLinear.a};
	m_graphicsCmdList->ClearRenderTargetView(m_msaaColorRtvHeap->GetCPUDescriptorHandleForHeapStart(), cc, 0, nullptr);
	m_graphicsCmdList->ClearDepthStencilView(m_dsvHeap->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0,
	                                         0, nullptr);
	const float normalClear[4] = {0.5f, 0.5f, 0.5f, 0.0f};
	m_graphicsCmdList->ClearRenderTargetView(m_normalRTVHeap->GetCPUDescriptorHandleForHeapStart(), normalClear, 0, nullptr);
	bindMainPassTargets();
}

/// @brief メインパスの描画先・viewport・ルートシグネチャを張る (beginFrame から)
inline void Renderer3D_DX12::bindMainPassTargets()
{
	auto msaaColorRtv  = m_msaaColorRtvHeap->GetCPUDescriptorHandleForHeapStart();
	auto normalRtvHandle = m_normalRTVHeap->GetCPUDescriptorHandleForHeapStart();
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandles[2] = { msaaColorRtv, normalRtvHandle };
	auto dsvHandle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
	m_graphicsCmdList->OMSetRenderTargets(2, rtvHandles, FALSE, &dsvHandle);

	D3D12_VIEWPORT viewport = {};
	viewport.Width = m_config.viewportWidth;
	viewport.Height = m_config.viewportHeight;
	viewport.MaxDepth = 1.0f;
	m_graphicsCmdList->RSSetViewports(1, &viewport);
	const D3D12_RECT scissor = {0, 0, static_cast<LONG>(m_config.viewportWidth), static_cast<LONG>(m_config.viewportHeight)};
	m_graphicsCmdList->RSSetScissorRects(1, &scissor);

	m_graphicsCmdList->SetGraphicsRootSignature(m_rootSignature.Get());
	m_graphicsCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_graphicsCmdList->SetPipelineState(
		(m_outlineMode == OutlineMode::Fresnel && m_fresnelMainPSO) ? m_fresnelMainPSO.Get() : m_mainPSO.Get());
}

/// @brief setCamera から。待たせていた主ビューの CbShadow を、このフレームのカメラで決める
inline void Renderer3D_DX12::preparePendingShadowCb()
{
	if (!m_mainShadowPending) { return; }
	m_mainShadowPending = false;
	prepareMainShadowCb();
	// パスごとの GPU 時間はしるしの番号順に区切るので、影のしるしの後でメインパスのしるしを打ち直す
	markPass3D(dx12::Pass3D::Opaque);
}

/// @brief カメラを設定する
/// @param camera 3D カメラ
inline void Renderer3D_DX12::setCamera(const Camera3D& requested)
{
	flushDrawRun();
	// 揺れは目と注視点を画面の右・上へ平行移動して作る。射影をずらすと、射影から位置を戻す
	// SSAO / DOF / clod の各経路で食い違うが、カメラごと動かせば全経路で同じように絵が揺れる
	Camera3D camera = requested;
	if (m_cameraShakeX != 0.0f || m_cameraShakeY != 0.0f)
	{
		const sgc::Vec3f eye = requested.position();
		const sgc::Vec3f tgt = requested.target();
		const sgc::Vec3f f = (tgt - eye).normalized();
		const sgc::Vec3f r = f.cross(requested.up()).normalized();
		const sgc::Vec3f u = r.cross(f);
		// 注視点の距離で画面 1 枚ぶんの高さ。絵を +x へ動かすにはカメラを -x へ動かす
		const float viewH = 2.0f * (tgt - eye).length() * std::tan(requested.fov() * 0.5f);
		const float viewW = viewH * requested.aspectRatio();
		const sgc::Vec3f shift = r * (-m_cameraShakeX * viewW) + u * (m_cameraShakeY * viewH);
		camera = Camera3D(eye + shift, tgt + shift, requested.up(), requested.fov(),
		                  requested.aspectRatio(), requested.nearClip(), requested.farClip());
	}

	// sgc の行列を経由せず、glm で直接計算する（行列規約の不整合を避けるため）
	m_viewMatrix = lookAt(camera.position(), camera.target(), camera.up());
	setTemporalCamera(perspective(camera.fov(), camera.aspectRatio(),
		camera.nearClip(), camera.farClip()));
	m_cameraPosition = camera.position();
	m_clodCamera = camera;   // clod パスは自前の行列規約で再構成する
	// カリング判定は描画用の射影と切り離し、camera 自身の GL 規約の
	// viewProjectionMatrix() から視錐台を作る（Frustum::extractFromCamera 参照）。
	m_frustum.extractFromCamera(camera);
	if (m_frameActive && m_activeView == nullptr)
	{
		m_cameraSetInFrame = true;
		preparePendingShadowCb();
	}
}

/// @brief メッシュを描画する
inline void Renderer3D_DX12::drawMesh(const Mesh& mesh,
                                      const sgc::Mat4f& worldTransform,
                                      const Material& material)
{
	drawMeshEx(mesh, worldTransform, material, nullptr, DrawTint{}, true);
}

/// @brief 視錐台・オクルージョンで落とすか (落とした数も数える)
inline bool Renderer3D_DX12::cullMesh(const Mesh& mesh, const sgc::Mat4f& world)
{
	if (m_frustumCullingEnabled && !m_frustum.isMeshVisible(mesh.localAABB(), world))
	{
		++m_culledCount;
		return true;
	}
	// オクルージョンの深度は主ビューのカメラのもの。副ビューでは視錐台だけで落とす
	if (m_activeView == nullptr && m_occlusionCullingEnabled && m_occlusionCuller.hasDepth() &&
	    m_occlusionCuller.isOccluded(worldOcclusionAABB(mesh.localAABB(), world), occlusionViewProj().data()))
	{
		++m_occludedCount;
		return true;
	}
	return false;
}

/// @brief skybox が必要なら最初の不透明 draw の前に描く (GPU リソースは recording 中のここで遅延構築する)
inline void Renderer3D_DX12::drawSkyboxBeforeFirstDraw()
{
	if (m_skyboxEnabled && !m_skyboxDrawnThisFrame && skyboxPresent())
	{
		ensureSkyboxPipelineDx12();
		ensureSkyboxTextureDx12();
		drawSkyboxIfNeededDx12();
	}
}

/// @brief メッシュの VB/IB を張って描く (インデックスが無ければ頂点だけ)
inline bool Renderer3D_DX12::drawMeshBuffers(const Mesh& mesh)
{
	const bool gpuOnly = mesh.isGpuOnly();
	const UINT vbSize = static_cast<UINT>(mesh.vertexCount() * sizeof(Vertex3D));
	auto* vb = gpuOnly ? boundGpuBuffer(m_meshVBCache, mesh)
	                   : acquireMeshBuffer(m_meshVBCache, mesh, mesh.vertices().data(), vbSize);
	if (!vb) { return false; }
	const auto indexCount = static_cast<UINT>(mesh.indexCount());
	ID3D12Resource* ib = nullptr;
	if (indexCount != 0)
	{
		const UINT ibSize = indexCount * static_cast<UINT>(sizeof(uint32_t));
		ib = gpuOnly ? boundGpuBuffer(m_meshIBCache, mesh)
		             : acquireMeshBuffer(m_meshIBCache, mesh, mesh.indices().data(), ibSize);
		if (!ib) { return false; }
	}
	drawBuffersRaw(vb, ib, static_cast<UINT>(mesh.vertexCount()), indexCount, tangentBufferOrNull(mesh));
	return true;
}

/// @brief mesh に結び付いた接線のバッファ (GPU スキニングの出力)。無ければ nullptr で、PS は画面の微分から接空間を組む
inline ID3D12Resource* Renderer3D_DX12::tangentBufferOrNull(const Mesh& mesh)
{
	const auto it = m_meshTangentCache.find(static_cast<const void*>(&mesh));
	if (it == m_meshTangentCache.end() || it->second.revision != mesh.revision()) { return nullptr; }
	it->second.lastUsedFrame = m_frameCounter;
	return it->second.resource.Get();
}

/// @brief 張る物が決まった VB/IB を張って 1 回描く。ひと続きの描画 (DX12DrawRun.hpp) は Mesh を flush まで持たないので、この形で描く
/// @param tangentVb 頂点ごとの接線 (float4)。nullptr なら slot 1 を外し、VS は 0 を読む
inline void Renderer3D_DX12::drawBuffersRaw(ID3D12Resource* vb, ID3D12Resource* ib, UINT vertexCount, UINT indexCount, ID3D12Resource* tangentVb)
{
	const D3D12_VERTEX_BUFFER_VIEW views[2] = {
		{vb->GetGPUVirtualAddress(), vertexCount * static_cast<UINT>(sizeof(Vertex3D)), sizeof(Vertex3D)},
		{tangentVb ? tangentVb->GetGPUVirtualAddress() : 0, tangentVb ? vertexCount * static_cast<UINT>(sizeof(float) * 4) : 0,
		 static_cast<UINT>(sizeof(float) * 4)},
	};
	m_graphicsCmdList->IASetVertexBuffers(0, 2, views);
	if (indexCount == 0)
	{
		m_graphicsCmdList->DrawInstanced(vertexCount, 1, 0, 0);
		return;
	}
	D3D12_INDEX_BUFFER_VIEW ibv = {};
	ibv.BufferLocation = ib->GetGPUVirtualAddress();
	ibv.SizeInBytes = indexCount * static_cast<UINT>(sizeof(uint32_t));
	ibv.Format = DXGI_FORMAT_R32_UINT;
	m_graphicsCmdList->IASetIndexBuffer(&ibv);
	m_graphicsCmdList->DrawIndexedInstanced(indexCount, 1, 0, 0, 0);
}

/// @brief 材質のマップと色の調整つきでメッシュを描く (drawMesh・glTF モデルの共通の入口)
/// @param mergeable drawMesh / drawMeshTinted からの呼び出し。連続した同じ見た目の描画を 1 回の instanced draw にまとめてよい (DX12DrawRun.hpp)
inline void Renderer3D_DX12::drawMeshExImpl(const Mesh& mesh, const sgc::Mat4f& worldTransform, const Material& material,
                                            const MaterialMaps* maps, const DrawTint& tint, bool mergeable)
{
	MITIRU_ZONE_NAMED("Draw::drawMeshEx");
	if (!m_initialized || !m_graphicsCmdList || mesh.vertexCount() == 0) { return; }
	if (mergeable && canJoinDrawRun(mesh, material, maps, tint))
	{
		ensureInstancedPipelineDx12();
		// この陰影の instanced PSO が作れない時は、Toon の絵に落とさず今までの経路で描く
		if (!m_instancedPipelineFailedDx12 && instancedMainPsoOrNull(material.doubleSided) != nullptr)
		{
			joinDrawRun(mesh, worldTransform, material, tint);
			return;
		}
	}
	flushDrawRun();   // 溜めた描画は、この描画の記録より先に描く
	/// 半透明は即時描画せず、不透明の後に OIT パスへ回す (順序非依存)。
	/// glTF が Blend を宣言していれば拡散色が不透明でも半透明として扱う。
	/// Mask は抜き (PS の clip) なので不透明パスのまま。
	const float alpha = material.diffuse.a * tint.mul[3];
	const bool wantsBlend = (material.alphaMode == Material::AlphaMode::Blend) ||
	                        (material.alphaMode != Material::AlphaMode::Mask && alpha < 1.0f);
	bool culled = false;
	{
		MITIRU_ZONE_NAMED("Draw::cull");
		culled = cullMesh(mesh, worldTransform);
	}
	// 新体制で oit を宣言していなければ OIT の PSO が無く、半透明も不透明と同じ経路で描く。使われたので 1 回だけ知らせる
	if (wantsBlend) { features::use(features::Feature::Oit); }
	if (wantsBlend && !m_oitTransparentPSO) { features::note(features::Feature::Oit); }
	const bool transparent = wantsBlend && m_oitTransparentPSO;
	{
		MITIRU_ZONE_NAMED("Draw::record");
		recordMotionDraw(mesh, worldTransform, !culled && !transparent);
		// DDGI の場面と影の caster は視錐台で落とす前に残す。画面の外の壁も光を遮り、影を画面の中へ落とす
		if (m_ddgiRecording && !wantsBlend) { recordDdgiCaster(mesh, worldTransform, drawBaseColor(material, maps, tint), material.doubleSided); }
		if (!transparent) { recordMeshShadowCaster(mesh, worldTransform); }
	}
	if (culled) { return; }
	if (!transparent) { recordFadeTargetDraw(mesh, worldTransform); }
	drawSkyboxBeforeFirstDraw();

	if (wantsBlend && m_oitTransparentPSO)
	{
		m_transparentCommands.push_back({&mesh, worldTransform, material, maps, tint, currentPass(), m_drawLightLayers});
		return;
	}
	issueMeshDraw(mesh, worldTransform, material, maps, tint);
}

/// @brief 不透明のメッシュ 1 個を、PSO・root 引数・VB/IB を張って 1 回の draw で描く
inline void Renderer3D_DX12::issueMeshDraw(const Mesh& mesh, const sgc::Mat4f& worldTransform, const Material& material,
                                           const MaterialMaps* maps, const DrawTint& tint)
{
	// 背景を読む材質と、afterBackground の材質は、場面の色を写した後に描く (DX12MaterialBackground.hpp)
	if (activeUserMaterialQueuesDraw())
	{
		queueBackgroundDraw(mesh, worldTransform, material, maps, tint);
		return;
	}
	{
		MITIRU_ZONE_NAMED("Draw::pso");
		if (auto* pso = selectMainPSO(material.doubleSided))
		{
			m_graphicsCmdList->SetPipelineState(pso);
		}
	}
	bool bound = false;
	{
		MITIRU_ZONE_NAMED("Draw::bind");
		bound = bindForwardDraw(worldTransform, material, maps, tint);
	}
	MITIRU_ZONE_NAMED("Draw::buffers");
	if (!bound || !drawMeshBuffers(mesh)) { return; }
	++m_drawCallCount;
}

/// @brief 半透明メッシュ 1 個を accum/reveal へ記録する (PSO は呼び出し側が設定済み)。
/// @details 不透明と同じ root 引数と VB/IB を使い、PSO だけ透明用。
inline void Renderer3D_DX12::recordTransparentMesh(const TransparentDraw& draw)
{
	if (draw.mesh->vertexCount() == 0) { return; }
	const std::uint32_t savedLayers = m_drawLightLayers;
	m_drawLightLayers = draw.layers;   // 積んだ時の物のレイヤーで定数を組む
	const bool bound = bindForwardDraw(draw.world, draw.material, draw.maps, draw.tint);
	m_drawLightLayers = savedLayers;
	if (!bound || !drawMeshBuffers(*draw.mesh)) { return; }
	++m_drawCallCount;
}

/// @brief 半透明 OIT パス。今のビューに溜めた透明メッシュを accum/reveal へ蓄積し MSAA color へ合成する。
inline void Renderer3D_DX12::renderTransparentPass(D3D12_CPU_DESCRIPTOR_HANDLE msaaColorRtv,
                                                   D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	const int pass = currentPass();
	dx12::WeightedBlendedOIT* oit = currentOit();
	if (oit == nullptr || !hasTransparentFor(pass)) { return; }
	// accum=0 / reveal=1 にクリアし、accum+reveal+(読み取り専用 depth) を bind する。
	oit->beginAccumulate(m_graphicsCmdList.Get(), &dsv);

	D3D12_VIEWPORT vp = {};
	vp.Width = m_config.viewportWidth;
	vp.Height = m_config.viewportHeight;
	vp.MaxDepth = 1.0f;
	m_graphicsCmdList->RSSetViewports(1, &vp);
	D3D12_RECT sc = {0, 0, static_cast<LONG>(m_config.viewportWidth),
	                       static_cast<LONG>(m_config.viewportHeight)};
	m_graphicsCmdList->RSSetScissorRects(1, &sc);

	m_graphicsCmdList->SetGraphicsRootSignature(m_rootSignature.Get());
	m_graphicsCmdList->SetPipelineState(m_oitTransparentPSO.Get());
	m_graphicsCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	for (const auto& cmd : m_transparentCommands)
	{
		if (cmd.pass == pass) { recordTransparentMesh(cmd); }
	}

	// accum/reveal を resolve して MSAA color (HDR) へ over 合成する。
	oit->composite(m_graphicsCmdList.Get(), msaaColorRtv);
}

inline bool Renderer3D_DX12::hasTransparentFor(int pass) const noexcept
{
	return std::any_of(m_transparentCommands.begin(), m_transparentCommands.end(),
	                   [pass](const TransparentDraw& d) { return d.pass == pass; });
}

/// @brief フレーム終了処理（アウトラインパス + バリア + コマンド実行）
inline void Renderer3D_DX12::endFrame()
{
	MITIRU_ZONE_NAMED("Render::Dx12::EndFrame");
	if (!m_initialized || !m_graphicsCmdList || m_device == nullptr || m_device->isDeviceLost())
	{
		return;
	}
	flushDrawRun();   // 溜めている描画を、後の全てのパスより先に描く
	m_drawLightLayers = 0;   // この先に endFrame が描く物 (水、半透明の合成など) は、ゲームが最後に宣言したレイヤーを引き継がない

	if (m_activeView != nullptr)
	{
		debug::verboseOnce("dx12.view.unclosed",
		                "endView3D を呼ばずにフレームが終わったので、副ビューをここで閉じます。beginView3D と endView3D を対で呼んでください。");
		endView();
	}
	// このフレームの局所光が出そろったので、froxel への割り当てを補助リストに積む (finalizeFrame でメインより先に流す)
	recordClusterBuild();
	// 描いた物の形も出そろったので、影の深度を補助リストに積む (影を落とすスポットは recordClusterBuild が選ぶ)
	recordShadowDepthPasses();
	finalizeDecals();
	const bool mainQueued = mainViewQueuedWork();

	// clod 世界ジオメトリ: offscreen に描いて depth-tested inject で
	// MSAA HDR + depth へ合成する (以降の OIT / resolve はこの上に重なる)。
	markPass3D(dx12::Pass3D::Clod);
	renderClodPass();

#ifdef MITIRU_HAS_MAKINA
	// Makina の CSG ソリッド: MSAA HDR + depth へ直接レイマーチする。clod と同じく
	// 不透明の一部なので OIT より前。深度を書くので、後続の半透明は正しく隠れる。
	renderCsgPass();
#endif
	// 隠れた的の影絵は、的を隠しうる不透明の物 (前方・clod・CSG) が出そろった後に塗る
	drawOccluderSilhouettes();

	// 空 (主パスの空いた所)・空気遠近の froxel・体積フォグの compute。半透明は空の上に重なる
	markPass3D(dx12::Pass3D::Sky);
	drawAtmospherePasses();
	// 水面: 不透明と空を描き終えた色と深度を読むので、空の後・半透明の前 (しるしは空の区間に含める)
	renderWaterPass();
	// 背景を読む材質: 水面まで描いた色を写して、その後に描く。半透明はこの上に重なる
	renderBackgroundMaterialPass();

	// 半透明 OIT: 不透明 (MSAA color + depth) の後、resolve/tonemap の前に HDR で合成する。
	markPass3D(dx12::Pass3D::Transparent);
	if (m_oitTransparentPSO && m_msaaColorRtvHeap && m_dsvHeap)
	{
		renderTransparentPass(
			m_msaaColorRtvHeap->GetCPUDescriptorHandleForHeapStart(),
			m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
	}
#if defined(MITIRU_HAS_EFFEKSEER)
	// Effekseer: 半透明の後・resolve の前。深度で隠れ、HDR のまま tonemap される
	renderEffekseerPass();
#endif
	// FSR の間だけ: 1 標本の深度と半透明・エフェクトの反応マスク。剣筋と粒はこの後で自分の被覆を反応マスクへ足す
	markPass3D(dx12::Pass3D::UpscaleInputs);
	timePostPass(PostGpuPass::UpscaleInputs, [this] { drawFsrInputs(); drawEffekseerReactive(); });
	markPass3D(dx12::Pass3D::Trails);
	timePostPass(PostGpuPass::Trails, [this] { drawTrailPass(); });
	timePostPass(PostGpuPass::Particles, [this] { drawParticlePass(); });
	// 副ビューの仕上げ。主ビューの粒が進んだ後なので、同じ粒を同じ姿で描ける
	finishViews();
	clearFrameQueues();
	m_mainPostSkipped = mainViewHidden(mainQueued);
	if (m_mainPostSkipped)
	{
		resetMainTemporalHistory();
		recordOcclusionReadbackIfDue();
	}
	else
	{
		drawMainPostPasses();
	}
	/// 副ビューの貼り付け (分割画面・小窓)。出力の大きさで、後処理の後・HUD の前
	drawViewComposites();

	/// ニューラル現像 (M3): 現像済み 2D 画像をバックバッファへ全画面 α 合成する
	/// (FXAA 後・overlay2D 前 = HUD は 2D 絵の上に残る)。strength=0 のとき no-op。
	markPass3D(dx12::Pass3D::StyleLive2DNeural);
	blitStyleDx12();

	/// Live2D (自前 D3D12 レンダラ): tonemap 後の backbuffer へ 2D オーバーレイ描画。
	/// (HUD overlay より前 = HUD は Live2D の上に残る)。要求が無ければ no-op。
	drawLive2DDx12();

	/// DirectML in-pipeline ニューラル後処理: backbuffer を CPU 往復なしで推論加工。
	/// (Live2D の後・HUD overlay の前 = HUD は加工されない)。無効なら no-op。
	neuralFxTickDx12();

	/// ニューラル・リライティング (Live2D の後・HUD overlay の前)。無効なら no-op。
	relightTickDx12();

	// HUD/2D は Engine が finalizeFrame 後に Screen::present3DOverlay() で描く。
#ifdef MITIRU_ZONE_ACCUM
	debug::zoneaccum::passClock().end();
#endif
	m_passTimeline.endFrame(m_graphicsCmdList.Get());
	m_frameTimer.end(m_graphicsCmdList.Get(), kFrameTimerMain);

	// ここではコマンドリストを閉じず、finalizeFrame() で閉じる。
	// Engine 経由で使われない場合（単体テスト等）に備えて m_needsFinalize フラグで制御する。
	m_needsFinalize = true;
}

/// @brief 主ビューの動きベクトルから当たった瞬間の演出まで。副ビューの貼り付けの前に呼ぶ
inline void Renderer3D_DX12::drawMainPostPasses()
{
	/// 動きベクトル: TAA か動きのぼけが有効なときだけ。深度は主パスの DEPTH_WRITE のまま受け取って返す
	markPass3D(dx12::Pass3D::Velocity);
	timePostPass(PostGpuPass::Velocity, [this] { drawVelocityPasses(); });

	/// MSAA color RT (FP16) を HDR intermediate に Resolve し、
	/// tonemap PS で backbuffer (LDR R8G8B8A8) に書き出す (ENG-105 v2 + ENG-106)。
	/// 以降の outline post-process / FXAA / overlay2D は LDR backbuffer
	/// を前提に動く。tonemap 失敗時 (PSO 未生成) はフォールバックで
	/// HDR intermediate を backbuffer に CopyResource したいところだが
	/// フォーマット不一致のため不可 → tonemap PSO 生成失敗時は黒画面。
	/// SSAO (v40): 深度と法線 RT から遮蔽率を作り、tonemap が HDR 色に掛ける。
	/// 深度が DEPTH_WRITE・法線が RENDER_TARGET の位置 (outline パスと同じ前提) で呼ぶ
	markPass3D(dx12::Pass3D::Ssao);
	timePostPass(PostGpuPass::AmbientOcclusion, [this] { drawAmbientOcclusionPasses(); });
	drawContactShadowPass();
	markPass3D(dx12::Pass3D::MsaaResolve);
	resolveMSAAColorToHDR();
	markPass3D(dx12::Pass3D::AerialFog);
	timePostPass(PostGpuPass::AerialComposite, [this] { drawAerialFogComposite(); });
	/// 画面の反射が次のフレームで辿る HZB と色の mip (空気遠近まで済んだ HDR から)
	markPass3D(dx12::Pass3D::Reflections);
	timePostPass(PostGpuPass::Reflections, [this] { buildSsrHistory(); });
	/// bloom (v41): resolve 済み HDR から明部を落として戻し、tonemap が t2 で読んで露出の前に足す
	markPass3D(dx12::Pass3D::Bloom);
	drawBloomPasses();
	drawAutoExposurePass();
	markPass3D(dx12::Pass3D::Tonemap);
	applyTonemap();

	/// ポストプロセスのアウトラインパス（深度エッジ検出）
	markPass3D(dx12::Pass3D::Outline);
	timePostPass(PostGpuPass::Outline, [this] { drawOutlinePasses(); });

	recordOcclusionReadbackIfDue();

	/// 被写界深度 (v44)。深度を読むので、outline とオクルージョンが深度を DEPTH_WRITE に戻した後に置く
	markPass3D(dx12::Pass3D::DepthOfField);
	drawDofPass();

	/// AA (FXAA か TAA、ENG-104) と動きのぼけ。outline までの 3D シーン色に掛ける。
	/// renderOverlay2D() より「前」に実行し、HUD/UI text にぼけが
	/// かからないようにする (2D 文字は pixel-perfect なまま残す)。
	markPass3D(dx12::Pass3D::AntiAliasing);
	timePostPass(PostGpuPass::AntiAliasing, [this] { drawAntiAliasingPass(); });
	markPass3D(dx12::Pass3D::MotionBlur);
	timePostPass(PostGpuPass::MotionBlur, [this] { drawMotionBlurPass(); });
	/// 内部解像度で描いている間は、動きのぼけまでを済ませた絵を TAAU で出力の大きさへ戻す
	markPass3D(dx12::Pass3D::Upscale);
	timePostPass(PostGpuPass::Upscale, [this] { drawUpscalePass(); });
	/// 色の仕上げ (LUT・ビネット・グレイン)。AA とアップスケールの後・当たりの演出と HUD の前。宣言の無いゲームは何もしない
	markPass3D(dx12::Pass3D::ColorFinish);
	// 使わないフレームは GPU のタイムスタンプも打たない (空のパスに 2 回打つと 0.01 ms の固定費になる)
	if (colorFinishWanted()) { timePostPass(PostGpuPass::ColorFinish, [this] { drawColorFinishPass(); }); }
	/// 当たった瞬間の演出。出力の大きさで、TAA・FSR の履歴の後・HUD の前
	/// 止め絵は当たりの演出 (白飛び) より先。白飛びは止め絵の上にも掛かる
	timePostPass(PostGpuPass::ImpactFrame, [this] { drawImpactFramePass(); });
	timePostPass(PostGpuPass::HitFeel, [this] { drawHitFeelPass(); });
}

/// @brief オクルージョン深度 resolve（`kOcclusionUpdateInterval` フレームに 1 回だけ）。
/// アウトラインパスと同じく深度を DEPTH_WRITE→PIXEL_SHADER_RESOURCE→DEPTH_WRITE
/// で往復するため、深度が DEPTH_WRITE に戻っている位置で呼ぶ。
inline void Renderer3D_DX12::recordOcclusionReadbackIfDue()
{
	markPass3D(dx12::Pass3D::OcclusionReadback);
	if (!m_occlusionCullingEnabled) { return; }
	++m_occlusionFrameCounter;
	if (m_occlusionFrameCounter % kOcclusionUpdateInterval == 0) { recordOcclusionResolvePass(); }
}

/// @brief clod、CSG、Effekseer は描画の数に入らないので、主ビューに積んだかを別に見る
inline bool Renderer3D_DX12::mainViewQueuedWork() const
{
	bool queued = m_clod.hasWork();
#ifdef MITIRU_HAS_MAKINA
	queued = queued || !m_csgQueue.empty();
#endif
#if defined(MITIRU_HAS_EFFEKSEER)
	queued = queued || m_effekseerQueued;
#endif
	return queued;
}

#ifdef MITIRU_HAS_MAKINA
inline void Renderer3D_DX12::renderCsgPass()
{
	if (m_csgQueue.empty())
	{
		return;
	}
	MITIRU_ZONE_NAMED("Render::Dx12::CsgPass");
	auto* cmd = m_graphicsCmdList.Get();
	if (cmd == nullptr || !m_msaaColorRtvHeap || !m_dsvHeap)
	{
		m_csgQueue.clear();
		return;
	}

	// パスは自分の PSO とシザーを持つが、ターゲットの束縛は呼び出し側が行う
	// (CsgRenderPass::draw の契約)。OIT と同じ MSAA HDR + depth に書く。
	const D3D12_CPU_DESCRIPTOR_HANDLE rtv =
		m_msaaColorRtvHeap->GetCPUDescriptorHandleForHeapStart();
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
	cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

	D3D12_VIEWPORT vp = {};
	vp.Width = m_config.viewportWidth;
	vp.Height = m_config.viewportHeight;
	vp.MaxDepth = 1.0f;
	cmd->RSSetViewports(1, &vp);

	const sgc::Vec3f lightDir = m_light.direction;

	for (const QueuedSolid& q : m_csgQueue)
	{
		CsgEntry& entry = m_csgCache[q.manifest];
		if (entry.failed)
		{
			continue;
		}
		if (!entry.pass.ready())
		{
			// 初回だけ読む。マニフェストにシーン名が書いてあるので、シーンは隣から読む。
			const std::size_t slash = q.manifest.find_last_of("/\\");
			const std::string dir =
				slash == std::string::npos ? std::string(".") : q.manifest.substr(0, slash);
			if (!entry.bake.loadFromFile(q.manifest) ||
			    !entry.solid.loadFromFile(dir + "/" + entry.bake.sceneName()) ||
			    !entry.pass.initialize(m_d3dDevice, entry.solid, entry.bake, {}))
			{
				entry.failed = true;
				console::noticef("CSG ソリッド %s を読めないので、.csgbake.json を確かめてください (%s)",
					q.manifest.c_str(),
					entry.pass.error().empty() ? "ファイルを読めない" : entry.pass.error().c_str());
				continue;
			}
		}
		csg::CsgDrawDesc desc;
		desc.position = q.position;
		desc.rotationYDeg = q.rotYDeg;
		desc.scale = q.scale;
		// live に焼いた立体 (D-15) だけが今フレームの姿を必要とする。焼き込みの bake には
		// 渡さない。渡しても読まれないが、毎フレーム平坦化の手間をかける理由が無い。
		const makina::EvalProgram* program =
			entry.bake.live() ? &entry.solid.programAt(q.timeSec) : nullptr;
		if (!entry.pass.draw(cmd, m_clodCamera, lightDir, desc,
		                     static_cast<int>(m_config.viewportWidth),
		                     static_cast<int>(m_config.viewportHeight), program))
		{
			debug::verboseOnce("dx12.csg.draw." + q.manifest,
			                   "CSG ソリッド " + q.manifest + " を描けませんでした (" + entry.pass.error() + ")。");
		}
	}
	m_csgQueue.clear();
}
#endif

/// @brief 太陽の影マップを PS だけが読む状態と、compute も読める状態の間で移す
inline void Renderer3D_DX12::transitionShadowMapsForCompute(bool enabled, bool toCompute)
{
	if (!enabled) { return; }
	constexpr auto kPsr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	constexpr auto kAll = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
	D3D12_RESOURCE_BARRIER b[2] = {};
	UINT count = 0;
	for (const dx12::Dx12ShadowMap* map : {&m_shadowMap, &m_shadowMapFar})
	{
		if (!map->isInitialized()) { continue; }
		b[count].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		b[count].Transition.pResource = map->nativeResource();
		b[count].Transition.StateBefore = toCompute ? kPsr : kAll;
		b[count].Transition.StateAfter = toCompute ? kAll : kPsr;
		b[count].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		++count;
	}
	if (count > 0) { m_graphicsCmdList->ResourceBarrier(count, b); }
}

/// @brief inject の表 {clod の色、visbuffer} を書く。visbuffer の要素数は clod の画面の大きさ
inline void Renderer3D_DX12::writeClodInjectViews()
{
	if (!m_clodInjectHeap) { return; }
	const UINT inc = m_d3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	auto cpu = m_clodInjectHeap->GetCPUDescriptorHandleForHeapStart();
	D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
	sv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	sv.Texture2D.MipLevels = 1;
	m_d3dDevice->CreateShaderResourceView(m_clod.colorTexture(), &sv, cpu);
	cpu.ptr += inc;
	D3D12_SHADER_RESOURCE_VIEW_DESC bv = {};
	bv.Format = DXGI_FORMAT_UNKNOWN;
	bv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
	bv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	bv.Buffer.NumElements = static_cast<UINT>(m_config.viewportWidth) * static_cast<UINT>(m_config.viewportHeight);
	bv.Buffer.StructureByteStride = 8;
	m_d3dDevice->CreateShaderResourceView(m_clod.visBuffer(), &bv, cpu);
}

/// @brief clod 世界ジオメトリパス: 記録 → depth-tested inject 合成
inline void Renderer3D_DX12::renderClodPass()
{
	if (!m_clod.supported() || !m_clod.hasWork() || !m_clodInjectPSO ||
	    !m_msaaColorRtvHeap || !m_dsvHeap)
	{
		m_clod.endFrame();
		return;
	}
	MITIRU_ZONE_NAMED("Render::Dx12::ClodPass");
	auto* cmd = m_graphicsCmdList.Get();
	const auto width = static_cast<uint32_t>(m_config.viewportWidth);
	const auto height = static_cast<uint32_t>(m_config.viewportHeight);
	const float dir[3] = { m_light.direction.x, m_light.direction.y, m_light.direction.z };
	// 前方の描画の CbLighting と同じ値 (光は色 × 強さ、環境光は線形)
	const float col[3] = { m_light.color.r * m_light.intensity, m_light.color.g * m_light.intensity, m_light.color.b * m_light.intensity };
	const sgc::Colorf flat = m_linAmbient(m_sceneAmbient);
	const sgc::Colorf sky = hemisphereAmbientSky();
	const sgc::Colorf ground = hemisphereAmbientGround();
	const clod::ClodAmbient ambient{{flat.r, flat.g, flat.b}, {sky.r, sky.g, sky.b}, {ground.r, ground.g, ground.b}};
	m_clod.setProjectionJitter(m_jitterNdc.x, m_jitterNdc.y);
	m_clod.setOccluderFade(occluderFadeGpu());
	m_clod.setShading(static_cast<uint32_t>(worldShadeIndex()));
	const ToonRampGpu toon = clodToonRamp();
	m_clod.setToonRamp(toon);
	// 局所光は recordClusterBuild が光の一覧と froxel の割り当てを決めた後 (endFrame の頭) なので、そのまま渡せる。
	// CbCluster は光が 0 個でも渡す (焼いた光の Gi* / Refl* が載っている)。光があるのに一覧を張れない時だけ外す
	const bool lights = m_visibleLightCount > 0 && m_clusterMasks && m_lightBufferAlloc.valid();
	const bool cluster = m_clusterFrameAlloc.valid() && (m_visibleLightCount == 0 || lights);
	m_clod.setLocalLights(lights ? m_lightBufferAlloc.gpuAddr : 0, lights ? m_clusterMasks->GetGPUVirtualAddress() : 0,
	                      cluster ? m_clusterFrameAlloc.gpuAddr : 0);
	// 太陽の影は前方の描画と同じ CbShadow と影マップを引く。resolve は compute なので、その間だけ非 PS からも読める状態にする
	const bool sunShadow = m_shadowMap.isInitialized();
	m_clod.setSunShadow(sunShadow ? uploadShadowCB() : 0);
	transitionShadowMapsForCompute(sunShadow, true);
	m_clod.record(cmd, m_clodCamera, dir, col, ambient, width, height, m_frameCursor);
	transitionShadowMapsForCompute(sunShadow, false);

	// inject: clod の color + visbuffer 深度を MSAA HDR + depth へ (両方向 depth test)。
	// record が clod の資源を作り替えたかもしれないので、heap の中身を世代で見直す
	(void)refreshDescriptorTables(dx12::RefreshPhase::Lazy);

	m_clod.transitionForInject(cmd);
	cmd->SetGraphicsRootSignature(m_clodInjectRS.Get());
	cmd->SetPipelineState(m_clodInjectPSO.Get());
	ID3D12DescriptorHeap* heaps[] = { m_clodInjectHeap.Get() };
	cmd->SetDescriptorHeaps(1, heaps);
	cmd->SetGraphicsRootDescriptorTable(0, m_clodInjectHeap->GetGPUDescriptorHandleForHeapStart());
	// 法線 RT には描画の印を書く (線と止め絵が clod の物を描画ごとの指定で扱う)
	uint32_t consts[3] = { width, height, 0 };
	std::memcpy(&consts[2], &toon.params[3], 4);
	cmd->SetGraphicsRoot32BitConstants(1, 3, consts, 0);
	const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2] = { m_msaaColorRtvHeap->GetCPUDescriptorHandleForHeapStart(),
	                                              m_normalRTVHeap->GetCPUDescriptorHandleForHeapStart() };
	const auto dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
	cmd->OMSetRenderTargets(2, rtvs, FALSE, &dsv);
	const D3D12_VIEWPORT vp = { 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
	const D3D12_RECT sc = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->DrawInstanced(3, 1, 0, 0);
	m_clod.transitionAfterInject(cmd);
	m_clod.endFrame();
}

/// @brief コマンドリストを閉じて GPU で実行する（Engine::endFrame 前に呼ぶ）
inline void Renderer3D_DX12::finalizeFrame()
{
	MITIRU_ZONE_NAMED("Render::Dx12::FinalizeFrame");
	// 揺れはそのフレームの setCamera にだけ反映する。残すと、次のフレームで揺れの量が渡される前に
	// カメラを置く経路 (host 側の別描画など) が前フレームの揺れで描かれる
	m_cameraShakeX = 0.0f;
	m_cameraShakeY = 0.0f;
	if (!m_needsFinalize || !m_graphicsCmdList)
	{
		return;
	}
	m_needsFinalize = false;
	if (m_device == nullptr || m_device->isDeviceLost())
	{
		return;
	}
	flushDrawRun();

	/// 記述子は GPU が実行する時に読まれる。このフレームの途中で作り替えた資源を写す組が残っていれば、提出の前に書き替える
	(void)refreshDescriptorTables(dx12::RefreshPhase::PreSubmit);

	/// RenderTarget→Present の遷移は直後に呼ばれる Dx12Device::endFrame が行う。
	/// ここで張ると二重バリアになるので、描画コマンドを閉じて実行するだけにする。
	m_graphicsCmdList->Close();
	m_cmdListOpen = false;
	// 局所光の割り当て・影の深度・スキニングの変形はメインの描画が読むので、同じ提出の先に置く。
	// 影の深度パスは変形した頂点を描くので、スキニングの後に置く
	ID3D12CommandList* lists[4] = {};
	UINT count = 0;
	if (ID3D12CommandList* skin = closeSkinList()) { lists[count++] = skin; }
	if (m_shadowListRecorded) { lists[count++] = m_shadowCmdList.Get(); }
	if (m_lightListRecorded) { lists[count++] = m_lightCmdList.Get(); }
	lists[count++] = m_graphicsCmdList.Get();
	m_device->commandQueue()->ExecuteCommandLists(count, lists);
	m_lightListRecorded = false;
	m_shadowListRecorded = false;

	/// 一時アップロードバッファを現在のフレームスロットに退避する
	const uint32_t frameIndex = m_device->currentFrameIndex();
	m_perFrameTempResources[frameIndex] = std::move(m_frameTempResources);
}

/// @brief メイン PSO とルートシグネチャに戻す
inline void Renderer3D_DX12::restoreMainState()
{
	if (m_graphicsCmdList && m_mainPSO && m_rootSignature)
	{
		m_graphicsCmdList->SetPipelineState(m_mainPSO.Get());
		m_graphicsCmdList->SetGraphicsRootSignature(m_rootSignature.Get());
		m_graphicsCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	}
}

/// @brief 複数ライトを設定する（DX12）
/// @details kMaxLights を超える分は捨てる。先頭は主光源になり、点光源・スポットは
///          useMultiLight=true の間だけ毎フレームの局所光に加わる (appendLegacyLights)。
inline void Renderer3D_DX12::setLights(std::span<const Light> lights)
{
	flushDrawRun();
	m_lights.clear();
	const int n = std::min(
		static_cast<int>(lights.size()), kMaxLights);
	m_lights.reserve(static_cast<std::size_t>(n));
	for (int i = 0; i < n; ++i)
	{
		m_lights.push_back(lights[i]);
	}
	// 互換のため、先頭ライトを既存の単一光源パスにも反映する
	if (!m_lights.empty())
	{
		m_light = m_lights.front();
		m_lightBaseColor = m_light.color;
		applySkyToLight();
	}
}

/// @brief 現在の (shaderMode, outlineMode) に対する PSO を選ぶ
inline ID3D12PipelineState* Renderer3D_DX12::selectMainPSO(bool doubleSided) const noexcept
{
	// 両面は同じ PS のカリング無しの双子を使う。双子が無い場合だけ片面を使う。
	const auto pick = [doubleSided](const ComPtr<ID3D12PipelineState>& one,
	                                const ComPtr<ID3D12PipelineState>& both)
		-> ID3D12PipelineState*
	{
		if (doubleSided && both) { return both.Get(); }
		return one.Get();
	};

	// 自作の材質を頼まれていれば、その PSO (登録の時に陰影ごとに作ってある) で描く
	if (auto* userPso = userMaterialPso(doubleSided)) { return userPso; }

	// Fresnel は OutlineMode 由来で main PSO を差し替える既存仕様
	// (Fresnel は輪郭専用で両面の双子を持たない)
	if (m_outlineMode == OutlineMode::Fresnel && m_fresnelMainPSO)
	{
		return m_fresnelMainPSO.Get();
	}
	switch (m_shaderMode)
	{
	case ShaderMode3D::PBR:
		if (m_pbrPSO) { return pick(m_pbrPSO, m_pbrPSONoCull); }
		break;
	case ShaderMode3D::Phong:
		if (m_phongPSO) { return pick(m_phongPSO, m_phongPSONoCull); }
		debug::verboseOnce("dx12.shadermode.phong_pso_missing",
		                   "Phong のシェーダーが作れていないので、代わりに Toon で描きます。");
		break;
	case ShaderMode3D::Unlit:
		if (m_unlitPSO) { return pick(m_unlitPSO, m_unlitPSONoCull); }
		debug::verboseOnce("dx12.shadermode.unlit_pso_missing",
		                   "Unlit のシェーダーが作れていないので、代わりに Toon で描きます。");
		break;
	case ShaderMode3D::Flat:
		if (m_flatPSO) { return pick(m_flatPSO, m_flatPSONoCull); }
		debug::verboseOnce("dx12.shadermode.flat_pso_missing",
		                   "Flat のシェーダーが作れていないので、代わりに Toon で描きます。");
		break;
	case ShaderMode3D::Toon:
		break;
	default:
		// Posterize/Halftone/Hatching/GradientMap/Silhouette 等は DX12 未実装（B9）
		debug::verboseOnce("dx12.shadermode.unimplemented." + std::to_string(static_cast<int>(m_shaderMode)),
		                   "DX12 は ShaderMode " + std::to_string(static_cast<int>(m_shaderMode)) +
		                       " に対応していないので、代わりに Toon で描きます。");
		break;
	}
	return pick(m_mainPSO, m_mainPSONoCull); // フォールバック: toon
}

} // namespace mitiru::render

#endif // _WIN32
