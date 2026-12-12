// SPDX-License-Identifier: MIT
// Chunked UTF-8 text with an O(log n) line index.
//
// The shape is deliberate: 4 KiB chunks, per-chunk newline offsets, and a prefix
// count of newlines. An edit rebuilds only the chunks the edit touches; every other
// chunk is shared through shared_ptr, so opening a 100 MB file and then typing a
// character never copies the file. That property is what makes snapshots cheap --
// a snapshot is a vector of pointers, not a copy of the text.
//
// Where the line index lives: LineCount/LineStart/LineEnd/LineOf are the index.
// A separate LineIndex class would have to own the same newline table the chunks
// already carry, so it is the buffer's job rather than a second object's.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace wui {

// Immutable once constructed: Edit() always allocates fresh chunks and never
// mutates an existing one, which is what lets snapshots share them safely.
struct TextChunk {
    std::string bytes;
    std::vector<uint32_t> nl;   // newline offsets relative to bytes[0]
};

// Cheap view of a buffer: shares chunks with the live buffer and with other
// snapshots. Copying it costs O(#chunks) pointers, not O(#bytes).
struct TextSnapshot {
    std::vector<std::shared_ptr<const TextChunk>> chunks;
    std::vector<uint64_t> starts;    // byte offset of each chunk
    std::vector<uint32_t> nlBefore;  // newlines in all preceding chunks
    size_t size = 0;
    size_t charCount = 0;
    size_t lineCount = 1;

    std::string Text() const;                // materialises the whole buffer
    bool WriteTo(std::ostream& out) const;   // streams chunk by chunk, no copy
};

class TextBuffer {
public:
    static constexpr size_t kChunkBytes = 4096;

    void Assign(std::string text);
    void Clear();

    size_t Size() const { return size_; }
    size_t CharCount() const { return charCount_; } // UTF-8 code points, cached
    bool Empty() const { return size_ == 0; }
    // Number of lines = number of '\n' + 1 (an empty buffer has one empty line).
    size_t LineCount() const { return lineCount_; }

    std::string Slice(size_t off, size_t len) const;
    std::string Line(size_t line) const;      // excludes the trailing '\n'
    char At(size_t off) const;
    size_t PrevCodePoint(size_t off) const;
    size_t NextCodePoint(size_t off) const;

    // Case-insensitive (ASCII) search across chunk boundaries. Returns npos when
    // no match exists at or after `from`; never materialises the whole buffer.
    size_t Find(size_t from, const std::string& needle) const;

    size_t LineStart(size_t line) const;      // byte offset of first byte of line
    size_t LineEnd(size_t line) const;        // byte offset of the '\n' (or Size())
    size_t LineOf(size_t off) const;          // line containing byte offset

    // Replaces [off, off+removeLen) with `insert`. Returns the first touched line.
    size_t Edit(size_t off, size_t removeLen, const std::string& insert);

    // Fast path for appending at EOF (streaming load / paste at end).
    void Append(const std::string& text);

    // Shares the current chunks without copying bytes; Restore() installs a
    // snapshot back into this buffer in O(#chunks).
    std::shared_ptr<const TextSnapshot> Snapshot() const;
    void Restore(const std::shared_ptr<const TextSnapshot>& snapshot);

    // Streams the whole buffer to `out` without materialising it first.
    bool WriteTo(std::ostream& out) const;

private:
    void Reindex();
    void AppendChunks(const std::string& text);
    size_t ChunkOf(size_t off) const;

    std::vector<std::shared_ptr<TextChunk>> chunks_;
    std::vector<uint64_t> starts_;   // byte offset of each chunk
    std::vector<uint32_t> nlBefore_; // newlines in all preceding chunks
    size_t size_ = 0;
    size_t charCount_ = 0;
    size_t lineCount_ = 1;
};

} // namespace wui
