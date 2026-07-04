include "./vendor/premake/premake_customization/solution_items.lua"
include "Dependencies.lua"

-- The product is HistoricalMapApp; Hazel is the engine library underneath.
-- This names the generated solution HistoricalMapApp.sln and makes the app
-- the startup project (F5 runs the globe, not the editor).
workspace "HistoricalMapApp"
	architecture "x86_64"
	startproject "HistoricalMapApp"

	configurations
	{
		"Debug",
		"Release",
		"Dist"
	}

	solution_items
	{
		".editorconfig"
	}

	flags
	{
		"MultiProcessorCompile"
	}

outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

group "Dependencies"
	include "vendor/premake"
	include "Hazel/vendor/Box2D"
	include "Hazel/vendor/GLFW"
	include "Hazel/vendor/Glad"
	include "Hazel/vendor/msdf-atlas-gen"
	include "Hazel/vendor/imgui"
	include "Hazel/vendor/yaml-cpp"
group ""

group "Core"
	include "Hazel"
	include "Hazel-ScriptCore"
group ""

group "App"
	include "HistoricalMapApp"
group ""

group "Tools"
	include "Hazelnut"
group ""

group "Misc"
	include "Sandbox"
group ""
