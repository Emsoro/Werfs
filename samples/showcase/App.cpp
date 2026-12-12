// SPDX-License-Identifier: MIT
// Sample entry point: a borderless window whose title bar is drawn by the page.
//
// The whole window-chrome contract lives in HostOptions:
//   borderless          the client area covers the window; no system title bar
//   titleBarHeightDip   how tall the drag strip is, measured from the top edge
//   titleBarDragTest    asked per hit test: false = "a control is here, do not drag"
//
// Everything else (snap, resize edges, double-click to maximise, the DWM shadow
// and corner rounding) is the host's, because Windows owns those behaviours and a
// page that re-implemented them would get them subtly wrong.
#include "ShowcaseVm.h"

#include "Navigation.h"
#include "SampleHost.h"
#include "ShowcaseResource.h" // IDR_WAML_SHOWCASE
#include "Widget.h"          // Widget::HitTest / Focusable, for the drag-strip test

#include <filesystem>
#include <memory>

namespace {

// The page's root, captured through HostOptions::onRootCreated. The drag test asks
// the widget TREE rather than a list of button rectangles: the buttons are laid out
// by the Grid, so a hand-maintained rectangle table would go stale on the first
// resize.
wui::Widget* g_root = nullptr;
// The ViewModel, so the panes wired in onRootCreated can report into the status line.
std::shared_ptr<sample::ShowcaseVm> g_vm;

// True where the strip should behave like a title bar.
//
// Anything focusable inside the strip is a control the page owns (a button, a text
// box), so the press must reach it as an ordinary click. Everywhere else -- the
// label area, the gaps between buttons -- the strip drags the window.
bool TitleBarDragArea(const wui::Point& point) {
    if (!g_root) return true;
    wui::Widget* hit = g_root->HitTest(point);
    return hit == nullptr || !hit->Focusable();
}

std::shared_ptr<wui::RefObject> MakeViewModel() {
    g_vm = std::make_shared<sample::ShowcaseVm>();
    return std::static_pointer_cast<wui::RefObject>(g_vm);
}

// Wires the two navigation panes. Both are model-backed, so this is the only place
// that knows what they show: the file tree points at the repository, the outline at a
// fixed list of the sections this page has (a real editor would feed it its headings).
void WireNavigationPanes(wui::Widget* root) {
    if (!root) return;
    if (auto* files = dynamic_cast<wui::FileTreeView*>(root->FindByName("Files"))) {
        files->Model()->SetExtensions({L"waml", L"h", L"cpp"});
        std::error_code ec;
        const std::wstring cwd = std::filesystem::current_path(ec).wstring();
        files->SetRoot(ec ? std::wstring() : cwd);
        files->OnOpen = [](const std::wstring& path) {
            if (g_vm) g_vm->StatusText.Set(L"filetree: opened " + path);
        };
    }
    if (auto* outline = dynamic_cast<wui::OutlineView*>(root->FindByName("Outline"))) {
        outline->SetEntries({{L"1. Page-drawn title bar", 0, 0},
                             {L"2. Explorer, splitter, tabs", 0, 1},
                             {L"RichText — one paragraph", 1, 2},
                             {L"VariableList — row heights", 1, 3},
                             {L"Dialogs and navigation", 1, 4},
                             {L"3. Status strip", 0, 5}});
        outline->OnJump = [](size_t line) {
            if (g_vm) g_vm->StatusText.Set(L"outline: jumped to section " + std::to_wstring(line));
        };
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    sample::HostOptions options;
    options.resourceType = WAML_RESOURCE_TYPE;
    options.resourceId = IDR_WAML_SHOWCASE;
    // Used in debug builds: markup read from disk so editing it needs no rebuild.
    options.relativePath = "samples\\showcase\\Showcase.waml";
    options.title = L"Werfs — Showcase";
    // Wide enough for three columns of prose; the sample is read, not clicked.
    options.widthDip = 1080.0f;
    options.heightDip = 720.0f;

    // The chrome the page owns. The strip height must match the first Grid row in
    // Showcase.waml (38) or the buttons will sit outside the drag test.
    options.borderless = true;
    options.titleBarHeightDip = 38.0f;
    options.titleBarDragTest = &TitleBarDragArea;
    options.onRootCreated = [](wui::Widget* root) {
        g_root = root;
        WireNavigationPanes(root);
    };

    // Remember the window rectangle between runs. LOCALAPPDATA rather than the
    // build directory: a sample launched from a build tree must not write next to
    // the binary. Deleting the file is the documented reset, and a rectangle that
    // no longer lands on a monitor is ignored instead of restored off screen.
    wchar_t appData[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", appData, MAX_PATH) > 0)
        options.placementPath = std::wstring(appData) + L"\\Werfs\\showcase.placement";

    return sample::RunSample(instance, options, &MakeViewModel);
}
