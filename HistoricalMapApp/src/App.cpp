// HistoricalMapApp — entry point.
// Drops into the Hazel solution alongside Sandbox/Hazelnut.
//
// Convention follows Hazel: subclass Application, push our root Layer,
// implement Hazel::CreateApplication() so EntryPoint.h's main() picks it up.

#include <filesystem>
#include <string>

#include <Hazel.h>
#include <Hazel/Core/EntryPoint.h>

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
		// Launch maximized — the globe deserves the whole screen.
		if (auto* native = (GLFWwindow*)GetWindow().GetNativeWindow())
			glfwMaximizeWindow(native);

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
