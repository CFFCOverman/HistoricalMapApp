#include "GlobeRenderer.h"
#include "GlobeView.h"

#include <Hazel/Renderer/Shader.h>
#include <Hazel/Renderer/VertexArray.h>
#include <Hazel/Renderer/Buffer.h>
#include <Hazel/Renderer/UniformBuffer.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <Hazel/Core/Log.h>

#include <glm/gtc/matrix_transform.hpp>
#include <vector>
#include <filesystem>

namespace HistoricalMap {

	// Per-frame data for the globe shader (binding = 1). std140: a lone vec3 is
	// padded to 16 bytes, so we store both as vec4 to keep the C++ struct and
	// the GLSL block byte-for-byte identical.
	struct GlobeUB
	{
		glm::vec4 CamPos;   // xyz used
		glm::vec4 SunDir;   // xyz used
		glm::vec4 Params;   // x=hasNight, y=hasClouds, z=cloudScroll, w=unused
	};

	void GlobeRenderer::Init()
	{
		if (m_Ready) return;

		// --- Build the UV-sphere mesh (pos + normal + uv), matching
		//     GlobeView::ToSphere so the 2D overlays line up. -----------------
		const int LAT = 180, LON = 360;
		std::vector<float>    verts;   // pos(3) + normal(3) + uv(2)
		std::vector<uint32_t> idx;
		verts.reserve((size_t)(LAT + 1) * (LON + 1) * 8);
		idx.reserve((size_t)LAT * LON * 6);

		for (int i = 0; i <= LAT; ++i)
		{
			const float lat = -90.0f + 180.0f * (float)i / (float)LAT;
			for (int j = 0; j <= LON; ++j)
			{
				const float lon = -180.0f + 360.0f * (float)j / (float)LON;
				const glm::vec3 p = GlobeView::ToSphere({ lat, lon });
				const glm::vec3 n = glm::normalize(p);
				verts.push_back(p.x); verts.push_back(p.y); verts.push_back(p.z);
				verts.push_back(n.x); verts.push_back(n.y); verts.push_back(n.z);
				verts.push_back((lon + 180.0f) / 360.0f);
				verts.push_back((lat + 90.0f) / 180.0f);
			}
		}
		for (int i = 0; i < LAT; ++i)
			for (int j = 0; j < LON; ++j)
			{
				const uint32_t a = (uint32_t)(i * (LON + 1) + j);
				const uint32_t b = a + 1;
				const uint32_t c = a + (uint32_t)(LON + 1);
				const uint32_t d = c + 1;
				idx.push_back(a); idx.push_back(c); idx.push_back(b);
				idx.push_back(b); idx.push_back(c); idx.push_back(d);
			}

		m_IndexCount = (uint32_t)idx.size();

		m_VAO = Hazel::VertexArray::Create();
		auto vb = Hazel::VertexBuffer::Create(verts.data(), (uint32_t)(verts.size() * sizeof(float)));
		vb->SetLayout({
			{ Hazel::ShaderDataType::Float3, "a_Position" },
			{ Hazel::ShaderDataType::Float3, "a_Normal"   },
			{ Hazel::ShaderDataType::Float2, "a_TexCoord" },
		});
		m_VAO->AddVertexBuffer(vb);
		auto ib = Hazel::IndexBuffer::Create(idx.data(), m_IndexCount);
		m_VAO->SetIndexBuffer(ib);

		// --- Load the shader from a FILE (the cached #version 450 path the
		//     engine's own shaders use). The previous inline #version 330 source
		//     was illegal under shaderc→Vulkan and hung. Guard everything so a
		//     missing/broken shader just leaves Ready() == false (→ fallback).
		const char* kShaderPath = "assets/shaders/Globe.glsl";
		if (!std::filesystem::exists(kShaderPath))
		{
			HZ_WARN("GlobeRenderer: {} not found — using procedural fallback.", kShaderPath);
			return;
		}

		m_Shader = Hazel::Shader::Create(kShaderPath);
		m_UB     = Hazel::UniformBuffer::Create(sizeof(GlobeUB), 1);

		m_Ready = (m_Shader != nullptr) && (m_VAO != nullptr) && (m_UB != nullptr);
		if (m_Ready)
			HZ_INFO("GlobeRenderer: textured sphere ready ({} indices).", m_IndexCount);
		else
			HZ_WARN("GlobeRenderer: shader/UBO build failed — using procedural fallback.");
	}

	void GlobeRenderer::Render(const glm::mat4& /*viewProj*/, const glm::vec3& camPos,
	                           const glm::vec3& sunDir, const Hazel::Ref<Hazel::Texture2D>& dayTex,
	                           const Hazel::Ref<Hazel::Texture2D>& nightTex,
	                           const Hazel::Ref<Hazel::Texture2D>& cloudTex,
	                           float cloudScroll)
	{
		if (!m_Ready || !dayTex) return;

		// The camera matrix is already bound at UBO binding 0 by Renderer2D's
		// BeginScene (this pass runs inside the Renderer2D scene). We only push
		// our per-frame eye/sun data at binding 1.
		GlobeUB ub;
		ub.CamPos = glm::vec4(camPos, 1.0f);
		ub.SunDir = glm::vec4(glm::normalize(sunDir), 0.0f);
		ub.Params = glm::vec4(nightTex ? 1.0f : 0.0f, cloudTex ? 1.0f : 0.0f,
		                      cloudScroll, 0.0f);
		m_UB->SetData(&ub, sizeof(GlobeUB));

		// Bind day → slot 0, night → 1, clouds → 2. Missing optional maps get
		// the day texture as a harmless placeholder (the shader ignores them
		// via the Params flags), so no sampler is ever left unbound.
		dayTex->Bind(0);
		(nightTex ? nightTex : dayTex)->Bind(1);
		(cloudTex ? cloudTex : dayTex)->Bind(2);
		m_Shader->Bind();
		Hazel::RenderCommand::DrawIndexed(m_VAO, m_IndexCount);
	}

} // namespace HistoricalMap
