// SPDX-License-Identifier: MIT
#include "Types.h"
#include "Converters.h"

#include "Controls.h"
#include "Chart.h"
#include "Navigation.h"
#include "Widget.h"

#include <algorithm>

namespace wui {

TypeRegistry& TypeRegistry::Instance() {
    static TypeRegistry registry;
    static const bool once = [] {
        registry.RegisterBuiltins();
        return true;
    }();
    (void)once;
    return registry;
}

void TypeRegistry::Register(const std::shared_ptr<TypeInfo>& info) {
    if (!info) return;
    for (const auto& existing : types_) {
        if (existing->Name() == info->Name()) return;
    }
    types_.push_back(info);
    byName_.clear();
}

const TypeInfo* TypeRegistry::Find(const std::string& qualifiedName) const {
    if (byName_.empty())
        for (const auto& t : types_) byName_.emplace(t->Name(), t.get());
    auto it = byName_.find(qualifiedName);
    return it == byName_.end() ? nullptr : it->second;
}

std::vector<std::string> TypeRegistry::AllNames() const {
    std::vector<std::string> out;
    for (const auto& t : types_) out.push_back(t->Name());
    return out;
}

// ---------------------------------------------------------------------------
// Common property groups
// ---------------------------------------------------------------------------
static void AddLayoutProps(TypeInfo& t) {
    t.Prop("Margin", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
    t.Prop("Width", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("Height", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("MinWidth", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("MinHeight", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("MaxWidth", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("MaxHeight", VType::Number, Value::Number(0), AffectsMeasure);

    // Visibility is a layout property, not a paint flag: a Collapsed widget takes
    // no space at all, so it must be skipped by Measure/Arrange rather than just
    // skipped when drawing. Declared here so every widget has it -- "show this
    // only when there is something to show" applies to any control.
    t.EnumProp("Visibility", {"Visible", "Collapsed"}, 0, AffectsMeasure);

    // Alignment inside the slot the parent gives this element. Stretch is the default
    // because it is what a StackPanel already does, so adding these changed no existing
    // layout -- Left/Center/Right are the opt-in.
    //
    // Both axes exist as enums rather than booleans: "centre" is not expressible as
    // "not left and not right", and a panel that honours one but not the other is a
    // defect the author cannot work around.
    t.EnumProp("HorizontalAlignment", {"Stretch", "Left", "Center", "Right"}, 0, AffectsMeasure);
    t.EnumProp("VerticalAlignment", {"Stretch", "Top", "Center", "Bottom"}, 0, AffectsMeasure);

    // Panel-placement properties. These are written on the CHILD
    // (Grid.Row="1"), so they must exist on every widget that can be a child,
    // not on the panel itself -- the validator checks the child's property
    // table, and a real attached-property mechanism does not exist here.
    // They are harmless on widgets that are never placed in a panel.
    t.Prop("Grid.Row", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("Grid.Column", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("Grid.RowSpan", VType::Number, Value::Number(1), AffectsMeasure);
    t.Prop("Grid.ColumnSpan", VType::Number, Value::Number(1), AffectsMeasure);
    t.Prop("Canvas.Left", VType::Number, Value::Number(0), AffectsMeasure);
    t.Prop("Canvas.Top", VType::Number, Value::Number(0), AffectsMeasure);
    // Canvas.Right / Bottom default to -1 = "unset", so Left+Right or Top+Bottom
    // together stretch the child; negative offsets are not a Canvas idiom.
    t.Prop("Canvas.Right", VType::Number, Value::Number(-1), AffectsMeasure);
    t.Prop("Canvas.Bottom", VType::Number, Value::Number(-1), AffectsMeasure);
    t.Prop("VariableSizedWrapGrid.ColumnSpan", VType::Number, Value::Number(1), AffectsMeasure);
    t.Prop("VariableSizedWrapGrid.RowSpan", VType::Number, Value::Number(1), AffectsMeasure);
    // RelativePanel anchors, for the same reason as Grid.Row: they are written on the
    // CHILD (RelativePanel.RightOf="other"), so every potential child must declare them.
    // Putting them on the panel alone made the validator reject the child -- which is what
    // the first version of this did.
    t.Prop("RelativePanel.RightOf", VType::Text, Value::Text(L""), AffectsMeasure);
    t.Prop("RelativePanel.LeftOf", VType::Text, Value::Text(L""), AffectsMeasure);
    t.Prop("RelativePanel.Below", VType::Text, Value::Text(L""), AffectsMeasure);
    t.Prop("RelativePanel.Above", VType::Text, Value::Text(L""), AffectsMeasure);
    t.Prop("RelativePanel.AlignRightWithPanel", VType::Bool, Value::Bool(false), AffectsMeasure);
    t.Prop("RelativePanel.AlignLeftWithPanel", VType::Bool, Value::Bool(false), AffectsMeasure);
    t.Prop("RelativePanel.AlignBottomWithPanel", VType::Bool, Value::Bool(false), AffectsMeasure);
    t.Prop("RelativePanel.AlignTopWithPanel", VType::Bool, Value::Bool(false), AffectsMeasure);
    t.Prop("RelativePanel.AlignHorizontalCenterWithPanel", VType::Bool, Value::Bool(false),
           AffectsMeasure);
    t.Prop("RelativePanel.AlignVerticalCenterWithPanel", VType::Bool, Value::Bool(false),
           AffectsMeasure);

    // DataContext is not a layout property, but this is the one table every
    // visual widget is built from, and every visual widget can carry a data
    // source. The core mirrors writes to this slot onto Widget::dataContext_
    // (see Widget::SetSlotValue), which is what makes a subtree switch sources:
    //   <Border DataContext="{Binding SelectedServer}"> ... </Border>
    // It has no layout/render flag because a context change is not, by itself,
    // a visual change -- the bindings that read it invalidate what they touch.
    t.Prop("DataContext", VType::Ref, Value::Null(), 0, BindingMode::OneWay);

    // Wheel forwarding for panel chrome. '|' separated x:Names; the first visible
    // target that handles the wheel wins. A container with no wheel source pays
    // nothing beyond one slot lookup when a wheel event bubbles through it.
    t.Prop("WheelTarget", VType::Text, Value::Text(L""), 0, BindingMode::OneWay);

    // Render-only animation properties. They are deliberately NOT AffectsMeasure:
    // scaling or translating a control must not reflow its siblings. The painter
    // applies them through PaintCtx's transform/opacity stack around the widget's
    // whole subtree, so a parent's scale also scales its children.
    t.Prop("Opacity", VType::Number, Value::Number(1), AffectsRender);
    t.Prop("ScaleX", VType::Number, Value::Number(1), AffectsRender);
    t.Prop("ScaleY", VType::Number, Value::Number(1), AffectsRender);
    t.Prop("Rotation", VType::Number, Value::Number(0), AffectsRender);
    t.Prop("TranslateX", VType::Number, Value::Number(0), AffectsRender);
    t.Prop("TranslateY", VType::Number, Value::Number(0), AffectsRender);
}

void AddCommonWidgetProps(TypeInfo& t) {
    AddLayoutProps(t);
}

void TypeRegistry::RegisterBuiltins() {
    if (builtins_) return;
    builtins_ = true;

    // Converters are registered alongside the types because both are
    // process-wide, name-keyed tables that markup refers to.
    RegisterBuiltinConverters();

    auto add = [this](std::shared_ptr<TypeInfo> t) { Register(std::move(t)); };

    {
        // ManyChildren, not SingleChild: a real application page is a row of
        // co-existing regions (menu bar, toolbar, content, status line). The
        // single-child form forced every sample to wrap everything in one Grid,
        // which is exactly the kind of ceremony that makes markup worse than code.
        // One child still works -- it is just a column of one.
        auto t = std::make_shared<TypeInfo>("wui/Page", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<Page>(); });
        AddLayoutProps(*t);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::AppBackground}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Title", VType::Text, Value::Text(L""), 0);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/TextBlock", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<TextBlock>(); });
        t->SetContentProperty("Text");
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        // Monospace is what code snippets need: without it a snippet cannot be aligned in
        // columns, which is most of what a snippet is for. Empty means the system default,
        // so existing markup is unchanged.
        t->Prop("FontFamily", VType::Text, Value::Text(L""), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsMeasure);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->EnumProp("TextAlignment", {"Left", "Center", "Right"}, 0, AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->EnumProp("AutomationRole", {"Text", "Heading", "Status"}, 0, 0);
        // Wrap makes the block size to the width it is given instead of to its
        // text, which is what long prose paragraphs need.
        t->EnumProp("TextWrapping", {"NoWrap", "Wrap"}, 0, AffectsMeasure);
        t->EnumProp("TextTrimming", {"None", "CharacterEllipsis"}, 0, AffectsRender);
        t->Prop("LineHeight", VType::Number, Value::Number(0), AffectsMeasure | AffectsRender);
        add(t);
    }
    {
        // Read-only rich text: a paragraph of styled spans. The runs are child
        // elements (see wui/Run), because that is how every other WAML control takes
        // structured content -- an inline mini-markup would be a second language to
        // learn, escape and get wrong inside attribute values.
        auto t = std::make_shared<TypeInfo>("wui/RichText", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<RichText>(); });
        AddLayoutProps(*t);
        // Defaults the runs inherit when they say nothing themselves.
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("FontFamily", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Run", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<Run>(); });
        t->SetContentProperty("Text");
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure);
        // 0 means "as large as the paragraph". A default of 14 would silently make
        // every run of an 18pt paragraph 14pt.
        t->Prop("FontSize", VType::Number, Value::Number(0), AffectsMeasure);
        // Empty means "the paragraph's family" (see RichText::BuildLayout).
        t->Prop("FontFamily", VType::Text, Value::Text(L""), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal,
                    AffectsMeasure);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}),
                AffectsRender, BindingMode::OneWay, true, true);
        // Inline code: monospace plus a tinted box. A separate flag rather than
        // "FontFamily=Consolas and hope", because the box is what makes a token read
        // as code when the prose around it is already monospace.
        t->Prop("IsCode", VType::Bool, Value::Bool(false), AffectsMeasure | AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Border", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<Border>(); });
        t->SetContentProperty("Child");
        AddLayoutProps(*t);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBackground}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("BorderBrush", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        // Thickness, not Number: a card wants a hairline all round, but a
        // divider wants one edge only ("0,1,0,0"). One uniform number cannot
        // express that, which is why the status bar in samples/editor failed to
        // compile until this became a Thickness.
        t->Prop("BorderThickness", VType::Thickness, Value::MakeThickness(Thickness{}),
                AffectsMeasure);
        t->Prop("CornerRadius", VType::Number, Value::Number(0), AffectsRender);
        // Soft card shadow, painted as concentric round rects behind the background.
        t->Prop("ShadowRadius", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("ShadowColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ShadowOffsetX", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("ShadowOffsetY", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/StackPanel", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<StackPanel>(); });
        AddLayoutProps(*t);
        t->EnumProp("Orientation", {"Vertical", "Horizontal"}, 0, AffectsMeasure);
        t->Prop("Spacing", VType::Number, Value::Number(0), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 0, Token::None}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Button", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<Button>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Button"), AffectsMeasure);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender,
                BindingMode::OneWay);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsMeasure);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextOnAccent}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("CornerRadius", VType::Number, Value::Number(4), AffectsRender);
        t->Prop("BorderBrush", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("BorderThickness", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{12, 6, 12, 6}),
                AffectsMeasure);
        // False keeps keyboard activation but hides the focus outline, which is
        // what compact icon-only buttons want after a pointer click.
        t->Prop("FocusVisual", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("TabIndex", VType::Number, Value::Number(0), 0);
        t->Prop("ToolTip", VType::Text, Value::Text(L""), 0);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/CheckBox", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<CheckBox>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"CheckBox"), AffectsMeasure);
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        // Transparent by default so the row looks unremarkable until a style or
        // trigger tints it.
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 0, Token::None}), AffectsRender, BindingMode::OneWay,
                true, true);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}),
                AffectsRender, BindingMode::OneWay, true, true);
        // The glyph's fill colour. Previously the check box was hard-wired to
        // the Accent token, so markup could not give it a neutral/gray look.
        t->Prop("CheckColor", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{4, 4, 4, 4}),
                AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/TextBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<TextBox>(); });
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender,
                BindingMode::TwoWay);
        t->Prop("PlaceholderText", VType::Text, Value::Text(L""), AffectsRender);
        // A document editor wants Enter to create a line; a one-line field wants
        // Enter to commit and leave. Default stays single-line for every other page.
        t->Prop("AcceptsReturn", VType::Bool, Value::Bool(false), AffectsRender);
        // Optional Enter hook: when bound, Enter runs this command and KEEPS focus
        // (a search box cycles hits); unbound, Enter commits and leaves, as before.
        t->Prop("EnterCommand", VType::Ref, Value::Null(), 0, BindingMode::OneWay);
        // Explicit switch for soft wrapping. Wrap is the default so an existing
        // tall multi-line box keeps its current behaviour; NoWrap still honours
        // explicit newlines, but never breaks a long line on width.
        t->EnumProp("TextWrapping", {"NoWrap", "Wrap"}, 1, AffectsMeasure | AffectsRender);
        t->EnumProp("TextAlignment", {"Left", "Center", "Right"}, 0, AffectsRender);
        // A log wants to stay pinned to the newest line; a document being edited
        // wants the view to stay where the reader left it. Both are one property.
        t->EnumProp("AutoScroll", {"None", "ToEnd"}, 0, 0);
        // The control publishes how far the text is scrolled. TwoWay so a page can
        // also drive the view; no AffectsRender flag because the control writes it
        // from its own paint path.
        t->Prop("ScrollOffset", VType::Number, Value::Number(0), 0, BindingMode::TwoWay);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal,
                    AffectsMeasure | AffectsRender);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::ControlFill}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("BorderThickness", VType::Thickness, Value::MakeThickness(Thickness{1, 1, 1, 1}),
                AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{10, 6, 10, 6}),
                AffectsMeasure);
        t->Prop("MinWidth", VType::Number, Value::Number(160), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/TabView", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<TabView>(); });
        AddLayoutProps(*t);
        t->Prop("ItemsSource", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        // Both selection entries are TwoWay: clicking a tab must reach the
        // ViewModel, and restoring a selection must reach the control.
        t->Prop("SelectedIndex", VType::Number, Value::Number(-1),
                AffectsMeasure | AffectsRender, BindingMode::TwoWay);
        t->Prop("SelectedItem", VType::Ref, Value::Null(),
                AffectsMeasure | AffectsRender, BindingMode::TwoWay);
        // The + button invokes this; the ViewModel decides what a new tab is.
        t->Prop("AddCommand", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        // False removes the + affordance entirely and gives its strip space back
        // to the tabs. Fixed tab sets (a side pane's pages) are not addable.
        t->Prop("ShowAddButton", VType::Bool, Value::Bool(true),
                AffectsMeasure | AffectsRender);
        // Fixed side-pane tabs are short labels rather than document names, so
        // their titles read better centred in the pill.
        t->Prop("CenterTitles", VType::Bool, Value::Bool(false), AffectsRender);
        // Set to the index the user asked to close; -1 when there is no pending
        // request. This MUST be TwoWay. Declared OneWay it looked like a
        // publish-only property, but a OneWay binding ignores slot changes made
        // by the target -- so the × published into nothing and no tab could ever
        // be closed. It is the control's write-back channel to the ViewModel,
        // exactly like SelectedIndex, and only the ViewModel can decide whether
        // closing is safe.
        t->Prop("CloseRequested", VType::Number, Value::Number(-1),
                AffectsRender, BindingMode::TwoWay);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        // Skin of the strip. A look is geometry plus "which surface is filled", not a
        // pile of colour slots every page would have to restate, so it is one enum.
        //   0 Card      filled tab + accent underline (the original look)
        //   1 Segmented pill row; the active pill is the raised surface
        //   2 Obsidian  flat strip, the active tab merges into the content below
        t->EnumProp("TabStyle", {"Card", "Segmented", "Obsidian"}, 0, AffectsRender);
        // Right-click policies. The strip knows WHICH tab was clicked; only the page
        // can decide whether a bulk close is safe, so the three bulk actions are
        // commands the page binds. The single "close" row needs no command: it goes
        // through CloseRequested above, which every page already handles.
        t->Prop("CloseOthersCommand", VType::Ref, Value::Null(), AffectsRender,
                BindingMode::OneWay);
        t->Prop("CloseRightCommand", VType::Ref, Value::Null(), AffectsRender,
                BindingMode::OneWay);
        t->Prop("CloseAllCommand", VType::Ref, Value::Null(), AffectsRender,
                BindingMode::OneWay);
        t->Prop("CloseText", VType::Text, Value::Text(L"Close"), AffectsRender);
        t->Prop("CloseOthersText", VType::Text, Value::Text(L"Close others"), AffectsRender);
        t->Prop("CloseRightText", VType::Text, Value::Text(L"Close to the right"), AffectsRender);
        t->Prop("CloseAllText", VType::Text, Value::Text(L"Close all"), AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/StatusBar", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<StatusBar>(); });
        AddLayoutProps(*t);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBackground}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("BorderBrush", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBorder}),
                AffectsRender, BindingMode::OneWay, true, true);
        // Thickness, not Number: the usual status strip separates itself from the page
        // with ONE top hairline ("0,1,0,0"), which a single number cannot express.
        t->Prop("BorderThickness", VType::Thickness,
                Value::MakeThickness(Thickness{0, 1, 0, 0}), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{10, 0, 10, 0}),
                AffectsMeasure);
        t->Prop("Spacing", VType::Number, Value::Number(12), AffectsMeasure);
        // Off by default: a strip of words reads better as gaps, and a strip of small
        // controls brings its own borders. Opt in where a divider is wanted.
        t->Prop("ShowSeparators", VType::Bool, Value::Bool(false), AffectsRender);
        t->Prop("SeparatorBrush", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::CardBorder}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/FindReplaceBar", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<FindReplaceBar>(); });
        AddLayoutProps(*t);
        // Inputs. TwoWay for the same reason TextBox.Text is: typing IS the user
        // changing the value, and the ViewModel has to hear it.
        t->Prop("Query", VType::Text, Value::Text(L""), AffectsRender, BindingMode::TwoWay);
        t->Prop("Replacement", VType::Text, Value::Text(L""), AffectsRender, BindingMode::TwoWay);
        t->Prop("MatchCase", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("WholeWord", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("UseRegex", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        // A find-only bar and a find/replace bar are the same control: this collapses
        // the replace row instead of growing a second control with its own layout.
        t->Prop("ShowReplace", VType::Bool, Value::Bool(true), AffectsMeasure);
        // Read-only greys the replace affordances and leaves the query usable.
        t->Prop("IsReadOnly", VType::Bool, Value::Bool(false), AffectsRender);
        // What the page has to say about the search ("3 / 12", "no matches"). Empty
        // collapses the label, so an unbound bar reserves no room for it.
        t->Prop("StatusText", VType::Text, Value::Text(L""), AffectsRender);
        t->Prop("StatusForeground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextSecondary}), AffectsRender,
                BindingMode::OneWay, true, true);
        // Labels are properties, not literals: a Chinese page wants 替换, and a
        // control that hard-codes its own language cannot be used there.
        t->Prop("ReplaceText", VType::Text, Value::Text(L"Replace"), AffectsRender);
        t->Prop("ReplaceAllText", VType::Text, Value::Text(L"All"), AffectsRender);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBackground}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("BorderBrush", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBorder}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("BorderThickness", VType::Thickness,
                Value::MakeThickness(Thickness{0, 1, 0, 0}), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{10, 4, 10, 4}),
                AffectsMeasure);
        t->Prop("Spacing", VType::Number, Value::Number(8), AffectsMeasure);
        // Intents. The control never touches a buffer: it publishes "the user asked
        // for the next hit" and the page decides where the document is and what a
        // match means.
        t->Prop("FindPreviousCommand", VType::Ref, Value::Null(), AffectsRender);
        t->Prop("FindNextCommand", VType::Ref, Value::Null(), AffectsRender);
        t->Prop("ReplaceCommand", VType::Ref, Value::Null(), AffectsRender);
        t->Prop("ReplaceAllCommand", VType::Ref, Value::Null(), AffectsRender);
        t->Prop("CloseCommand", VType::Ref, Value::Null(), AffectsRender);
        add(t);
    }
    {
        // Navigation panes: a file tree and an outline. Neither is bound to an
        // ItemsSource -- their children come from a model the page fills (a directory
        // listing, a heading list), not from an ObservableList of view items.
        auto makePane = [](auto widget, const char* name) {
            auto t = std::make_shared<TypeInfo>(name, ContentModel::None, [widget]() -> WidgetPtr {
                return widget();
            });
            AddLayoutProps(*t);
            t->Prop("ItemHeight", VType::Number, Value::Number(24), AffectsMeasure);
            t->Prop("Indent", VType::Number, Value::Number(14), AffectsRender);
            t->Prop("FontSize", VType::Number, Value::Number(12), AffectsMeasure);
            t->Prop("Background", VType::Color,
                    Value::MakeColor(Color{0, 0, 0, 0, Token::None}), AffectsRender,
                    BindingMode::OneWay, true, true);
            t->Prop("Foreground", VType::Color,
                    Value::MakeColor(Color{0, 0, 0, 1, Token::TextSecondary}), AffectsRender,
                    BindingMode::OneWay, true, true);
            t->Prop("SelectionFill", VType::Color,
                    Value::MakeColor(Color{0, 0, 0, 1, Token::ControlFill}), AffectsRender,
                    BindingMode::OneWay, true, true);
            t->Prop("ShowScrollBar", VType::Bool, Value::Bool(true), AffectsRender);
            return t;
        };
        add(makePane([] { return std::make_shared<FileTreeView>(); }, "wui/FileTreeView"));
        add(makePane([] { return std::make_shared<OutlineView>(); }, "wui/OutlineView"));
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ListBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ListBox>(); });
        AddLayoutProps(*t);
        t->Prop("ItemsSource", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        t->Prop("ItemTemplate", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ItemHeight", VType::Number, Value::Number(26), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        // Opt-in sticky follow. "ToEnd" pins the list to the newest row when
        // items are appended; the default "None" keeps row 0 visible.
        t->EnumProp("AutoScroll", {"None", "ToEnd"}, 0, AffectsMeasure);
        // Selection: TwoWay on both, because the canonical use is "click a row,
        // the ViewModel learns" and the reverse (restore selection) must work too.
        // -1 means nothing selected.
        t->Prop("SelectedIndex", VType::Number, Value::Number(-1),
                AffectsRender, BindingMode::TwoWay);
        t->Prop("SelectedItem", VType::Ref, Value::Null(),
                AffectsRender, BindingMode::TwoWay);
        // Virtualisation surface. These four are CONTROL-TO-VIEWMODEL outputs: the
        // list publishes where its window is and how big it is, and a page may show
        // that. They must be TwoWay for the same reason CloseRequested is -- a OneWay
        // binding silently ignores the target's write (§7.16) -- and ScrollOffset is
        // additionally an INPUT: a ViewModel may set it to scroll the list. Marked
        // writable because the loader rejects TwoWay bindings to read-only targets,
        // not because setting RealizedCount means anything: the control overwrites it
        // on the next layout.
        t->Prop("RealizedCount", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        t->Prop("IsVirtualized", VType::Bool, Value::Bool(false), AffectsRender,
                BindingMode::TwoWay);
        t->Prop("FirstVisibleIndex", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        t->Prop("ScrollOffset", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        // What ScrollOffset clamps to. Published rather than derived by the page from
        // "rows x itemHeight" in markup, because the page does not know the viewport
        // height the host actually granted.
        t->Prop("ScrollMax", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        // Content width actually granted by layout. A page can use it to measure
        // text before deciding a row height, instead of guessing from window size.
        t->Prop("ViewportWidth", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/VariableList", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<VariableList>(); });
        AddLayoutProps(*t);
        t->Prop("ItemsSource", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        t->Prop("ItemTemplate", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender);
        // Transparent by default, like ListBox: the surrounding Border supplies the
        // surface, so the page's own theming is not painted over.
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        // Fallback pitch for items that do not declare their own RowHeight.
        t->Prop("ItemHeight", VType::Number, Value::Number(26), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("SelectedIndex", VType::Number, Value::Number(-1), AffectsRender,
                BindingMode::TwoWay);
        t->Prop("SelectedItem", VType::Ref, Value::Null(), AffectsRender,
                BindingMode::TwoWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/TreeView", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<TreeView>(); });
        AddLayoutProps(*t);
        t->Prop("ItemsSource", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        t->Prop("SelectedItem", VType::Ref, Value::Null(), AffectsRender, BindingMode::TwoWay);
        // Like ListBox: no background of its own. The surrounding Border supplies
        // the surface, so light/dark themes stay consistent. An opaque default here
        // would paint black over that surface in BOTH themes.
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ItemHeight", VType::Number, Value::Number(26), AffectsMeasure);
        t->Prop("Indent", VType::Number, Value::Number(16), AffectsMeasure);
        t->Prop("IconKey", VType::Text, Value::Text(L""), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}),
                AffectsMeasure | AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(12), AffectsRender);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsRender);
        t->Prop("ScrollOffset", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        t->Prop("ShowCheckBoxes", VType::Bool, Value::Bool(false),
                AffectsMeasure | AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>(
            "wui/TreeDataGrid", ContentModel::None,
            []() -> WidgetPtr { return std::make_shared<TreeDataGrid>(); });
        AddLayoutProps(*t);
        t->Prop("ItemsSource", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        t->Prop("SelectedItem", VType::Ref, Value::Null(), AffectsRender, BindingMode::TwoWay);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ItemHeight", VType::Number, Value::Number(26), AffectsMeasure);
        t->Prop("Indent", VType::Number, Value::Number(16), AffectsMeasure);
        t->Prop("IconKey", VType::Text, Value::Text(L""), AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}),
                AffectsMeasure | AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(12), AffectsRender);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsRender);
        t->Prop("ScrollOffset", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        t->Prop("ColumnCount", VType::Number, Value::Number(1), AffectsMeasure | AffectsRender);
        t->Prop("ShowCheckBoxes", VType::Bool, Value::Bool(false),
                AffectsMeasure | AffectsRender);
        t->Prop("SortColumn", VType::Number, Value::Number(-1),
                AffectsMeasure | AffectsRender, BindingMode::TwoWay);
        t->Prop("SortAscending", VType::Bool, Value::Bool(true),
                AffectsMeasure | AffectsRender, BindingMode::TwoWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Grid", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<Grid>(); });
        AddLayoutProps(*t);
        // Track specs: "Auto,2*,1*,80". See Grid::Measure for the grammar.
        t->Prop("ColumnDefinitions", VType::Text, Value::Text(L"1*"), AffectsMeasure);
        t->Prop("RowDefinitions", VType::Text, Value::Text(L"Auto"), AffectsMeasure);
        t->Prop("ColumnSpacing", VType::Number, Value::Number(0), AffectsMeasure);
        t->Prop("RowSpacing", VType::Number, Value::Number(0), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);

        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Canvas", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<Canvas>(); });
        AddLayoutProps(*t);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);

        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/WrapPanel", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<WrapPanel>(); });
        AddLayoutProps(*t);
        t->EnumProp("Orientation", {"Horizontal", "Vertical"}, 0, AffectsMeasure);
        t->Prop("Spacing", VType::Number, Value::Number(0), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/VariableSizedWrapGrid", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<VariableSizedWrapGrid>(); });
        AddLayoutProps(*t);
        t->Prop("ItemWidth", VType::Number, Value::Number(120), AffectsMeasure);
        t->Prop("ItemHeight", VType::Number, Value::Number(90), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);

        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Viewbox", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<Viewbox>(); });
        t->SetContentProperty("Child");
        AddLayoutProps(*t);
        // Standard WPF / WinUI Stretch enum (was a Bool where true merely meant
        // "align top-left"). Indices: 0 None, 1 Fill, 2 Uniform (default), 3 UniformToFill.
        t->EnumProp("Stretch", {"None", "Fill", "Uniform", "UniformToFill"}, 2, AffectsMeasure);
        t->EnumProp("StretchDirection", {"UpOnly", "DownOnly", "Both"}, 2, AffectsMeasure);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Expander", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<Expander>(); });
        AddLayoutProps(*t);
        t->Prop("Header", VType::Text, Value::Text(L"Header"), AffectsMeasure);
        t->Prop("HeaderHeight", VType::Number, Value::Number(36), AffectsMeasure | AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsMeasure);
        t->Prop("Foreground", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::CardBackground}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}),
                AffectsMeasure);
        // TwoWay: clicking the header IS the user expanding, and a ViewModel must
        // be able to drive the same state from outside.
        t->Prop("IsExpanded", VType::Bool, Value::Bool(false),
                AffectsMeasure | AffectsRender, BindingMode::TwoWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ScrollViewer", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<ScrollViewer>(); });
        t->SetContentProperty("Child");
        AddLayoutProps(*t);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ShowScrollBar", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("ScrollOffset", VType::Number, Value::Number(0), 0, BindingMode::TwoWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/DataTemplate", ContentModel::SingleTemplate,
                                            []() -> WidgetPtr { return nullptr; });
        add(t);
    }
    // --- application shell ------------------------------------------------
    {
        auto t = std::make_shared<TypeInfo>("wui/MenuBar", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<MenuBar>(); });
        AddLayoutProps(*t);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 0, Token::None}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        t->Prop("Height", VType::Number, Value::Number(34), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/MenuBarItem", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<MenuBarItemImpl>(); });
        AddLayoutProps(*t);
        t->Prop("Title", VType::Text, Value::Text(L"Menu"), AffectsMeasure);
        add(t);
    }
    {
        // The flyout level carries the items; it is not a widget that draws, which
        // is why it has no appearance properties at all.
        auto t = std::make_shared<TypeInfo>("wui/MenuFlyout", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<MenuFlyout>(); });
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/MenuFlyoutItem", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<MenuFlyoutItem>(); });
        t->Prop("Text", VType::Text, Value::Text(L""), 0);
        // Display-only accelerator text. Key dispatch is host-level, because a
        // control cannot know what else in the app wants the same chord.
        t->Prop("Hint", VType::Text, Value::Text(L""), 0);
        t->Prop("Icon", VType::Text, Value::Text(L""), 0);
        t->Prop("Command", VType::Ref, Value::Null(), 0, BindingMode::OneWay);
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), 0, BindingMode::OneWay);
        t->EnumProp("Kind", {"Command", "Toggle"}, 0, 0);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/MenuFlyoutSeparator", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<MenuFlyoutSeparator>(); });
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/MenuFlyoutSubItem", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<MenuFlyoutSubItem>(); });
        t->Prop("Text", VType::Text, Value::Text(L""), 0);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/CommandBar", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<CommandBar>(); });
        AddLayoutProps(*t);
        t->Prop("Height", VType::Number, Value::Number(44), AffectsMeasure);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::CardBackground}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{8, 6, 8, 6}),
                AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/AppBarButton", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<AppBarButton>(); });
        AddLayoutProps(*t);
        // A short glyph string rather than an icon descriptor: the control draws
        // it through the same text path as everything else, so no icon format and
        // no image decoding is needed for the toolbar to exist.
        t->Prop("Icon", VType::Text, Value::Text(L""), 0);
        t->Prop("Label", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("ToolTip", VType::Text, Value::Text(L""), 0);
        // FontSize and Foreground exist so a toolbar button can be STYLED like any
        // other text-bearing control. Leaving them out meant a style targeting
        // AppBarButton could only set layout properties, which is the sort of gap
        // that makes a style system feel half-finished.
        t->Prop("FontSize", VType::Number, Value::Number(12), AffectsMeasure | AffectsRender);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/AppBarSeparator", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<AppBarButton>(); });
        t->Prop("IsSeparator", VType::Bool, Value::Bool(true), 0);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/AppBarToggleButton", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<AppBarToggleButton>(); });
        AddLayoutProps(*t);
        t->Prop("Icon", VType::Text, Value::Text(L""), 0);
        t->Prop("Label", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        // TwoWay: a toolbar click is the user changing a setting.
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("ToolTip", VType::Text, Value::Text(L""), 0);
        t->Prop("FontSize", VType::Number, Value::Number(12), AffectsMeasure | AffectsRender);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/RatingControl", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<RatingControl>(); });
        AddLayoutProps(*t);
        t->Prop("Value", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        t->Prop("MaxRating", VType::Number, Value::Number(5), AffectsMeasure | AffectsRender);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(24), AffectsMeasure | AffectsRender);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/BreadcrumbBar", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<BreadcrumbBar>(); });
        AddLayoutProps(*t);
        // Same ';' rule as ComboBox: one label per segment, no item template needed.
        t->Prop("Items", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        t->Prop("SelectedIndex", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure | AffectsRender);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ContentHost", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<ContentHost>(); });
        AddLayoutProps(*t);
        // A second WAML document can be supplied from the app (SetContent) or as a
        // Ref from a ViewModel; the host participates in normal layout/hit-test.
        t->Prop("Content", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ContentDialog", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ContentDialog>(); });
        AddLayoutProps(*t);
        t->Prop("Title", VType::Text, Value::Text(L""), 0);
        t->Prop("Message", VType::Text, Value::Text(L""), 0);
        t->Prop("PrimaryButtonText", VType::Text, Value::Text(L"OK"), 0);
        t->Prop("SecondaryButtonText", VType::Text, Value::Text(L""), 0);
        t->Prop("CloseButtonText", VType::Text, Value::Text(L"Cancel"), 0);
        // IsOpen is TwoWay: the ViewModel asks, the dialog reports (the user closed
        // it by choosing a button). Result carries which button, as a number the
        // sample maps back to its own enum.
        t->Prop("IsOpen", VType::Bool, Value::Bool(false), 0, BindingMode::TwoWay);
        t->Prop("Result", VType::Number, Value::Number(ContentDialog::ResultNone), 0,
                BindingMode::OneWay);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ProgressBar", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ProgressBar>(); });
        AddLayoutProps(*t);
        // Value defaults to a FRACTION (0..1). Maximum exists for markup that prefers
        // a 0..100 count; the control divides by it when painting.
        t->Prop("Value", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("Maximum", VType::Number, Value::Number(1), AffectsRender);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::ControlFill}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender, BindingMode::OneWay,
                true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ProgressRing", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ProgressRing>(); });
        AddLayoutProps(*t);
        t->Prop("Value", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("Size", VType::Number, Value::Number(32), AffectsMeasure);
        t->Prop("Thickness", VType::Number, Value::Number(3), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender, BindingMode::OneWay,
                true, true);
        // Trail / empty part of the ring. Alpha 0 falls back to the palette.
        t->Prop("TrackColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/LoadingSpinner", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<LoadingSpinner>(); });
        AddLayoutProps(*t);
        // Four mainstream indeterminate shapes. One enum rather than four control
        // types: they share the clock, the palette and the sizing contract, and a
        // fifth shape is one enum entry plus one switch arm away.
        t->EnumProp("Kind", {"Ring", "Bars", "Dots", "Bounce"}, 0, AffectsRender);
        // Phase is in cycles and is written from outside (a ViewModel bound to the
        // host's frame callback). No control reads a clock: a snapshot freezes a
        // spinner simply by leaving this slot alone.
        t->Prop("Phase", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("IsActive", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("Size", VType::Number, Value::Number(44), AffectsMeasure);
        t->Prop("Thickness", VType::Number, Value::Number(3), AffectsRender);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender, BindingMode::OneWay,
                true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/InfoBar", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<InfoBar>(); });
        AddLayoutProps(*t);
        t->Prop("Title", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("Message", VType::Text, Value::Text(L""), AffectsMeasure);
        // Informational is the default (index 0) so the least alarming severity is what
        // an author gets before deciding otherwise.
        t->EnumProp("Severity", {"Informational", "Success", "Warning", "Error"}, 0, AffectsRender);
        t->Prop("IsClosable", VType::Bool, Value::Bool(false), AffectsRender);
        // IsOpen is TwoWay for the same reason ContentDialog's is: the bar reports that
        // the user dismissed it, and whether it comes back is the ViewModel's decision.
        t->Prop("IsOpen", VType::Bool, Value::Bool(true), AffectsMeasure | AffectsRender,
                BindingMode::TwoWay);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/InfoBadge", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<InfoBadge>(); });
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(11), AffectsMeasure);
        t->Prop("Background", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender, BindingMode::OneWay,
                true, true);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextOnAccent}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Line", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Line>(); });
        AddLayoutProps(*t);
        // Endpoints rather than a start point plus a size: a diagonal has no meaningful
        // width/height pair.
        t->Prop("StartX", VType::Number, Value::Number(0), AffectsMeasure | AffectsRender);
        t->Prop("StartY", VType::Number, Value::Number(0), AffectsMeasure | AffectsRender);
        t->Prop("EndX", VType::Number, Value::Number(100), AffectsMeasure | AffectsRender);
        t->Prop("EndY", VType::Number, Value::Number(0), AffectsMeasure | AffectsRender);
        t->Prop("StrokeThickness", VType::Number, Value::Number(1), AffectsMeasure | AffectsRender);
        t->Prop("Stroke", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::CardBorder}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Shape", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Shape>(); });
        AddLayoutProps(*t);
        // One class with a Kind enum instead of a class per geometry: layout and paint
        // are identical, and splitting would duplicate five methods to change two lines.
        t->EnumProp("Kind", {"Rectangle", "Ellipse"}, 0, AffectsRender);
        t->Prop("ShapeWidth", VType::Number, Value::Number(40), AffectsMeasure);
        t->Prop("ShapeHeight", VType::Number, Value::Number(40), AffectsMeasure);
        t->Prop("CornerRadius", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("StrokeThickness", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("Fill", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::ControlFill}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Stroke", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::CardBorder}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ToggleButton", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<ToggleButton>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"ToggleButton"), AffectsMeasure);
        // TwoWay: clicking is the user changing the value, and the ViewModel has to
        // hear about it.
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->EnumProp("FontWeight", {"Normal", "Medium", "SemiBold", "Bold"}, WeightNormal, AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        t->Prop("Background", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("CornerRadius", VType::Number, Value::Number(4), AffectsRender);
        t->Prop("BorderThickness", VType::Thickness, Value::MakeThickness(Thickness{1, 1, 1, 1}),
                AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{6, 4, 6, 4}), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ToggleSwitch", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<ToggleSwitch>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        // Optional switch track/knob colours. Alpha 0 falls back to the palette.
        t->Prop("OnColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("OffColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("KnobColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/HyperlinkButton", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<HyperlinkButton>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Link"), AffectsMeasure);
        t->EnumProp("TextTrimming", {"None", "CharacterEllipsis"}, 0, AffectsRender);
        t->Prop("ToolTip", VType::Text, Value::Text(L""), 0);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}), AffectsRender, BindingMode::OneWay,
                true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Slider", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Slider>(); });
        AddLayoutProps(*t);
        // A real range, unlike ProgressBar's fraction: a slider's bounds are part of what
        // it means (volume 0..100). Value is TwoWay -- dragging is the user setting it.
        t->Prop("Minimum", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("Maximum", VType::Number, Value::Number(100), AffectsRender);
        t->Prop("Value", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        // 0 means "no snapping"; a slider bound to a frequency list sets one.
        t->Prop("StepFrequency", VType::Number, Value::Number(0), AffectsRender);
        // SmallChange is the keyboard arrow step; StepFrequency remains the snapping grid.
        t->Prop("SmallChange", VType::Number, Value::Number(0), AffectsRender);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Splitter", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Splitter>(); });
        AddLayoutProps(*t);
        // Horizontal means "the panes are side by side", so the divider itself is a
        // vertical strip. Value is the extent of the pane BEFORE the divider, TwoWay
        // because dragging IS the user setting it.
        t->EnumProp("Orientation", {"Horizontal", "Vertical"}, 0, AffectsMeasure);
        t->Prop("Value", VType::Number, Value::Number(200), AffectsMeasure,
                BindingMode::TwoWay);
        t->Prop("Minimum", VType::Number, Value::Number(0), AffectsMeasure);
        // 0 means "no upper bound": the page's layout clamps it in practice, and a
        // number invented here would fight a resizable window.
        t->Prop("Maximum", VType::Number, Value::Number(0), AffectsMeasure);
        t->Prop("StepFrequency", VType::Number, Value::Number(8), AffectsMeasure);
        t->Prop("Thickness", VType::Number, Value::Number(6), AffectsMeasure);
        t->Prop("Brush", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("HoverBrush", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::Selection}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/RepeatButton", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<RepeatButton>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Repeat"), AffectsMeasure);
        t->Prop("Command", VType::Ref, Value::Null(), AffectsRender, BindingMode::OneWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/PasswordBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<PasswordBox>(); });
        AddLayoutProps(*t);
        // The real characters live in Text, so a ViewModel still reads what was typed --
        // the mask is a paint concern only.
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender,
                BindingMode::TwoWay);
        t->Prop("PlaceholderText", VType::Text, Value::Text(L""), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{8, 6, 8, 6}),
                AffectsMeasure);
        t->Prop("MinHeight", VType::Number, Value::Number(30), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/NumberBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<NumberBox>(); });
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender,
                BindingMode::TwoWay);
        t->Prop("Value", VType::Number, Value::Number(0), AffectsRender, BindingMode::TwoWay);
        // IsValid is PUBLISHED, not enforced: a user typing "-" or "1e" mid-number must be
        // allowed to, and the ViewModel decides whether an invalid entry blocks anything.
        t->Prop("IsValid", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("Minimum", VType::Number, Value::Number(-1.0e18), AffectsRender);
        t->Prop("Maximum", VType::Number, Value::Number(1.0e18), AffectsRender);
        t->Prop("PlaceholderText", VType::Text, Value::Text(L""), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{8, 6, 8, 6}),
                AffectsMeasure);
        t->Prop("MinHeight", VType::Number, Value::Number(30), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        // Optional switch track/knob colours. Alpha 0 falls back to the palette.
        t->Prop("OnColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("OffColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("KnobColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 0, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/RadioButton", ContentModel::TextContent,
                                            []() -> WidgetPtr { return std::make_shared<RadioButton>(); });
        t->SetContentProperty("Content");
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Option"), AffectsMeasure);
        // GroupName is a string, not a per-parent scope: radios in one group are routinely
        // spread across panels, and scoping to the parent would make a re-layout silently
        // change which radios are exclusive with each other.
        t->Prop("GroupName", VType::Text, Value::Text(L"default"), 0);
        t->Prop("IsChecked", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(14), AffectsMeasure);
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::TextPrimary}), AffectsRender,
                BindingMode::OneWay, true, true);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/RelativePanel", ContentModel::ManyChildren,
                                            []() -> WidgetPtr { return std::make_shared<RelativePanel>(); });
        AddLayoutProps(*t);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
                // The anchors themselves are declared in AddLayoutProps, because they are written
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Image", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Image>(); });
        AddLayoutProps(*t);
        t->Prop("Source", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        // 0 = Uniform (keep the aspect ratio), 1 = Fill (stretch). The default keeps the
        // ratio because a squashed photo is the most visible layout bug a picture can have.
        t->EnumProp("Stretch", {"Uniform", "Fill", "None", "UniformToFill"}, 0, AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/SvgImage", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<SvgImage>(); });
        AddLayoutProps(*t);
        t->Prop("Source", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        // Token::None means keep the SVG's own colours. A token here recolours the
        // whole icon to that palette entry, so one asset works in both themes.
        t->Prop("Foreground", VType::Color,
                Value::MakeColor(Color{0, 0, 0, 1, Token::None}), AffectsRender);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/PersonPicture", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<PersonPicture>(); });
        AddLayoutProps(*t);
        t->Prop("Source", VType::Text, Value::Text(L""), AffectsMeasure | AffectsRender);
        t->Prop("DisplayName", VType::Text, Value::Text(L""), AffectsRender);
        // One Diameter rather than Width/Height: a person picture that is not round looks
        // like a bug, so the control does not offer the choice.
        t->Prop("Diameter", VType::Number, Value::Number(40), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Flyout", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<Flyout>(); });
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Open"), AffectsMeasure);
        // IsOpen is TwoWay: the ViewModel can open it, and the layer reports that the user
        // dismissed it. Both directions must land in the same slot or the caret lies.
        t->Prop("IsOpen", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Popup", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<Popup>(); });
        AddLayoutProps(*t);
        t->Prop("Content", VType::Text, Value::Text(L"Open"), AffectsMeasure);
        t->Prop("IsOpen", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/AutoSuggestBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<AutoSuggestBox>(); });
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsRender, BindingMode::TwoWay);
        // ';' again, shared with ComboBox through one SplitItems so the two cannot drift.
        t->Prop("Items", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("PlaceholderText", VType::Text, Value::Text(L"Search..."), AffectsRender);
        t->Prop("IsOpen", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ToolTip", ContentModel::SingleChild,
                                            []() -> WidgetPtr { return std::make_shared<ToolTip>(); });
        AddLayoutProps(*t);
        t->Prop("Text", VType::Text, Value::Text(L""), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ComboBox", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ComboBox>(); });
        AddLayoutProps(*t);
        // Items are a ';'-separated string: an item template needs a templated collection,
        // and a comma separator would break on "Paris, France".
        t->Prop("Items", VType::Text, Value::Text(L""), AffectsMeasure);
        t->Prop("SelectedIndex", VType::Number, Value::Number(-1), AffectsRender,
                BindingMode::TwoWay);
        // Derived from SelectedIndex, so binding either one is safe and they cannot
        // disagree.
        t->Prop("SelectedText", VType::Text, Value::Text(L""), AffectsRender, BindingMode::OneWay);
        t->Prop("PlaceholderText", VType::Text, Value::Text(L"Select..."), AffectsRender);
        t->Prop("IsOpen", VType::Bool, Value::Bool(false), AffectsRender, BindingMode::TwoWay);
        t->Prop("IsEnabled", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("FontSize", VType::Number, Value::Number(13), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/ChartPlot", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<ChartPlot>(); });
        AddLayoutProps(*t);
        // PlotKind lives here because this is the control that draws the bars or
        // the line; the Chart re-exposes it so a page can author it on the figure.
        t->EnumProp("PlotKind", {"Line", "Bar", "Area"}, 0, AffectsRender);
        t->Prop("Padding", VType::Thickness, Value::MakeThickness(Thickness{}), AffectsMeasure);
        add(t);
    }
    {
        auto t = std::make_shared<TypeInfo>("wui/Chart", ContentModel::None,
                                            []() -> WidgetPtr { return std::make_shared<Chart>(); });
        AddLayoutProps(*t);
        t->Prop("Title", VType::Text, Value::Text(L""), AffectsMeasure);
        // Series is a Ref rather than a templated collection: the chart data is a
        // packed numeric array held by a ChartSeries, and a per-item object would
        // make a 10-million-point demo measure the allocator instead.
        t->Prop("Series", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        // A live ring-buffer source. Separate from Series because the control has to
        // re-read it every frame; a fixed series is read once and cached.
        t->Prop("Stream", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        // Draws the measured frame rate in the plot's top-right corner. The number is
        // sampled from real paint intervals, so it describes the frame, not a timer.
        t->Prop("ShowFps", VType::Bool, Value::Bool(false), AffectsRender);
        t->Prop("AutoFit", VType::Bool, Value::Bool(true), AffectsRender);
        // Downsampling is a first-class, bindable property, not a hidden heuristic:
        // the sample switches it on and off from the page precisely because "the
        // chart is fast" is only meaningful next to "and here it is slow".
        t->EnumProp("Downsample", {"None", "Uniform", "MinMax", "Lttb"}, 3, AffectsRender);
        // 0 = one point per horizontal pixel. A non-zero value pins an explicit
        // budget, which is what the comparison in the sample uses.
        t->Prop("MaxPoints", VType::Number, Value::Number(0), AffectsRender);
        t->EnumProp("PlotKind", {"Line", "Bar", "Area"}, 0, AffectsRender);
        // A second x/y series (the 50-point line over the 50 bars). It shares the
        // primary series' transform, so the two encodings cannot drift apart.
        t->Prop("OverlaySeries", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        // OHLC candles for the K-line figure.
        t->Prop("Candles", VType::Ref, Value::Null(), AffectsMeasure | AffectsRender,
                BindingMode::OneWay);
        // Series colours. Token defaults follow the theme; a ViewModel can publish
        // a literal Color from a colour picker and override them.
        t->Prop("BarColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("LineColor", VType::Color, Value::MakeColor(Color{0, 0, 0, 1, Token::Accent}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("CandleUpColor", VType::Color,
                Value::MakeColor(Color{0.11f, 0.62f, 0.36f, 1.0f, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("CandleDownColor", VType::Color,
                Value::MakeColor(Color{0.82f, 0.28f, 0.24f, 1.0f, Token::None}),
                AffectsRender, BindingMode::OneWay, true, true);
        t->Prop("ShowBars", VType::Bool, Value::Bool(true), AffectsRender);
        t->Prop("ShowLine", VType::Bool, Value::Bool(true), AffectsRender);
        // Left gutter reserved for y-axis labels. Smaller values move the 0 axis
        // left; the default keeps the existing chart layout unchanged.
        t->Prop("AxisLeftPadding", VType::Number, Value::Number(64),
                AffectsMeasure | AffectsRender);
        // Published by the control from its ScrollViewer-aware paint path. No
        // AffectsRender flag: writing it during paint must not invalidate the tree.
        t->Prop("ViewportVisible", VType::Bool, Value::Bool(true), 0, BindingMode::TwoWay);
        // Read-back surface for the sample: what the last paint actually drew.
        t->Prop("DrawnPoints", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        t->Prop("SourcePoints", VType::Number, Value::Number(0), AffectsRender,
                BindingMode::TwoWay);
        add(t);
    }
}

} // namespace wui
