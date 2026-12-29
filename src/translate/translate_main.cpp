// vnhook-translate: reads lines from the hook, translates them with an LLM
// (any OpenAI-compatible server) or LibreTranslate (free machine
// translation), and sends the translations back for the in-game overlay.
//
// Threads: main reads the hook connection and queues jobs; a worker runs the
// translation. A newly displayed line drops queued jobs and aborts the running
// one, so fast clicking or skip mode never builds a backlog.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../common/config.h"
#include "../common/console.h"
#include "../common/json.h"
#include "../common/net.h"
#include "cache.h"
#include "libre.h"
#include "llm.h"
#include "postprocess.h"
#include "profile.h"

using namespace vnhook;

namespace {

struct Options {
    std::string host = kDefaultHost;
    uint16_t port = kDefaultPort;
    std::string engine = "llm";  // llm | libretranslate
    LlmSettings llm;
    LibreSettings libre;
    std::string profile_path;
    std::string cache_path;
    std::string out_path;
    int context = 8;
    bool overlay = true;
    bool clipboard = false;
    bool use_cache = true;
    bool from_stdin = false;
    bool verbose = false;
};

struct Job {
    enum Kind { Text, Choice } kind = Text;
    int64_t seq = 0, scene = -1, line = -1;
    int64_t index = 0;
    int64_t replaces = -1;  // seq of the partial text this one completes, or -1
    std::string name_ja, text_ja;
    std::string narration;  // --stdin: the line's own narration tag
    // The game's own translation, when it ships one (the hook's "official").
    bool official = false;
    std::string name_official, text_official;
};

class JobQueue {
public:
    void push(Job j) {
        std::lock_guard<std::mutex> lock(mu_);
        if (j.kind == Job::Text) {
            jobs_.clear();
            latest_text_ = j.seq;
        }
        jobs_.push_back(std::move(j));
        cv_.notify_one();
    }
    Job pop() {
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait(lock, [&] { return !jobs_.empty(); });
        Job j = std::move(jobs_.front());
        jobs_.pop_front();
        return j;
    }
    // A job is stale once a later line has been displayed.
    bool stale(const Job& j) const { return latest_text_.load() > j.seq; }

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::atomic<int64_t> latest_text_{-1};
};

// The connection to the hook, shared between reader and worker.
class HookLink {
public:
    void set(net::Socket s) {
        std::lock_guard<std::mutex> lock(mu_);
        sock_ = s;
    }
    void send(const std::string& line) {
        std::lock_guard<std::mutex> lock(mu_);
        if (sock_ != net::kInvalid) net::send_all(sock_, line);
    }

private:
    std::mutex mu_;
    net::Socket sock_ = net::kInvalid;
};

class Transcript {
public:
    void open(const std::string& path) {
        if (!path.empty()) file_.open(std::filesystem::u8path(path), std::ios::app | std::ios::binary);
    }
    void write(const std::string& s) {
        std::lock_guard<std::mutex> lock(mu_);
        console_write(s);
        if (file_) {
            file_ << s;
            file_.flush();
        }
    }

private:
    std::mutex mu_;
    std::ofstream file_;
};

const char* const kIndent = "        ";

class Translator {
public:
    Translator(const Options& opt, const Profile& profile, TranslationCache& cache, HookLink& link, JobQueue& queue,
               Transcript& out)
        : opt_(opt), profile_(profile), cache_(cache), link_(link), queue_(queue), out_(out) {}

    void run() {
        for (;;) {
            Job job = queue_.pop();
            if (!queue_.stale(job)) handle(job);
        }
    }

    // Translates one job on the calling thread (used by --stdin).
    void translate_now(const Job& job) { handle(job); }

private:
    void send(const Job& job, const std::string& name, const std::string& text, bool done) {
        if (!opt_.overlay) return;
        link_.send(JsonObjectWriter()
                       .str("type", "translation")
                       .num("seq", job.seq)
                       .str("name", name)
                       .str("text", text)
                       .boolean("done", done)
                       .line());
    }

    bool libre() const { return opt_.engine == "libretranslate"; }
    const std::string& engine_id() const { return libre() ? opt_.engine : opt_.llm.model; }

    // LibreTranslate, with the profile's names in `text` as its glossary.
    // For a line (`for_line`), it waits while LibreTranslate starts (the
    // launcher starts it with the game) and reports failures. False if
    // aborted or failed.
    bool ask_libre(const Job& job, const std::string& text, const std::string& name_en, std::string& out,
                   bool for_line = true) {
        const auto start = std::chrono::steady_clock::now();
        const auto glossary = libre_glossary(profile_.names, text);
        bool told_waiting = false;
        for (;;) {
            std::string err;
            bool reached = false;
            const auto stale = [&] { return queue_.stale(job); };
            if (libre_translate(opt_.libre, text, glossary, stale, out, err, &reached)) return true;
            if (err == "aborted" || stale()) return false;
            if (for_line && !reached && std::chrono::steady_clock::now() - start < std::chrono::seconds(90)) {
                if (!told_waiting) {
                    send(job, name_en, "[waiting for LibreTranslate...]", false);
                    told_waiting = true;
                }
                for (int i = 0; i < 10 && !stale(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            if (for_line) {
                out_.write(std::string(kIndent) + "! translation failed: " + err + "\n");
                send(job, name_en, "[translation failed: " + err + "]", true);
            }
            return false;
        }
    }

    // English label for the speaker box: glossary, then cache, then the model.
    std::string speaker_label(const Job& job, const std::string& name_ja) {
        std::string en = lookup_name(profile_, name_ja);
        if (!en.empty()) return en;
        // Already English ("Name", "???"): nothing to translate.
        if (std::all_of(name_ja.begin(), name_ja.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }))
            return name_ja;
        const std::string key = "Name\t" + name_ja;
        if (cache_.lookup(key, en)) return en;
        if (libre()) {
            std::string mt;
            if (!ask_libre(job, name_ja, std::string(), mt, false)) return name_ja;
            // "girl" -> "Girl", "six flowers" -> "Six Flowers"
            en = finalize_machine_translation(name_ja, mt);
            while (!en.empty() && (en.back() == '.' || en.back() == '!' || en.back() == '?')) en.pop_back();
            for (size_t i = 0; i < en.size(); ++i) {
                if ((i == 0 || en[i - 1] == ' ') && en[i] >= 'a' && en[i] <= 'z') en[i] = static_cast<char>(en[i] - 32);
            }
            if (en.empty() || en.size() > 40) return name_ja;
            cache_.store(key, en, -1, -1, engine_id());
            return en;
        }
        LlmSettings s = opt_.llm;
        s.max_tokens = 32;
        s.temperature = 0;
        s.stop = {"\n"};
        std::vector<ChatMessage> msgs = {
            {"system",
             "You translate speaker labels from a Japanese visual novel into English. Personal names are "
             "romanized (Hepburn); other labels are translated. Reply with the English label only."},
            {"user", "\xE5\x85\xAD\xE8\x8A\xB1"},  // 六花
            {"assistant", "Rikka"},
            {"user", "\xE5\xA5\xB3\xE3\x81\xAE\xE5\xAD\x90"},  // 女の子
            {"assistant", "Girl"},
            {"user", name_ja},
        };
        std::string raw, err;
        if (!llm_chat(s, msgs, nullptr, nullptr, raw, err)) {
            if (opt_.verbose) out_.write(std::string(kIndent) + "# name label failed: " + err + "\n");
            return name_ja;
        }
        en = strip_added_asides(name_ja, clean_translation(raw, std::string(), true));
        while (!en.empty() && (en.back() == '.' || en.back() == '"')) en.pop_back();
        if (!en.empty() && en.front() == '"') en.erase(0, 1);
        if (en.empty() || en.size() > 40) {
            if (opt_.verbose) out_.write(std::string(kIndent) + "# unusable name label: " + raw + "\n");
            return name_ja;
        }
        cache_.store(key, en, -1, -1, engine_id());
        return en;
    }

    std::vector<ChatMessage> build_messages(const std::string& user) const {
        std::vector<ChatMessage> msgs;
        msgs.push_back({"system", profile_.prompt});
        for (const auto& ex : profile_.examples) {
            msgs.push_back({"user", ex.first});
            msgs.push_back({"assistant", ex.second});
        }
        for (const auto& h : history_) {
            msgs.push_back({"user", h.first});
            msgs.push_back({"assistant", h.second});
        }
        msgs.push_back({"user", user});
        return msgs;
    }

    // Streams a translation into the overlay. False if aborted or failed.
    bool ask_model(const Job& job, const std::string& user, const std::string& name_en, std::string& raw) {
        LlmSettings s = opt_.llm;
        // Single-line source: anything after a newline is commentary.
        if (job.text_ja.find('\n') == std::string::npos) s.stop = {"\n"};
        auto last_sent = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        auto on_text = [&](const std::string& so_far) {
            auto now = std::chrono::steady_clock::now();
            if (now - last_sent < std::chrono::milliseconds(60)) return;
            last_sent = now;
            std::string partial = finalize_translation(job.text_ja, so_far, name_en);
            if (!partial.empty()) send(job, name_en, partial, false);
        };
        const std::vector<ChatMessage> msgs = build_messages(user);
        for (int attempt = 0; attempt < 2; ++attempt) {
            std::string err;
            LlmStats st;
            const bool ok = llm_chat(s, msgs, on_text, [&] { return queue_.stale(job); }, raw, err, &st);
            if (!st.adjustments.empty()) {
                out_.write(std::string(kIndent) + "# adjusted request for " + s.model + ": " + st.adjustments + "\n");
            }
            if (!ok) {
                if (err == "aborted") return false;
                out_.write(std::string(kIndent) + "! translation failed: " + err + "\n");
                send(job, name_en, "[translation failed: " + err + "]", true);
                return false;
            }
            if (opt_.verbose) {
                const std::string cleaned = finalize_translation(job.text_ja, raw, name_en);
                out_.write(std::string(kIndent) + "# " + std::to_string(st.prompt_tokens) + " prompt + " +
                           std::to_string(st.completion_tokens) + " tokens, first token " +
                           std::to_string(st.first_token_ms) + " ms, total " + std::to_string(st.total_ms) + " ms" +
                           (cleaned != raw ? "\n" + std::string(kIndent) + "# raw: " + raw : std::string()) + "\n");
            }
            // A model that opens with a newline hits the stop at once; retry without it.
            if (!finalize_translation(job.text_ja, raw, name_en).empty() || s.stop.empty()) return true;
            s.stop.clear();
        }
        return true;
    }

    void handle(const Job& job) {
        const bool choice = job.kind == Job::Choice;
        const std::string tag = choice                   ? "Choice"
                                : !job.name_ja.empty()   ? job.name_ja
                                : !job.narration.empty() ? job.narration
                                                         : narration_tag(profile_, job.scene, job.line);
        const std::string user = "\xE3\x80\x90" + tag + "\xE3\x80\x91" + job.text_ja;  // 【tag】text
        const std::string key = tag + "\t" + job.text_ja;
        std::string name_en, en;
        if (job.official) {
            // The game's own translation: the hook shows it already.
            name_en = job.name_official;
            en = job.text_official;
            if (en.empty()) return;
        } else {
            name_en = choice || job.name_ja.empty() ? std::string() : speaker_label(job, job.name_ja);
            if (queue_.stale(job)) return;
            if (translate_without_words(job.text_ja, en)) {
                if (en.empty()) return;  // blank line: nothing to show
            } else if (cache_.lookup(key, en)) {
                if (!libre()) en = finalize_translation(job.text_ja, en, name_en);  // entries from older versions
            } else if (libre()) {
                std::string mt;
                if (!ask_libre(job, machine_translation_input(job.text_ja), name_en, mt)) return;
                en = finalize_machine_translation(job.text_ja, mt);
                if (en.empty()) return;
                cache_.store(key, en, job.scene, job.line, engine_id());
            } else {
                std::string raw;
                if (!ask_model(job, user, name_en, raw)) return;
                en = finalize_translation(job.text_ja, raw, name_en);
                if (en.empty()) return;
                cache_.store(key, en, job.scene, job.line, engine_id());
            }
            send(job, name_en, en, true);
        }

        if (choice) {
            out_.write("  [" + std::to_string(job.index + 1) + "] " + job.text_ja + "\n" + kIndent + en + "\n");
            return;
        }
        std::string ja = job.name_ja.empty() ? job.text_ja : "\xE3\x80\x90" + job.name_ja + "\xE3\x80\x91" + job.text_ja;
        out_.write(ja + "\n" + kIndent + (name_en.empty() ? en : name_en + ": " + en) + "\n");
        // A completed line replaces its partial translation in the context.
        if (job.replaces >= 0 && !history_.empty() && history_seq_.back() == job.replaces) {
            history_.pop_back();
            history_seq_.pop_back();
        }
        history_.emplace_back(user, en);
        history_seq_.push_back(job.seq);
        while (static_cast<int>(history_.size()) > opt_.context) {
            history_.pop_front();
            history_seq_.pop_front();
        }
        if (opt_.clipboard) clipboard_set(en);
    }

    const Options& opt_;
    const Profile& profile_;
    TranslationCache& cache_;
    HookLink& link_;
    JobQueue& queue_;
    Transcript& out_;
    std::deque<std::pair<std::string, std::string>> history_;
    std::deque<int64_t> history_seq_;
};

void usage() {
    std::printf(
        "usage: vnhook-translate [options]\n"
        "\n"
        "Settings come from vnhook-translate.ini next to the program (or --config FILE);\n"
        "command-line options override them.\n"
        "\n"
        "  --engine E         llm (default): a language model on an OpenAI-compatible server;\n"
        "                     libretranslate: LibreTranslate, free machine translation\n"
        "  --libretranslate URL  LibreTranslate's server (default http://127.0.0.1:5000)\n"
        "  --libretranslate-key KEY  for a LibreTranslate server that requires one\n"
        "  --api URL          OpenAI-compatible endpoint, http:// or https://\n"
        "                     (default http://127.0.0.1:1234/v1, e.g. https://api.openai.com/v1 or\n"
        "                     Gemini's https://generativelanguage.googleapis.com/v1beta/openai)\n"
        "  --model NAME       model id, e.g. shisa-v2.1-qwen3-8b, gpt-5.4-mini or gemini-3.5-flash-lite\n"
        "  --api-key KEY      bearer token (default: $GEMINI_API_KEY for Gemini, otherwise\n"
        "                     $LM_API_TOKEN, then $OPENAI_API_KEY)\n"
        "  --reasoning-effort E  reasoning models: none, minimal, low, ... (adjusted to what\n"
        "                     the model accepts; also --reasoning-budget N, --max-tokens N)\n"
        "  --profile FILE     game profile with prompt and glossary (default: generic prompt)\n"
        "  --cache FILE       translation cache (default: cache/<title>.jsonl)\n"
        "  --context N        previous lines sent as context (default 8)\n"
        "  --temperature T    sampling temperature (also --top-p, --top-k, --repeat-penalty)\n"
        "  --out FILE         also append the transcript to FILE\n"
        "  --clipboard        copy each translation to the clipboard (Windows)\n"
        "  --no-overlay       do not send translations to the in-game overlay\n"
        "  --no-cache         neither read nor write the translation cache\n"
        "  --verbose          show token counts, latency and raw model output\n"
        "  --stdin            translate lines from standard input instead of the game, e.g.\n"
        "                     \"\xE3\x80\x90\xE5\x85\xAD\xE8\x8A\xB1\xE3\x80\x91\xE3\x80\x8C...\xE3\x80\x8D\" or "
        "\"\xE3\x80\x90Narration\xE3\x80\x91...\" (for tuning a profile)\n"
        "  --host ADDR --port N   hook address (default %s:%u)\n",
        kDefaultHost, static_cast<unsigned>(kDefaultPort));
}

std::string resolve(const std::string& base_dir, const std::string& p) {
    if (p.empty()) return p;
    auto path = std::filesystem::u8path(p);
    return path.is_absolute() ? p : (std::filesystem::u8path(base_dir) / path).lexically_normal().u8string();
}

bool truthy(const std::string& v) { return v == "1" || v == "true" || v == "yes" || v == "on"; }

void apply(Options& o, const std::string& k, const std::string& v, const std::string& base_dir) {
    if (k == "engine") o.engine = v;
    else if (k == "libretranslate") o.libre.url = v;
    else if (k == "libretranslate_key") o.libre.api_key = v;
    else if (k == "api") o.llm.api_base = v;
    else if (k == "model") o.llm.model = v;
    else if (k == "api_key") o.llm.api_key = v;
    else if (k == "profile") o.profile_path = resolve(base_dir, v);
    else if (k == "cache") o.cache_path = resolve(base_dir, v);
    else if (k == "out") o.out_path = resolve(base_dir, v);
    else if (k == "context") o.context = std::atoi(v.c_str());
    else if (k == "temperature") o.llm.temperature = std::atof(v.c_str());
    else if (k == "top_p") o.llm.top_p = std::atof(v.c_str());
    else if (k == "top_k") o.llm.top_k = std::atoi(v.c_str());
    else if (k == "repeat_penalty") o.llm.repeat_penalty = std::atof(v.c_str());
    else if (k == "verbose") o.verbose = truthy(v);
    else if (k == "max_tokens") o.llm.max_tokens = std::atoi(v.c_str());
    else if (k == "reasoning_effort") o.llm.reasoning_effort = v;
    else if (k == "reasoning_budget") o.llm.reasoning_budget = std::atoi(v.c_str());
    else if (k == "host") o.host = v;
    else if (k == "port") o.port = parse_port(v, o.port);
    else if (k == "overlay") o.overlay = truthy(v);
    else if (k == "clipboard") o.clipboard = truthy(v);
}

bool parse_args(int argc, char** argv, Options& o, const std::string& exe_dir) {
    std::string config = exe_dir + "vnhook-translate.ini";
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--config") == 0) config = argv[i + 1];
    }
    const std::string config_dir = std::filesystem::u8path(config).parent_path().u8string();
    for (const auto& kv : read_config_file(config)) apply(o, kv.first, kv.second, config_dir);

    const std::string cwd = std::filesystem::current_path().u8string();
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        bool has_value = i + 1 < argc;
        if (a == "--no-overlay") o.overlay = false;
        else if (a == "--clipboard") o.clipboard = true;
        else if (a == "--no-cache") o.use_cache = false;
        else if (a == "--stdin") o.from_stdin = true;
        else if (a == "--verbose") o.verbose = true;
        else if (has_value && a.compare(0, 2, "--") == 0 && a != "--help") {
            std::string k = a.substr(2);
            for (char& c : k) if (c == '-') c = '_';
            std::string v = argv[++i];
            if (k == "config") continue;
            if (k != "engine" && k != "libretranslate" && k != "libretranslate_key" && k != "api" && k != "model" &&
                k != "api_key" && k != "profile" && k != "cache" && k != "out" &&
                k != "context" && k != "temperature" && k != "top_p" && k != "top_k" && k != "repeat_penalty" &&
                k != "max_tokens" && k != "reasoning_effort" && k != "reasoning_budget" && k != "host" &&
                k != "port")
                return false;
            apply(o, k, v, cwd);
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const std::string exe_dir = executable_dir(argc > 0 ? argv[0] : nullptr);
    Options opt;
    if (!parse_args(argc, argv, opt, exe_dir)) {
        usage();
        return argc > 1 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0) ? 0 : 2;
    }
    if (opt.llm.api_key.empty()) opt.llm.api_key = llm_env_api_key(opt.llm.api_base);
    const bool libre = opt.engine == "libretranslate";
    if (!libre && opt.engine != "llm") {
        std::fprintf(stderr, "unknown engine '%s': llm or libretranslate\n", opt.engine.c_str());
        return 2;
    }
    if (!libre && opt.llm.model.empty()) {
        std::fprintf(stderr, "no model configured: pass --model or set model= in vnhook-translate.ini\n");
        return 2;
    }

    Profile profile = default_profile();
    std::string err;
    if (!opt.profile_path.empty() && !load_profile(opt.profile_path, profile, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    // Each engine has its own cache: machine translations must not stand in
    // for a model's once a model is set up, nor the other way round.
    if (opt.cache_path.empty())
        opt.cache_path = exe_dir + "cache/" + profile.title + (libre ? ".libretranslate" : "") + ".jsonl";
    TranslationCache cache;
    if (opt.use_cache && !cache.open(opt.cache_path, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (!net::startup()) {
        std::fprintf(stderr, "socket library initialisation failed\n");
        return 1;
    }

    Transcript out;
    out.open(opt.out_path);
    if (libre) {
        out.write("# profile: " + profile.title + ", LibreTranslate @ " + opt.libre.url +
                  ", cached lines: " + std::to_string(cache.size()) + "\n");
        // It may still be starting (the launcher starts it with the game):
        // checked in the background, without holding up the hook connection
        // (before translating, for --stdin).
        auto check = [&out, s = opt.libre] {
            const auto start = std::chrono::steady_clock::now();
            for (;;) {
                bool has_pair = false, reached = false;
                std::string e;
                if (libre_check(s, has_pair, e, &reached)) {
                    out.write(has_pair ? "# LibreTranslate is ready (" + s.source + " -> " + s.target + ")\n"
                                       : "# warning: LibreTranslate doesn't translate " + s.source + " -> " + s.target +
                                             " (start it with --load-only " + s.source + "," + s.target + ")\n");
                    return;
                }
                if (reached || std::chrono::steady_clock::now() - start > std::chrono::seconds(90)) {
                    out.write("# warning: LibreTranslate check failed: " + e + "\n");
                    return;
                }
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        };
        if (opt.from_stdin) check();
        else std::thread(check).detach();
    } else {
        out.write("# profile: " + profile.title + ", model: " + opt.llm.model + " @ " + opt.llm.api_base +
                  ", cached lines: " + std::to_string(cache.size()) + "\n");
        std::vector<std::string> models;
        if (!llm_list_models(opt.llm, models, err)) {
            // Gemini answers a missing or wrong key with 400 "Please pass a valid API key".
            const bool key = err.find("401") != std::string::npos || err.find("API key") != std::string::npos;
            const char* var = llm_is_gemini_api(opt.llm.api_base) ? "GEMINI_API_KEY" : "LM_API_TOKEN";
            out.write("# warning: LLM server check failed: " + err +
                      (key ? std::string(" (set ") + var + " or api_key)" : std::string()) + "\n");
        } else if (!models.empty() && std::find(models.begin(), models.end(), opt.llm.model) == models.end()) {
            out.write("# warning: the server does not list model '" + opt.llm.model + "'\n");
        }
    }

    JobQueue queue;
    HookLink link;
    Translator translator(opt, profile, cache, link, queue, out);

    if (opt.from_stdin) {
        // 【tag】text per line; Narration / Choice tags as in the game prompt.
        const std::string open = "\xE3\x80\x90", close = "\xE3\x80\x91";
        std::string line;
        int64_t seq = 0;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            Job j;
            j.seq = ++seq;
            j.text_ja = line;
            size_t end = line.find(close);
            if (line.compare(0, open.size(), open) == 0 && end != std::string::npos) {
                const std::string tag = line.substr(open.size(), end - open.size());
                j.text_ja = line.substr(end + close.size());
                if (tag == "Choice") j.kind = Job::Choice;
                else if (tag == "Narration" || tag.compare(0, 11, "Narration: ") == 0) j.narration = tag;
                else j.name_ja = tag;
            }
            translator.translate_now(j);
        }
        return 0;
    }

    std::thread worker([&] { translator.run(); });
    worker.detach();

    bool announced_wait = false;
    int64_t last_text_seq = -1;
    for (;;) {
        net::Socket s = net::connect_tcp(opt.host, opt.port, err);
        if (s == net::kInvalid) {
            if (!announced_wait) {
                out.write("# waiting for the hook on " + opt.host + ":" + std::to_string(opt.port) +
                          " (inject it with vnhook-inject)\n");
                announced_wait = true;
            }
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }
        announced_wait = false;
        link.set(s);

        std::string pending;
        char buf[4096];
        int n;
        while ((n = net::recv_some(s, buf, sizeof(buf))) > 0) {
            pending.append(buf, static_cast<size_t>(n));
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                Json ev;
                bool ok = json_parse(pending.substr(0, nl), ev);
                pending.erase(0, nl + 1);
                if (!ok) continue;
                const std::string type = ev.get_string("type");
                if (type == "hello") {
                    out.write("# connected to " + ev.get_string("module") + "\n");
                    const Json* errors = ev.get("errors");
                    if (errors && errors->kind == Json::Array) {
                        for (const Json& e : errors->items) out.write("# hook error: " + e.s + "\n");
                    }
                } else if (type == "text" || type == "choice") {
                    Job j;
                    j.kind = type == "text" ? Job::Text : Job::Choice;
                    j.seq = static_cast<int64_t>(ev.get_number("seq", 0));
                    j.scene = static_cast<int64_t>(ev.get_number("scene", -1));
                    j.line = static_cast<int64_t>(ev.get_number("line", -1));
                    j.index = static_cast<int64_t>(ev.get_number("index", 0));
                    j.name_ja = ev.get_string("name");
                    j.text_ja = ev.get_string("text");
                    const Json* official = ev.get("official");
                    if (official && official->kind == Json::Object) {
                        j.official = true;
                        j.name_official = official->get_string("name");
                        j.text_official = official->get_string("text");
                    }
                    if (j.kind == Job::Text) {
                        if (ev.get_bool("update")) j.replaces = last_text_seq;
                        last_text_seq = j.seq;
                    }
                    queue.push(std::move(j));
                }
            }
        }
        link.set(net::kInvalid);
        net::close_socket(s);
        out.write("# disconnected from the hook\n");
    }
}
