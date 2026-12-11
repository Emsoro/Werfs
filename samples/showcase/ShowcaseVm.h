// SPDX-License-Identifier: MIT
// Sample: the showcase page's ViewModel.
//
// SAMPLE code. It exists to give samples/showcase/Showcase.waml something to bind
// to, and three things in here are the point of the page:
//
//   1. The window buttons are COMMANDS. The title bar is drawn by the page, so the
//      page owns the buttons; the host owns the drag strip, the resize edges and
//      the snap behaviour (see HostOptions::borderless).
//   2. ExplorerWidth is the splitter's position AND the Grid's first column width.
//      Dragging the divider writes one number; the Grid's track spec is a string
//      bound to it. No widget ever resizes another widget, and the divider can sit
//      anywhere the page likes.
//   3. CardRow::RowHeight is what makes the variable-height list possible. The list
//      asks the MODEL how tall a row is instead of measuring every template -- the
//      only way to keep a 48-row list with three different row heights virtualised.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// winuser.h maps DrawText onto DrawTextW, and the framework declares a method with
// that name. The macro has to go before any framework header is parsed.
#undef DrawText

#include "Controls.h"
#include "Mvvm.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sample {

// One row of the variable-height list.
//
// RowHeight is published as a property because that is the contract the list asks
// for: an item that knows how tall it is says so, and an item that does not is
// `ItemHeight` tall. Measuring the template instead would mean measuring the whole
// model, which is exactly the pass virtualisation exists to avoid.
class CardRow final : public wui::ObservableObject {
public:
    CardRow(std::wstring title, std::wstring body, double rowHeight) {
        Title.Set(std::move(title));
        Body.Set(std::move(body));
        RowHeight.Set(rowHeight);
        Make("Title", Title);
        Make("Body", Body);
        Make("RowHeight", RowHeight);
    }

    wui::ObservableProperty<std::wstring> Title{"Title"};
    wui::ObservableProperty<std::wstring> Body{"Body"};
    wui::ObservableProperty<double> RowHeight{"RowHeight", 60.0};
};

// The whole page. Every property name here is bound by name in Showcase.waml.
class ShowcaseVm final : public wui::ObservableObject, private wui::IPropertyObserver {
public:
    ShowcaseVm();
    ~ShowcaseVm() override;

    // --- window chrome (self-drawn title bar) -------------------------------
    //
    // The sample calls Win32 here on purpose: the page IS the title bar. A host
    // callback per button would be three more HostOptions fields for three lines of
    // ShowWindow, and the host deliberately keeps no opinion about how a page
    // decorates its own chrome.
    void MinimizeWindow();
    void ToggleMaximizeWindow();
    void CloseWindow();

    // --- dialogs ------------------------------------------------------------
    void OpenDialog();

    // Cycles the tab strip's skin: Card -> Segmented -> Obsidian -> Card. The skin
    // lives on the control (TabView.TabStyle), so this is one int, not a pile of
    // colours the page would have to restate.
    void CycleTabStyle();

    // --- tab strip intents --------------------------------------------------
    //
    // The strip reports WHAT the user asked for; this ViewModel decides whether it is
    // safe. "Close" travels through CloseRequested (the control resets it to -1); the
    // three bulk actions are commands, because only the page can say what a bulk close
    // means for work that has not been saved.
    void AddTab();
    void CloseTabAt(int index);
    void CloseOthers(int keep);
    void CloseRight(int from);
    void CloseAll();

    void OnSourceChanged(const wui::Value& value) override;

    // --- find bar -----------------------------------------------------------
    //
    // FindReplaceBar publishes what was typed and which switches are on, and runs
    // the commands below for intent. It owns no document and never hides itself:
    // "next", "replace" and even "close" are the page's decisions, which is what
    // makes the same control usable in an editor, a log viewer and a browser.
    void ReportFind(const std::wstring& action);

    // --- properties ---------------------------------------------------------
    wui::ObservableProperty<wui::RefPtr> MinimizeCommand{"MinimizeCommand"};
    wui::ObservableProperty<wui::RefPtr> MaximizeCommand{"MaximizeCommand"};
    wui::ObservableProperty<wui::RefPtr> CloseCommand{"CloseCommand"};
    wui::ObservableProperty<wui::RefPtr> OpenDialogCommand{"OpenDialogCommand"};

    wui::ObservableProperty<wui::RefPtr> TreeNodes{"TreeNodes"};
    wui::ObservableProperty<wui::RefPtr> SelectedNode{"SelectedNode"};
    wui::ObservableProperty<std::wstring> NodeText{"NodeText"};

    wui::ObservableProperty<wui::RefPtr> Documents{"Documents"};
    wui::ObservableProperty<int> ActiveIndex{"ActiveIndex", 0};

    // The splitter's position, in DIPs, and the Grid track spec derived from it.
    wui::ObservableProperty<double> ExplorerWidth{"ExplorerWidth", 220.0};
    wui::ObservableProperty<std::wstring> ExplorerColumns{"ExplorerColumns"};

    wui::ObservableProperty<wui::RefPtr> CardRows{"CardRows"};
    wui::ObservableProperty<int> SelectedRowIndex{"SelectedRowIndex", -1};
    wui::ObservableProperty<std::wstring> RowDetail{"RowDetail"};

    wui::ObservableProperty<bool> DialogOpen{"DialogOpen", false};
    wui::ObservableProperty<int> DialogResult{"DialogResult", -100};
    wui::ObservableProperty<std::wstring> DialogVerdict{"DialogVerdict"};

    wui::ObservableProperty<std::wstring> StatusText{"StatusText"};

    // Find strip: open state (the page owns it), the two-way query and the match
    // switches, plus one command per intent the control publishes.
    wui::ObservableProperty<bool> FindOpen{"FindOpen", false};
    wui::ObservableProperty<std::wstring> FindQuery{"FindQuery"};
    wui::ObservableProperty<bool> FindMatchCase{"FindMatchCase", false};
    wui::ObservableProperty<std::wstring> FindStatus{"FindStatus"};
    wui::ObservableProperty<wui::RefPtr> OpenFindCommand{"OpenFindCommand"};
    wui::ObservableProperty<wui::RefPtr> FindNextCommand{"FindNextCommand"};
    wui::ObservableProperty<wui::RefPtr> FindPreviousCommand{"FindPreviousCommand"};
    wui::ObservableProperty<wui::RefPtr> FindReplaceCommand{"FindReplaceCommand"};
    wui::ObservableProperty<wui::RefPtr> FindReplaceAllCommand{"FindReplaceAllCommand"};
    wui::ObservableProperty<wui::RefPtr> CloseFindCommand{"CloseFindCommand"};

    // Tab strip skin, bound to TabView.TabStyle, plus the label the switching button
    // shows ("Tab style: Card").
    wui::ObservableProperty<int> TabStyleIndex{"TabStyleIndex", 0};
    wui::ObservableProperty<std::wstring> TabStyleLabel{"TabStyleLabel"};
    wui::ObservableProperty<wui::RefPtr> CycleTabStyleCommand{"CycleTabStyleCommand"};

    // Tab strip: two-way close request plus the add/bulk-close commands the strip's
    // + button and right-click menu invoke.
    wui::ObservableProperty<int> TabCloseRequested{"TabCloseRequested", -1};
    wui::ObservableProperty<wui::RefPtr> AddTabCommand{"AddTabCommand"};
    wui::ObservableProperty<wui::RefPtr> CloseOthersCommand{"CloseOthersCommand"};
    wui::ObservableProperty<wui::RefPtr> CloseRightCommand{"CloseRightCommand"};
    wui::ObservableProperty<wui::RefPtr> CloseAllCommand{"CloseAllCommand"};

private:
    // One observer per property group. IPropertyObserver::OnSourceChanged carries
    // no identity, so the only way to know WHICH property changed is to subscribe a
    // distinct object to each -- see ListVm for the same pattern.
    struct Callback final : wui::IPropertyObserver {
        explicit Callback(std::function<void()> fn) : fn_(std::move(fn)) {}
        void OnSourceChanged(const wui::Value&) override {
            if (fn_) fn_();
        }
        std::function<void()> fn_;
    };

    void SeedTree();
    void SeedTabs();
    void SeedCards();
    void SyncWidth();
    void SyncNode();
    void SyncTab();
    // Reads the strip's close request and performs it. The control resets the slot to
    // -1 itself, so only the non-negative edge is a request.
    void SyncTabClose();

    void SyncRow();
    void SyncDialog();
    // Rewrites the status line from whatever the properties currently say.
    void ComposeStatus();

    Callback widthSync_{[this] { SyncWidth(); }};
    Callback nodeSync_{[this] { SyncNode(); }};
    Callback tabSync_{[this] { SyncTab(); }};
    Callback tabCloseSync_{[this] { SyncTabClose(); }};
    Callback rowSync_{[this] { SyncRow(); }};
    Callback dialogSync_{[this] { SyncDialog(); }};

    std::shared_ptr<wui::ObservableList<wui::TreeNode>> tree_;
    std::shared_ptr<wui::ObservableList<wui::TabEntryModel>> tabs_;
    std::shared_ptr<wui::ObservableList<CardRow>> cards_;
};

} // namespace sample
