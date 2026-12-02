// SPDX-License-Identifier: MIT
// Sample entry point: a page whose cards bind their own data sources.
//
// The Win32 / D2D / DPI / input plumbing lives in samples/shared/SampleHost, so
// this file only says which markup, which ViewModel and which window.
#include "UserControlResource.h" // IDR_WAML_USERCONTROL, IDR_WAML_SERVER_EDITOR
#include "SampleHost.h"
#include "UserControlVm.h"

#include "Controls.h"    // ContentHost, PopupBase
#include "Diagnostics.h" // DiagnosticBag
#include "Resources.h"   // LoadWaml
#include "Waml.h"        // CompileWaml, CompiledDocument, ParseOptions

#include <windows.h>

#include <functional>
#include <memory>
#include <utility>

namespace {

// The host owns the root VM through RunSample; this typed alias lets onRootCreated
// reach the third VM and give the page a way to close its popup.
std::shared_ptr<sample::UserControlVm> g_mainVm;
// A widget tree can outlive the CompiledDocument it came from: keep the child
// document alive for the whole process (styles bind into it).
std::shared_ptr<wui::CompiledDocument> g_editorDoc;

std::shared_ptr<wui::RefObject> MakeViewModel() {
    g_mainVm = std::make_shared<sample::UserControlVm>();
    return g_mainVm;
}

void AttachEditor(wui::Widget* root) {
    if (!g_mainVm) return;

    const auto loaded = wui::LoadWaml(WAML_RESOURCE_TYPE, IDR_WAML_SERVER_EDITOR,
                                      "samples\\usercontrol\\ServerEditor.waml");
    if (!loaded.ok) return;

    wui::ParseOptions options;
    options.fileName = loaded.FileName();
    wui::DiagnosticBag bag;
    g_editorDoc = wui::CompileWaml(loaded.text, options, bag);
    if (!g_editorDoc) return;

    auto child = g_editorDoc->Instantiate(wui::TextSystem::Get());
    child->SetDataContext(std::static_pointer_cast<wui::RefObject>(g_mainVm->EditorVm()));

    if (auto* host = dynamic_cast<wui::ContentHost*>(root->FindByName("EditorHost"))) {
        host->SetContent(std::move(child));
    }
    // Close through the control, not just IsOpen=false: PopupBase::ClosePopup also
    // detaches the overlay, while a slot write alone leaves it installed.
    if (auto* flyout = dynamic_cast<wui::PopupBase*>(root->FindByName("EditorFlyout"))) {
        g_mainVm->SetEditorCloseCallback([flyout] { flyout->ClosePopup(); });
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    sample::HostOptions options;
    options.resourceType = WAML_RESOURCE_TYPE;
    options.resourceId = IDR_WAML_USERCONTROL;
    // Used in debug builds: markup read from disk so editing it needs no rebuild.
    options.relativePath = "samples\\usercontrol\\UserControl.waml";
    options.title = L"Werfs — Component Scope";
    options.onRootCreated = &AttachEditor;
    // Two cards side by side, with a page-level block above them.
    options.widthDip = 760.0f;
    options.heightDip = 620.0f;
    return sample::RunSample(instance, options, &MakeViewModel);
}
