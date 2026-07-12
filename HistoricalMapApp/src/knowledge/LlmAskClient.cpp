#include "LlmAskClient.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

namespace HistoricalMap {

	static const char* kCacheDir = "assets/ai_cache";

	// ------------------------------------------------------------------
	//  Small JSON helpers (self-contained).
	// ------------------------------------------------------------------
	static void AppendUtf8(std::string& out, uint32_t cp)
	{
		if (cp < 0x80) out += (char)cp;
		else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
		else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
	}

	// Escape a UTF-8 string as a JSON string body (UTF-8 bytes pass through).
	static std::string JsonEscape(const std::string& s)
	{
		std::string out;
		out.reserve(s.size() + 16);
		for (unsigned char c : s)
		{
			switch (c)
			{
				case '"':  out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\n': out += "\\n";  break;
				case '\r': out += "\\r";  break;
				case '\t': out += "\\t";  break;
				default:
					if (c < 0x20)
					{
						char buf[8];
						std::snprintf(buf, sizeof(buf), "\\u%04x", (int)c);
						out += buf;
					}
					else out += (char)c;
			}
		}
		return out;
	}

	// Find "key":"<value>" at/after `from`, unescape the value into `out`.
	static bool FindJsonString(const std::string& json, const std::string& key,
	                           size_t from, std::string& out)
	{
		const std::string needle = "\"" + key + "\":\"";
		const size_t start = json.find(needle, from);
		if (start == std::string::npos) return false;
		out.clear();
		size_t i = start + needle.size();
		while (i < json.size())
		{
			const char c = json[i];
			if (c == '"') return true;
			if (c == '\\' && i + 1 < json.size())
			{
				const char e = json[i + 1];
				switch (e)
				{
					case 'n': out += '\n'; i += 2; break;
					case 't': out += '\t'; i += 2; break;
					case 'r': i += 2; break;
					case '"': out += '"';  i += 2; break;
					case '\\': out += '\\'; i += 2; break;
					case '/': out += '/';  i += 2; break;
					case 'u':
						if (i + 5 < json.size())
						{
							uint32_t cp = (uint32_t)std::strtoul(json.substr(i + 2, 4).c_str(), nullptr, 16);
							if (cp >= 0xD800 && cp <= 0xDBFF && i + 11 < json.size() &&
							    json[i + 6] == '\\' && json[i + 7] == 'u')
							{
								const uint32_t lo = (uint32_t)std::strtoul(json.substr(i + 8, 4).c_str(), nullptr, 16);
								cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
								i += 12;
							}
							else i += 6;
							AppendUtf8(out, cp);
						}
						else i += 2;
						break;
					default: out += e; i += 2; break;
				}
				continue;
			}
			out += c;
			++i;
		}
		return false;
	}

	// ------------------------------------------------------------------
	//  Disk cache
	// ------------------------------------------------------------------
	static std::string CacheKey(const std::string& model, const std::string& sys,
	                            const std::string& user)
	{
		const std::string blob = model + "\x1f" + sys + "\x1f" + user;
		const size_t h = std::hash<std::string>{}(blob);
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%016zx", h);
		return buf;
	}

	static bool ReadCache(const std::string& key, std::string& out)
	{
		std::ifstream in(std::string(kCacheDir) + "/" + key + ".txt", std::ios::binary);
		if (!in) return false;
		std::stringstream ss; ss << in.rdbuf();
		out = ss.str();
		return !out.empty();
	}

	static void WriteCache(const std::string& key, const std::string& text)
	{
		std::error_code ec;
		std::filesystem::create_directories(kCacheDir, ec);
		const std::string tmp = std::string(kCacheDir) + "/" + key + ".txt.tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) return;
			out << text;
		}
		std::filesystem::rename(tmp, std::string(kCacheDir) + "/" + key + ".txt", ec);
	}

	// ------------------------------------------------------------------
	//  Anthropic request
	// ------------------------------------------------------------------
	static std::wstring AsciiToWide(const std::string& s)
	{
		return std::wstring(s.begin(), s.end());   // headers/key are ASCII
	}

	// --- Per-provider request assembly + response parsing (M75) ---

	static std::string BuildAnthropicBody(const std::string& model, const std::string& sys,
	                                      const std::string& user)
	{
		std::string b = "{\"model\":\"" + JsonEscape(model) + "\",";
		b += "\"max_tokens\":1024,";
		b += "\"system\":\"" + JsonEscape(sys) + "\",";
		b += "\"messages\":[{\"role\":\"user\",\"content\":\"" + JsonEscape(user) + "\"}]}";
		return b;
	}

	// OpenAI chat/completions: system + user as two messages.
	static std::string BuildOpenAiBody(const std::string& model, const std::string& sys,
	                                   const std::string& user,
	                                   const std::string& responseFormat = std::string())
	{
		std::string b = "{\"model\":\"" + JsonEscape(model) + "\",";
		b += "\"max_tokens\":1024,";
		// M152: strong constraint - a raw JSON "response_format" fragment (e.g.
		// a json_schema) forces the local/OpenAI-compatible server to emit only
		// structurally valid JSON. Empty for prose requests (deep answer).
		if (!responseFormat.empty())
			b += "\"response_format\":" + responseFormat + ",";
		b += "\"messages\":[{\"role\":\"system\",\"content\":\"" + JsonEscape(sys) + "\"},";
		b += "{\"role\":\"user\",\"content\":\"" + JsonEscape(user) + "\"}]}";
		return b;
	}

	// Split "https://host/path" → host, path.
	static void SplitUrl(const std::string& url, std::string& host, std::string& path)
	{
		std::string u = url;
		const size_t s = u.find("://");
		if (s != std::string::npos) u = u.substr(s + 3);
		const size_t slash = u.find('/');
		if (slash == std::string::npos) { host = u; path = "/v1/chat/completions"; }
		else { host = u.substr(0, slash); path = u.substr(slash); }
	}

	// M121: parse "http://127.0.0.1:11434[/path]" → host / port / secure / path.
	// A bare host (no path, or just "/") gets the OpenAI-compatible default.
	static void ParseEndpoint(const std::string& url, std::wstring& host,
	                          unsigned short& port, bool& secure, std::wstring& path)
	{
		std::string u = url;
		// Local model endpoints are plaintext HTTP by default. Only an explicit
		// "https://" opts into TLS - otherwise a scheme-less "127.0.0.1:1234"
		// would wrongly try a TLS handshake against a plaintext port and fail.
		secure = false; port = 80;
		if (u.rfind("https://", 0) == 0)     { secure = true;  port = 443; u = u.substr(8); }
		else if (u.rfind("http://", 0) == 0) { secure = false; port = 80;  u = u.substr(7); }

		std::string hostport = u, p = "/v1/chat/completions";
		const size_t slash = u.find('/');
		if (slash != std::string::npos)
		{
			hostport = u.substr(0, slash);
			if (slash + 1 < u.size()) p = u.substr(slash);
		}
		std::string h = hostport;
		const size_t colon = hostport.find(':');
		if (colon != std::string::npos)
		{
			h = hostport.substr(0, colon);
			const int prt = std::atoi(hostport.c_str() + colon + 1);
			if (prt > 0 && prt < 65536) port = (unsigned short)prt;
		}
		// Force IPv4 loopback: on Windows "localhost" often resolves to IPv6
		// ::1 first, but Ollama / LM Studio bind to 127.0.0.1 (IPv4) only, so a
		// "localhost" endpoint yields ERROR_WINHTTP_CANNOT_CONNECT (12029).
		if (h == "localhost") h = "127.0.0.1";
		host = AsciiToWide(h);
		path = AsciiToWide(p);
	}

	// M121: collect every "key":"value" occurrence (model lists are flat).
	static void ScanJsonStrings(const std::string& json, const std::string& key,
	                            std::vector<std::string>& out)
	{
		const std::string needle = "\"" + key + "\":\"";
		size_t pos = 0;
		while ((pos = json.find(needle, pos)) != std::string::npos)
		{
			std::string val;
			size_t i = pos + needle.size();
			while (i < json.size() && json[i] != '"')
			{
				if (json[i] == '\\' && i + 1 < json.size()) { val += json[i + 1]; i += 2; }
				else val += json[i++];
			}
			if (!val.empty()) out.push_back(val);
			pos = i;
		}
	}

	// M135: endpoint + headers for the configured provider (shared by the
	// single-turn and the chat request builders). Returns true when the
	// request must use the Anthropic body shape (system field + messages).
	static bool PrepareTransport(const AiConfig& cfg,
	                             std::wstring& host, unsigned short& port, bool& secure,
	                             std::wstring& path, std::wstring& headers)
	{
		port = 443; secure = true;

		// M121: local model server — plain HTTP, OpenAI-compatible, no key.
		if (cfg.UseLocal)
		{
			ParseEndpoint(cfg.LocalEndpoint.empty() ? "http://127.0.0.1:11434"
			                                        : cfg.LocalEndpoint,
			              host, port, secure, path);
			headers = L"content-type: application/json\r\n";
			return false;
		}

		if (cfg.Provider == "anthropic")
		{
			host    = L"api.anthropic.com";
			path    = L"/v1/messages";
			headers = L"x-api-key: " + AsciiToWide(cfg.ApiKey) + L"\r\n"
			          L"anthropic-version: 2023-06-01\r\n"
			          L"content-type: application/json\r\n";
			return true;
		}

		// openai / openai-compat
		if (cfg.Provider == "openai-compat" && !cfg.BaseUrl.empty())
		{
			std::string h, p;
			SplitUrl(cfg.BaseUrl, h, p);
			host = AsciiToWide(h); path = AsciiToWide(p);
		}
		else { host = L"api.openai.com"; path = L"/v1/chat/completions"; }
		headers = L"Authorization: Bearer " + AsciiToWide(cfg.ApiKey) + L"\r\n"
		          L"content-type: application/json\r\n";
		return false;
	}

	// Produce host/port/path/headers/body for the configured provider.
	static void PrepareRequest(const AiConfig& cfg, const std::string& sys, const std::string& user,
	                           std::wstring& host, unsigned short& port, bool& secure,
	                           std::wstring& path,
	                           std::wstring& headers, std::string& body,
	                           const std::string& responseFormat = std::string())
	{
		const bool anthropic = PrepareTransport(cfg, host, port, secure, path, headers);
		const std::string model = cfg.EffectiveModel();
		body = anthropic ? BuildAnthropicBody(model, sys, user)
		                 : BuildOpenAiBody(model, sys, user, responseFormat);
	}

	// --- M135: multi-turn chat bodies ---

	// Serialize the transcript as a messages array (shared JSON fragment).
	// `leadingSystem` prepends {"role":"system","content":sys} — the OpenAI
	// shape; Anthropic passes false and sends `sys` as the top-level field.
	static std::string BuildMessagesArray(const std::vector<LlmChatTurn>& turns,
	                                      bool leadingSystem,
	                                      const std::string& sys)
	{
		std::string b = "[";
		bool first = true;
		if (leadingSystem)
		{
			b += "{\"role\":\"system\",\"content\":\"" + JsonEscape(sys) + "\"}";
			first = false;
		}
		for (const auto& t : turns)
		{
			if (!first) b += ",";
			first = false;
			b += "{\"role\":\"";
			b += t.FromUser ? "user" : "assistant";
			b += "\",\"content\":\"" + JsonEscape(t.Text) + "\"}";
		}
		b += "]";
		return b;
	}

	static std::string BuildAnthropicChatBody(const std::string& model, const std::string& sys,
	                                          const std::vector<LlmChatTurn>& turns)
	{
		std::string b = "{\"model\":\"" + JsonEscape(model) + "\",";
		b += "\"max_tokens\":1024,";
		b += "\"system\":\"" + JsonEscape(sys) + "\",";
		b += "\"messages\":" + BuildMessagesArray(turns, false, sys) + "}";
		return b;
	}

	static std::string BuildOpenAiChatBody(const std::string& model, const std::string& sys,
	                                       const std::vector<LlmChatTurn>& turns)
	{
		std::string b = "{\"model\":\"" + JsonEscape(model) + "\",";
		b += "\"max_tokens\":1024,";
		b += "\"messages\":" + BuildMessagesArray(turns, true, sys) + "}";
		return b;
	}

	// M135: normalize a transcript into what the APIs accept — first message
	// from the user, strictly alternating roles, ending on a user turn.
	// Same-role neighbours are merged; an assistant-first transcript (the
	// auto-overview opened the conversation) gets a synthetic opening; a
	// transcript that ends on the assistant gets a synthetic "continue".
	static std::vector<LlmChatTurn> NormalizeTurns(std::vector<LlmChatTurn> in)
	{
		std::vector<LlmChatTurn> out;
		for (auto& t : in)
		{
			if (t.Text.empty()) continue;
			if (!out.empty() && out.back().FromUser == t.FromUser)
			{
				out.back().Text += "\n\n" + t.Text;
				continue;
			}
			out.push_back(std::move(t));
		}
		if (out.empty() || !out.front().FromUser)
			out.insert(out.begin(), LlmChatTurn{ true,
				"(none - analyze these materials however you judge most insightful)" });
		if (!out.back().FromUser)
			out.push_back(LlmChatTurn{ true,
				"(continue - what else do the materials reveal?)" });
		return out;
	}

	// Extract the answer text from a 200 response, per provider.
	static bool ParseAnswer(const std::string& provider, const std::string& respBody,
	                        std::string& out)
	{
		if (provider == "anthropic")   // (local mode passes "openai" here — M121)
		{
			const size_t cpos = respBody.find("\"content\"");      // content[0].text
			return FindJsonString(respBody, "text", cpos == std::string::npos ? 0 : cpos, out) &&
			       !out.empty();
		}
		const size_t mpos = respBody.find("\"message\"");          // choices[0].message.content
		return FindJsonString(respBody, "content", mpos == std::string::npos ? 0 : mpos, out) &&
		       !out.empty();
	}

	void LlmAskClient::AskAsync(const std::string& systemPrompt,
	                            const std::string& userMessage,
	                            Callback cb,
	                            const std::string& responseFormat)
	{
		// Reap any previous request first (only one in flight at a time).
		Stop();
		m_Cancel.store(false);

		const std::string key = CacheKey((m_Cfg.UseLocal ? std::string("local")
		                                                 : m_Cfg.Provider) +
		                                 ":" + m_Cfg.EffectiveModel() +
		                                 (responseFormat.empty() ? "" : "#json"),
		                                 systemPrompt, userMessage);
		AiConfig cfg = m_Cfg;   // snapshot for the worker

		m_Thread = std::thread([this, key, cfg, systemPrompt, userMessage, responseFormat,
		                        cb = std::move(cb)]() mutable
		{
			LlmResult r;

			// 1. Cache hit → return immediately, no network.
			std::string cached;
			if (ReadCache(key, cached))
			{
				r.Ok = true; r.Text = std::move(cached); r.FromCache = true;
				Hazel::Application::Get().SubmitToMainThread(
					[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
				return;
			}
			if (m_Cancel.load()) return;

			// 2. POST to the configured provider (cloud, or the local server).
			std::wstring host, path, headers; std::string body;
			unsigned short port = 443; bool secure = true;
			PrepareRequest(cfg, systemPrompt, userMessage, host, port, secure,
			               path, headers, body, responseFormat);

			HttpResponse resp;
			HttpPostEx(host, port, secure, path, headers, body, resp, &m_Http);
			if (m_Cancel.load()) return;

			if (resp.Status == 200)
			{
				std::string text;
				if (ParseAnswer(cfg.UseLocal ? "openai" : cfg.Provider, resp.Body, text))
				{
					r.Ok = true; r.Text = text;
					WriteCache(key, text);
				}
				else r.Error = "Model returned no text.";
			}
			else
			{
				std::string msg;
				if (FindJsonString(resp.Body, "message", 0, msg) && !msg.empty())
					r.Error = "AI error: " + msg;
				else
					r.Error = resp.Error.empty() ? "AI request failed." : ("AI request failed: " + resp.Error);
			}

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
		});
	}

	void LlmAskClient::ChatAsync(const std::string& systemPrompt,
	                             std::vector<LlmChatTurn> turns,
	                             Callback cb)
	{
		// Same single-worker contract as AskAsync.
		Stop();
		m_Cancel.store(false);

		turns = NormalizeTurns(std::move(turns));

		// Cache key spans the WHOLE transcript, so replaying a conversation
		// (same materials, same questions) is instant and works offline.
		std::string blob;
		for (const auto& t : turns)
			blob += std::string(t.FromUser ? "U\x1e" : "A\x1e") + t.Text + "\x1f";
		const std::string key = CacheKey((m_Cfg.UseLocal ? std::string("local")
		                                                 : m_Cfg.Provider) +
		                                 ":" + m_Cfg.EffectiveModel(),
		                                 systemPrompt, blob);
		AiConfig cfg = m_Cfg;   // snapshot for the worker

		m_Thread = std::thread([this, key, cfg, systemPrompt,
		                        turns = std::move(turns), cb = std::move(cb)]() mutable
		{
			LlmResult r;

			// 1. Cache hit → return immediately, no network.
			std::string cached;
			if (ReadCache(key, cached))
			{
				r.Ok = true; r.Text = std::move(cached); r.FromCache = true;
				Hazel::Application::Get().SubmitToMainThread(
					[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
				return;
			}
			if (m_Cancel.load()) return;

			// 2. POST the whole conversation to the configured provider.
			std::wstring host, path, headers;
			unsigned short port = 443; bool secure = true;
			const bool anthropic = PrepareTransport(cfg, host, port, secure, path, headers);
			const std::string body = anthropic
				? BuildAnthropicChatBody(cfg.EffectiveModel(), systemPrompt, turns)
				: BuildOpenAiChatBody(cfg.EffectiveModel(), systemPrompt, turns);

			HttpResponse resp;
			HttpPostEx(host, port, secure, path, headers, body, resp, &m_Http);
			if (m_Cancel.load()) return;

			if (resp.Status == 200)
			{
				std::string text;
				if (ParseAnswer(cfg.UseLocal ? "openai" : cfg.Provider, resp.Body, text))
				{
					r.Ok = true; r.Text = text;
					WriteCache(key, text);
				}
				else r.Error = "Model returned no text.";
			}
			else
			{
				std::string msg;
				if (FindJsonString(resp.Body, "message", 0, msg) && !msg.empty())
					r.Error = "AI error: " + msg;
				else
					r.Error = resp.Error.empty() ? "AI request failed." : ("AI request failed: " + resp.Error);
			}

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
		});
	}

	void LlmAskClient::ListModelsAsync(std::string endpoint, ModelsCallback cb)
	{
		// M121: same single-worker contract as AskAsync.
		Stop();
		m_Cancel.store(false);

		m_Thread = std::thread([this, endpoint = std::move(endpoint),
		                        cb = std::move(cb)]() mutable
		{
			ModelList r;

			std::wstring host, path; unsigned short port = 80; bool secure = false;
			ParseEndpoint(endpoint.empty() ? "http://127.0.0.1:11434" : endpoint,
			              host, port, secure, path);

			// 1. Ollama's native list: GET /api/tags → models[].name
			HttpResponse resp;
			HttpGetEx(host, port, secure, L"/api/tags", resp, &m_Http);
			if (m_Cancel.load()) return;
			if (resp.Status == 200)
				ScanJsonStrings(resp.Body, "name", r.Models);

			// 2. OpenAI-compatible fallback: GET /v1/models → data[].id
			//    (LM Studio, llama.cpp server, vLLM...)
			if (r.Models.empty())
			{
				HttpGetEx(host, port, secure, L"/v1/models", resp, &m_Http);
				if (m_Cancel.load()) return;
				if (resp.Status == 200)
					ScanJsonStrings(resp.Body, "id", r.Models);
			}

			// De-duplicate, preserving order.
			{
				std::vector<std::string> uniq;
				for (const auto& m : r.Models)
				{
					bool dup = false;
					for (const auto& u : uniq) if (u == m) { dup = true; break; }
					if (!dup) uniq.push_back(m);
				}
				r.Models = std::move(uniq);
			}

			r.Ok = !r.Models.empty();
			if (!r.Ok)
				r.Error = resp.Error.empty()
					? "No models found - is the local server running?"
					: ("Local server unreachable: " + resp.Error);

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
		});
	}

	void LlmAskClient::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);
		if (m_Thread.joinable())
			m_Thread.join();
	}

	LlmResult LlmAskClient::Complete(const std::string& systemPrompt,
	                                 const std::string& userMessage,
	                                 HttpAbortSlot* abort) const
	{
		LlmResult r;
		if (!m_Cfg.Ok()) { r.Error = "No API key."; return r; }

		std::wstring host, path, headers; std::string body;
		unsigned short port = 443; bool secure = true;
		PrepareRequest(m_Cfg, systemPrompt, userMessage, host, port, secure,
		               path, headers, body);

		HttpResponse resp;
		HttpPostEx(host, port, secure, path, headers, body, resp, abort);

		if (resp.Status == 200)
		{
			std::string text;
			if (ParseAnswer(m_Cfg.UseLocal ? "openai" : m_Cfg.Provider, resp.Body, text))
			{
				r.Ok = true; r.Text = std::move(text);
			}
			else r.Error = "Model returned no text.";
		}
		else
		{
			std::string msg;
			if (FindJsonString(resp.Body, "message", 0, msg) && !msg.empty())
				r.Error = "AI error: " + msg;
			else
				r.Error = resp.Error.empty() ? "AI request failed." : ("AI request failed: " + resp.Error);
		}
		return r;
	}

} // namespace HistoricalMap
