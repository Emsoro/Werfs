// SPDX-License-Identifier: MIT
// Two navigation panes that came back from Jmark's sidebar: a FILE TREE (the
// project on disk) and an OUTLINE (the headings of whatever is open).
//
// Why not extend TreeView: TreeView is item-model driven -- an ObservableList of
// TreeNode plus a DataTemplate -- which is right for a tree the ViewModel owns. A
// file tree is different in one decisive way: its children come from the DISK, are
// expensive to enumerate, and go stale. Both panes here are model-backed for that
// reason, with the model kept headless and the file system injected, so the tree can
// be tested without touching a real directory.
#pragma once

#include "Widget.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wui {

// One child of a directory.
struct FileEntry {
    std::wstring path;
    std::wstring name;
    bool isDirectory = false;
};

// Directory listing. Injected so a test supplies a fixed tree and so an application
// can point the pane at something that is not a directory at all.
class IFileSystem {
public:
    virtual ~IFileSystem() = default;
    // Appends the immediate children of `dir` to `out`, sorted directories-first then
    // by name. Returns false when `dir` cannot be listed.
    virtual bool List(const std::wstring& dir, std::vector<FileEntry>& out) const = 0;
};

// Process-wide file system. Null means "use the platform's" (Win32 in this build), so
// an application that never sets one still gets a working tree.
class FileSystem {
public:
    static IFileSystem* Get();
    static void Set(IFileSystem* fs);   // not owned; pass null to go back to the platform
};

// The visible rows of a directory tree: a flattened list of what is expanded now.
//
// Deliberately a FLAT list, not a node graph: painting, hit testing and scrolling all
// want "row N is at y = N * pitch", and recomputing it costs one directory listing per
// expanded folder -- which is what keeps a project with 50 000 files responsive.
class FileTreeModel {
public:
    struct Row {
        std::wstring path;
        std::wstring name;
        int depth = 0;
        bool isDirectory = false;
        bool expanded = false;
    };

    void SetRoot(std::wstring dir);
    const std::wstring& Root() const { return root_; }
    // Extensions to show, lower-case, with or without the dot. Directories are always
    // shown. Empty means "files only by extension list" -- see Rebuild.
    void SetExtensions(std::vector<std::wstring> extensions);
    const std::vector<std::wstring>& Extensions() const { return extensions_; }

    void Refresh() { Rebuild(); }
    void Toggle(const std::wstring& dir);
    bool IsExpanded(const std::wstring& path) const;

    const std::vector<Row>& Rows() const { return rows_; }
    // Rows kept for very large folders: past this the tree stops walking.
    static constexpr size_t kMaxRows = 2000;

private:
    void Rebuild();

    std::wstring root_;
    std::vector<std::wstring> extensions_;
    std::vector<std::wstring> expanded_;
    std::vector<Row> rows_;
};

struct OutlineEntry {
    std::wstring text;
    int level = 0;      // 0-based; the pane indents by Indent per level
    size_t line = 0;    // application-defined handle, usually a source line
};

// ---------------------------------------------------------------------------
// FileTreeView
//
// Fixed-pitch rows, a chevron on directories, hover and selection, wheel scrolling.
// It reports intent only: a click on a file calls OnOpen, a click on a folder toggles
// the model, and a right click asks the page for a menu.
// ---------------------------------------------------------------------------
class FileTreeView : public Widget {
public:
    FileTreeView();

    void SetModel(std::shared_ptr<FileTreeModel> model);
    FileTreeModel* Model() const { return model_.get(); }
    // Convenience: point the model at `dir` and expand the root's folders.
    void SetRoot(std::wstring dir);
    void Refresh();

    Size Measure(const Size& available) override;
    void Arrange(const Rect& finalRect) override;
    void OnPaint(PaintCtx& ctx, const ThemePalette& palette) override;
    void OnPointerDown(const Point& local) override;
    void OnPointerUp(const Point& local) override;
    void OnPointerMove(const Point& local) override;
    void OnPointerLeave() override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk) override;
    bool Focusable() const override { return true; }

    std::function<void(const std::wstring&)> OnOpen;
    std::function<void(const std::wstring&)> OnNewFile;
    std::function<void(const std::wstring&, const Point&)> OnContextMenuRequest;

    int SelectedIndex() const { return selected_; }
    void SetSelectedIndex(int index);
    void ScrollTo(float offset);
    // Test hooks: row geometry and what a point would do.
    size_t RowCount() const;
    Rect RowBounds(size_t index) const;
    int RowAtPoint(const Point& local) const;
    float ScrollOffset() const { return scroll_; }
    Rect ScrollbarTrack() const;
    float ScrollbarThumbHeight() const;
    float ScrollbarThumbTop() const;

private:
    float Pitch() const;
    float MaxScroll() const;
    bool ShowScrollBar() const;
    void BeginScrollbarDrag(const Point& local);
    void UpdateScrollbarDrag(const Point& local);
    void EndScrollbarDrag();
    std::shared_ptr<FileTreeModel> model_;
    float scroll_ = 0.0f;
    int hover_ = -1;
    int pressed_ = -1;
    int selected_ = -1;
    bool scrollbarDragging_ = false;
    float scrollbarGrab_ = 0.0f;
};

// ---------------------------------------------------------------------------
// OutlineView
//
// The heading list of whatever the page has open. The same fixed-pitch row shape as
// the file tree, indented by heading level, and one action: jump to a line.
// ---------------------------------------------------------------------------
class OutlineView : public Widget {
public:
    OutlineView();

    void SetEntries(std::vector<OutlineEntry> entries);
    const std::vector<OutlineEntry>& Entries() const { return entries_; }
    void SetSelectedLine(size_t line);

    Size Measure(const Size& available) override;
    void Arrange(const Rect& finalRect) override;
    void OnPaint(PaintCtx& ctx, const ThemePalette& palette) override;
    void OnPointerDown(const Point& local) override;
    void OnPointerUp(const Point& local) override;
    void OnPointerMove(const Point& local) override;
    void OnPointerLeave() override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk) override;
    bool Focusable() const override { return true; }

    // Called with the entry's `line` when a row is chosen.
    std::function<void(size_t)> OnJump;

    int SelectedIndex() const { return selected_; }
    void SetSelectedIndex(int index);
    void ScrollTo(float offset);
    size_t RowCount() const { return entries_.size(); }
    Rect RowBounds(size_t index) const;
    int RowAtPoint(const Point& local) const;
    float ScrollOffset() const { return scroll_; }
    Rect ScrollbarTrack() const;
    float ScrollbarThumbHeight() const;
    float ScrollbarThumbTop() const;

private:
    float Pitch() const;
    float MaxScroll() const;
    bool ShowScrollBar() const;
    void BeginScrollbarDrag(const Point& local);
    void UpdateScrollbarDrag(const Point& local);
    void EndScrollbarDrag();
    std::vector<OutlineEntry> entries_;
    float scroll_ = 0.0f;
    int hover_ = -1;
    int pressed_ = -1;
    int selected_ = -1;
    bool scrollbarDragging_ = false;
    float scrollbarGrab_ = 0.0f;
};

} // namespace wui
