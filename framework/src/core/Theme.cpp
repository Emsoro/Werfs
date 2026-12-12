// SPDX-License-Identifier: MIT
#include "Theme.h"

#include <algorithm>
#include <cctype>

namespace wui {
namespace {

std::string LowerAscii(std::string_view id) {
    std::string out(id);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

Color ColorFromRgb(unsigned hex) {
    return Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                 static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                 static_cast<float>(hex & 0xFF) / 255.0f, 1.0f, Token::None};
}

ThemePalette PaletteFromHex(unsigned appBg, unsigned cardBg, unsigned border, unsigned text,
                            unsigned textMuted, unsigned textFaint, unsigned accent,
                            unsigned onAccent, unsigned control, unsigned controlHover,
                            unsigned controlPressed, unsigned selection) {
    ThemePalette p{};
    const auto set = [&p](Token token, unsigned hex) {
        p.colors[static_cast<int>(token)] = ColorFromRgb(hex);
    };
    set(Token::AppBackground, appBg);
    set(Token::CardBackground, cardBg);
    set(Token::CardBorder, border);
    set(Token::TextPrimary, text);
    set(Token::TextSecondary, textMuted);
    set(Token::TextDisabled, textFaint);
    set(Token::Accent, accent);
    set(Token::TextOnAccent, onAccent);
    set(Token::ControlFill, control);
    set(Token::ControlFillHover, controlHover);
    set(Token::ControlFillPressed, controlPressed);
    set(Token::Selection, selection);
    return p;
}

ThemeDef ThemeRegistry::Make(std::string id, std::wstring name, bool dark,
                             const std::array<Color, static_cast<size_t>(Token::Count)>& colors) {
    ThemeDef def;
    def.id = std::move(id);
    def.name = std::move(name);
    def.dark = dark;
    for (int i = 0; i < static_cast<int>(Token::Count); ++i) {
        def.palette.colors[i] = colors[static_cast<size_t>(i)];
    }
    return def;
}

// ---------------------------------------------------------------------------
// Built-ins
// ---------------------------------------------------------------------------
namespace {

void AddBuiltins(std::vector<ThemeDef>& themes) {
    // The framework's original two, in the same numbers MakePalette produced so an
    // existing page looks unchanged.
    {
        ThemeDef light;
        light.id = "Light";
        light.name = L"Light";
        light.dark = false;
        light.palette = LightPalette();
        themes.push_back(std::move(light));
    }
    {
        ThemeDef dark;
        dark.id = "Dark";
        dark.name = L"Dark";
        dark.dark = true;
        dark.palette = DarkPalette();
        themes.push_back(std::move(dark));
    }

    // The seven that came back from Jmark, in that application's cycle order. The
    // tables are the first-edition CSS variables (--bg / --bg-elevated / --line /
    // --text / --text-muted / --text-faint / --brand / --brand-on / --bg-sunken /
    // --hover / --active / --selection). The dark one is Luxury (it used to be called
    // Obsidian): a couture palette rather than the Dracula it borrowed -- black page,
    // ivory ink, antique-gold accent.
    struct Skin {
        const char* id;
        const wchar_t* name;
        bool dark;
        unsigned app, card, border, text, muted, faint, accent, onAccent;
        unsigned control, hover, pressed, selection;
    };
    static const Skin kSkins[] = {
        {"Paper", L"Paper", false,
         0xFCFCFA, 0xFDFFFC, 0xE6EAE2, 0x303831, 0x5E6B62, 0x96A097,
         0x2F8A5B, 0xFFFFFF, 0xF3F5F0, 0xEAEFE8, 0xDFE8DC, 0xE4F0E2},
        // Mint: a low-glare paper reading tone with a green accent.
        {"Mint", L"Mint", false,
         0xF2F6EF, 0xF8FBF6, 0xD7E2D2, 0x2F3A32, 0x5D6B60, 0x8B998D,
         0x3E7A54, 0xF7FCF7, 0xE8F0E5, 0xDCE9D7, 0xCFDFC9, 0xD5E8CE},
        {"Neon", L"Neon", false,
         0xF4F7FC, 0xFFFFFF, 0xDCE6F5, 0x101828, 0x4E5F76, 0x7E8FA6,
         0x0A66C2, 0xFFFFFF, 0xE9F0FA, 0xE9F0FA, 0xDCE7F7, 0xCFE3FA},
        {"Bloom", L"Bloom", false,
         0xFFF7F9, 0xFFFFFF, 0xF1DEE5, 0x3B2A33, 0x7F6775, 0x947E8A,
         0xC2255C, 0xFFFFFF, 0xFCEFF3, 0xFCEFF3, 0xF8E1E8, 0xF9D3E0},
        {"Lilac", L"Lilac", false,
         0xF7F6FB, 0xFFFFFF, 0xE7E1F4, 0x1E1A2B, 0x615B72, 0x8B85A0,
         0x6A45EC, 0xFFFFFF, 0xF3EFFD, 0xF3EFFD, 0xE9E2FB, 0xE3DBFB},
        {"Mocha", L"Mocha", false,
         0xFBF7F3, 0xFFFFFF, 0xF0E4D8, 0x3A2E26, 0x7A675A, 0x94816F,
         0x96563D, 0xFFFFFF, 0xF6EFE8, 0xF6EFE8, 0xEFE4D8, 0xF0DCCD},
        {"Luxury", L"Luxury", true,
         0x1A1A1A, 0x232019, 0x3B342A, 0xF5F0E8, 0xC3B394, 0x8C7F68,
         0xA88D5C, 0x1A1A1A, 0x201E1A, 0x2B2721, 0x3A342A, 0x453A26},
    };
    for (const Skin& skin : kSkins) {
        ThemeDef def;
        def.id = skin.id;
        def.name = skin.name;
        def.dark = skin.dark;
        def.palette = PaletteFromHex(skin.app, skin.card, skin.border, skin.text, skin.muted,
                                     skin.faint, skin.accent, skin.onAccent, skin.control,
                                     skin.hover, skin.pressed, skin.selection);
        themes.push_back(std::move(def));
    }
}

} // namespace

ThemeRegistry::ThemeRegistry() {
    AddBuiltins(themes_);
    // Light is the framework's historical default (ThemeKind::Light).
    current_ = 0;
}

ThemeRegistry& ThemeRegistry::Instance() {
    static ThemeRegistry registry;
    return registry;
}

const ThemeDef* ThemeRegistry::Find(std::string_view id) const {
    const std::string wanted = LowerAscii(id);
    for (const auto& def : themes_) {
        if (LowerAscii(def.id) == wanted) return &def;
    }
    return nullptr;
}

const ThemeDef* ThemeRegistry::Register(ThemeDef def) {
    if (def.id.empty()) return nullptr;
    if (const ThemeDef* existing = Find(def.id)) {
        // Replace in place: the cycle order IS the registration order, so an app
        // restyling a built-in must not move it to the end of the ring.
        const size_t index = static_cast<size_t>(existing - themes_.data());
        themes_[index] = std::move(def);
        return &themes_[index];
    }
    themes_.push_back(std::move(def));
    return &themes_.back();
}

bool ThemeRegistry::SetCurrent(std::string_view id) {
    const ThemeDef* def = Find(id);
    if (def == nullptr) return false;
    current_ = static_cast<size_t>(def - themes_.data());
    return true;
}

const ThemeDef& ThemeRegistry::Current() const {
    if (themes_.empty() || current_ >= themes_.size()) {
        static const ThemeDef kFallback{"Light", L"Light", false, LightPalette()};
        return kFallback;
    }
    return themes_[current_];
}

const ThemeDef& ThemeRegistry::Cycle(int step) {
    if (themes_.empty()) return Current();
    const long count = static_cast<long>(themes_.size());
    long index = static_cast<long>(current_) + step;
    index %= count;
    if (index < 0) index += count;
    current_ = static_cast<size_t>(index);
    return Current();
}

} // namespace wui
