// How KiriKiri KAG games show text (analysed on KiriKiri Z 1.3.3.7, "Re:LieF"):
//
// The scenario runs on KAG, a framework written in TJS (the engine's script
// language) that ships with each game. The native KAGParser plugin expands
// macros and turns scenario lines into tags; the conductor hands every tag to
// a function in kag.tagHandlers. Text is drawn one character per `ch` tag,
// and a message ends with a click wait, [l] or [p]. Speakers and choices are
// up to each game's macros: Re:LieF shows a name plate image for
// [name src=日向子] and draws choice buttons for [choice label="賛成"].
//
// So the hook works at that level. Through the engine's plugin interface
// (tjs.h) it defines a native function, vnhook_emit(), and runs a script that
// wraps those tag handlers and the main conductor's onTag, which sees the
// arguments of the macro being run. Nothing in the engine's code is patched,
// and nothing the game saves is changed: saves hold the conductor's state and
// macros, not the handlers.
#include "kirikiri.h"

#include <chrono>
#include <cstdio>
#include <thread>

#include "../common/json.h"
#include "../common/utf.h"
#include "kag_text.h"
#include "log.h"
#include "overlay.h"
#include "overlay_renderer.h"
#include "platform.h"
#include "server.h"
#include "tjs.h"

namespace vnhook {

namespace {

// Runs on the game's main thread, again on every retry until `kag` exists,
// and again if a newer hook is injected: the original handlers are kept in
// global.vnhook_state and never wrapped twice. Errors in the wrappers are
// reported, never thrown into the game. /*CONFIG*/ is replaced with the
// macro tables.
constexpr const char16_t* kScript = uR"TJS(
try {
    if (typeof global.kag != "Object" || !isvalid kag || typeof kag.tagHandlers != "Object" ||
        typeof kag.conductor != "Object") {
        vnhook_emit("pending");
    } else {
        if (typeof global.vnhook_state == "undefined")
            global.vnhook_state = %[ orig: %[], conductor: void, onTag: void ];
        var st = global.vnhook_state;
        st.fresh = true;
        st.name = void;
        st.choiceKey = "";
        st.errors = 0;
        /*CONFIG*/
        st.main = typeof kag.mainConductor == "Object" ? kag.mainConductor : kag.conductor;
        st.hasExtra = typeof kag.usingExtraConductor != "undefined";

        // Names are qualified below: in a function bound to a dictionary, an
        // unqualified name resolves to the dictionary (void when missing),
        // not to the global object.

        // Text on the visible page, from the scenario rather than a menu.
        st.active = function() {
            return !global.kag.currentPage && !(this.hasExtra && global.kag.usingExtraConductor);
        } incontextof st;
        st.error = function(e) {
            if (this.errors++ < 20) global.vnhook_emit("error", e.message);
        } incontextof st;
        // The first piece after a boundary carries the rest of its line.
        st.text = function(piece) {
            if (piece === void || piece == "" || !this.active()) return;
            this.choiceKey = "";
            if (this.fresh) {
                this.fresh = false;
                var c = global.kag.conductor;
                global.vnhook_emit("text", piece, c.curLineStr.substring(c.curPos), c.curStorage, c.curLine);
            } else {
                global.vnhook_emit("text", piece);
            }
        } incontextof st;
        st.event = function(kind) {
            this.fresh = true;
            this.choiceKey = "";
            if (this.active()) global.vnhook_emit(kind);
        } incontextof st;
        st.ruby = function(reading) {
            if (this.active()) global.vnhook_emit("ruby", "" + reading);
        } incontextof st;
        // Every tag of a macro body sees that call's arguments as
        // macroParams. KAGParser refills one dictionary per nesting depth, so
        // calls are told apart by content: the speaker when it changes, an
        // option when its arguments differ from the last one's.
        st.tag = function(conductor) {
            var mp = conductor.macroParams;
            if (mp === void || mp === null) return;
            var macro = mp.tagname, name;
            if (this.nameMacros[macro] !== void) name = "" + mp[this.nameMacros[macro]];
            else if (this.nonameMacros[macro] !== void) name = "";
            if (name !== void) {
                if (name !== this.name) global.vnhook_emit("name", this.name = name);
            } else if (this.choiceMacros[macro] !== void) {
                var args = [];
                args.assign(mp);
                var key = args.join("\n");
                if (key != this.choiceKey) global.vnhook_emit("choice", "" + mp[this.choiceMacros[macro]]);
                this.choiceKey = key;
            }
        } incontextof st;

        if (st.conductor !== st.main) {
            st.conductor = st.main;
            st.onTag = st.main.onTag;
        }
        st.main.onTag = function(elm) {
            try { global.vnhook_state.tag(this); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.onTag(elm);
        } incontextof st.main;

        var h = kag.tagHandlers, o = st.orig;
        if (o.ch === void) {
            o.ch = h.ch; o.graph = h.graph; o.hch = h.hch; o.ruby = h.ruby; o.r = h.r;
            o.l = h.l; o.p = h.p; o.cm = h.cm; o.ct = h.ct; o.er = h.er;
        }
        // -5 and -3 mean the character was not drawn yet and the tag runs again.
        if (o.ch !== void) h.ch = function(elm) {
            var ret = global.vnhook_state.orig.ch(elm);
            if (ret != -5 && ret != -3) {
                try { global.vnhook_state.text(elm.text); } catch (e) { global.vnhook_state.error(e); }
            }
            return ret;
        } incontextof kag;
        if (o.graph !== void) h.graph = function(elm) {
            var ret = global.vnhook_state.orig.graph(elm);
            if (ret != -5 && ret != -3) {
                try { global.vnhook_state.text(elm.alt); } catch (e) { global.vnhook_state.error(e); }
            }
            return ret;
        } incontextof kag;
        if (o.hch !== void) h.hch = function(elm) {
            var ret = global.vnhook_state.orig.hch(elm);
            if (ret != -5 && ret != -3) {
                try { global.vnhook_state.text(elm.text); } catch (e) { global.vnhook_state.error(e); }
            }
            return ret;
        } incontextof kag;
        if (o.ruby !== void) h.ruby = function(elm) {
            try { global.vnhook_state.ruby(elm.text); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.ruby(elm);
        } incontextof kag;
        if (o.r !== void) h.r = function(elm) {
            var ret = global.vnhook_state.orig.r(elm);
            try { global.vnhook_state.event("r"); } catch (e) { global.vnhook_state.error(e); }
            return ret;
        } incontextof kag;
        if (o.l !== void) h.l = function(elm) {
            try { global.vnhook_state.event("wait"); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.l(elm);
        } incontextof kag;
        if (o.p !== void) h.p = function(elm) {
            try { global.vnhook_state.event("wait"); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.p(elm);
        } incontextof kag;
        if (o.cm !== void) h.cm = function(elm) {
            try { global.vnhook_state.event("clear"); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.cm(elm);
        } incontextof kag;
        if (o.ct !== void) h.ct = function(elm) {
            try { global.vnhook_state.event("clear"); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.ct(elm);
        } incontextof kag;
        if (o.er !== void) h.er = function(elm) {
            try { global.vnhook_state.event("clear"); } catch (e) { global.vnhook_state.error(e); }
            return global.vnhook_state.orig.er(elm);
        } incontextof kag;

        if (typeof kag.drawDevice == "Object" && typeof kag.drawDevice.interface != "undefined")
            vnhook_emit("device", kag.drawDevice.interface);
        vnhook_emit("ready");
    }
} catch (e) {
    vnhook_emit("error", e.message);
}
)TJS";

constexpr int kLocateTries = 60;  // 30 s for Steam's DRM to unpack the code
constexpr int kWaitLoggedAfter = 120;
constexpr size_t kDrawDeviceBytes = 0x200;

Broadcaster* g_out = nullptr;
tjs::Engine g_tjs;
bool g_defined = false;

// Script-thread state. Events only arrive on the game's main thread, and the
// install thread reads the flags after call_on_window_thread() returns.
KagText g_text;
int64_t g_seq = 0;
int g_choice_index = 0;
bool g_ready = false;
int64_t g_draw_device = 0;
std::vector<std::string> g_script_errors;

std::u16string str_arg(const std::vector<tjs::Value>& args, size_t i) {
    return i < args.size() && args[i].type == tjs::Value::String ? args[i].str : std::u16string();
}

void publish_text(const KagText::Message& m) {
    overlay_model().on_text(++g_seq);
    JsonObjectWriter w;
    w.str("type", "text").num("seq", g_seq).num("scene", -1).num("line", m.line).str("storage", m.storage);
    w.str("name", m.name).str("text", m.text);
    if (m.update) w.boolean("update", true);
    g_choice_index = 0;
    g_out->publish(w.line(), true);
}

void publish_choice(const std::u16string& option) {
    overlay_model().on_choice(++g_seq, g_choice_index);
    JsonObjectWriter w;
    w.str("type", "choice").num("seq", g_seq).num("index", g_choice_index++).str("text", utf16_to_utf8(option));
    g_out->publish(w.line());
}

// vnhook_emit(kind, ...) from the script.
void on_event(const std::vector<tjs::Value>& args) {
    const std::u16string kind = str_arg(args, 0);
    KagText::Message m;
    if (kind == u"text") {
        const bool has_line = args.size() >= 5;
        const std::u16string rest = str_arg(args, 2);
        const int64_t line = has_line && args[4].type == tjs::Value::Integer ? args[4].num : -1;
        if (g_text.add_text(str_arg(args, 1), has_line ? &rest : nullptr, utf16_to_utf8(str_arg(args, 3)), line, m)) {
            publish_text(m);
        }
    } else if (kind == u"wait") {
        if (g_text.click_wait(m)) publish_text(m);
    } else if (kind == u"r") {
        g_text.line_break();
    } else if (kind == u"ruby") {
        g_text.set_ruby(str_arg(args, 1));
    } else if (kind == u"clear") {
        g_text.clear();
        g_choice_index = 0;
    } else if (kind == u"name") {
        g_text.set_name(str_arg(args, 1));
    } else if (kind == u"choice") {
        publish_choice(str_arg(args, 1));
    } else if (kind == u"device") {
        if (args.size() > 1 && args[1].type == tjs::Value::Integer) g_draw_device = args[1].num;
    } else if (kind == u"ready") {
        g_ready = true;
    } else if (kind == u"error") {
        const std::string e = utf16_to_utf8(str_arg(args, 1));
        log_line("KAG script error: " + e);
        if (!g_ready) g_script_errors.push_back(e);
    }
}

struct InstallCall {
    const std::u16string* script;
    std::string err;
    bool done = false;  // installed, or failed for good
    void* const* device_slot = nullptr;
};

void install_on_main(void* p) {
    auto* call = static_cast<InstallCall*>(p);
    try {
        if (!g_defined) {
            if (!g_tjs.define_function(u"vnhook_emit", on_event, call->err)) {
                call->done = true;
                return;
            }
            g_defined = true;
        }
        g_script_errors.clear();
        g_tjs.execute(*call->script);
        if (!g_script_errors.empty()) {
            call->err = g_script_errors.front();
            call->done = true;
        } else if (g_ready) {
            call->done = true;
            if (g_draw_device) {
                call->device_slot = find_d3d9_device_field(
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(g_draw_device)), kDrawDeviceBytes);
            }
        }
    } catch (...) {
        call->err = "the hook script did not compile";
        call->done = true;
    }
}

// Every TVP window belongs to the thread that runs the scripts.
uintptr_t script_window() {
    uintptr_t any = 0;
    for (const auto& w : plat::process_windows()) {
        if (w.cls == "TVPMainWindow" || w.cls == "TTVPWindowForm") return w.handle;
        if (!any && w.cls.compare(0, 3, "TVP") == 0) any = w.handle;
    }
    return any;
}

std::u16string tjs_string(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return utf8_to_utf16(out + "\"");
}

std::u16string tjs_dict(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::u16string out = u"%[";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i) out += u", ";
        out += tjs_string(entries[i].first) + u" => " + tjs_string(entries[i].second);
    }
    return out + u"]";
}

std::u16string build_script(const KagConfig& cfg) {
    std::u16string script = kScript;
    const std::u16string config = u"st.nameMacros = " + tjs_dict(cfg.name_macros) + u";\n        st.nonameMacros = " +
                                  tjs_dict(cfg.noname_macros) + u";\n        st.choiceMacros = " +
                                  tjs_dict(cfg.choice_macros) + u";";
    script.replace(script.find(u"/*CONFIG*/"), 10, config);
    return script;
}

std::vector<std::pair<std::string, std::string>> parse_entries(const std::string& value, const char* fallback) {
    const std::string v = value.empty() ? fallback : value;
    std::vector<std::pair<std::string, std::string>> out;
    if (v == "none") return out;
    size_t i = 0;
    while (i < v.size()) {
        while (i < v.size() && (v[i] == ' ' || v[i] == ',' || v[i] == '\t')) ++i;
        size_t end = i;
        while (end < v.size() && v[end] != ' ' && v[end] != ',' && v[end] != '\t') ++end;
        if (end > i) {
            const std::string item = v.substr(i, end - i);
            const size_t colon = item.find(':');
            out.emplace_back(item.substr(0, colon), colon == std::string::npos ? "" : item.substr(colon + 1));
        }
        i = end;
    }
    return out;
}

std::string hex(const void* p) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)));
    return buf;
}

void install_thread(std::u16string script, std::function<void(const InstallReport&)> done) {
    InstallReport rep;
    rep.engine = "KiriKiri";
    rep.overlay_y = 0.65;  // Re:LieF's name plate starts higher than anemoi's
    std::string err;
    for (int i = 0; !g_tjs.locate(err); ++i) {
        if (i == kLocateTries) {
            rep.errors.push_back("tjs: " + err);
            done(rep);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    log_line("KiriKiri plugin interface at " + hex(g_tjs.exporter()));

    for (int i = 0;; ++i) {
        InstallCall call{&script};
        const uintptr_t window = script_window();
        if (window && plat::call_on_window_thread(window, install_on_main, &call) && call.done) {
            if (!call.err.empty()) {
                rep.errors.push_back("kag: " + call.err);
            } else {
                rep.installed = {"tjs", "text", "name", "choice"};
                rep.d3d_device_slot = call.device_slot;
                if (!call.device_slot) rep.errors.push_back("overlay: Direct3D device not found");
            }
            break;
        }
        if (i == kWaitLoggedAfter) log_line("still waiting for the game's KAG window");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    done(rep);
}

} // namespace

KagConfig parse_kag_config(const std::string& name, const std::string& noname, const std::string& choice) {
    KagConfig cfg;
    cfg.name_macros = parse_entries(name, "name:src");
    cfg.noname_macros = parse_entries(noname, "noname");
    cfg.choice_macros = parse_entries(choice, "choice:label choice3:label choice4:label");
    return cfg;
}

bool is_kirikiri() {
    return tjs::is_tvp_core();
}

void install_kirikiri_hooks(Broadcaster& out, const KagConfig& cfg, std::function<void(const InstallReport&)> done) {
    g_out = &out;
    std::thread(install_thread, build_script(cfg), std::move(done)).detach();
}

} // namespace vnhook
