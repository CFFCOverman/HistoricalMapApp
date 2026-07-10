#pragma once

// AiConfig (M71) — where the LLM (Anthropic) credentials come from.
//
// Resolution order (first non-empty wins), so nothing secret is hard-coded or
// committed:
//   1. Environment variables: HM_AI_API_KEY, HM_AI_MODEL.
//   2. assets/ai_config.json  (gitignored):
//        { "api_key": "sk-ant-...", "model": "claude-3-5-haiku-latest" }
//
// If no key is found, Ok() is false and the app quietly falls back to the
// offline AIService for Ask AI — the feature degrades, it never breaks.

#include <string>

namespace HistoricalMap {

	struct AiConfig
	{
		// "anthropic" | "openai" | "openai-compat"
		std::string Provider = "anthropic";
		std::string ApiKey;
		std::string Model;      // empty → a provider-appropriate default is used
		// Full HTTPS endpoint for openai-compat (e.g. Groq, Together, a local
		// proxy): "https://api.groq.com/openai/v1/chat/completions".
		std::string BaseUrl;

		// M121 — LOCAL small model (Ollama / LM Studio / llama.cpp server).
		// When UseLocal is true every LLM feature (Ask AI, analysis, entity
		// extraction, current events) talks to LocalEndpoint instead of the
		// cloud — no API key, no internet, the model runs on this machine.
		// The endpoint must expose the OpenAI-compatible /v1/chat/completions
		// (Ollama, LM Studio and llama.cpp server all do).
		bool        UseLocal = false;
		std::string LocalEndpoint = "http://127.0.0.1:11434";   // Ollama default
		std::string LocalModel;   // e.g. "llama3.2", "qwen2.5:3b" — pick in Settings

		// M100 — optional Google Programmable Search credentials for the Web
		// channel. Wikipedia needs none; Google needs both a key and a search
		// engine id. Env: HM_GOOGLE_API_KEY / HM_GOOGLE_CX.
		std::string GoogleApiKey;
		std::string GoogleCx;

		// M121: local mode needs no key — a reachable endpoint is enough.
		bool Ok() const { return UseLocal ? !LocalEndpoint.empty() : !ApiKey.empty(); }
		bool GoogleOk() const { return !GoogleApiKey.empty() && !GoogleCx.empty(); }

		// The default model for this provider when Model is left blank.
		std::string EffectiveModel() const
		{
			if (UseLocal) return LocalModel.empty() ? "llama3.2" : LocalModel;   // M121
			if (!Model.empty()) return Model;
			if (Provider == "openai" || Provider == "openai-compat") return "gpt-4o-mini";
			return "claude-3-5-haiku-latest";
		}
	};

	// Read env vars first, then assets/ai_config.json. Never throws.
	AiConfig LoadAiConfig();

	// Write assets/ai_config.json (api_key + model) so the in-app AI settings
	// page can persist a key the user pastes. Returns false on write failure.
	// Note: env vars still take priority at load time.
	bool SaveAiConfig(const AiConfig& cfg);

	// True if HM_AI_API_KEY is set in the environment (which overrides the file).
	bool AiKeyFromEnv();

} // namespace HistoricalMap
