// SPDX-License-Identifier: MIT
// Sample: the showcase page's ViewModel. See ShowcaseVm.h for what it demonstrates.
#include "ShowcaseVm.h"

namespace sample {

ShowcaseVm::ShowcaseVm() {
    MinimizeCommand.Set(std::make_shared<wui::RelayCommand>([this] { MinimizeWindow(); }));
    MaximizeCommand.Set(std::make_shared<wui::RelayCommand>([this] { ToggleMaximizeWindow(); }));
    CloseCommand.Set(std::make_shared<wui::RelayCommand>([this] { CloseWindow(); }));
    OpenDialogCommand.Set(std::make_shared<wui::RelayCommand>([this] { OpenDialog(); }));
    CycleTabStyleCommand.Set(std::make_shared<wui::RelayCommand>([this] { CycleTabStyle(); }));
    AddTabCommand.Set(std::make_shared<wui::RelayCommand>([this] { AddTab(); }));
    // Right-click selects the tab before opening the menu, so "the selected tab" is
    // exactly the row the pointer was over -- the commands need no argument.
    CloseOthersCommand.Set(std::make_shared<wui::RelayCommand>(
        [this] { CloseOthers(ActiveIndex.Get()); }));
    CloseRightCommand.Set(std::make_shared<wui::RelayCommand>(
        [this] { CloseRight(ActiveIndex.Get()); }));
    CloseAllCommand.Set(std::make_shared<wui::RelayCommand>([this] { CloseAll(); }));

    // The find strip's intents. Each one reports what arrived instead of pretending
    // to search: this sample has no document, and the point of the demo is that the
    // control published the intent and the page is free to decide what it means.
    OpenFindCommand.Set(std::make_shared<wui::RelayCommand>([this] {
        FindOpen.Set(true);
        FindStatus.Set(L"strip opened by the page — the control never shows itself");
    }));
    FindNextCommand.Set(std::make_shared<wui::RelayCommand>([this] { ReportFind(L"find next"); }));
    FindPreviousCommand.Set(
        std::make_shared<wui::RelayCommand>([this] { ReportFind(L"find previous"); }));
    FindReplaceCommand.Set(std::make_shared<wui::RelayCommand>([this] { ReportFind(L"replace"); }));
    FindReplaceAllCommand.Set(
        std::make_shared<wui::RelayCommand>([this] { ReportFind(L"replace all"); }));
    CloseFindCommand.Set(std::make_shared<wui::RelayCommand>([this] {
        FindOpen.Set(false);
        FindStatus.Set(L"closed by the page (Escape and the x both ran CloseCommand)");
    }));

    Make("MinimizeCommand", MinimizeCommand);
    Make("MaximizeCommand", MaximizeCommand);
    Make("CloseCommand", CloseCommand);
    Make("OpenDialogCommand", OpenDialogCommand);
    Make("CycleTabStyleCommand", CycleTabStyleCommand);

    Make("TreeNodes", TreeNodes);
    Make("SelectedNode", SelectedNode);
    Make("NodeText", NodeText);
    Make("Documents", Documents);
    Make("ActiveIndex", ActiveIndex);
    Make("ExplorerWidth", ExplorerWidth);
    Make("ExplorerColumns", ExplorerColumns);
    Make("CardRows", CardRows);
    Make("SelectedRowIndex", SelectedRowIndex);
    Make("RowDetail", RowDetail);
    Make("DialogOpen", DialogOpen);
    Make("DialogResult", DialogResult);
    Make("DialogVerdict", DialogVerdict);
    Make("StatusText", StatusText);
    Make("FindOpen", FindOpen);
    Make("FindQuery", FindQuery);
    Make("FindMatchCase", FindMatchCase);
    Make("FindStatus", FindStatus);
    Make("OpenFindCommand", OpenFindCommand);
    Make("FindNextCommand", FindNextCommand);
    Make("FindPreviousCommand", FindPreviousCommand);
    Make("FindReplaceCommand", FindReplaceCommand);
    Make("FindReplaceAllCommand", FindReplaceAllCommand);
    Make("CloseFindCommand", CloseFindCommand);
    Make("TabStyleIndex", TabStyleIndex);
    Make("TabStyleLabel", TabStyleLabel);
    Make("TabCloseRequested", TabCloseRequested);
    Make("AddTabCommand", AddTabCommand);
    Make("CloseOthersCommand", CloseOthersCommand);
    Make("CloseRightCommand", CloseRightCommand);
    Make("CloseAllCommand", CloseAllCommand);

    ExplorerWidth.Subscribe(&widthSync_);
    SelectedNode.Subscribe(&nodeSync_);
    ActiveIndex.Subscribe(&tabSync_);
    TabCloseRequested.Subscribe(&tabCloseSync_);
    SelectedRowIndex.Subscribe(&rowSync_);
    DialogResult.Subscribe(&dialogSync_);

    SeedTree();
    SeedTabs();
    SeedCards();

    NodeText.Set(L"no node selected");
    RowDetail.Set(L"no row selected");
    DialogVerdict.Set(L"the dialog has not been used yet");
    FindStatus.Set(L"the strip is closed until the page says otherwise");
    ExplorerColumns.Set(L"220,6,*");
    TabStyleIndex.Set(0);
    TabStyleLabel.Set(L"Tab style: Card");
    ComposeStatus();
}

ShowcaseVm::~ShowcaseVm() {
    // Orders matter for the same reason they do in ListVm: the observers hold raw
    // pointers to this object, so they must be detached while it still exists.
    ExplorerWidth.Unsubscribe(&widthSync_);
    SelectedNode.Unsubscribe(&nodeSync_);
    ActiveIndex.Unsubscribe(&tabSync_);
    TabCloseRequested.Unsubscribe(&tabCloseSync_);
    SelectedRowIndex.Unsubscribe(&rowSync_);
    DialogResult.Unsubscribe(&dialogSync_);
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
void ShowcaseVm::MinimizeWindow() {
    if (HWND hwnd = GetActiveWindow()) ShowWindow(hwnd, SW_MINIMIZE);
}

void ShowcaseVm::ToggleMaximizeWindow() {
    HWND hwnd = GetActiveWindow();
    if (!hwnd) return;
    // The host owns WM_GETMINMAXINFO and the DWM corner preference, so a maximise
    // requested from here still lands exactly on the work area.
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

void ShowcaseVm::CloseWindow() {
    // WM_CLOSE, not DestroyWindow: the host's onClosing hook is what decides
    // whether the window may go, and a page that skipped it could lose data.
    if (HWND hwnd = GetActiveWindow()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void ShowcaseVm::OpenDialog() { DialogOpen.Set(true); }

void ShowcaseVm::CycleTabStyle() {
    // Three skins, one int. The TabView binds TabStyle to it, so the switch is the
    // same declarative path as every other property -- the page never reaches into
    // the control, and the control never learns that a button exists.
    static const wchar_t* const kNames[] = {L"Card", L"Segmented", L"Obsidian"};
    const int next = (TabStyleIndex.Get() + 1) % 3;
    TabStyleIndex.Set(next);
    TabStyleLabel.Set(std::wstring(L"Tab style: ") + kNames[next]);
    ComposeStatus();
}

// ---------------------------------------------------------------------------
// Tab strip
// ---------------------------------------------------------------------------
void ShowcaseVm::SyncTabClose() {
    const int index = TabCloseRequested.Get();
    if (index < 0) return; // the control's own reset, not a request
    CloseTabAt(index);
}

void ShowcaseVm::AddTab() {
    if (!tabs_) return;
    auto tab = std::make_shared<wui::TabEntryModel>();
    tab->SetTitle(L"Tab " + std::to_wstring(tabs_->Count() + 1));
    tab->SetClosable(true);
    tabs_->Add(tab);
    ActiveIndex.Set(static_cast<int>(tabs_->Count()) - 1);
    ComposeStatus();
}

void ShowcaseVm::CloseTabAt(int index) {
    if (!tabs_ || index < 0 || static_cast<size_t>(index) >= tabs_->Count()) return;
    tabs_->RemoveAt(static_cast<size_t>(index));
    // The strip clamps its own selection, but ActiveIndex is the single source of
    // truth here, so it has to follow or the status line and the page would disagree.
    const int last = static_cast<int>(tabs_->Count()) - 1;
    if (ActiveIndex.Get() > last) ActiveIndex.Set(std::max(0, last));
    ComposeStatus();
}

void ShowcaseVm::CloseOthers(int keep) {
    if (!tabs_ || tabs_->Count() <= 1) return;
    if (keep < 0 || static_cast<size_t>(keep) >= tabs_->Count()) return;
    for (size_t i = tabs_->Count(); i-- > 0;) {
        if (static_cast<int>(i) != keep) tabs_->RemoveAt(i);
    }
    // Everything before `keep` is gone, so it is now the first tab.
    ActiveIndex.Set(0);
    ComposeStatus();
}

void ShowcaseVm::CloseRight(int from) {
    if (!tabs_ || from < 0) return;
    while (tabs_->Count() > static_cast<size_t>(from) + 1) tabs_->RemoveAt(tabs_->Count() - 1);
    if (ActiveIndex.Get() > from) ActiveIndex.Set(from);
    ComposeStatus();
}

void ShowcaseVm::CloseAll() {
    if (!tabs_) return;
    while (tabs_->Count() > 0) tabs_->RemoveAt(tabs_->Count() - 1);
    ActiveIndex.Set(-1);
    ComposeStatus();
}

// ---------------------------------------------------------------------------
// Derivations
// ---------------------------------------------------------------------------
void ShowcaseVm::OnSourceChanged(const wui::Value&) {
    // Never reached: each property has its own Callback observer, because the
    // notification carries no identity. Kept to satisfy IPropertyObserver.
}

void ShowcaseVm::SyncWidth() {
    // One number drives both the splitter and the Grid: the track spec is a string
    // and the Grid re-parses it when it changes, so a drag is just a number write.
    const int width = static_cast<int>(ExplorerWidth.Get() + 0.5);
    ExplorerColumns.Set(std::to_wstring(width) + L",6,*");
    ComposeStatus();
}

void ShowcaseVm::SyncNode() {
    auto* node = dynamic_cast<wui::TreeNode*>(SelectedNode.Get().get());
    NodeText.Set(node ? node->TreeTitle() : L"no node selected");
    ComposeStatus();
}

void ShowcaseVm::SyncTab() { ComposeStatus(); }

void ShowcaseVm::ReportFind(const std::wstring& action) {
    std::wstring report = action;
    const std::wstring query = FindQuery.Get();
    report += query.empty() ? L": no query" : L": \"" + query + L"\"";
    if (FindMatchCase.Get()) report += L" · match case";
    FindStatus.Set(report);
}

void ShowcaseVm::SyncRow() {
    const int index = SelectedRowIndex.Get();
    if (index < 0 || static_cast<size_t>(index) >= cards_->Count()) {
        RowDetail.Set(L"no row selected");
        ComposeStatus();
        return;
    }
    const auto& row = cards_->At(static_cast<size_t>(index));
    RowDetail.Set(L"row " + std::to_wstring(index) + L" · " + row->Title.Get() + L" · " +
                  std::to_wstring(static_cast<int>(row->RowHeight.Get())) + L" px tall");
    ComposeStatus();
}

void ShowcaseVm::SyncDialog() {
    const int result = DialogResult.Get();
    if (result == 1) DialogVerdict.Set(L"primary button — Save");
    else if (result == 2) DialogVerdict.Set(L"secondary button — Don't save");
    else if (result == 0) DialogVerdict.Set(L"close button — Cancel");
    else DialogVerdict.Set(L"the dialog was dismissed without a choice");
    ComposeStatus();
}

void ShowcaseVm::ComposeStatus() {
    std::wstring tab = L"none";
    const int index = ActiveIndex.Get();
    if (tabs_ && index >= 0 && static_cast<size_t>(index) < tabs_->Count()) {
        tab = tabs_->At(static_cast<size_t>(index))->Title();
    }
    StatusText.Set(L"tab: " + tab + L"   ·   splitter: " +
                   std::to_wstring(static_cast<int>(ExplorerWidth.Get() + 0.5)) +
                   L" px   ·   tree: " + NodeText.Get() + L"   ·   " + RowDetail.Get());
}

// ---------------------------------------------------------------------------
// Seeded data
// ---------------------------------------------------------------------------
void ShowcaseVm::SeedTree() {
    tree_ = std::make_shared<wui::ObservableList<wui::TreeNode>>();

    auto samples = std::make_shared<wui::TreeNode>(L"samples");
    auto showcase = std::make_shared<wui::TreeNode>(L"showcase");
    showcase->Add(std::make_shared<wui::TreeNode>(L"Showcase.waml"));
    showcase->Add(std::make_shared<wui::TreeNode>(L"ShowcaseVm.h"));
    showcase->Add(std::make_shared<wui::TreeNode>(L"App.cpp"));
    samples->Add(showcase);
    auto editor = std::make_shared<wui::TreeNode>(L"editor");
    editor->Add(std::make_shared<wui::TreeNode>(L"Editor.waml"));
    samples->Add(editor);
    samples->Add(std::make_shared<wui::TreeNode>(L"list"));

    auto framework = std::make_shared<wui::TreeNode>(L"framework");
    auto core = std::make_shared<wui::TreeNode>(L"core");
    core->Add(std::make_shared<wui::TreeNode>(L"RichText + Run"));
    core->Add(std::make_shared<wui::TreeNode>(L"Splitter"));
    core->Add(std::make_shared<wui::TreeNode>(L"VariableList"));
    framework->Add(core);

    // Expanded by default: a tree whose only visible row is a collapsed root
    // demonstrates nothing about expanding.
    samples->SetTreeExpanded(true);
    framework->SetTreeExpanded(true);

    tree_->Add(samples);
    tree_->Add(framework);
    TreeNodes.Set(std::static_pointer_cast<wui::RefObject>(tree_));
}

void ShowcaseVm::SeedTabs() {
    tabs_ = std::make_shared<wui::ObservableList<wui::TabEntryModel>>();
    auto add = [this](const wchar_t* title) {
        auto tab = std::make_shared<wui::TabEntryModel>();
        tab->SetTitle(title);
        // Closable, because the + button can bring one back: the right-click menu and
        // the strip's × are the point of this page, and a close that cannot happen is
        // a poor demonstration.
        tab->SetClosable(true);
        tabs_->Add(tab);
    };
    add(L"Rich text");
    add(L"Variable rows");
    add(L"Dialogs");
    Documents.Set(std::static_pointer_cast<wui::RefObject>(tabs_));
}

void ShowcaseVm::SeedCards() {
    cards_ = std::make_shared<wui::ObservableList<CardRow>>();
    struct Spec {
        const wchar_t* title;
        const wchar_t* body;
        double height;
    };
    // Three shapes of row, cycled: the list has to place every one of them without
    // ever measuring the ones outside the viewport.
    static const Spec specs[] = {
        {L"One-line row", L"A row that holds a single line of text.", 44.0},
        {L"Two-line row", L"A row whose body wraps onto a second line, so the pitch is "
                          L"larger than its neighbour's.", 62.0},
        {L"Three-line row", L"This body is long enough to need three lines, which is the "
                            L"case a fixed-pitch list cannot draw: the two rows after it "
                            L"start at different offsets.",
         80.0},
    };
    for (int i = 0; i < 48; ++i) {
        const Spec& spec = specs[i % 3];
        cards_->Add(std::make_shared<CardRow>(std::wstring(spec.title) + L" #" +
                                                 std::to_wstring(i + 1),
                                             spec.body, spec.height));
    }
    CardRows.Set(std::static_pointer_cast<wui::RefObject>(cards_));
}

} // namespace sample
