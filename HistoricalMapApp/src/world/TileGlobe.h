#pragma once

// TileGlobe (M163) — streamed satellite-imagery layer for the globe.
//
// At close zoom a single equirectangular Earth texture is hopelessly blurry
// (an 8K map is ~5 km/pixel). Like Google Earth, we instead stream small
// Web-Mercator image tiles (256x256) for the visible area at a zoom level
// picked from the camera distance, and drape each tile over a tessellated
// patch of the sphere. Source: ESRI World Imagery (free, no API key,
// attribution: "Esri, Maxar, Earthstar Geographics").
//
// Design (self-contained + fail-safe, like GlobeRenderer):
//   - Init() builds the shader. If it fails, Ready()==false and Render() is a
//     no-op — the app keeps working on the base texture, never breaks.
//   - A single worker thread fetches + decodes tiles (HTTP + stb_image), off
//     the main thread. GPU work (texture + mesh) happens on the main thread.
//   - Render() runs INSIDE the Renderer2D scene (camera UBO already at
//     binding 0), right after the base globe draw, only when zoomed in.
//
// Header-only so no new .cpp / premake regen is needed. Include from exactly
// one TU chain (HistoricalMapLayer) to avoid pulling the heavy deps widely.

#include <Hazel/Core/Base.h>
#include <Hazel/Core/Log.h>
#include <Hazel/Renderer/Shader.h>
#include <Hazel/Renderer/VertexArray.h>
#include <Hazel/Renderer/Buffer.h>
#include <Hazel/Renderer/Texture.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <Hazel/Renderer/UniformBuffer.h>

#include <glm/glm.hpp>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "GlobeView.h"
#include "Http.h"

#include "stb_image/stb_image.h"   // declarations only; impl lives in Hazel

namespace HistoricalMap {

	class TileGlobe
	{
	public:
		~TileGlobe() { Stop(); }

		// Build the shader + start the worker. Safe to call once (LazyInit).
		void Init()
		{
			if (m_Init) return;
			m_Init = true;

			const char* kShaderPath = "assets/shaders/Tile.glsl";
			m_Shader = Hazel::Shader::Create(kShaderPath);
			if (!m_Shader)
			{
				HZ_WARN("TileGlobe: shader build failed - satellite tiles disabled.");
				return;
			}
			m_UB = Hazel::UniformBuffer::Create(sizeof(glm::vec4), 2);
			m_Ready = true;
			m_Running.store(true);
			for (int i = 0; i < 5; ++i)
				m_Workers.emplace_back([this] { WorkerLoop(); });
			HZ_INFO("TileGlobe: ready (ESRI World Imagery).");
		}

		void Stop()
		{
			m_Running.store(false);
			m_CV.notify_all();
			for (auto& t : m_Workers) if (t.joinable()) t.join();
			m_Workers.clear();
		}

		bool Ready() const { return m_Ready; }

		// Draw satellite tiles for the area under the camera. Call inside the
		// Renderer2D scene, after the base globe. `camPos` is the camera world
		// position; `camDist` = its distance to the globe centre.
		void Render(const glm::vec3& camPos, float camDist, const glm::vec3& sunDir)
		{
			if (!m_Ready) return;
			++m_Frame;

			// Sun direction (binding 2) so tiles dim on the night side.
			if (m_UB) { const glm::vec4 sd(glm::normalize(sunDir), 0.0f); m_UB->SetData(&sd, sizeof(sd)); }

			// Upload a few freshly-decoded tiles this frame (bounded to avoid
			// a hitch), turning CPU pixels into GPU textures + patch meshes.
			DrainDecoded(6);

			// Sub-camera surface point (nearest point of the globe to the eye).
			const glm::vec3 dir = glm::normalize(camPos);
			const float cLat = glm::degrees(std::asin(glm::clamp(dir.y, -1.0f, 1.0f)));
			const float cLon = glm::degrees(std::atan2(dir.x, dir.z));

			const int z = PickZoom(camDist);
			const int n = 1 << z;

			// Centre tile at this zoom.
			double tx, ty;
			LonLatToTile(cLon, cLat, z, tx, ty);
			const int cx = (int)std::floor(tx);
			const int cy = (int)std::floor(ty);

			// Tiles paint OVER the base globe at ANY zoom: depth-test off (they
			// are opaque + drawn after the base) sidesteps the lift-vs-depth
			// tradeoff that made a fixed lift lose to the base at some zooms.
			Hazel::RenderCommand::SetDepthTest(false);
			m_Shader->Bind();
			for (int dy = -kWindow; dy <= kWindow; ++dy)
			{
				const int y = cy + dy;
				if (y < 0 || y >= n) continue;              // off the poles
				for (int dx = -kWindow; dx <= kWindow; ++dx)
				{
					int x = (cx + dx) % n;                  // wrap longitude
					if (x < 0) x += n;
					Draw(z, x, y, camPos);
				}
			}
			Hazel::RenderCommand::SetDepthTest(true);   // restore for later passes

			EvictStale();
		}

	private:
		// ---- tile <-> lon/lat (Web Mercator, EPSG:3857) ---------------------
		static void LonLatToTile(double lon, double lat, int z, double& x, double& y)
		{
			const double n = (double)(1 << z);
			x = (lon + 180.0) / 360.0 * n;
			const double lr = lat * 3.14159265358979323846 / 180.0;
			y = (1.0 - std::asinh(std::tan(lr)) / 3.14159265358979323846) / 2.0 * n;
		}
		static double TileYToLat(int z, double y)          // y may be fractional
		{
			const double n = (double)(1 << z);
			const double t = 3.14159265358979323846 * (1.0 - 2.0 * y / n);
			return std::atan(std::sinh(t)) * 180.0 / 3.14159265358979323846;
		}
		static double TileXToLon(int z, double x)
		{
			const double n = (double)(1 << z);
			return x / n * 360.0 - 180.0;
		}

		// Zoom level from camera distance. R=90; closer camera -> higher zoom.
		static int PickZoom(float dist)
		{
			const float R = GlobeView::kRadius;
			float alt = dist - R;                       // altitude in world units
			if (alt < 0.002f) alt = 0.002f;
			// ~2100/alt calibrates to the 50-deg FOV + ~900px viewport so a
			// Web-Mercator tile maps to roughly its native pixel size.
			int z = (int)std::lround(std::log2(2100.0f / alt));
			if (z < 3)  z = 3;
			if (z > 19) z = 19;
			return z;
		}

		static uint64_t Key(int z, int x, int y)
		{
			return ((uint64_t)z << 58) ^ ((uint64_t)(uint32_t)x << 29) ^ (uint64_t)(uint32_t)y;
		}

		// ---- per-tile GPU state ---------------------------------------------
		enum class State { Requested, Ready, Failed };
		struct Tile
		{
			State                          St = State::Requested;
			Hazel::Ref<Hazel::Texture2D>   Tex;
			Hazel::Ref<Hazel::VertexArray> Vao;
			uint32_t                       Indices = 0;
			uint64_t                       LastSeen = 0;
		};

		// Decoded pixels handed from the worker to the main thread.
		struct Decoded
		{
			uint64_t Key = 0; int Z = 0, X = 0, Y = 0;
			int W = 0, H = 0; bool Ok = false;
			std::vector<unsigned char> Px;   // RGBA8
		};

		void Draw(int z, int x, int y, const glm::vec3& camPos)
		{
			// Front-hemisphere cull: the tile pass runs with depth-test OFF, so
			// back-facing tiles must be rejected here or they paint through the
			// globe (matters at low zoom, where the tile window spans far).
			const float R = GlobeView::kRadius;
			const glm::vec3 tc = GlobeView::ToSphere(
				{ (float)TileYToLat(z, (double)y + 0.5), (float)TileXToLon(z, (double)x + 0.5) });
			if (glm::dot(tc, camPos) <= R * R) return;

			const uint64_t k = Key(z, x, y);
			auto it = m_Cache.find(k);
			if (it == m_Cache.end())
			{
				// Not requested yet: create a slot + enqueue the fetch.
				Tile t; t.St = State::Requested; t.LastSeen = m_Frame;
				m_Cache.emplace(k, std::move(t));
				{
					std::lock_guard<std::mutex> lk(m_QMutex);
					if (m_Queued.size() < 128)
						m_Queue.push_back(Req{ k, z, x, y });
					m_Queued.insert(k);
				}
				m_CV.notify_one();
				return;
			}
			it->second.LastSeen = m_Frame;
			if (it->second.St != State::Ready || !it->second.Vao) return;
			it->second.Tex->Bind(0);
			Hazel::RenderCommand::DrawIndexed(it->second.Vao, it->second.Indices);
		}

		void DrainDecoded(int budget)
		{
			for (int i = 0; i < budget; ++i)
			{
				Decoded d;
				{
					std::lock_guard<std::mutex> lk(m_DMutex);
					if (m_Done.empty()) return;
					d = std::move(m_Done.front());
					m_Done.pop_front();
				}
				auto it = m_Cache.find(d.Key);
				if (it == m_Cache.end()) continue;
				if (!d.Ok || d.W <= 0 || d.H <= 0)
				{
					it->second.St = State::Failed;
					continue;
				}
				// Upload the texture (mipmapped for crisp minification).
				Hazel::TextureSpecification spec;
				spec.Width = (uint32_t)d.W; spec.Height = (uint32_t)d.H;
				spec.Format = Hazel::ImageFormat::RGBA8; spec.GenerateMips = true;
				auto tex = Hazel::Texture2D::Create(spec);
				tex->SetData(d.Px.data(), (uint32_t)(d.W * d.H * 4));
				it->second.Tex = tex;
				BuildPatch(it->second, d.Z, d.X, d.Y);
				it->second.St = State::Ready;
			}
		}

		// Tessellated sphere patch for tile (z,x,y): a kGrid x kGrid quad grid,
		// vertices placed on the sphere (lifted slightly so it sits over the
		// base globe), UVs 0..1 across the tile image.
		void BuildPatch(Tile& t, int z, int x, int y)
		{
			const int   G = kGrid;
			const float lift = 1.00001f;
			std::vector<float>    v; v.reserve((size_t)(G + 1) * (G + 1) * 5);
			std::vector<uint32_t> idx; idx.reserve((size_t)G * G * 6);

			for (int gj = 0; gj <= G; ++gj)
			{
				const float fv = (float)gj / (float)G;                 // 0=north edge
				const double lat = TileYToLat(z, (double)y + fv);
				for (int gi = 0; gi <= G; ++gi)
				{
					const float fu = (float)gi / (float)G;
					const double lon = TileXToLon(z, (double)x + fu);
					glm::vec3 p = GlobeView::ToSphere({ (float)lat, (float)lon }) * lift;
					v.push_back(p.x); v.push_back(p.y); v.push_back(p.z);
					v.push_back(fu);
					v.push_back(kFlipV ? (1.0f - fv) : fv);
				}
			}
			for (int gj = 0; gj < G; ++gj)
				for (int gi = 0; gi < G; ++gi)
				{
					const uint32_t a = (uint32_t)(gj * (G + 1) + gi);
					const uint32_t b = a + 1;
					const uint32_t c = a + (uint32_t)(G + 1);
					const uint32_t d = c + 1;
					idx.push_back(a); idx.push_back(c); idx.push_back(b);
					idx.push_back(b); idx.push_back(c); idx.push_back(d);
				}

			auto vao = Hazel::VertexArray::Create();
			auto vb = Hazel::VertexBuffer::Create(v.data(), (uint32_t)(v.size() * sizeof(float)));
			vb->SetLayout({
				{ Hazel::ShaderDataType::Float3, "a_Position" },
				{ Hazel::ShaderDataType::Float2, "a_TexCoord" },
			});
			vao->AddVertexBuffer(vb);
			auto ib = Hazel::IndexBuffer::Create(idx.data(), (uint32_t)idx.size());
			vao->SetIndexBuffer(ib);
			t.Vao = vao;
			t.Indices = (uint32_t)idx.size();
		}

		void EvictStale()
		{
			if (m_Cache.size() <= kMaxCache) return;
			for (auto it = m_Cache.begin(); it != m_Cache.end(); )
			{
				if (m_Frame - it->second.LastSeen > 240)   // ~4s unseen
					it = m_Cache.erase(it);
				else
					++it;
			}
		}

		// ---- worker: fetch + decode ----------------------------------------
		struct Req { uint64_t Key; int Z, X, Y; };

		void WorkerLoop()
		{
			while (m_Running.load())
			{
				Req r;
				{
					std::unique_lock<std::mutex> lk(m_QMutex);
					m_CV.wait(lk, [this] { return !m_Queue.empty() || !m_Running.load(); });
					if (!m_Running.load()) return;
					r = m_Queue.front(); m_Queue.pop_front();
					m_Queued.erase(r.Key);
				}

				Decoded out; out.Key = r.Key; out.Z = r.Z; out.X = r.X; out.Y = r.Y;

				// ESRI World Imagery XYZ endpoint: /tile/{z}/{y}/{x}
				std::string path = "/ArcGIS/rest/services/World_Imagery/MapServer/tile/"
					+ std::to_string(r.Z) + "/" + std::to_string(r.Y) + "/" + std::to_string(r.X);
				std::wstring wpath(path.begin(), path.end());

				HttpResponse resp;
				const bool ok = HttpsGet(L"server.arcgisonline.com", wpath, resp);
				if (ok && resp.Ok())
				{
					int w = 0, h = 0, ch = 0;
					unsigned char* px = stbi_load_from_memory(
						(const unsigned char*)resp.Body.data(), (int)resp.Body.size(),
						&w, &h, &ch, 4);
					if (px && w > 0 && h > 0)
					{
						out.W = w; out.H = h; out.Ok = true;
						out.Px.assign(px, px + (size_t)w * h * 4);
					}
					if (px) stbi_image_free(px);
				}
				{
					std::lock_guard<std::mutex> lk(m_DMutex);
					m_Done.push_back(std::move(out));
				}
			}
		}

		// ---- config ----
		static constexpr int      kWindow   = 3;        // (2*3+1)^2 = 49 tiles max
		static constexpr int      kGrid     = 6;        // patch tessellation
		static constexpr size_t   kMaxCache = 400;
		static constexpr bool     kFlipV    = false;    // toggle if imagery is upside-down

		// ---- state ----
		bool m_Init = false;
		bool m_Ready = false;
		Hazel::Ref<Hazel::Shader> m_Shader;
		Hazel::Ref<Hazel::UniformBuffer> m_UB;   // binding 2: sun dir
		uint64_t m_Frame = 0;

		std::unordered_map<uint64_t, Tile> m_Cache;

		std::vector<std::thread> m_Workers;
		std::atomic<bool> m_Running{ false };
		std::mutex m_QMutex;
		std::condition_variable m_CV;
		std::deque<Req> m_Queue;
		std::unordered_set<uint64_t> m_Queued;

		std::mutex m_DMutex;
		std::deque<Decoded> m_Done;
	};

} // namespace HistoricalMap
