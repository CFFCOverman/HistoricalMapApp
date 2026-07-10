#include "AiConfig.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace HistoricalMap {

	static std::string EnvOr(const char* name)
	{
#ifdef HZ_PLATFORM_WINDOWS
		// std::getenv is fine on Windows for our purposes; MSVC warns but it works.
		char* v = nullptr;
		size_t len = 0;
		if (_dupenv_s(&v, &len, name) == 0 && v)
		{
			std::string out(v);
			free(v);
			return out;
		}
		return {};
#else
		const char* v = std::getenv(name);
		return v ? std::string(v) : std::string{};
#endif
	}

	AiConfig LoadAiConfig()
	{
		AiConfig cfg;

		// 1. Environment variables win.
		cfg.ApiKey = EnvOr("HM_AI_API_KEY");
		const std::string envModel = EnvOr("HM_AI_MODEL");
		if (!envModel.empty()) cfg.Model = envModel;
		const std::string envProv = EnvOr("HM_AI_PROVIDER");
		if (!envProv.empty()) cfg.Provider = envProv;
		const std::string envBase = EnvOr("HM_AI_BASE_URL");
		if (!envBase.empty()) cfg.BaseUrl = envBase;
		cfg.GoogleApiKey = EnvOr("HM_GOOGLE_API_KEY");
		cfg.GoogleCx     = EnvOr("HM_GOOGLE_CX");

		// NOTE: we no longer early-out when the LLM key came from the environment.
		// The Google credentials may still live in the file, and vice versa — each
		// field falls back independently (env wins per-field, not per-file).
		const bool llmFromEnv = cfg.Ok();
		if (llmFromEnv)
			HZ_INFO("AiConfig: using API key from environment (provider {}).", cfg.Provider);

		// 2. assets/ai_config.json (gitignored).
		std::ifstream in("assets/ai_config.json");
		if (!in)
			return cfg;   // no config file → env-only (possibly nothing at all)

		std::stringstream ss; ss << in.rdbuf();
		try
		{
			YAML::Node root = YAML::Load(ss.str());   // JSON is a YAML subset
			if (root && root.IsMap())
			{
				// Env wins per-field: only fill what the environment left empty.
				if (!llmFromEnv && root["api_key"]) cfg.ApiKey = root["api_key"].as<std::string>("");
				if (root["model"])    cfg.Model    = root["model"].as<std::string>(cfg.Model);
				if (root["provider"]) cfg.Provider = root["provider"].as<std::string>(cfg.Provider);
				if (root["base_url"]) cfg.BaseUrl  = root["base_url"].as<std::string>("");
				// M121: local model settings.
				if (root["use_local"])      cfg.UseLocal      = root["use_local"].as<bool>(false);
				if (root["local_endpoint"]) cfg.LocalEndpoint = root["local_endpoint"].as<std::string>(cfg.LocalEndpoint);
				if (root["local_model"])    cfg.LocalModel    = root["local_model"].as<std::string>("");
				if (cfg.GoogleApiKey.empty() && root["google_api_key"])
					cfg.GoogleApiKey = root["google_api_key"].as<std::string>("");
				if (cfg.GoogleCx.empty() && root["google_cx"])
					cfg.GoogleCx = root["google_cx"].as<std::string>("");
			}
		}
		catch (const std::exception& e)
		{
			HZ_WARN("AiConfig: parse error in assets/ai_config.json: {}", e.what());
		}

		if (cfg.Ok() && !llmFromEnv)
			HZ_INFO("AiConfig: using API key from assets/ai_config.json (model {}).", cfg.Model);
		if (cfg.GoogleOk())
			HZ_INFO("AiConfig: Google Custom Search credentials found — Web channel can use Google.");
		return cfg;
	}

	bool AiKeyFromEnv()
	{
		return !EnvOr("HM_AI_API_KEY").empty();
	}

	// Minimal JSON string escape (keys/models are ASCII, but be safe).
	static std::string JsonEsc(const std::string& s)
	{
		std::string o;
		for (unsigned char c : s)
		{
			if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
			else if (c == '\n') o += "\\n";
			else if (c == '\r') o += "\\r";
			else if (c == '\t') o += "\\t";
			else if (c >= 0x20) o += (char)c;
		}
		return o;
	}

	bool SaveAiConfig(const AiConfig& cfg)
	{
		std::error_code ec;
		std::filesystem::create_directories("assets", ec);
		std::ofstream out("assets/ai_config.json", std::ios::binary | std::ios::trunc);
		if (!out)
		{
			HZ_WARN("AiConfig: could not write assets/ai_config.json.");
			return false;
		}
		out << "{\n";
		out << "  \"provider\": \"" << JsonEsc(cfg.Provider) << "\",\n";
		out << "  \"api_key\": \""  << JsonEsc(cfg.ApiKey)   << "\",\n";
		out << "  \"model\": \""    << JsonEsc(cfg.Model)    << "\",\n";
		out << "  \"base_url\": \"" << JsonEsc(cfg.BaseUrl)  << "\",\n";
		out << "  \"use_local\": " << (cfg.UseLocal ? "true" : "false") << ",\n";
		out << "  \"local_endpoint\": \"" << JsonEsc(cfg.LocalEndpoint) << "\",\n";
		out << "  \"local_model\": \""    << JsonEsc(cfg.LocalModel)    << "\",\n";
		out << "  \"google_api_key\": \"" << JsonEsc(cfg.GoogleApiKey) << "\",\n";
		out << "  \"google_cx\": \""      << JsonEsc(cfg.GoogleCx)     << "\"\n";
		out << "}\n";
		return true;
	}

} // namespace HistoricalMap
