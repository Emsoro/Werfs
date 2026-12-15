// SPDX-License-Identifier: MIT
// Accessibility semantics derived from the live widget tree.
//
// This header is deliberately data-only and Windows-agnostic: tests can build
// and inspect a semantic tree without COM, and the Win32 UIA provider merely
// projects this tree. Nothing is built until a client asks for it.
#pragma once

#include "Core.h"
#include "Widget.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace wui {

enum class A11yRole {
    Window,
    Group,
    Text,
    Heading,
    Status,
    Button,
    CheckBox,
    RadioButton,
    Edit,
    ComboBox,
    List,
    ListItem,
    Tree,
    TreeItem,
    TabItem,
    Menu,
    MenuItem,
    Dialog,
    ProgressBar,
    Slider,
    Hyperlink,
    Image,
    Custom,
};

enum A11yState : uint32_t {
    A11yStateNone = 0,
    A11yStateEnabled = 1u << 0,
    A11yStateFocusable = 1u << 1,
    A11yStateFocused = 1u << 2,
    A11yStateSelected = 1u << 3,
    A11yStateChecked = 1u << 4,
    A11yStateExpanded = 1u << 5,
    A11yStateCollapsed = 1u << 6,
    A11yStateReadOnly = 1u << 7,
    A11yStateOffscreen = 1u << 8,
};

enum class A11yAction {
    None,
    Invoke,
    Toggle,
    ExpandCollapse,
    SetText,
    SetValue,
};

struct SemanticNode : std::enable_shared_from_this<SemanticNode> {
    uint32_t id = 0;
    A11yRole role = A11yRole::Group;
    std::wstring name;
    std::wstring value;
    Rect bounds{};
    uint32_t state = A11yStateNone;
    A11yAction action = A11yAction::None;
    // Weak on purpose: UIA may keep a provider alive after a window closes.
    std::weak_ptr<Widget> widget;
    SemanticNode* parent = nullptr;
    std::vector<std::shared_ptr<SemanticNode>> children;
};

namespace a11y_detail {

inline std::wstring NarrowToWide(const std::string& text) {
    return std::wstring(text.begin(), text.end());
}

inline int Slot(const Widget* widget, const char* name) {
    return widget ? widget->SlotOf(name) : -1;
}

inline std::wstring SlotText(const Widget* widget, const char* name) {
    const int slot = Slot(widget, name);
    return slot >= 0 ? widget->Get<std::wstring>(slot) : std::wstring{};
}

inline bool SlotBool(const Widget* widget, const char* name, bool fallback = false) {
    const int slot = Slot(widget, name);
    return slot >= 0 ? widget->Get<bool>(slot) : fallback;
}

inline bool IsRole(const Widget* widget, const char* suffix) {
    const std::string_view type = widget ? widget->TypeName() : "";
    return type.size() >= std::string_view(suffix).size() &&
           type.substr(type.size() - std::string_view(suffix).size()) == suffix;
}

inline A11yRole ExplicitRole(const Widget* widget) {
    const int slot = Slot(widget, "AutomationRole");
    if (slot < 0) return A11yRole::Custom;
    switch (widget->Get<int>(slot)) {
        case 1: return A11yRole::Heading;
        case 2: return A11yRole::Status;
        default: return A11yRole::Text;
    }
}

inline A11yRole RoleOf(const Widget* widget) {
    if (!widget) return A11yRole::Custom;
    if (Slot(widget, "AutomationRole") >= 0) return ExplicitRole(widget);

    if (IsRole(widget, "TextBlock") || IsRole(widget, "Run") || IsRole(widget, "InfoBadge"))
        return A11yRole::Text;
    if (IsRole(widget, "InfoBar")) return A11yRole::Status;
    if (IsRole(widget, "HyperlinkButton")) return A11yRole::Hyperlink;
    if (IsRole(widget, "ToggleButton") || IsRole(widget, "ToggleSwitch") ||
        IsRole(widget, "AppBarToggleButton"))
        return A11yRole::CheckBox;
    if (IsRole(widget, "RadioButton")) return A11yRole::RadioButton;
    if (IsRole(widget, "CheckBox")) return A11yRole::CheckBox;
    if (IsRole(widget, "Button") || IsRole(widget, "AppBarButton") ||
        IsRole(widget, "RepeatButton") || IsRole(widget, "Flyout") ||
        IsRole(widget, "Popup"))
        return A11yRole::Button;
    if (IsRole(widget, "TextBox") || IsRole(widget, "PasswordBox") ||
        IsRole(widget, "NumberBox") || IsRole(widget, "AutoSuggestBox"))
        return A11yRole::Edit;
    if (IsRole(widget, "ComboBox")) return A11yRole::ComboBox;
    if (IsRole(widget, "ListBox") || IsRole(widget, "VariableList")) return A11yRole::List;
    if (IsRole(widget, "TreeView") || IsRole(widget, "TreeDataGrid") ||
        IsRole(widget, "FileTreeView") || IsRole(widget, "OutlineView"))
        return A11yRole::Tree;
    if (IsRole(widget, "MenuBarItem") || IsRole(widget, "MenuFlyoutItem") ||
        IsRole(widget, "MenuFlyoutSubItem"))
        return A11yRole::MenuItem;
    if (IsRole(widget, "MenuBar") || IsRole(widget, "MenuFlyout")) return A11yRole::Menu;
    if (IsRole(widget, "ContentDialog")) return A11yRole::Dialog;
    if (IsRole(widget, "ProgressBar") || IsRole(widget, "ProgressRing") ||
        IsRole(widget, "LoadingSpinner"))
        return A11yRole::ProgressBar;
    if (IsRole(widget, "Slider") || IsRole(widget, "Splitter")) return A11yRole::Slider;
    if (IsRole(widget, "Image") || IsRole(widget, "SvgImage") ||
        IsRole(widget, "PersonPicture"))
        return A11yRole::Image;
    if (IsRole(widget, "Page")) return A11yRole::Window;
    if (IsRole(widget, "StackPanel") || IsRole(widget, "Grid") || IsRole(widget, "Canvas") ||
        IsRole(widget, "WrapPanel") || IsRole(widget, "VariableSizedWrapGrid") ||
        IsRole(widget, "RelativePanel") || IsRole(widget, "Border") ||
        IsRole(widget, "Viewbox") || IsRole(widget, "ScrollViewer") ||
        IsRole(widget, "Expander") || IsRole(widget, "TabView") ||
        IsRole(widget, "CommandBar") || IsRole(widget, "StatusBar") ||
        IsRole(widget, "ContentHost"))
        return A11yRole::Group;
    return A11yRole::Custom;
}

inline std::wstring NameOf(const Widget* widget, A11yRole role) {
    static constexpr const char* kTextSlots[] = {"Text", "Content", "Header", "Title"};
    for (const char* slot : kTextSlots) {
        std::wstring text = SlotText(widget, slot);
        if (!text.empty()) return text;
    }
    if (!widget->Name().empty()) return NarrowToWide(widget->Name());
    switch (role) {
        case A11yRole::Button: return L"Button";
        case A11yRole::CheckBox: return L"Check box";
        case A11yRole::Edit: return L"Text field";
        case A11yRole::List: return L"List";
        case A11yRole::Tree: return L"Tree";
        case A11yRole::Group: return L"Group";
        default: return {};
    }
}

inline uint32_t StateOf(const Widget* widget, A11yRole role) {
    uint32_t state = SlotBool(widget, "IsEnabled", true) ? A11yStateEnabled : 0;
    if (widget->Focusable()) state |= A11yStateFocusable;
    if (widget->Focused()) state |= A11yStateFocused;
    if (!widget->IsVisible()) state |= A11yStateOffscreen;
    if (SlotBool(widget, "IsChecked") || SlotBool(widget, "IsSelected"))
        state |= A11yStateChecked | A11yStateSelected;
    const int expanded = Slot(widget, "IsExpanded");
    if (expanded >= 0)
        state |= widget->Get<bool>(expanded) ? A11yStateExpanded : A11yStateCollapsed;
    if (role == A11yRole::Edit || role == A11yRole::ComboBox || role == A11yRole::Text ||
        !(state & A11yStateEnabled))
        state |= A11yStateReadOnly;
    return state;
}

inline A11yAction ActionOf(const Widget* widget, A11yRole role) {
    switch (role) {
        case A11yRole::Button:
        case A11yRole::Hyperlink:
        case A11yRole::MenuItem:
            return A11yAction::Invoke;
        case A11yRole::CheckBox:
        case A11yRole::RadioButton:
            return A11yAction::Toggle;
        case A11yRole::Edit:
            return A11yAction::SetText;
        case A11yRole::Slider:
            return A11yAction::SetValue;
        default:
            if (Slot(widget, "IsExpanded") >= 0) return A11yAction::ExpandCollapse;
            return A11yAction::None;
    }
}

inline std::wstring ValueOf(const Widget* widget, A11yRole role) {
    if (role == A11yRole::Edit) return SlotText(widget, "Text");
    const int value = Slot(widget, "Value");
    if (value >= 0) return std::to_wstring(widget->Get<float>(value));
    return {};
}

inline std::shared_ptr<SemanticNode> BuildWidgetNode(Widget* widget, uint32_t& nextId,
                                                     SemanticNode* parent,
                                                     const Point& offset) {
    if (!widget || !widget->IsVisible()) return nullptr;
    const A11yRole role = RoleOf(widget);
    auto node = std::make_shared<SemanticNode>();
    node->id = nextId++;
    node->role = role;
    node->name = NameOf(widget, role);
    node->value = ValueOf(widget, role);
    node->bounds = widget->WindowBounds();
    node->bounds.x += offset.x;
    node->bounds.y += offset.y;
    node->state = StateOf(widget, role);
    node->action = ActionOf(widget, role);
    node->widget = widget->shared_from_this();
    node->parent = parent;
    for (const auto& child : widget->Children()) {
        if (auto built = BuildWidgetNode(child.get(), nextId, node.get(), offset))
            node->children.push_back(std::move(built));
    }
    return node;
}

inline SemanticNode* FindAt(SemanticNode* node, const Point& point) {
    if (!node || !node->bounds.Contains(point)) return nullptr;
    for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) {
        if (SemanticNode* hit = FindAt(it->get(), point)) return hit;
    }
    return node;
}

} // namespace a11y_detail

// Builds the tree exposed to assistive technology. An active overlay replaces
// the document: `modal` reports whether the background must be hidden.
inline std::shared_ptr<SemanticNode> BuildSemanticTree(const std::shared_ptr<Widget>& root,
                                                       bool* modal = nullptr) {
    if (modal) *modal = false;
    if (!root) return nullptr;
    uint32_t nextId = 1;

    OverlayLayer* layer = root->Overlay();
    if (layer && layer->Active()) {
        const bool isModal = layer->IsModal();
        if (modal) *modal = isModal;
        auto node = std::make_shared<SemanticNode>();
        node->id = nextId++;
        node->role = isModal ? A11yRole::Dialog : A11yRole::Group;
        node->name = layer->AutomationName();
        if (node->name.empty()) node->name = L"Popup";
        node->bounds = layer->Bounds();
        node->state = A11yStateEnabled | A11yStateFocusable;
        if (Widget* content = layer->Content()) {
            const Point offset{node->bounds.x, node->bounds.y};
            if (auto child = a11y_detail::BuildWidgetNode(content, nextId, node.get(), offset))
                node->children.push_back(std::move(child));
        }
        return node;
    }

    return a11y_detail::BuildWidgetNode(root.get(), nextId, nullptr, Point{0, 0});
}

inline SemanticNode* FindSemanticNode(SemanticNode* node, const Widget* widget) {
    if (!node || !widget) return nullptr;
    if (node->widget.lock().get() == widget) return node;
    for (const auto& child : node->children) {
        if (SemanticNode* found = FindSemanticNode(child.get(), widget)) return found;
    }
    return nullptr;
}

inline SemanticNode* FindSemanticNodeAt(SemanticNode* root, const Point& windowPoint) {
    return a11y_detail::FindAt(root, windowPoint);
}

} // namespace wui
