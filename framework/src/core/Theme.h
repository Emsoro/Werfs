// SPDX-License-Identifier: MIT
// Named theme table: the two framework looks, the seven that came back from a real
// editor, and a public registration point for consumers.
//
// Why a registry rather than another enum: ThemeKind is baked into the host and into
// every sample, and a third look would mean a fourth enum value, a fourth branch in
// MakePalette and a recompile of every consumer. A registry makes a look DATA -- an
// id, a display name, a dark flag and twelve resolved colours -- so an application
// can ship its own palettes (and its own names) without touching the framework.
#pragma once

#include "Core.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace wui {

// One registered look.
struct ThemeDef {
    // Stable key, compared case-insensitively: "Light", "Dark", "Paper", "Luxury".
    std::string id;
    // Display name. Consumers that localise re-register the entry with their own.
    std::wstring name;
    // Drives the parts the palette cannot: dark caption/title-bar colours, scrim
    // shadows, and the D2D background clear. A palette that merely LOOKS dark is not
    // the same thing as ThemeKind::Dark.
    bool dark = false;
    ThemePalette palette{};
};

// A 24-bit colour as the old CSS tables were written (#RRGGBB), fully opaque.
Color ColorFromRgb(unsigned hex);

// Twelve token colours in Token order, matching the shape of ThemePalette.
ThemePalette PaletteFromHex(unsigned appBg, unsigned cardBg, unsigned border, unsigned text,
                            unsigned textMuted, unsigned textFaint, unsigned accent,
                            unsigned onAccent, unsigned control, unsigned controlHover,
                            unsigned controlPressed, unsigned selection);

// Process-wide theme table.
//
// Built-ins, in cycle order (the order a "next theme" button walks):
//   Light, Dark, Paper, Mint, Neon, Bloom, Lilac, Mocha, Luxury
// The last seven are the looks that came back from Jmark; Luxury (formerly Obsidian)
// is the dark one.
//
// Registration replaces an entry with the same id, so a consumer can restyle a
// built-in (or give it a localised name) without the framework growing a second
// list. ThemeDef pointers stay valid for the life of the process.
class ThemeRegistry {
public:
    static ThemeRegistry& Instance();

    const ThemeDef* Find(std::string_view id) const;
    const ThemeDef* Register(ThemeDef def);

    // Convenience: build a definition from twelve token colours.
    static ThemeDef Make(std::string id, std::wstring name, bool dark,
                         const std::array<Color, static_cast<size_t>(Token::Count)>& colors);

    const std::vector<ThemeDef>& All() const { return themes_; }

    // What the host paints with. An unknown id leaves the current theme untouched
    // (returns false) rather than falling back to Light behind the caller's back.
    bool SetCurrent(std::string_view id);
    const ThemeDef& Current() const;
    const ThemePalette* CurrentPalette() const { return &Current().palette; }

    // Walks All() by `step`, wrapping. This is what a single "switch theme" button
    // wants: no menu, no ids in the page.
    const ThemeDef& Cycle(int step = 1);

private:
    ThemeRegistry();

    std::vector<ThemeDef> themes_;
    size_t current_ = 0;
};

} // namespace wui
