// OpenAI-compatible chat completions client (LM Studio, llama.cpp server,
// Ollama, vLLM, OpenAI, OpenRouter, Google's Gemini API, ...), streaming over
// server-sent events.
//
// Servers differ in which request fields they accept: OpenAI's reasoning
// models (gpt-5.x, o-series) reject max_tokens, stop and sometimes
// temperature / top_p, llama.cpp extensions such as top_k are unknown to
// OpenAI and Gemini, and each Gemini model takes its own reasoning efforts.
// When a server rejects a field with HTTP 400, the client adjusts the request
// (drops the field, or switches to the value or field the error suggests),
// retries, and remembers the adjustment for that endpoint + model.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace vnhook {

struct LlmSettings {
    std::string api_base = "http://127.0.0.1:1234/v1";  // without /chat/completions
    std::string model;
    std::string api_key;  // sent as "Authorization: Bearer ..." when set
    // Low-randomness sampling: in testing, higher temperatures made the model
    // add more stage directions and notes.
    double temperature = 0.1;
    double top_p = 0.8;
    int top_k = 20;                 // 0: server default (not sent)
    double repeat_penalty = 0;      // 0: server default (not sent)
    int max_tokens = 400;           // visible output; sent as max_completion_tokens where required
    std::vector<std::string> stop;  // generation stops before any of these
    // Reasoning models: "none", "minimal", "low", ... (empty: not sent, server
    // default). A value the model rejects is replaced by the lowest it accepts.
    std::string reasoning_effort;
    // Extra completion tokens allowed for hidden reasoning, added to max_tokens
    // when a reasoning model may reason (effort not "none" / "minimal").
    int reasoning_budget = 2048;
    int timeout_ms = 120000;
};

struct ChatMessage {
    std::string role;  // "system", "user" or "assistant"
    std::string content;
};

struct LlmStats {
    int prompt_tokens = -1;      // as reported by the server, -1 if not
    int completion_tokens = -1;
    int first_token_ms = -1;
    int total_ms = 0;
    std::string adjustments;     // request changes learned from server errors during this call
};

// Forgets all learned request adjustments (tests).
void llm_reset_adjustments();

// Runs one completion. `on_text` receives the accumulated raw output after
// every streamed chunk. Returns false with `err` set on failure; err is
// "aborted" when `should_abort` cancelled the request.
bool llm_chat(const LlmSettings& s, const std::vector<ChatMessage>& messages,
              const std::function<void(const std::string& raw_so_far)>& on_text,
              const std::function<bool()>& should_abort, std::string& out, std::string& err,
              LlmStats* stats = nullptr);

// GET {api_base}/models: verifies the server is reachable and the API key is
// accepted, and returns the model ids it offers.
bool llm_list_models(const LlmSettings& s, std::vector<std::string>& ids, std::string& err);

// Whether `api_base` is Google's Gemini API
// (https://generativelanguage.googleapis.com/v1beta/openai).
bool llm_is_gemini_api(const std::string& api_base);

// The API key the environment holds for `api_base`: $GEMINI_API_KEY for the
// Gemini API, otherwise $LM_API_TOKEN, then $OPENAI_API_KEY. Empty if unset.
// Neither kind is sent to the other's server.
std::string llm_env_api_key(const std::string& api_base);

} // namespace vnhook
