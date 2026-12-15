// SPDX-License-Identifier: MIT
// Sample entry point. See SampleHost.h for the contract.
//
// This file used to BE the host: ~900 lines of window class, D2D target, DPI,
// pointer/keyboard/IME dispatch and borderless chrome. That is framework code now
// (wui::AppWindow), because the first downstream consumer copied those 900 lines
// instead of linking them and the copies drifted. What is left is the part that
// genuinely differs per application: where the markup comes from, and what a
// self test prints.
#include "SampleHost.h"

#include <windows.h>
#include <shellapi.h> // CommandLineToArgvW

#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "AppWindow.h"
#include "Diagnostics.h"
#include "Resources.h"
#include "Telemetry.h"
#include "Waml.h"
#include "Widget.h"

using namespace wui;

namespace sample {
namespace {

// Selftest-only binding diagnostics sink.
//
// A binding that fails at RUN time is silent in a GUI run, and the "binding errors:
// 0" line printed after compilation says nothing about instantiation. Without this,
// a failing self test only said "bindings or target", which is not actionable.
struct PrintBindingSink final : IBindingDiagnostics {
    void OnBindingError(std::string_view scope, std::string_view path,
                        std::string_view message) override {
        std::printf("BINDING ERROR [%.*s] %.*s : %.*s\n", static_cast<int>(scope.size()),
                    scope.data(), static_cast<int>(path.size()), path.data(),
                    static_cast<int>(message.size()), message.data());
    }
};
PrintBindingSink g_bindingSink;

// One window per process is the contract RunSample offers (and what the Python
// bridge's Shutdown() releases), so the window lives here rather than being
// handed back to the caller.
std::unique_ptr<AppWindow> g_window;

// Collects a command-line path argument (anything that is not a switch).
std::string ExplicitPathArgument() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string path;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (!arg.empty() && arg[0] != L'-') {
                path = WideToUtf8(arg);
                break;
            }
        }
        LocalFree(argv);
    }
    return path;
}

// Reports a startup failure the way the caller can see it: a log line under
// --selftest, a message box in a GUI run.
int FailStartup(bool selfTest, const std::string& message) {
    if (selfTest) std::printf("SELFTEST FAIL: %s\n", message.c_str());
    else MessageBoxW(nullptr, Utf8ToWide(message).c_str(), L"Werfs sample", MB_ICONERROR);
    return 1;
}

int RunInternal(HINSTANCE instance, const HostOptions& options, std::shared_ptr<RefObject> vm) {
    const bool selfTest = wcsstr(GetCommandLineW(), L"--selftest") != nullptr;
    if (selfTest) {
        // GUI subsystem: redirect the standard streams to a log file so the
        // result survives outside a console.
        FILE* dummy = nullptr;
        freopen_s(&dummy, "selftest.log", "w", stdout);
        freopen_s(&dummy, "selftest.log", "a", stderr);
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    // Only in self test: a GUI run has nowhere to print, and the sink is a global.
    if (selfTest) SetBindingDiagnostics(&g_bindingSink);

    WindowDesc desc;
    desc.title = options.title;
    desc.iconResourceId = options.iconResourceId;
    desc.widthDip = options.widthDip;
    desc.heightDip = options.heightDip;
    desc.borderless = options.borderless;
    desc.titleBarHeightDip = options.titleBarHeightDip;
    desc.titleBarDragTest = options.titleBarDragTest;
    // A self test must not inherit (or leave) window state: it would make the run
    // depend on whatever the last interactive session did.
    if (!selfTest) desc.placementPath = options.placementPath;

    AppHooks hooks;
    hooks.paletteProvider = options.paletteProvider;
    hooks.themeProperty = options.themeProperty;
    hooks.onFrame = options.onFrame;
    hooks.onRootCreated = options.onRootCreated;
    hooks.onClosing = options.onClosing;
    // Explorer drag-and-drop is skipped in self test: the flag survives
    // DestroyWindow there and tears down after the shell freed its state.
    if (!selfTest) hooks.onFilesDropped = options.onFilesDropped;
    hooks.accelerators = options.accelerators;

    // The window comes up before the markup is compiled: it owns the DPI scale and
    // the text service the tree is instantiated with, and it is invisible until
    // Show(), so a compile error at worst leaves an unused window behind.
    g_window = AppWindow::Create(instance, desc, std::move(hooks));
    if (!g_window) return FailStartup(selfTest, "out of memory for the window");
    if (selfTest) std::printf("system dpi=%.0f, scale=%.2f\n", g_window->Scale() * 96.0f,
                              g_window->Scale());
    if (!g_window->Ok()) return FailStartup(selfTest, g_window->LastError());
    if (options.onWindowReady) options.onWindowReady(*g_window);

    // Markup delivery: an explicit option wins, then a command-line path, then the
    // build configuration. The Python sample needs the first branch: in
    // `python main.py` the command line's first non-switch argument is main.py
    // itself, not a markup file.
    const std::string explicitPath = ExplicitPathArgument();
    WamlLoadResult loaded;
    if (!options.markupPath.empty()) {
        loaded = LoadWamlFile(options.markupPath);
    } else if (!explicitPath.empty()) {
        // A file dropped onto the exe is usually data for the app, not markup: let
        // the app consume it and fall back to the embedded resource.
        if (options.onLaunchFile && options.onLaunchFile(Utf8ToWide(explicitPath))) {
            loaded = LoadWaml(options.resourceType, options.resourceId, options.relativePath);
        } else {
            const std::string resolved = ResolveWamlPath(explicitPath);
            loaded = LoadWamlFile(resolved.empty() ? explicitPath : resolved);
        }
    } else {
        loaded = LoadWaml(options.resourceType, options.resourceId, options.relativePath);
    }

    if (selfTest) {
        std::printf("markup mode: %ls\n",
                    PrefersLooseWamlFiles() ? L"loose files (debug)" : L"embedded resource (release)");
        std::printf("markup origin: %s (%s)\n", loaded.origin.c_str(),
                    loaded.ok ? "ok" : loaded.error.c_str());
    }
    if (!loaded.ok) return FailStartup(selfTest, loaded.error);

    ParseOptions opt;
    opt.fileName = loaded.FileName();
    DiagnosticBag bag;
    auto doc = CompileWaml(loaded.text, opt, bag);
    if (!doc) {
        if (selfTest) return FailStartup(true, "compile\n" + bag.ToText());
        MessageBoxW(nullptr, Utf8ToWide(bag.ToText()).c_str(), L"WAML compile error", MB_ICONERROR);
        return 1;
    }
    if (selfTest) {
        std::printf("compiled: %zu nodes, %zu bindings, %zu props\n", doc->nodeCount,
                    doc->bindingCount, doc->propertyCount);
        std::printf("binding errors: %zu\n", BindingErrorCount());
    }

    // Instantiate against the window's text service: measuring a string is the one
    // thing a widget cannot do without, and the window owns the process-wide one.
    WidgetPtr root = doc->Instantiate(g_window->Text());
    if (!g_window->SetRoot(root, std::static_pointer_cast<RefObject>(vm)))
        return FailStartup(selfTest, g_window->LastError());
    if (selfTest && !options.themeProperty.empty())
        std::printf("theme property: %ls\n", options.themeProperty.c_str());

    if (selfTest) {
        // Build the real HWND + D2D target and paint one frame: this proves the
        // windowed path without needing an interactive desktop.
        g_window->Show();
        const bool rendered = g_window->RenderFrame();
        // Exercise the F12 diagnostics path in the headless window selftest: the
        // panel uses the same PaintCtx primitives as the document, so a broken
        // inspector would fail here rather than only on a developer's desktop.
        if (g_window->Hwnd()) {
            auto hwnd = static_cast<HWND>(g_window->Hwnd());
            SendMessageW(hwnd, WM_KEYDOWN, VK_F12, 0);
            SendMessageW(hwnd, WM_KEYUP, VK_F12, 0);
            g_window->RenderFrame();
            SendMessageW(hwnd, WM_KEYDOWN, VK_F12, 0);
            SendMessageW(hwnd, WM_KEYUP, VK_F12, 0);
        }
        RECT rc{};
        if (g_window->Hwnd()) GetWindowRect(static_cast<HWND>(g_window->Hwnd()), &rc);
        std::printf("window %ldx%ld, d2d target %s\n", rc.right - rc.left, rc.bottom - rc.top,
                    rendered ? "ok" : "MISSING");
        const size_t errors = BindingErrorCount();
        if (errors != 0) std::printf("binding errors at runtime: %zu\n", errors);
        const FrameTelemetry& t = g_window->Telemetry();
        std::printf("frames=%llu avg_layout=%.3fms avg_paint=%.3fms p95=%.3fms fps=%.1f\n",
                    static_cast<unsigned long long>(t.frame_count()), t.avg_layout_ms(),
                    t.avg_paint_ms(), t.p95_frame_ms(), t.estimated_fps());
        const bool ok = rendered && errors == 0;
        std::printf("%s\n", ok ? "SELFTEST OK" : "SELFTEST FAIL: bindings or target");
        g_window->Close();
        return ok ? 0 : 1;
    }

    return g_window->Run();
}

} // namespace

int RunSample(HINSTANCE instance, const HostOptions& options,
              std::shared_ptr<RefObject> (*makeVm)()) {
    std::shared_ptr<RefObject> vm;
    if (makeVm) vm = makeVm();
    return RunInternal(instance, options, std::move(vm));
}

int RunSample(HINSTANCE instance, const HostOptions& options, std::shared_ptr<RefObject> vm) {
    return RunInternal(instance, options, std::move(vm));
}

void Shutdown() {
    // Destroying the window releases everything in the one order that is safe:
    // bindings in the tree hold raw pointers into the ViewModel's property
    // sources, so the tree goes before the ViewModel, and the cached brushes and
    // text formats come from the render target, so they go before the factories.
    // An embedded interpreter needs this before Py_FinalizeEx: a ViewModel bridge
    // can hold PyObject references, and those must be dropped while Python lives.
    g_window.reset();
}

} // namespace sample
