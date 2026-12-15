// SPDX-License-Identifier: MIT
// Minimal Win32 UI Automation provider for the Werfs semantic tree.
//
// The provider is created on demand from WM_GETOBJECT and is not cached by the
// window: every accessibility query sees the current widget state. It exposes
// the fragment tree plus the small set of patterns that map cleanly onto
// existing widget properties (Invoke/Toggle/ExpandCollapse/Value/SelectionItem).
#pragma once

#include <windows.h>
#include <uiautomation.h>

#include <atomic>
#include <cwchar>
#include <memory>

#pragma comment(lib, "uiautomationcore.lib")
#pragma comment(lib, "oleaut32.lib")

#include "A11y.h"

namespace wui {

class Win32A11yProvider final :
    public IRawElementProviderSimple,
    public IRawElementProviderFragment,
    public IRawElementProviderFragmentRoot,
    public IInvokeProvider,
    public IToggleProvider,
    public ISelectionItemProvider,
    public IExpandCollapseProvider,
    public IValueProvider {
public:
    Win32A11yProvider(std::shared_ptr<SemanticNode> node,
                      std::shared_ptr<SemanticNode> root,
                      HWND hwnd,
                      float scale)
        : node_(std::move(node)), root_(std::move(root)), hwnd_(hwnd), scale_(scale > 0 ? scale : 1.0f) {}

    // --- IUnknown ----------------------------------------------------------
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        *ppvObject = nullptr;
        if (riid == IID_IUnknown) {
            *ppvObject = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == IID_IRawElementProviderSimple) {
            *ppvObject = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == IID_IRawElementProviderFragment) {
            *ppvObject = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == IID_IRawElementProviderFragmentRoot) {
            *ppvObject = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == IID_IInvokeProvider && Has(A11yAction::Invoke)) {
            *ppvObject = static_cast<IInvokeProvider*>(this);
        } else if (riid == IID_IToggleProvider && Has(A11yAction::Toggle)) {
            *ppvObject = static_cast<IToggleProvider*>(this);
        } else if (riid == IID_ISelectionItemProvider && Has(A11yAction::Toggle)) {
            *ppvObject = static_cast<ISelectionItemProvider*>(this);
        } else if (riid == IID_IExpandCollapseProvider && Has(A11yAction::ExpandCollapse)) {
            *ppvObject = static_cast<IExpandCollapseProvider*>(this);
        } else if (riid == IID_IValueProvider &&
                   (Has(A11yAction::SetText) || Has(A11yAction::SetValue))) {
            *ppvObject = static_cast<IValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refs_.fetch_add(1, std::memory_order_relaxed));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining =
            static_cast<ULONG>(refs_.fetch_sub(1, std::memory_order_acq_rel)) - 1;
        if (remaining == 0) delete this;
        return remaining;
    }

    // --- IRawElementProviderSimple -----------------------------------------
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId,
                                                 IUnknown** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (patternId == UIA_InvokePatternId && Has(A11yAction::Invoke)) {
            *pRetVal = static_cast<IInvokeProvider*>(this);
        } else if (patternId == UIA_TogglePatternId && Has(A11yAction::Toggle)) {
            *pRetVal = static_cast<IToggleProvider*>(this);
        } else if (patternId == UIA_SelectionItemPatternId && Has(A11yAction::Toggle)) {
            *pRetVal = static_cast<ISelectionItemProvider*>(this);
        } else if (patternId == UIA_ExpandCollapsePatternId &&
                   Has(A11yAction::ExpandCollapse)) {
            *pRetVal = static_cast<IExpandCollapseProvider*>(this);
        } else if ((patternId == UIA_ValuePatternId) &&
                   (Has(A11yAction::SetText) || Has(A11yAction::SetValue))) {
            *pRetVal = static_cast<IValueProvider*>(this);
        } else {
            return S_FALSE;
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId,
                                               VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        switch (propertyId) {
            case UIA_ControlTypePropertyId:
                V_VT(pRetVal) = VT_I4;
                V_I4(pRetVal) = ControlTypeOf(node_->role);
                return S_OK;
            case UIA_NamePropertyId:
                return SetBstr(pRetVal, node_->name);
            case UIA_AutomationIdPropertyId:
                if (auto widget = node_->widget.lock())
                    return SetBstr(pRetVal, a11y_detail::NarrowToWide(widget->Name()));
                return S_OK;
            case UIA_ClassNamePropertyId:
                if (auto widget = node_->widget.lock())
                    return SetBstr(pRetVal,
                                   a11y_detail::NarrowToWide(widget->TypeName()));
                return S_OK;
            case UIA_FrameworkIdPropertyId:
                return SetBstr(pRetVal, L"Werfs");
            case UIA_ProviderDescriptionPropertyId:
                return SetBstr(pRetVal, L"Werfs native Win32 UIA provider");
            case UIA_IsEnabledPropertyId:
                return SetBool(pRetVal, HasState(A11yStateEnabled));
            case UIA_IsKeyboardFocusablePropertyId:
                return SetBool(pRetVal, HasState(A11yStateFocusable));
            case UIA_HasKeyboardFocusPropertyId:
                return SetBool(pRetVal, HasState(A11yStateFocused));
            case UIA_IsOffscreenPropertyId:
                return SetBool(pRetVal, HasState(A11yStateOffscreen));
            case UIA_SelectionItemIsSelectedPropertyId:
                return SetBool(pRetVal, HasState(A11yStateSelected));
            case UIA_ToggleToggleStatePropertyId:
                V_VT(pRetVal) = VT_I4;
                V_I4(pRetVal) = HasState(A11yStateChecked) ? ToggleState_On
                                                           : ToggleState_Off;
                return S_OK;
            case UIA_ExpandCollapseExpandCollapseStatePropertyId:
                V_VT(pRetVal) = VT_I4;
                V_I4(pRetVal) = HasState(A11yStateExpanded)
                                    ? ExpandCollapseState_Expanded
                                    : HasState(A11yStateCollapsed)
                                          ? ExpandCollapseState_Collapsed
                                          : ExpandCollapseState_LeafNode;
                return S_OK;
            case UIA_ValueValuePropertyId:
                if (auto widget = node_->widget.lock())
                    return SetBstr(pRetVal,
                                   a11y_detail::ValueOf(widget.get(), node_->role));
                return SetBstr(pRetVal, node_->value);
            case UIA_BoundingRectanglePropertyId: {
                UiaRect rect{};
                if (SUCCEEDED(GetScreenRect(&rect))) {
                    SAFEARRAY* array = SafeArrayCreateVector(VT_R8, 0, 4);
                    if (!array) return E_OUTOFMEMORY;
                    double* values = nullptr;
                    if (FAILED(SafeArrayAccessData(array,
                                                   reinterpret_cast<void**>(&values)))) {
                        SafeArrayDestroy(array);
                        return E_FAIL;
                    }
                    values[0] = rect.left;
                    values[1] = rect.top;
                    values[2] = rect.width;
                    values[3] = rect.height;
                    SafeArrayUnaccessData(array);
                    V_VT(pRetVal) = VT_ARRAY | VT_R8;
                    V_ARRAY(pRetVal) = array;
                }
                return S_OK;
            }
            default:
                return S_OK;
        }
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(
        IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (node_->parent == nullptr && hwnd_)
            return UiaHostProviderFromHwnd(hwnd_, pRetVal);
        return S_OK;
    }

    // --- IRawElementProviderFragment ---------------------------------------
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction,
                                       IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::shared_ptr<SemanticNode> target;
        switch (direction) {
            case NavigateDirection_Parent:
                if (node_->parent) {
                    target = node_->parent == root_.get()
                                 ? root_
                                 : FindShared(root_.get(), node_->parent);
                }
                break;
            case NavigateDirection_FirstChild:
                if (!node_->children.empty()) target = node_->children.front();
                break;
            case NavigateDirection_LastChild:
                if (!node_->children.empty()) target = node_->children.back();
                break;
            case NavigateDirection_NextSibling:
                target = Sibling(1);
                break;
            case NavigateDirection_PreviousSibling:
                target = Sibling(-1);
                break;
            default:
                return S_FALSE;
        }
        if (!target) return S_FALSE;
        *pRetVal = static_cast<IRawElementProviderFragment*>(
            new Win32A11yProvider(target, root_, hwnd_, scale_));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        SAFEARRAY* array = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!array) return E_OUTOFMEMORY;
        LONG* ids = nullptr;
        if (FAILED(SafeArrayAccessData(array, reinterpret_cast<void**>(&ids)))) {
            SafeArrayDestroy(array);
            return E_FAIL;
        }
        ids[0] = 0x5755; // Werfs provider namespace
        ids[1] = static_cast<LONG>(node_->id);
        SafeArrayUnaccessData(array);
        *pRetVal = array;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = UiaRect{};
        return GetScreenRect(pRetVal);
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override {
        auto widget = node_->widget.lock();
        if (!widget) return S_FALSE;
        widget->SetFocused(true);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(
        IRawElementProviderFragmentRoot** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(
            new Win32A11yProvider(root_, root_, hwnd_, scale_));
        return S_OK;
    }

    // --- IRawElementProviderFragmentRoot -----------------------------------
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(
        double x, double y, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!hwnd_) return S_FALSE;
        POINT client{static_cast<LONG>(x), static_cast<LONG>(y)};
        if (!ScreenToClient(hwnd_, &client)) return S_FALSE;
        const Point dip{static_cast<float>(client.x) / scale_,
                        static_cast<float>(client.y) / scale_};
        SemanticNode* hit = FindSemanticNodeAt(root_.get(), dip);
        if (!hit) return S_FALSE;
        auto target = FindShared(root_.get(), hit);
        if (!target) return S_FALSE;
        *pRetVal = static_cast<IRawElementProviderFragment*>(
            new Win32A11yProvider(target, root_, hwnd_, scale_));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        SemanticNode* focused = FocusedNode(root_.get());
        auto target = focused ? FindShared(root_.get(), focused) : nullptr;
        if (!target) target = root_;
        *pRetVal = static_cast<IRawElementProviderFragment*>(
            new Win32A11yProvider(target, root_, hwnd_, scale_));
        return S_OK;
    }

    // --- Patterns ----------------------------------------------------------
    HRESULT STDMETHODCALLTYPE Invoke() override {
        auto widget = node_->widget.lock();
        if (!widget) return S_FALSE;
        const Rect bounds = widget->WindowBounds();
        const Point center{bounds.x + bounds.w / 2.0f, bounds.y + bounds.h / 2.0f};
        const Point local = widget->ToLocal(center);
        widget->OnPointerDown(local);
        widget->OnPointerUp(local);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Toggle() override {
        return SetBoolSlot("IsChecked", !HasState(A11yStateChecked));
    }

    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = HasState(A11yStateChecked) ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Select() override { return Toggle(); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Toggle(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
        return SetBoolSlot("IsChecked", false);
    }

    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = HasState(A11yStateSelected) ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_SelectionContainer(
        IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!node_->parent) return S_FALSE;
        auto target = FindShared(root_.get(), node_->parent);
        if (!target) return S_FALSE;
        *pRetVal = static_cast<IRawElementProviderSimple*>(
            new Win32A11yProvider(target, root_, hwnd_, scale_));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Expand() override {
        return SetBoolSlot("IsExpanded", true);
    }

    HRESULT STDMETHODCALLTYPE Collapse() override {
        return SetBoolSlot("IsExpanded", false);
    }

    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(
        ExpandCollapseState* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = HasState(A11yStateExpanded)
                       ? ExpandCollapseState_Expanded
                       : HasState(A11yStateCollapsed)
                             ? ExpandCollapseState_Collapsed
                             : ExpandCollapseState_LeafNode;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
        if (!value) return E_INVALIDARG;
        auto widget = node_->widget.lock();
        if (!widget) return S_FALSE;
        if (Has(A11yAction::SetText)) {
            const int slot = widget->SlotOf("Text");
            if (slot < 0) return S_FALSE;
            widget->SetSlotValue(slot, Value::Text(value));
            return S_OK;
        }
        if (Has(A11yAction::SetValue)) {
            const int slot = widget->SlotOf("Value");
            if (slot < 0) return S_FALSE;
            widget->SetSlotValue(slot, Value::Number(std::wcstof(value, nullptr)));
            return S_OK;
        }
        return S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::wstring value = node_->value;
        if (auto widget = node_->widget.lock())
            value = a11y_detail::ValueOf(widget.get(), node_->role);
        *pRetVal = SysAllocString(value.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = HasState(A11yStateReadOnly) ? TRUE : FALSE;
        return S_OK;
    }

private:
    bool Has(A11yAction action) const { return node_ && node_->action == action; }
    bool HasState(uint32_t state) const { return node_ && (node_->state & state) != 0; }

    static HRESULT SetBool(VARIANT* value, bool on) {
        V_VT(value) = VT_BOOL;
        V_BOOL(value) = on ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    }

    static HRESULT SetBstr(VARIANT* value, const std::wstring& text) {
        V_VT(value) = VT_BSTR;
        V_BSTR(value) = SysAllocString(text.c_str());
        return V_BSTR(value) ? S_OK : E_OUTOFMEMORY;
    }

    static long ControlTypeOf(A11yRole role) {
        switch (role) {
            case A11yRole::Window: return UIA_WindowControlTypeId;
            case A11yRole::Button: return UIA_ButtonControlTypeId;
            case A11yRole::CheckBox:
            case A11yRole::RadioButton: return UIA_CheckBoxControlTypeId;
            case A11yRole::Edit: return UIA_EditControlTypeId;
            case A11yRole::ComboBox: return UIA_ComboBoxControlTypeId;
            case A11yRole::List: return UIA_ListControlTypeId;
            case A11yRole::ListItem: return UIA_ListItemControlTypeId;
            case A11yRole::Tree: return UIA_TreeControlTypeId;
            case A11yRole::TreeItem: return UIA_TreeItemControlTypeId;
            case A11yRole::TabItem: return UIA_TabItemControlTypeId;
            case A11yRole::Menu: return UIA_MenuControlTypeId;
            case A11yRole::MenuItem: return UIA_MenuItemControlTypeId;
            case A11yRole::Dialog: return UIA_WindowControlTypeId;
            case A11yRole::ProgressBar: return UIA_ProgressBarControlTypeId;
            case A11yRole::Slider: return UIA_SliderControlTypeId;
            case A11yRole::Hyperlink: return UIA_HyperlinkControlTypeId;
            case A11yRole::Image: return UIA_ImageControlTypeId;
            case A11yRole::Text:
            case A11yRole::Heading:
            case A11yRole::Status: return UIA_TextControlTypeId;
            case A11yRole::Group: return UIA_GroupControlTypeId;
            default: return UIA_CustomControlTypeId;
        }
    }

    HRESULT GetScreenRect(UiaRect* out) const {
        if (!hwnd_) return S_FALSE;
        POINT origin{0, 0};
        if (!ClientToScreen(hwnd_, &origin)) return S_FALSE;
        out->left = static_cast<double>(origin.x) + node_->bounds.x * scale_;
        out->top = static_cast<double>(origin.y) + node_->bounds.y * scale_;
        out->width = node_->bounds.w * scale_;
        out->height = node_->bounds.h * scale_;
        return S_OK;
    }

    HRESULT SetBoolSlot(const char* name, bool value) {
        auto widget = node_->widget.lock();
        if (!widget) return S_FALSE;
        const int slot = widget->SlotOf(name);
        if (slot < 0) return S_FALSE;
        widget->SetSlotValue(slot, Value::Bool(value));
        return S_OK;
    }

    std::shared_ptr<SemanticNode> Sibling(int delta) const {
        SemanticNode* parent = node_->parent;
        if (!parent) return nullptr;
        for (size_t i = 0; i < parent->children.size(); ++i) {
            if (parent->children[i].get() != node_.get()) continue;
            const long long index = static_cast<long long>(i) + delta;
            if (index < 0 || index >= static_cast<long long>(parent->children.size()))
                return nullptr;
            return parent->children[static_cast<size_t>(index)];
        }
        return nullptr;
    }

    static std::shared_ptr<SemanticNode> FindShared(SemanticNode* root,
                                                    const SemanticNode* target) {
        if (!root || !target) return nullptr;
        if (root == target) return root->shared_from_this();
        for (const auto& child : root->children) {
            if (child.get() == target) return child;
            if (auto found = FindShared(child.get(), target)) return found;
        }
        return nullptr;
    }

    static SemanticNode* FocusedNode(SemanticNode* node) {
        if (!node) return nullptr;
        if ((node->state & A11yStateFocused) != 0) return node;
        for (const auto& child : node->children) {
            if (SemanticNode* found = FocusedNode(child.get())) return found;
        }
        return nullptr;
    }

    std::atomic<ULONG> refs_{1};
    std::shared_ptr<SemanticNode> node_;
    std::shared_ptr<SemanticNode> root_;
    HWND hwnd_ = nullptr;
    float scale_ = 1.0f;
};

} // namespace wui
