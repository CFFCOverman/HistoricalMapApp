#pragma once

// LlmAskClient (M71) — async Anthropic Messages API call for the Ask AI window.
//
// This is a thin transport: the layer builds a grounded prompt (the question
// plus context retrieved from the app's own databases via AIService — i.e. the
// retrieval half of a RAG pipeline), hands it here, and gets back prose.
//
// Behaviour:
//   - Async: AskAsync() returns immediately; the callback runs on the MAIN
//     thread (via Application::SubmitToMainThread), so UI code is safe.
//   - Cached: answers are written to assets/ai_cache/<hash>.txt keyed on the
//     model + system + user text, so repeated questions are instant and work
//     offline. A cache hit skips the network entirely.
//   - Abortable: a new AskAsync (or Stop() on shutdown) cancels any in-flight
//     request so nothing hangs — same HttpAbort mechanism as the enrichment
//     worker.

#include "AiConfig.h"
#include "Http.h"          // HttpAbortSlot

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace HistoricalMap {

	struct LlmResult
	{
		bool        Ok = false;
		std::string Text;     // the model's answer (or a cached copy)
		std::string Error;    // populated when Ok == false
		bool        FromCache = false;
	};

	// M135: one turn of a multi-turn conversation (Simiducer dialogue).
	// FromUser == false means the assistant said it.
	struct LlmChatTurn
	{
		bool        FromUser = true;
		std::string Text;
	};

	class LlmAskClient
	{
	public:
		explicit LlmAskClient(AiConfig cfg) : m_Cfg(std::move(cfg)) {}
		~LlmAskClient() { Stop(); }

		bool Configured() const { return m_Cfg.Ok(); }
		const std::string& Model() const { return m_Cfg.Model; }

		using Callback = std::function<void(LlmResult)>;

		// Start a request. Reaps any previous one first (abort + join), so only
		// one is ever in flight. `cb` runs on the main thread.
		void AskAsync(const std::string& systemPrompt,
		              const std::string& userMessage,
		              Callback cb,
		              // M152: optional raw JSON "response_format" fragment (e.g. a
		              // json_schema) - forces structured JSON on local/OpenAI
		              // endpoints. Empty = free-form prose (the default).
		              const std::string& responseFormat = std::string());

		// M135: multi-turn chat — same contract as AskAsync (single in-flight
		// request, main-thread callback, disk cache keyed on the WHOLE
		// transcript) but the model sees the full conversation, so it can
		// answer follow-ups in context. Works with every provider, including
		// the local server (OpenAI-compatible messages array).
		void ChatAsync(const std::string& systemPrompt,
		               std::vector<LlmChatTurn> turns,
		               Callback cb);

		// Cancel any in-flight request and join the worker (UI-safe: the abort
		// makes the join near-instant). Called on shutdown and before restart.
		void Stop();

		// Synchronous, no-cache request — for callers that already run on their
		// own worker thread (e.g. the current-events pipeline). Blocks. `abort`
		// lets another thread cancel it.
		LlmResult Complete(const std::string& systemPrompt,
		                   const std::string& userMessage,
		                   HttpAbortSlot* abort) const;

		// M121: ask a LOCAL model server which models it has installed, so the
		// Settings page can offer a picker instead of a blind text box. Tries
		// Ollama's /api/tags first, then the OpenAI-compatible /v1/models.
		// Async; `cb` runs on the main thread. Reuses the single worker slot
		// (a new Ask or List cancels the previous call).
		struct ModelList
		{
			bool        Ok = false;
			std::vector<std::string> Models;
			std::string Error;
		};
		using ModelsCallback = std::function<void(ModelList)>;
		void ListModelsAsync(std::string endpoint, ModelsCallback cb);

	private:
		AiConfig            m_Cfg;
		std::thread         m_Thread;
		std::atomic<bool>   m_Cancel{ false };
		HttpAbortSlot       m_Http{ nullptr };
	};

} // namespace HistoricalMap
