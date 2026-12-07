#include "message.h"

#include "../common/utf.h"

namespace vnhook {

void MessageAssembler::add_text(const std::u16string& piece, const std::u16string* engine_before, int64_t scene,
                                int64_t line, uint64_t now_ms) {
    if (piece.empty()) return;
    const bool continues = engine_before && !engine_before->empty() && *engine_before == plain_;
    if (!continues) {
        // A new message, or one we joined part-way (e.g. injected mid-line):
        // the engine's copy is the authority for what is already on screen.
        plain_ = engine_before ? *engine_before : std::u16string();
        text_ = plain_;
        name_ = name_pending_;
        name_pending_.clear();
        scene_ = scene;
        line_ = line;
        emitted_ = false;
    }
    plain_ += piece;
    text_ += piece;
    if (!ruby_pending_.empty()) {
        text_ += u"《" + ruby_pending_ + u"》";  // 《reading》
        ruby_pending_.clear();
    }
    dirty_ = true;
    changed_ms_ = now_ms;
}

bool MessageAssembler::take_ready(uint64_t now_ms, uint64_t quiet_ms, Message& out) {
    if (!dirty_ || now_ms - changed_ms_ < quiet_ms) return false;
    out.name = utf16_to_utf8(name_);
    out.text = utf16_to_utf8(text_);
    out.scene = scene_;
    out.line = line_;
    out.update = emitted_;
    dirty_ = false;
    emitted_ = true;
    return true;
}

} // namespace vnhook
