// OpenAI-compatible chat completions client (LM Studio, llama.cpp server,
// Ollama, vLLM, ...), streaming over server-sent events.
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
    int max_tokens = 400;
    std::vector<std::string> stop;  // generation stops before any of these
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
};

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

} // namespace vnhook
