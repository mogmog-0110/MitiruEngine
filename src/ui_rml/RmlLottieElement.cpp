#include <mitiru/ui_rml/RmlLottieElement.hpp>
#include <mitiru/ui_rml/RmlDynamicImage.hpp>

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Geometry.h>
#include <RmlUi/Core/Log.h>
#include <RmlUi/Core/Mesh.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/SystemInterface.h>
#include <RmlUi/Core/Texture.h>

#include <thorvg.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace mitiru::ui_rml
{

namespace
{

template <class T>
struct TvgDelete
{
	void operator()(T* p) const noexcept { delete p; }
};

class LottieElement final : public Rml::Element
{
public:
	explicit LottieElement(const Rml::String& tag) : Rml::Element(tag) {}
	~LottieElement() override { releaseTarget(); }

	bool GetIntrinsicDimensions(Rml::Vector2f& dimensions, float& ratio) override
	{
		if (m_reload) { load(); }
		dimensions = m_natural;
		ratio = (m_natural.y > 0.0f) ? m_natural.x / m_natural.y : 0.0f;
		return m_natural.x > 0.0f && m_natural.y > 0.0f;
	}

protected:
	void OnAttributeChange(const Rml::ElementAttributes& changed) override
	{
		Rml::Element::OnAttributeChange(changed);
		if (changed.find("src") != changed.end())
		{
			m_reload = true;
			DirtyLayout();
		}
	}

	void OnResize() override { m_targetDirty = true; }

	void OnUpdate() override
	{
		Rml::Element::OnUpdate();
		if (m_reload) { load(); }
		if (!m_anim) { return; }
		// 時間は読み込んだ後の最初の更新から数える。配置が決まるまでのフレームも経過に入れる
		const double now = Rml::GetSystemInterface()->GetElapsedTime();
		if (m_startTime < 0.0) { m_startTime = now; }
		if (m_targetDirty) { retarget(); }
		if (!m_canvas) { return; }
		drawFrame(frameAt(now - m_startTime));
	}

	void OnRender() override
	{
		if (!m_canvas || m_image.serial == 0) { return; }
		if (m_geometryDirty) { rebuildGeometry(); }
		m_geometry.Render(GetAbsoluteOffset(Rml::BoxArea::Content), m_texture);
	}

private:
	using Canvas = std::unique_ptr<tvg::SwCanvas, TvgDelete<tvg::SwCanvas>>;
	using Animation = std::unique_ptr<tvg::Animation, TvgDelete<tvg::Animation>>;

	void load()
	{
		m_reload = false;
		releaseTarget();
		m_anim.reset();
		m_natural = { 0.0f, 0.0f };
		const Rml::String src = GetAttribute<Rml::String>("src", "");
		std::vector<char> data;
		if (src.empty() || !readSource(src, data)) { return; }
		Animation anim(tvg::Animation::gen());
		tvg::Picture* picture = anim ? anim->picture() : nullptr;
		if (picture == nullptr || picture->load(data.data(), static_cast<uint32_t>(data.size()), "lottie+json", nullptr, true) != tvg::Result::Success)
		{
			Rml::Log::Message(Rml::Log::LT_WARNING, "lottie: could not load %s (expressions, images and text layers are not supported)", src.c_str());
			return;
		}
		float w = 0.0f, h = 0.0f;
		picture->size(&w, &h);
		m_natural = { w, h };
		m_anim = std::move(anim);
		m_startTime = -1.0;
		m_targetDirty = true;
	}

	bool readSource(const Rml::String& src, std::vector<char>& out) const
	{
		Rml::String path = src;
		if (const Rml::ElementDocument* doc = GetOwnerDocument())
		{
			Rml::GetSystemInterface()->JoinPath(path, Rml::StringUtilities::Replace(doc->GetSourceURL(), '|', ':'), src);
		}
		Rml::FileInterface* files = Rml::GetFileInterface();
		const Rml::FileHandle file = files->Open(path);
		if (!file)
		{
			Rml::Log::Message(Rml::Log::LT_WARNING, "lottie: file not found: %s", path.c_str());
			return false;
		}
		out.resize(files->Length(file));
		const std::size_t read = files->Read(out.data(), out.size(), file);
		files->Close(file);
		return read == out.size() && !out.empty();
	}

	// 大きさが変わったら画素の置き場とテクスチャを作り直す (名前ごと変える。RmlUi は名前でテクスチャを覚えるため)
	void retarget()
	{
		m_targetDirty = false;
		releaseTarget();
		const Rml::Vector2f box = GetBox().GetSize(Rml::BoxArea::Content);
		const float density = GetContext() ? GetContext()->GetDensityIndependentPixelRatio() : 1.0f;
		const int w = static_cast<int>(std::lround(box.x * density));
		const int h = static_cast<int>(std::lround(box.y * density));
		auto* rm = GetRenderManager();
		if (w <= 0 || h <= 0 || rm == nullptr || m_natural.x <= 0.0f || m_natural.y <= 0.0f) { return; }
		m_image.width = w;
		m_image.height = h;
		m_image.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
		m_image.serial = 0;
		Canvas canvas(tvg::SwCanvas::gen());
		if (!canvas || canvas->target(reinterpret_cast<uint32_t*>(m_image.rgba.data()), static_cast<uint32_t>(w), static_cast<uint32_t>(w),
		                              static_cast<uint32_t>(h), tvg::ColorSpace::ABGR8888) != tvg::Result::Success)
		{
			return;
		}
		// 縦横比を保って中に収める。CSS の object-fit: contain と同じ置き方
		tvg::Picture* picture = m_anim->picture();
		const float scale = std::min(static_cast<float>(w) / m_natural.x, static_cast<float>(h) / m_natural.y);
		picture->size(m_natural.x * scale, m_natural.y * scale);
		picture->translate((static_cast<float>(w) - m_natural.x * scale) * 0.5f, (static_cast<float>(h) - m_natural.y * scale) * 0.5f);
		// add は picture の参照を 1 つ増やす。canvas を消すと減り、picture は Animation の持ち物として残る
		if (canvas->add(picture) != tvg::Result::Success) { return; }
		m_canvas = std::move(canvas);
		m_textureName = registerDynamicImage(&m_image);
		m_texture = rm->LoadTexture(m_textureName);
		m_lastFrame = -1.0f;
		m_geometryDirty = true;
	}

	void releaseTarget()
	{
		m_canvas.reset();
		if (!m_textureName.empty())
		{
			unregisterDynamicImage(&m_image);
			m_texture = Rml::Texture();
			Rml::ReleaseTexture(m_textureName);
			m_textureName.clear();
		}
		m_geometry = Rml::Geometry();
	}

	[[nodiscard]] float frameAt(double seconds) const
	{
		const float total = m_anim->totalFrame();
		const float duration = m_anim->duration();
		if (total <= 1.0f || duration <= 0.0f) { return 0.0f; }
		const double frame = std::max(0.0, seconds) * static_cast<double>(total / duration);
		if (HasAttribute("loop")) { return static_cast<float>(std::fmod(frame, static_cast<double>(total))); }
		return std::min(static_cast<float>(frame), total - 1.0f);
	}

	void drawFrame(float frame)
	{
		if (frame == m_lastFrame && m_image.serial != 0) { return; }
		m_lastFrame = frame;
		(void)m_anim->frame(frame);
		if (m_canvas->update() != tvg::Result::Success || m_canvas->draw(true) != tvg::Result::Success ||
		    m_canvas->sync() != tvg::Result::Success)
		{
			return;
		}
		++m_image.serial;
	}

	void rebuildGeometry()
	{
		m_geometryDirty = false;
		auto* rm = GetRenderManager();
		if (rm == nullptr) { return; }
		const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
		const Rml::ColourbPremultiplied tint = Rml::Colourb(255, 255, 255, 255).ToPremultiplied(GetComputedValues().opacity());
		Rml::Mesh mesh;
		Rml::MeshUtilities::GenerateQuad(mesh, { 0.0f, 0.0f }, size, tint, { 0.0f, 0.0f }, { 1.0f, 1.0f });
		m_geometry = rm->MakeGeometry(std::move(mesh));
	}

	Animation m_anim;
	Canvas m_canvas;
	RmlDynamicImage m_image;
	Rml::String m_textureName;
	Rml::Texture m_texture;
	Rml::Geometry m_geometry;
	Rml::Vector2f m_natural = { 0.0f, 0.0f };
	double m_startTime = -1.0;
	float m_lastFrame = -1.0f;
	bool m_reload = true;
	bool m_targetDirty = true;
	bool m_geometryDirty = true;
};

} // namespace

void registerLottieElement()
{
	static const bool initialized = tvg::Initializer::init(0) == tvg::Result::Success;
	if (!initialized)
	{
		Rml::Log::Message(Rml::Log::LT_ERROR, "lottie: ThorVG could not be initialized; <lottie> draws nothing");
		return;
	}
	static Rml::ElementInstancerGeneric<LottieElement> instancer;
	Rml::Factory::RegisterElementInstancer("lottie", &instancer);
}

} // namespace mitiru::ui_rml
