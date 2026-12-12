// SPDX-License-Identifier: MIT
#include "Highlight.h"

#include <algorithm>
#include <cctype>
#include <cwctype>

namespace wui {
namespace {

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::wstring LowerWide(std::wstring text) {
    for (auto& c : text) c = static_cast<wchar_t>(std::towlower(c));
    return text;
}

bool IsWord(wchar_t c) { return std::iswalnum(c) != 0 || c == L'_'; }

bool InSet(const std::wstring& word, const std::vector<std::wstring>& set, bool caseSensitive) {
    if (set.empty()) return false;
    if (caseSensitive) {
        return std::find(set.begin(), set.end(), word) != set.end();
    }
    const std::wstring folded = LowerWide(word);
    for (const auto& entry : set) {
        if (entry.size() == folded.size() && LowerWide(entry) == folded) return true;
    }
    return false;
}

std::vector<std::wstring> Words(std::initializer_list<const wchar_t*> words) {
    std::vector<std::wstring> out;
    out.reserve(words.size());
    for (const wchar_t* word : words) out.emplace_back(word);
    return out;
}

KeywordSet MakeSet(std::initializer_list<const wchar_t*> keywords,
                   std::initializer_list<const wchar_t*> types, bool hashPreproc = false,
                   bool caseSensitive = true) {
    KeywordSet set;
    set.keywords = Words(keywords);
    set.types = Words(types);
    set.hashPreproc = hashPreproc;
    set.caseSensitive = caseSensitive;
    return set;
}

} // namespace

// ---------------------------------------------------------------------------
// KeywordHighlighter
// ---------------------------------------------------------------------------
KeywordHighlighter::KeywordHighlighter(KeywordSet set) : set_(std::move(set)) {}

std::vector<SyntaxSpan> KeywordHighlighter::Line(const std::wstring& line,
                                                HighlightState& state) const {
    std::vector<SyntaxSpan> out;
    const size_t n = line.size();
    size_t i = 0;
    const auto push = [&out](size_t a, size_t b, SyntaxKind kind) {
        if (b > a) out.push_back(SyntaxSpan{a, b - a, kind});
    };

    while (i < n) {
        // Continuing a /* ... */ from an earlier line: everything up to the closer is
        // a comment, even if it contains quotes or keywords.
        if (InBlockComment(state)) {
            const size_t end = line.find(L"*/", i);
            if (end == std::wstring::npos) {
                push(i, n, SyntaxKind::Comment);
                return out;
            }
            push(i, end + 2, SyntaxKind::Comment);
            i = end + 2;
            SetBlockComment(state, false);
            continue;
        }
        const wchar_t c = line[i];
        if (c == L'/' && i + 1 < n && line[i + 1] == L'/') {
            push(i, n, SyntaxKind::Comment);
            break;
        }
        if (set_.hashPreproc && c == L'#') {
            push(i, n, SyntaxKind::Preproc);
            break;
        }
        if (c == L'/' && i + 1 < n && line[i + 1] == L'*') {
            const size_t end = line.find(L"*/", i + 2);
            if (end == std::wstring::npos) {
                push(i, n, SyntaxKind::Comment);
                SetBlockComment(state, true);
                break;
            }
            push(i, end + 2, SyntaxKind::Comment);
            i = end + 2;
            continue;
        }
        if (c == L'"' || c == L'\'' || c == L'`') {
            const wchar_t quote = c;
            size_t j = i + 1;
            while (j < n) {
                if (line[j] == L'\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == quote) {
                    ++j;
                    break;
                }
                ++j;
            }
            push(i, std::min(j, n), SyntaxKind::String);
            i = std::min(j, n);
            continue;
        }
        if (std::iswdigit(c) != 0 || (c == L'.' && i + 1 < n && std::iswdigit(line[i + 1]) != 0)) {
            size_t j = i;
            while (j < n && (std::iswalnum(line[j]) != 0 || line[j] == L'.' ||
                             ((line[j] == L'+' || line[j] == L'-') &&
                              (line[j - 1] == L'e' || line[j - 1] == L'E')))) {
                ++j;
            }
            push(i, j, SyntaxKind::Number);
            i = j;
            continue;
        }
        if (IsWord(c)) {
            size_t j = i;
            while (j < n && IsWord(line[j])) ++j;
            const std::wstring word = line.substr(i, j - i);
            SyntaxKind kind = SyntaxKind::Plain;
            if (InSet(word, set_.keywords, set_.caseSensitive)) kind = SyntaxKind::Keyword;
            else if (InSet(word, set_.types, set_.caseSensitive)) kind = SyntaxKind::Type;
            // A bare callable name is the word before '(': the cheap, table-free way
            // to give function calls their own colour.
            if (kind == SyntaxKind::Plain && j < n && line[j] == L'(') kind = SyntaxKind::Function;
            push(i, j, kind);
            i = j;
            continue;
        }
        ++i;
    }
    return out;
}

// ---------------------------------------------------------------------------
// LanguageRegistry
// ---------------------------------------------------------------------------
namespace {

void AddBuiltinLanguages(LanguageRegistry& registry) {
    // The C-like table also serves Java and Go, exactly as the original lexer did.
    const KeywordSet cpp = MakeSet(
        {L"auto", L"break", L"case", L"class", L"const", L"constexpr", L"continue", L"default",
         L"delete", L"do", L"else", L"enum", L"explicit", L"export", L"extern", L"false", L"for",
         L"friend", L"goto", L"if", L"inline", L"mutable", L"namespace", L"new", L"noexcept",
         L"nullptr", L"operator", L"private", L"protected", L"public", L"return", L"sizeof",
         L"static", L"struct", L"switch", L"template", L"this", L"throw", L"true", L"try",
         L"typedef", L"typename", L"union", L"using", L"virtual", L"void", L"volatile", L"while"},
        {L"bool", L"char", L"double", L"float", L"int", L"long", L"short", L"unsigned", L"signed",
         L"string", L"wstring", L"vector", L"map", L"unique_ptr", L"shared_ptr", L"size_t"});
    registry.Register("cpp", {"cpp", "c", "cc", "cxx", "h", "hpp", "hh", "hxx", "inl"},
                      std::make_unique<KeywordHighlighter>(cpp));
    registry.Register("java", {"java"}, std::make_unique<KeywordHighlighter>(cpp));
    registry.Register("go", {"go"}, std::make_unique<KeywordHighlighter>(cpp));

    const KeywordSet python = MakeSet(
        {L"and", L"as", L"assert", L"async", L"await", L"break", L"class", L"continue", L"def",
         L"del", L"elif", L"else", L"except", L"finally", L"for", L"from", L"global", L"if",
         L"import", L"in", L"is", L"lambda", L"nonlocal", L"not", L"or", L"pass", L"raise",
         L"return", L"try", L"while", L"with", L"yield", L"True", L"False", L"None"},
        {L"int", L"float", L"str", L"bool", L"list", L"dict", L"set", L"tuple"}, true);
    registry.Register("python", {"py", "pyw"}, std::make_unique<KeywordHighlighter>(python));

    const KeywordSet js = MakeSet(
        {L"async", L"await", L"break", L"case", L"catch", L"class", L"const", L"continue",
         L"default", L"delete", L"do", L"else", L"export", L"extends", L"false", L"finally",
         L"for", L"function", L"if", L"import", L"in", L"instanceof", L"let", L"new", L"null",
         L"return", L"static", L"super", L"switch", L"this", L"throw", L"true", L"try", L"typeof",
         L"undefined", L"var", L"void", L"while", L"yield"},
        {L"number", L"string", L"boolean", L"object", L"any", L"unknown", L"never"},
        false);
    registry.Register("javascript", {"js", "jsx", "mjs", "ts", "tsx"},
                      std::make_unique<KeywordHighlighter>(js));

    const KeywordSet rust = MakeSet(
        {L"as", L"async", L"await", L"break", L"const", L"continue", L"crate", L"dyn", L"else",
         L"enum", L"extern", L"false", L"fn", L"for", L"if", L"impl", L"in", L"let", L"loop",
         L"match", L"mod", L"move", L"mut", L"pub", L"ref", L"return", L"self", L"Self", L"static",
         L"struct", L"super", L"trait", L"true", L"type", L"unsafe", L"use", L"where", L"while"},
        {L"i8", L"i16", L"i32", L"i64", L"u8", L"u16", L"u32", L"u64", L"f32", L"f64", L"bool",
         L"str", L"String", L"Vec", L"Option", L"Result"},
        true);
    registry.Register("rust", {"rs"}, std::make_unique<KeywordHighlighter>(rust));

    // SQL keywords are matched case-insensitively but written upper-case in the table.
    const KeywordSet sql = MakeSet(
        {L"SELECT", L"FROM", L"WHERE", L"INSERT", L"INTO", L"VALUES", L"UPDATE", L"SET",
         L"DELETE", L"CREATE", L"TABLE", L"DROP", L"ALTER", L"JOIN", L"ON", L"GROUP", L"BY",
         L"ORDER", L"LIMIT", L"AS", L"AND", L"OR", L"NOT", L"NULL", L"TRUE", L"FALSE",
         L"PRIMARY", L"KEY"},
        {}, false, false);
    registry.Register("sql", {"sql"}, std::make_unique<KeywordHighlighter>(sql));

    const KeywordSet json = MakeSet({L"true", L"false", L"null"}, {});
    registry.Register("json", {"json", "jsonc"}, std::make_unique<KeywordHighlighter>(json));
}

} // namespace

LanguageRegistry::LanguageRegistry() { AddBuiltinLanguages(*this); }

LanguageRegistry& LanguageRegistry::Instance() {
    static LanguageRegistry registry;
    return registry;
}

ISyntaxHighlighter* LanguageRegistry::Register(std::string id,
                                               std::vector<std::string> extensions,
                                               std::unique_ptr<ISyntaxHighlighter> highlighter) {
    if (id.empty() || !highlighter) return nullptr;
    const std::string key = LowerAscii(id);
    size_t index = 0;
    const auto it = std::find(ids_.begin(), ids_.end(), key);
    if (it != ids_.end()) {
        // Replace the highlighter but keep the id's position: a picker lists ids in
        // registration order and a consumer correcting a table must not reorder them.
        index = static_cast<size_t>(it - ids_.begin());
        owners_[index] = std::move(highlighter);
    } else {
        index = ids_.size();
        ids_.push_back(key);
        owners_.push_back(std::move(highlighter));
    }
    for (const auto& ext : extensions) {
        const std::string lower = LowerAscii(ext.front() == '.' ? std::string_view(ext).substr(1)
                                                                : std::string_view(ext));
        if (lower.empty()) continue;
        const auto found = std::find_if(extensions_.begin(), extensions_.end(),
                                        [&lower](const auto& pair) { return pair.first == lower; });
        if (found != extensions_.end()) found->second = index;
        else extensions_.emplace_back(lower, index);
    }
    return owners_[index].get();
}

ISyntaxHighlighter* LanguageRegistry::ForExtension(std::string_view extension) const {
    if (extension.empty()) return nullptr;
    std::string key = LowerAscii(extension.front() == '.' ? extension.substr(1) : extension);
    for (const auto& pair : extensions_) {
        if (pair.first == key && pair.second < owners_.size()) return owners_[pair.second].get();
    }
    return nullptr;
}

ISyntaxHighlighter* LanguageRegistry::ForId(std::string_view id) const {
    if (id.empty()) return nullptr;
    const std::string key = LowerAscii(id);
    for (size_t i = 0; i < ids_.size(); ++i) {
        if (ids_[i] == key) return owners_[i].get();
    }
    return nullptr;
}

} // namespace wui
