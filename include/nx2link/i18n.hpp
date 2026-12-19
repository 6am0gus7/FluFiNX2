// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <string>

namespace nx2link {

enum class UiLang : int { Pt = 0, En = 1, Es = 2 };

inline std::atomic<int>& ui_lang_storage() {
    static std::atomic<int> lang{static_cast<int>(UiLang::Pt)};
    return lang;
}

inline UiLang ui_lang() {
    const int v = ui_lang_storage().load(std::memory_order_relaxed);
    return v == static_cast<int>(UiLang::En) ? UiLang::En
         : (v == static_cast<int>(UiLang::Es) ? UiLang::Es : UiLang::Pt);
}

inline void set_ui_lang(UiLang lang) {
    ui_lang_storage().store(static_cast<int>(lang), std::memory_order_relaxed);
}

inline UiLang parse_ui_lang(const std::string& code) {
    if (code == "en" || code.rfind("en-", 0) == 0 || code.rfind("en_", 0) == 0) return UiLang::En;
    if (code == "es" || code.rfind("es-", 0) == 0 || code.rfind("es_", 0) == 0) return UiLang::Es;
    return UiLang::Pt;
}

inline const char* ui_lang_code(UiLang lang) {
    return lang == UiLang::En ? "en" : (lang == UiLang::Es ? "es" : "pt");
}

inline const char* ui_lang_name(UiLang lang) {
    return lang == UiLang::En ? "English" : (lang == UiLang::Es ? "Español" : "Português");
}

inline const char* tr_for(UiLang lang, const char* pt, const char* en, const char* es) {
    switch (lang) {
        case UiLang::En: return en;
        case UiLang::Es: return es;
        default: return pt;
    }
}

inline const char* tr(const char* pt, const char* en, const char* es) {
    return tr_for(ui_lang(), pt, en, es);
}

} // namespace nx2link
