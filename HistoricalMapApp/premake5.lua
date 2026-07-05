project "HistoricalMapApp"
	kind "ConsoleApp"
	language "C++"
	cppdialect "C++17"
	staticruntime "off"

	targetdir ("%{wks.location}/bin/" .. outputdir .. "/%{prj.name}")
	objdir    ("%{wks.location}/bin-int/" .. outputdir .. "/%{prj.name}")

	files
	{
		"src/**.h",
		"src/**.cpp",
	}

	includedirs
	{
		"%{wks.location}/Hazel/vendor/spdlog/include",
		"%{wks.location}/Hazel/src",
		"%{wks.location}/Hazel/vendor",
		"%{IncludeDir.glm}",
		"%{IncludeDir.entt}",
		"%{IncludeDir.ImGui}",
		"%{IncludeDir.yaml_cpp}",
		"%{IncludeDir.GLFW}",
		-- Module folders (M62): quoted includes resolve across modules.
		"src",
		"src/core",       -- app layer, session, localization, helpers
		"src/world",      -- globe math, cameras, plates, coastlines
		"src/data",       -- databases + geojson loaders + notes
		"src/knowledge",  -- similarity, AI service, briefing clients
		"src/net",        -- Wikipedia clients (WinHTTP + stubs)
		"src/media",      -- music player backends
	}

	links
	{
		"Hazel",
		"yaml-cpp",
	}

	filter "system:windows"
		systemversion "latest"
		defines { "HZ_PLATFORM_WINDOWS" }
		links { "winhttp.lib", "winmm.lib" }   -- Wikipedia client + MCI soundtrack
		buildoptions { "/utf-8" }      -- Chinese string literals must stay UTF-8

	filter "configurations:Debug"
		defines "HZ_DEBUG"
		runtime "Debug"
		symbols "on"

	filter "configurations:Release"
		defines "HZ_RELEASE"
		runtime "Release"
		optimize "on"

	filter "configurations:Dist"
		defines "HZ_DIST"
		runtime "Release"
		optimize "on"
