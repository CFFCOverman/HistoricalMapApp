// HistoricalMapApp — entry point.
// Drops into the Hazel solution alongside Sandbox/Hazelnut.
//
// Convention follows Hazel: subclass Application, push our root Layer,
// implement Hazel::CreateApplication() so EntryPoint.h's main() picks it up.

#include <filesystem>
#include <string>

#include <Hazel.h>
#include <Hazel/Core/EntryPoint.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <glm/glm.hpp>
#include <stb_image/stb_image.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "HistoricalMapLayer.h"

// Hazel applies `current_path(spec.WorkingDirectory)` in its constructor.
// We want that to land on the folder that contains our `assets/`, no matter
// how VS launched the exe. Try a few likely spots and pick the first one
// where assets/data/regions.geojson actually exists.
//
// Common cases this covers:
//   - VS Debugging > Working Directory = $(ProjectDir)        → "." matches
//   - VS Debugging left as default (exe folder in bin/...)    → "../../../HistoricalMapApp" matches
//   - VS at repo root                                         → "HistoricalMapApp" matches
static std::string FindAppRoot()
{
	namespace fs = std::filesystem;
	const char* candidates[] = {
		".",
		"HistoricalMapApp",
		"../HistoricalMapApp",
		"../../HistoricalMapApp",
		"../../../HistoricalMapApp",
		"../../../../HistoricalMapApp",
	};
	for (const char* c : candidates)
	{
		std::error_code ec;
		if (fs::exists(fs::path(c) / "assets" / "data" / "regions.geojson", ec))
			return c;
	}
	return ".";  // fall through; the load errors will tell you what's missing
}

class HistoricalMapApp : public Hazel::Application
{
public:
	HistoricalMapApp(const Hazel::ApplicationSpecification& spec)
		: Hazel::Application(spec)
	{
		GLFWwindow* native = (GLFWwindow*)GetWindow().GetNativeWindow();

		// Launch borderless-fullscreen — drops the title bar (that white strip)
		// and fills the whole monitor. Windowed-fullscreen (monitor stays
		// nullptr), so it's not exclusive: Alt-Tab and multi-monitor behave.
		if (native)
		{
			GLFWmonitor* mon = glfwGetPrimaryMonitor();
			const GLFWvidmode* mode = mon ? glfwGetVideoMode(mon) : nullptr;
			if (mode)
			{
				glfwSetWindowAttrib(native, GLFW_DECORATED, GLFW_FALSE);
				glfwSetWindowMonitor(native, nullptr, 0, 0, mode->width, mode->height, 0);
				glfwSetWindowPos(native, 0, 0);
			}
			else
				glfwMaximizeWindow(native);

			// Window / taskbar icon: the compass App Avatar (multi-size for crisp
			// small renders). GLFW copies the pixels, so we free them right after.
			const char* iconPaths[] = {
				"assets/textures/app_icon_256.png",
				"assets/textures/app_icon_48.png",
				"assets/textures/app_icon_32.png",
				"assets/textures/app_icon_16.png",
			};
			GLFWimage images[4];
			int n = 0;
			for (const char* p : iconPaths)
			{
				int w = 0, h = 0, ch = 0;
				unsigned char* px = stbi_load(p, &w, &h, &ch, 4);
				if (px) { images[n].width = w; images[n].height = h; images[n].pixels = px; ++n; }
			}
			if (n > 0)
				glfwSetWindowIcon(native, n, images);
			for (int i = 0; i < n; ++i)
				stbi_image_free(images[i].pixels);
		}

		// Paint the window the loading screen's dark ground immediately so its
		// first presented pixels aren't white (kills the startup flash) and match
		// the teal-on-dark splash — no parchment/yellow flash before it appears.
		Hazel::RenderCommand::SetClearColor(glm::vec4{ 0.039f, 0.071f, 0.106f, 1.0f });
		Hazel::RenderCommand::Clear();
		GetWindow().OnUpdate();   // swap buffers now

		PushLayer(new HistoricalMap::HistoricalMapLayer());
	}
};

Hazel::Application* Hazel::CreateApplication(Hazel::ApplicationCommandLineArgs args)
{
	Hazel::ApplicationSpecification spec;
	spec.Name = "Historical Map";
	spec.WorkingDirectory = FindAppRoot();
	spec.CommandLineArgs = args;
	return new HistoricalMapApp(spec);
}
