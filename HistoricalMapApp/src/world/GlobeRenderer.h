#pragma once

// GlobeRenderer (M78) — a dedicated custom-shader render pass for the Earth,
// so the globe gets true PER-PIXEL lighting instead of Renderer2D's per-patch
// flat tint. Draws a real UV-sphere mesh (matching GlobeView::ToSphere so the
// 2D border/marker overlays still register) through a GLSL program that does:
//   - Lambert day/night with a moving sun (terminator),
//   - a cool-blue night side,
//   - approximate ocean specular highlights,
//   - a Fresnel atmosphere rim (the "glow" that reads as a real planet).
//
// It renders immediately (RenderCommand::DrawIndexed) at the START of the globe
// pass, writing depth; the Renderer2D overlays then composite on top. If the
// shader fails to build at runtime, Ready() stays false and the layer falls
// back to the old textured-patch path — the app never breaks.

#include <Hazel.h>
#include <Hazel/Renderer/UniformBuffer.h>

namespace HistoricalMap {

	class GlobeRenderer
	{
	public:
		// Build the sphere mesh + shader. Safe to call once (e.g. in LazyInit).
		void Init();
		bool Ready() const { return m_Ready; }

		// Draw the lit sphere. `viewProj` = OrbitCamera::GetViewProjection();
		// `sunDir` need not be normalized (the shader normalizes). `nightTex`
		// (city lights) and `cloudTex` are optional — pass null to skip them.
		// `cloudScroll` is a [0,1) longitudinal UV offset for cloud drift.
		void Render(const glm::mat4& viewProj, const glm::vec3& camPos,
		            const glm::vec3& sunDir, const Hazel::Ref<Hazel::Texture2D>& dayTex,
		            const Hazel::Ref<Hazel::Texture2D>& nightTex = nullptr,
		            const Hazel::Ref<Hazel::Texture2D>& cloudTex = nullptr,
		            float cloudScroll = 0.0f);

	private:
		bool                              m_Ready = false;
		Hazel::Ref<Hazel::VertexArray>    m_VAO;
		Hazel::Ref<Hazel::Shader>         m_Shader;
		Hazel::Ref<Hazel::UniformBuffer>  m_UB;      // binding 1: camPos + sunDir
		uint32_t                          m_IndexCount = 0;
	};

} // namespace HistoricalMap
