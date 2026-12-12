// SPDX-License-Identifier: MIT
// Syntax highlighting as a REGISTRY, not an enum.
//
// What came back from Jmark was a lexer with a hard-coded `Lang` enum: eight
// languages, one keyword table each, and every new language meant editing the
// framework. The lexing rules themselves are worth keeping -- they are small, they
// never materialise the document, and they carry block-comment state from line to
// line -- so they stay; the language TABLE becomes data.
//
// The contract is deliberately line-oriented:
//   * a highlighter is handed one line plus the state the previous line left,
//   * it returns spans (offset, length, kind) into that line,
//   * it may update the state (an open /* ... */, a future raw string).
// That is what makes highlighting a visible window cheap: an editor calls it for the
// lines it is about to paint, not for the file.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wui {

// What a span means. Kept close to the token kinds an editor theme can colour; a
// consumer that needs more maps its own names onto these.
enum class SyntaxKind : uint8_t { Plain, Keyword, Type, Number, String, Comment, Function, Preproc };

struct SyntaxSpan {
    size_t start = 0;    // offset into the line, in wchar_t units
    size_t length = 0;
    SyntaxKind kind = SyntaxKind::Plain;
};

// State carried from one line to the next. Opaque to callers; a highlighter that
// needs nothing ignores it.
struct HighlightState {
    // Bit 0: inside a /* ... */ block comment. Bits 1..: reserved for multi-line
    // strings and similar; a highlighter must not reuse them for anything else.
    int flags = 0;
};

inline bool InBlockComment(const HighlightState& state) { return (state.flags & 1) != 0; }
inline void SetBlockComment(HighlightState& state, bool open) {
    state.flags = open ? (state.flags | 1) : (state.flags & ~1);
}

// One language. Stateless apart from the state it is handed, which is what lets a
// single instance serve every visible line and every document.
class ISyntaxHighlighter {
public:
    virtual ~ISyntaxHighlighter() = default;
    virtual std::vector<SyntaxSpan> Line(const std::wstring& line, HighlightState& state) const = 0;
};

// Keyword tables for a C-like language. This is the shape most languages need, and
// the one a consumer extends to add its own without writing a lexer.
struct KeywordSet {
    std::vector<std::wstring> keywords;
    std::vector<std::wstring> types;
    // '#' starts a line comment (Python, Rust, shell).
    bool hashPreproc = false;
    // Match keywords case-sensitively. SQL wants false: it is written SELECT or select.
    bool caseSensitive = true;
};

// The lexer that came back from Jmark, parameterised: comments, quoted strings,
// numbers, words -- and "a callable name is the word before an opening parenthesis".
class KeywordHighlighter final : public ISyntaxHighlighter {
public:
    explicit KeywordHighlighter(KeywordSet set);
    std::vector<SyntaxSpan> Line(const std::wstring& line, HighlightState& state) const override;

private:
    KeywordSet set_;
};

// Process-wide language table: id + file extensions -> highlighter.
//
// Built-ins: cpp, python, javascript, rust, sql, json, go, java. Ids and extensions
// are compared case-insensitively; registering an existing id replaces it, which is
// how a consumer corrects a built-in table or claims "cs".
class LanguageRegistry {
public:
    static LanguageRegistry& Instance();

    // Takes ownership. Returns the registered highlighter, or null when the id is
    // empty. `extensions` may be empty for a language that is only chosen by id.
    ISyntaxHighlighter* Register(std::string id, std::vector<std::string> extensions,
                                 std::unique_ptr<ISyntaxHighlighter> highlighter);

    // `extension` is "cpp", "h", "md" -- with or without the leading dot.
    ISyntaxHighlighter* ForExtension(std::string_view extension) const;
    ISyntaxHighlighter* ForId(std::string_view id) const;
    // Registered ids in registration order: what a language picker lists.
    const std::vector<std::string>& Ids() const { return ids_; }

private:
    LanguageRegistry();

    std::vector<std::string> ids_;                       // lower-case, parallel to owners_
    std::vector<std::unique_ptr<ISyntaxHighlighter>> owners_;
    std::vector<std::pair<std::string, size_t>> extensions_;   // lower-case ext -> owner index
};

} // namespace wui
