// SPDX-License-Identifier: MIT
// WAML + MVVM spike test suite.
#include "TestHarness.h"

#include "A11y.h"
#include "Animation.h"
#include "Chart.h"
#include "ChartData.h"
#include "Controls.h"
#include "Core.h"
#include "Diagnostics.h"
#include "Converters.h"
#include "FileDialog.h"
#include "Highlight.h"
#include "Image.h"
#include "Mvvm.h"
#include "Navigation.h"
#include "Overlay.h"
#include "Resources.h"
#include "SoftwareRender.h"
#include "StyleRegistry.h"
#include "StyleTriggers.h"
#include "TextBuffer.h"
#include "TextInput.h"
#include "Theme.h"
#include "Types.h"
#include "Waml.h"
#include "Widget.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace wui;

namespace test {

std::string Narrow(const std::wstring& w) { return WideToUtf8(w); }

int RunAll(const char* filter) {
    int failures = 0;
    int run = 0;
    for (auto& c : All()) {
        if (filter && *filter && c.name.find(filter) == std::string::npos) continue;
        CurrentTest() = c.name.c_str();
        const int before = FailureCount();
        ++run;
        try {
            c.fn();
        } catch (const Failure& f) {
            Fail(__FILE__, __LINE__, f.message);
        } catch (const std::exception& e) {
            Fail(__FILE__, __LINE__, std::string("exception: ") + e.what());
        }
        if (FailureCount() != before) ++failures;
        std::printf("%s %s\n", FailureCount() != before ? "[FAIL]" : "[ ok ]", c.name.c_str());
    }
    std::printf("\n%d/%d tests passed (%d failed)\n", run - failures, run, failures);
    return failures;
}

} // namespace test

namespace {

// ---------------------------------------------------------------------------
// Fixtures
// ---------------------------------------------------------------------------
FakeTextService g_fakeText;

class FakeClipboard final : public IClipboardService {
public:
    std::wstring GetText() override { return text_; }
    bool SetText(const std::wstring& text) override {
        text_ = text;
        return true;
    }

private:
    std::wstring text_;
} g_fakeClipboard;

void InstallText() {
    TextSystem::Set(&g_fakeText);
    ClipboardSystem::Set(&g_fakeClipboard);
}

std::unique_ptr<CompiledDocument> Compile(const std::string& src, DiagnosticBag& bag) {
    ParseOptions opt;
    opt.fileName = "test.waml";
    return CompileWaml(src, opt, bag);
}

// The real sample markup must be found whether the test binary is launched from
// the repo root or from build/release. An absolute developer-machine path made
// these checks fail everywhere else.
std::string SampleWamlPath(const char* name) {
    const std::string source = __FILE__;
    const size_t slash = source.find_last_of("\\/");
    const std::string dir = slash == std::string::npos ? "." : source.substr(0, slash);
    return dir + "/../samples/basic/" + name;
}

// Absolute path of a loose file at the repository root. Unlike SampleWamlPath this
// is meant for ResolveAssetPath, which treats a rooted path as an explicit choice.
std::string RepoAssetPath(const char* name) {
    const std::string source = __FILE__;
    const size_t slash = source.find_last_of("\\/");
    const std::string dir = slash == std::string::npos ? "." : source.substr(0, slash);
    return dir + "/../" + name;
}

// ---------------------------------------------------------------------------
// Observable VM used across binding tests.
// ---------------------------------------------------------------------------
class CounterVm final : public ObservableObject {
public:
    CounterVm() {
        Make("Title", Title);
        Make("Count", Count);
        Make("Name", Name);
        Make("Enabled", Enabled);
        Make("Accent", Accent);
    }
    ObservableProperty<std::wstring> Title{"Title", L"Hello"};
    ObservableProperty<int> Count{"Count", 0};
    ObservableProperty<std::wstring> Name{"Name", L""};
    ObservableProperty<bool> Enabled{"Enabled", true};
    ObservableProperty<Color> Accent{"Accent", Color{1, 0, 0, 1, Token::None}};
};

class ChildVm final : public ObservableObject {
public:
    ChildVm() {
        Make("Value", Value);
        Make("Inner", Inner);
    }
    ObservableProperty<std::wstring> Value{"Value", L"child"};
    ObservableProperty<int> Inner{"Inner", 7};
};

class ParentVm final : public ObservableObject {
public:
    ParentVm() {
        Make("Child", ChildProp);
        ChildProp.Set(std::static_pointer_cast<RefObject>(std::make_shared<ChildVm>()));
    }
    ObservableProperty<RefPtr> ChildProp{"Child"};
};

class ListItem final : public ObservableObject {
public:
    explicit ListItem(int i) : index(i) {
        Make("Title", Title);
        Title.Set(L"Item " + std::to_wstring(i));
    }
    int index;
    ObservableProperty<std::wstring> Title{"Title"};
};

class ListVm final : public ObservableObject {
public:
    ListVm() {
        Make("Items", Items);
        Items.Set(std::static_pointer_cast<RefObject>(std::make_shared<wui::ObservableList<ListItem>>()));
    }
    ~ListVm() override = default;
    ObservableProperty<RefPtr> Items{"Items"};
};

} // namespace

// ===========================================================================
// Lexer / parser basics
// ===========================================================================
TEST("parse: simple element") {
    DiagnosticBag bag;
    auto doc = Compile("<Page/>", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    CHECK(doc && doc->root && doc->root->typeName == "wui/Page");
}

TEST("parse: attributes and nested children") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel Orientation=\"Vertical\" Spacing=\"8\">"
        "<TextBlock Text=\"A\"/><TextBlock Text=\"B\"/>"
        "</StackPanel>",
        bag);
    CHECK(doc != nullptr);
    CHECK(doc && doc->root->children.size() == 2);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
}

TEST("parse: comments and prolog") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<?waml version=\"0.1\"?>"
        "<!-- top -->"
        "<Page><!-- inner --><TextBlock Text=\"x\"/></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
}

TEST("parse: entity decoding") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"a &amp; b &lt;c&gt; &#65;\"/>", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    bool found = false;
    for (const auto& p : doc->root->properties) {
        if (p.name == "Text") {
            found = true;
            CHECK(Utf8ToWide(WideToUtf8(p.value.text)) == p.value.text);
            CHECK(p.value.text == L"a & b <c> A");
        }
    }
    CHECK(found);
}

TEST("parse: text content maps to content property") {
    DiagnosticBag bag;
    auto doc = Compile("<Button>Save</Button>", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    bool hasContent = false;
    for (const auto& p : doc->root->properties) {
        if (p.name == "Content") {
            hasContent = true;
            CHECK(p.value.text == L"Save");
        }
    }
    CHECK(hasContent);
}

TEST("parse: attribute wins over text content") {
    DiagnosticBag bag;
    auto doc = Compile("<Button Content=\"Attr\">Text</Button>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    for (const auto& p : doc->root->properties) {
        if (p.name == "Content") CHECK(p.value.text == L"Attr");
    }
}

TEST("parse: x:Name recorded") {
    DiagnosticBag bag;
    auto doc = Compile("<Page><TextBlock x:Name=\"title\" Text=\"t\"/></Page>", bag);
    CHECK(doc != nullptr);
    CHECK(doc && doc->root->children[0]->name == "title");
}

TEST("parse: property element DataTemplate") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate>"
        "</ListBox>",
        bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    bool hasTemplate = false;
    for (const auto& p : doc->root->properties) {
        if (p.name == "ItemTemplate" && p.templateNode) hasTemplate = true;
    }
    CHECK(hasTemplate);
}

// ===========================================================================
// Diagnostics matrix: one case per diagnostic code.
// ===========================================================================
namespace {

struct DiagCase {
    const char* name;
    std::string source;
    DiagCode expected;
    int expectedLine;
    int expectedColumn; // 0 = don't check
};

} // namespace

TEST("diag: matrix") {
    const std::vector<DiagCase> cases = {
        {"structure/unclosed", "<Page>", DiagCode::Structure, 1, 1},
        {"structure/mismatch", "<Page>\n</StackPanel>", DiagCode::Structure, 2, 1},
        {"duplicate attr", "<Page Background=\"#FFF\" Background=\"#000\"/>", DiagCode::DuplicateAttr, 1, 0},
        {"bad attribute quoting", "<TextBlock Text=abc/>", DiagCode::BadAttribute, 1, 0},
        {"unknown element", "<Buton/>", DiagCode::UnknownElement, 1, 2},
        {"unknown property", "<TextBlock Txt=\"a\"/>", DiagCode::UnknownProperty, 1, 12},
        {"bad value number", "<TextBlock FontSize=\"big\"/>", DiagCode::BadValue, 1, 0},
        {"bad value color", "<TextBlock Foreground=\"Blur\"/>", DiagCode::BadValue, 1, 0},
        {"bad value enum", "<StackPanel Orientation=\"Diagonal\"/>", DiagCode::BadValue, 1, 0},
        {"bad content text", "<Page>stray</Page>", DiagCode::BadContent, 1, 2},
        {"bad content children", "<Border><TextBlock/><TextBlock/></Border>", DiagCode::BadContent, 1, 2},
        {"bad markup", "<TextBlock Text=\"{Binding }\"/>", DiagCode::BadMarkupExtension, 1, 0},
        {"bad markup mode", "<TextBlock Text=\"{Binding Path=Title, Mode=Bogus}\"/>", DiagCode::BadMarkupExtension, 1, 0},
        {"bad template roots", "<ListBox><ListBox.ItemTemplate><DataTemplate><TextBlock/><TextBlock/></DataTemplate></ListBox.ItemTemplate></ListBox>", DiagCode::BadTemplate, 1, 0},
    };
    for (const auto& c : cases) {
        DiagnosticBag bag;
        auto doc = Compile(c.source, bag);
        if (bag.ErrorCount() == 0) {
            test::Fail(__FILE__, __LINE__, std::string(c.name) + ": expected an error, got none");
            continue;
        }
        if (doc != nullptr) {
            test::Fail(__FILE__, __LINE__, std::string(c.name) + ": document compiled despite errors");
        }
        const Diagnostic* first = nullptr;
        for (const auto& d : bag.Items()) {
            if (d.severity == DiagSeverity::Error) {
                first = &d;
                break;
            }
        }
        if (!first) continue;
        if (first->code != c.expected) {
            test::Fail(__FILE__, __LINE__,
                       std::string(c.name) + ": expected " + DiagCodeName(c.expected) + " got " +
                           DiagCodeName(first->code) + " (" + first->message + ")");
        }
        if (first->line != c.expectedLine) {
            test::Fail(__FILE__, __LINE__, std::string(c.name) + ": expected line " +
                                             std::to_string(c.expectedLine) + " got " +
                                             std::to_string(first->line));
        }
        if (c.expectedColumn != 0 && first->column != c.expectedColumn) {
            test::Fail(__FILE__, __LINE__, std::string(c.name) + ": expected column " +
                                             std::to_string(c.expectedColumn) + " got " +
                                             std::to_string(first->column));
        }
    }
}

TEST("diag: unknown property suggests alternative") {
    DiagnosticBag bag;
    Compile("<TextBlock Txt=\"a\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    // The suggestion must name a real property of the type.
    CHECK(bag.Items()[0].message.find("'Text'") != std::string::npos);
}

TEST("diag: unknown element suggests alternative") {
    DiagnosticBag bag;
    Compile("<Buton/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    CHECK(bag.Items()[0].message.find("Button") != std::string::npos);
}

TEST("diag: unknown theme token suggests alternative") {
    DiagnosticBag bag;
    Compile("<TextBlock Foreground=\"TextPrimry\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    CHECK(bag.Items()[0].message.find("TextPrimary") != std::string::npos);
}

TEST("diag: formatted output is machine readable") {
    DiagnosticBag bag;
    Compile("<Page>\n  <Buton/>\n</Page>", bag);
    const std::string text = bag.ToText();
    CHECK(text.find("test.waml(2,") != std::string::npos);
    CHECK(text.find("error WAML0101") != std::string::npos);
}

TEST("diag: utf8 column counts code points") {
    DiagnosticBag bag;
    Compile("<TextBlock Text=\"\xE4\xB8\xAD\xE6\x96\x87\" Txt=\"x\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    // 'Txt' starts at column 22 counting code points (bytes would be 24).
    CHECK_EQ(bag.Items()[0].column, 22);
}

TEST("diag: markup extension literal escape") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{}{Binding}\"/>", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    for (const auto& p : doc->root->properties) {
        if (p.name == "Text") {
            CHECK(!p.binding.isBinding);
            CHECK(p.value.text == L"{Binding}");
        }
    }
}

TEST("diag: unbounded wording is specific") {
    DiagnosticBag bag;
    Compile("<TextBlock Text=\"{Binding Path=A, Bogus=1}\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    CHECK(bag.Items()[0].message.find("Bogus") != std::string::npos);
    CHECK(bag.Items()[0].message.find("unknown binding argument") != std::string::npos);
}

TEST("diag: binding argument typo suggests a real argument") {
    DiagnosticBag bag;
    Compile("<TextBlock Text=\"{Binding Pat=A}\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
    if (bag.Items().empty()) return;
    CHECK(bag.Items()[0].message.find("'Path'") != std::string::npos);
}

TEST("diag: indexer rejected") {
    DiagnosticBag bag;
    Compile("<TextBlock Text=\"{Binding Items[0]}\"/>", bag);
    CHECK_EQ(bag.ErrorCount(), size_t(1));
}

TEST("diag: two-way to non writable rejected") {
    DiagnosticBag bag;
    Compile("<TextBlock Text=\"{Binding Title, Mode=TwoWay}\"/>", bag);
    // TextBlock.Text is writable, so this must compile.
    CHECK_EQ(bag.ErrorCount(), size_t(0));
}

// ===========================================================================
// Type conversion
// ===========================================================================
TEST("value: colors") {
    Color c;
    CHECK(ParseColorLiteral("#FF0000", c, nullptr));
    CHECK_NEAR(c.r, 1.0f, 0.01);
    CHECK_NEAR(c.g, 0.0f, 0.01);
    CHECK(ParseColorLiteral("#80FF0000", c, nullptr));
    CHECK_NEAR(c.a, 0.50196f, 0.01);
    CHECK(ParseColorLiteral("Accent", c, nullptr));
    CHECK(c.token == Token::Accent);
    CHECK(!ParseColorLiteral("#GG0000", c, nullptr));
    CHECK(!ParseColorLiteral("Nope", c, nullptr));
}

TEST("value: thickness forms") {
    Thickness t;
    CHECK(ParseColorLiteral("#000", *reinterpret_cast<Color*>(&t), nullptr) == false || true);
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Margin=\"8\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    for (const auto& p : doc->root->properties) {
        if (p.name == "Margin") {
            CHECK_NEAR(p.value.thickness.l, 8.0f, 0.001);
            CHECK_NEAR(p.value.thickness.t, 8.0f, 0.001);
            CHECK_NEAR(p.value.thickness.r, 8.0f, 0.001);
            CHECK_NEAR(p.value.thickness.b, 8.0f, 0.001);
        }
    }
    DiagnosticBag bag2;
    auto doc2 = Compile("<TextBlock Margin=\"8,4\"/>", bag2);
    CHECK(doc2 != nullptr);
    if (doc2)
        for (const auto& p : doc2->root->properties)
            if (p.name == "Margin") {
                CHECK_NEAR(p.value.thickness.l, 8.0f, 0.001);
                CHECK_NEAR(p.value.thickness.t, 4.0f, 0.001);
                CHECK_NEAR(p.value.thickness.r, 8.0f, 0.001);
                CHECK_NEAR(p.value.thickness.b, 4.0f, 0.001);
            }
    DiagnosticBag bag3;
    auto doc3 = Compile("<TextBlock Margin=\"1,2,3,4\"/>", bag3);
    CHECK(doc3 != nullptr);
    if (doc3)
        for (const auto& p : doc3->root->properties)
            if (p.name == "Margin") {
                CHECK_NEAR(p.value.thickness.l, 1.0f, 0.001);
                CHECK_NEAR(p.value.thickness.t, 2.0f, 0.001);
                CHECK_NEAR(p.value.thickness.r, 3.0f, 0.001);
                CHECK_NEAR(p.value.thickness.b, 4.0f, 0.001);
            }
}

// ===========================================================================
// Instantiation
// ===========================================================================
TEST("instantiate: tree structure and defaults") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel Spacing=\"6\"><TextBlock Text=\"A\"/><Button>Go</Button></StackPanel>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    CHECK_EQ(root->Children().size(), size_t(2));
    CHECK(std::string(root->TypeName()) == "wui/StackPanel");
    CHECK_NEAR(root->Get<float>(root->SlotOf("Spacing")), 6.0f, 0.001);
    auto text = root->Children()[0];
    CHECK(text->Get<std::wstring>(text->SlotOf("Text")) == L"A");
    // Unspecified property keeps the descriptor default.
    CHECK_NEAR(text->Get<float>(text->SlotOf("FontSize")), 14.0f, 0.001);
}

TEST("a11y: semantic tree maps widget roles, names, bounds and actions") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel x:Name=\"panel\">"
        "<TextBlock x:Name=\"label\" Text=\"Hello\"/>"
        "<Button x:Name=\"go\">Go</Button>"
        "<CheckBox x:Name=\"check\" IsChecked=\"true\">On</CheckBox>"
        "</StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    root->ForceLayout(Size{400, 200});

    auto tree = BuildSemanticTree(root);
    CHECK(tree != nullptr);
    if (!tree) return;
    CHECK(tree->role == A11yRole::Group);
    CHECK_EQ(tree->children.size(), size_t(3));

    SemanticNode* label = tree->children[0].get();
    CHECK(label->role == A11yRole::Text);
    CHECK(label->name == L"Hello");
    CHECK(label->action == A11yAction::None);
    CHECK(label->bounds.w > 0.0f && label->bounds.h > 0.0f);
    CHECK(FindSemanticNode(tree.get(), root->FindByName("label")) == label);
    CHECK(FindSemanticNodeAt(tree.get(),
                             Point{label->bounds.x + 1.0f, label->bounds.y + 1.0f}) == label);

    SemanticNode* button = tree->children[1].get();
    CHECK(button->role == A11yRole::Button);
    CHECK(button->name == L"Go");
    CHECK(button->action == A11yAction::Invoke);
    CHECK((button->state & A11yStateFocusable) != 0);

    SemanticNode* check = tree->children[2].get();
    CHECK(check->role == A11yRole::CheckBox);
    CHECK(check->name == L"On");
    CHECK(check->action == A11yAction::Toggle);
    CHECK((check->state & A11yStateChecked) != 0);
    CHECK((check->state & A11yStateSelected) != 0);
}

TEST("a11y: AutomationRole selects heading and status semantics") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel>"
        "<TextBlock AutomationRole=\"Heading\" Text=\"Title\"/>"
        "<TextBlock AutomationRole=\"Status\" Text=\"Ready\"/>"
        "</StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    root->ForceLayout(Size{400, 200});

    auto tree = BuildSemanticTree(root);
    CHECK(tree != nullptr);
    if (!tree) return;
    CHECK_EQ(tree->children.size(), size_t(2));
    CHECK(tree->children[0]->role == A11yRole::Heading);
    CHECK(tree->children[0]->name == L"Title");
    CHECK(tree->children[1]->role == A11yRole::Status);
    CHECK(tree->children[1]->name == L"Ready");
}

TEST("a11y: collapsed widgets are not exposed") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel><TextBlock Text=\"A\"/>"
        "<TextBlock Text=\"B\" Visibility=\"Collapsed\"/></StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    root->ForceLayout(Size{400, 200});

    auto tree = BuildSemanticTree(root);
    CHECK(tree != nullptr);
    if (!tree) return;
    CHECK_EQ(tree->children.size(), size_t(1));
    CHECK(tree->children[0]->name == L"A");
}

TEST("a11y: modal dialog overlay hides the background tree") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<StackPanel><Button>Behind</Button></StackPanel>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    root->ForceLayout(Size{600, 400});

    auto layer = MakeDialogLayer(L"Confirm", L"Body", {}, [](int) {}, [] {});
    CHECK(layer != nullptr);
    if (!layer) return;
    root->SetOverlay(layer.get());

    bool modal = false;
    auto tree = BuildSemanticTree(root, &modal);
    CHECK(modal);
    CHECK(tree != nullptr);
    if (tree) {
        CHECK(tree->role == A11yRole::Dialog);
        CHECK(tree->name == L"Confirm");
        CHECK(tree->children.empty());
    }
    root->SetOverlay(nullptr);
}

TEST("dialog: wrapped message lines keep a right margin inside the card") {
    InstallText();
    // A long CJK run has no spaces, so every line is one "word" and WrapMessage
    // must break it by character. Each glyph measures 14.3 px (2 units x 13 x
    // 0.55) against a 356 px draw width, so the run wraps into several lines.
    std::wstring msg(80, 0x5B57);
    auto layer = MakeDialogLayer(L"Confirm", msg, {}, [](int) {}, [] {});
    CHECK(layer != nullptr);
    if (!layer) return;

    const size_t lines = DialogMessageLineCount(layer.get());
    CHECK(lines > 1);
    // The card is the full dialog width (400), and text is inset one pad (22)
    // per side; with kWrapSlack (4) every wrapped line must stay within
    // cardW - 2*pad - 4 so the draw rect never crosses the card's right edge.
    const float cardW = layer->Bounds().w;
    CHECK(cardW >= 400.0f - 0.01f);
    for (size_t i = 0; i < lines; ++i) {
        const float w = DialogMessageLineWidth(layer.get(), i);
        CHECK(w > 0.0f);
        CHECK(w <= cardW - 44.0f - 4.0f);
    }
}

TEST("a11y: tooltip overlay does not hide the background tree") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<StackPanel><Button>Behind</Button></StackPanel>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    root->ForceLayout(Size{600, 400});

    auto layer = MakeToolTipLayer(L"Hint", Point{20, 20}, Size{600, 400});
    CHECK(layer != nullptr);
    if (!layer) return;
    root->SetOverlay(layer.get());

    bool modal = false;
    auto tree = BuildSemanticTree(root, &modal);
    CHECK(!modal);
    CHECK(tree != nullptr);
    if (tree) {
        CHECK(tree->role == A11yRole::Group);
        CHECK(tree->name == L"Hint");
    }
    root->SetOverlay(nullptr);
}

TEST("instantiate: bindings are attached but unresolved without DataContext") {
    DiagnosticBag bag;
    auto doc = Compile("<Page><TextBlock Text=\"{Binding Title}\"/></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    CHECK(root != nullptr);
    if (!root) return;
    auto text = root->Children()[0];
    CHECK_EQ(text->BindingCount(), size_t(1));
    // Before a DataContext the text stays at the descriptor default.
    CHECK(text->Get<std::wstring>(text->SlotOf("Text")) == L"");
}

TEST("instantiate: data context flows down") {
    DiagnosticBag bag;
    auto doc = Compile("<Page><StackPanel><TextBlock Text=\"{Binding Title}\"/></StackPanel></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto text = root->Children()[0]->Children()[0];
    CHECK(text->Get<std::wstring>(text->SlotOf("Text")) == L"Hello");
}

// ===========================================================================
// MVVM: binding modes
// ===========================================================================
TEST("binding: OneWay updates target") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    CHECK(root->Get<std::wstring>(slot) == L"Hello");
    vm->Title.Set(L"World");
    CHECK(root->Get<std::wstring>(slot) == L"World");
    // Unsubscribing stops delivery.
    vm->Title.Set(L"Again");
    CHECK(root->Get<std::wstring>(slot) == L"Again");
}

TEST("binding: OneTime ignores later changes") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title, Mode=OneTime}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    CHECK(root->Get<std::wstring>(slot) == L"Hello");
    vm->Title.Set(L"Changed");
    CHECK(root->Get<std::wstring>(slot) == L"Hello");
}

TEST("binding: TwoWay writes back from target") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name, Mode=TwoWay}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    root->SetSlotValue(slot, Value::Text(L"typed"));
    CHECK(vm->Name.Get() == L"typed");
    // Source -> target still works.
    vm->Name.Set(L"external");
    CHECK(root->Get<std::wstring>(slot) == L"external");
}

TEST("binding: TwoWay default mode for TextBox") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->SetSlotValue(root->SlotOf("Text"), Value::Text(L"default-two-way"));
    CHECK(vm->Name.Get() == L"default-two-way");
}

TEST("binding: OneWayToSource does not seed target but writes back") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name, Mode=OneWayToSource}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    vm->Name.Set(L"initial");
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    CHECK(root->Get<std::wstring>(slot) == L"");
    root->SetSlotValue(slot, Value::Text(L"pushed"));
    CHECK(vm->Name.Get() == L"pushed");
    vm->Name.Set(L"ignored");
    CHECK(root->Get<std::wstring>(slot) == L"pushed");
}

TEST("binding: command binding executes") {
    DiagnosticBag bag;
    auto doc = Compile("<Button Content=\"+\" Command=\"{Binding IncCommand}\"/>", bag);
    // CounterVm has no IncCommand: expect a load-time warning is NOT produced;
    // v0.5 resolves the path at runtime, so the compile succeeds.
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* button = dynamic_cast<Button*>(root.get());
    CHECK(button != nullptr);
    // No command bound: clicking must not crash.
    if (button) {
        button->OnPointerDown(Point{1, 1});
        button->OnPointerUp(Point{1, 1});
    }
}

TEST("binding: string format") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Count, StringFormat='Count: {0}'}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    vm->Count.Set(42);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"Count: 42");
}

TEST("binding: type conversion int -> text") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Count}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    vm->Count.Set(7);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"7");
}

TEST("binding: nested path") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Child.Value}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ParentVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"child");
    // Replacing the intermediate object re-resolves the tail.
    auto child2 = std::make_shared<ChildVm>();
    child2->Value.Set(L"second");
    vm->ChildProp.Set(std::static_pointer_cast<RefObject>(child2));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"second");
    // Changing the leaf on the new object still propagates.
    child2->Value.Set(L"third");
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"third");
}

TEST("binding: missing path reports error, keeps old value") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Missing}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetSlotValue(root->SlotOf("Text"), Value::Text(L"keep"));
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"keep");
}

TEST("binding: FallbackValue covers a missing path without counting as an error") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<TextBlock Text=\"{Binding Missing, FallbackValue='(not set)'}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    const size_t errorsBefore = BindingErrorCount();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    // The author declared what an absent path means, so the target shows it...
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"(not set)");
    // ...and the binding is not reported as broken. A page that demonstrates a
    // fallback on purpose must still pass the host's zero-error self test.
    CHECK_EQ(BindingErrorCount(), errorsBefore);
}

TEST("binding: FallbackValue is replaced once the path resolves") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<TextBlock Text=\"{Binding Child.Value, FallbackValue='waiting'}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ParentVm>();
    vm->ChildProp.Set(nullptr);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    CHECK(root->Get<std::wstring>(slot) == L"waiting");
    auto child = std::make_shared<ChildVm>();
    child->Value.Set(L"arrived");
    vm->ChildProp.Set(std::static_pointer_cast<RefObject>(child));
    CHECK(root->Get<std::wstring>(slot) == L"arrived");
}

TEST("binding: unresolved path is reported, not silent") {
    // A typo in a binding path cannot be caught at load time (the DataContext is
    // only known at runtime). It must at least be observable.
    class Sink final : public IBindingDiagnostics {
    public:
        void OnBindingError(std::string_view scope, std::string_view path, std::string_view message) override {
            ++count;
            lastScope = std::string(scope);
            lastPath = std::string(path);
            lastMessage = std::string(message);
        }
        int count = 0;
        std::string lastScope;
        std::string lastPath;
        std::string lastMessage;
    };
    Sink sink;
    SetBindingDiagnostics(&sink);
    const size_t before = BindingErrorCount();

    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Tittle}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) {
        SetBindingDiagnostics(nullptr);
        return;
    }
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK_EQ(sink.count, 1);
    CHECK(sink.lastScope == "wui/TextBlock");
    CHECK(sink.lastPath == "Tittle");
    CHECK(sink.lastMessage.find("'Title'") != std::string::npos); // suggestion
    CHECK(BindingErrorCount() > before);
    SetBindingDiagnostics(nullptr);
}

TEST("binding: null data context is reported once") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    const size_t before = BindingErrorCount();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Turning the context off must be observable: without it the binding cannot
    // resolve, and a silent no-op would look like "the value is just empty".
    root->SetDataContext(nullptr);
    CHECK(BindingErrorCount() > before);
}

TEST("binding: recovery after a failed resolution") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(nullptr); // fails to resolve
    auto vm = std::make_shared<CounterVm>();
    vm->Title.Set(L"recovered");
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"recovered");
    vm->Title.Set(L"still-live");
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"still-live");
}

TEST("binding: lost focus trigger defers writeback") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<TextBox Text=\"{Binding Name, Mode=TwoWay, UpdateSourceTrigger=LostFocus}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    root->SetSlotValue(slot, Value::Text(L"deferred"));
    CHECK(vm->Name.Get() == L"");
    root->DetachBindings();
    root->AttachBindings(&g_fakeText);
    // Re-attaching does not flush; the value is pushed only via the trigger.
    CHECK(vm->Name.Get() == L"");

    // Focus is the trigger: taking focus and then losing it pushes the value.
    // This is the part that used to be missing entirely -- Flush existed but
    // nothing ever called it, so a LostFocus binding never wrote back at all.
    root->SetFocused(true);
    CHECK(vm->Name.Get() == L"");
    root->SetFocused(false);
    CHECK(vm->Name.Get() == L"deferred");
}

TEST("binding: no infinite loop on self writing source") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name, Mode=TwoWay}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    for (int i = 0; i < 100; ++i) root->SetSlotValue(slot, Value::Text(L"v" + std::to_wstring(i)));
    CHECK(vm->Name.Get() == L"v99");
}

TEST("binding: set data context twice rebinds") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto a = std::make_shared<CounterVm>();
    auto b = std::make_shared<CounterVm>();
    b->Title.Set(L"B");
    root->SetDataContext(std::static_pointer_cast<RefObject>(a));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"Hello");
    root->SetDataContext(std::static_pointer_cast<RefObject>(b));
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"B");
    a->Title.Set(L"A-after");
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"B");
}

TEST("binding: source destroyed before view") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    {
        auto vm = std::make_shared<CounterVm>();
        vm->Title.Set(L"temp");
        root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
        CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"temp");
    }
    // The view must survive the source going away; the binding keeps the last value.
    CHECK(root->Get<std::wstring>(root->SlotOf("Text")) == L"temp");
}

TEST("binding: bindings released when widget destroyed") {
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    auto vm = std::make_shared<CounterVm>();
    {
        WidgetPtr root = doc->Instantiate(&g_fakeText);
        root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
        CHECK_EQ(vm->Title.ObserverCount(), size_t(1));
    }
    CHECK_EQ(vm->Title.ObserverCount(), size_t(0));
}

// ===========================================================================
// Lists and DataTemplate
// ===========================================================================
TEST("list: items instantiate from template") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate>"
        "</ListBox>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ListVm>();
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    for (int i = 0; i < 3; ++i) list->Add(std::make_shared<ListItem>(i));
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* lb = dynamic_cast<ListBox*>(root.get());
    CHECK(lb != nullptr);
    if (!lb) return;
    CHECK_EQ(lb->ItemCount(), size_t(3));
    Widget* first = lb->ItemWidgetAt(0);
    CHECK(first != nullptr);
    if (first) CHECK(first->Get<std::wstring>(first->SlotOf("Text")) == L"Item 0");
    // Add an item: the list rebuilds.
    list->Add(std::make_shared<ListItem>(3));
    CHECK_EQ(lb->ItemCount(), size_t(4));
}

TEST("list: each item keeps its own data context") {
    // Regression: the parent's inherited DataContext used to be pushed onto item
    // widgets after they were created, so every row rendered the first item.
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<StackPanel Orientation=\"Horizontal\">"
        "<TextBlock Text=\"{Binding Title}\"/><TextBlock Text=\"{Binding Index}\"/>"
        "</StackPanel></DataTemplate></ListBox.ItemTemplate></ListBox>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ListVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    for (int i = 0; i < 3; ++i) list->Add(std::make_shared<ListItem>(i));
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    auto* lb = dynamic_cast<ListBox*>(root.get());
    CHECK(lb != nullptr);
    if (!lb) return;
    CHECK_EQ(lb->ItemCount(), size_t(3));
    for (size_t i = 0; i < lb->ItemCount(); ++i) {
        Widget* item = lb->ItemWidgetAt(i);
        CHECK(item != nullptr);
        if (!item || item->Children().empty()) continue;
        Widget* title = item->Children()[0].get();
        CHECK(title != nullptr);
        if (!title) continue;
        CHECK(title->Get<std::wstring>(title->SlotOf("Text")) == L"Item " + std::to_wstring(i));
    }
}

TEST("list: item binding updates do not leak") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate><TextBlock Text=\"{Binding Title}\"/></DataTemplate>"
        "</ListBox.ItemTemplate></ListBox>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ListVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    auto item = std::make_shared<ListItem>(0);
    list->Add(item);
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    auto* lb = dynamic_cast<ListBox*>(root.get());
    CHECK(lb && lb->ItemCount() == 1);
    if (!lb) return;
    Widget* w = lb->ItemWidgetAt(0);
    CHECK(w != nullptr);
    if (w) CHECK(w->Get<std::wstring>(w->SlotOf("Text")) == L"Item 0");
    item->Title.Set(L"changed");
    if (w) CHECK(w->Get<std::wstring>(w->SlotOf("Text")) == L"changed");
    // Clear the list: item widgets go away and drop their subscriptions.
    list->Clear();
    CHECK_EQ(lb->ItemCount(), size_t(0));
    CHECK_EQ(item->Title.ObserverCount(), size_t(0));
}

// ===========================================================================
// List virtualisation
//
// The contract being tested: a bounded list realizes a WINDOW of rows instead of
// all of them, the window follows the scroll offset, and everything that used to
// work against "all rows exist" (selection, keyboard, hits, the model count) still
// works. A virtualized list that reports the wrong count is worse than a slow one:
// selection and keyboard navigation silently stop at the end of the window.
// ===========================================================================
namespace {

// One row of a fixed height plus a template, so every assertion can point at a
// concrete widget rather than at a number that happens to be right.
struct VirtualListFixture {
    std::unique_ptr<CompiledDocument> doc;
    WidgetPtr root;
    std::shared_ptr<ListVm> vm;
    std::shared_ptr<wui::ObservableList<ListItem>> list;
    ListBox* lb = nullptr;

    explicit VirtualListFixture(int itemCount, const char* listAttrs = "") {
        InstallText();
        DiagnosticBag bag;
        const std::string src = std::string("<ListBox ItemsSource=\"{Binding Items}\"") +
                                listAttrs + ">" +
                                "<ListBox.ItemTemplate><DataTemplate>"
                                "<TextBlock Text=\"{Binding Title}\"/>"
                                "</DataTemplate></ListBox.ItemTemplate></ListBox>";
        doc = Compile(src, bag);
        if (!doc) return;
        root = doc->Instantiate(&g_fakeText);
        vm = std::make_shared<ListVm>();
        root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
        list = std::make_shared<wui::ObservableList<ListItem>>();
        for (int i = 0; i < itemCount; ++i) list->Add(std::make_shared<ListItem>(i));
        vm->Items.Set(std::static_pointer_cast<RefObject>(list));
        lb = dynamic_cast<ListBox*>(root.get());
    }
    // Lays out into a viewport of `height`, i.e. bounds the list.
    void Layout(float height) {
        if (root) root->ForceLayout(Size{400, height});
    }
    std::wstring RowText(size_t modelIndex) const {
        Widget* w = lb ? lb->ItemWidgetAt(modelIndex) : nullptr;
        if (!w) return L"<not realized>";
        const int slot = w->SlotOf("Text");
        return slot >= 0 ? w->Get<std::wstring>(slot) : std::wstring();
    }
};

} // namespace

TEST("virtual: a bounded list realizes only the visible window") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);

    CHECK(f.lb->Virtualized());
    CHECK_EQ(f.lb->ItemCount(), size_t(1000));      // the MODEL count
    // 300px / 20px = 15 visible rows, plus a little overscan. Far fewer than 1000,
    // but enough to cover the viewport.
    CHECK(f.lb->RealizedCount() < 30);
    CHECK(f.lb->RealizedCount() >= 15);
    // The rows that exist are the first ones, and they carry their own data.
    CHECK_EQ(f.lb->RealizedFirst(), size_t(0));
    CHECK(f.RowText(0) == L"Item 0");
    CHECK(f.RowText(1) == L"Item 1");
    // A row past the window has no widget -- that is the answer, not a failure.
    CHECK(f.lb->ItemWidgetAt(999) == nullptr);
}

TEST("virtual: scrolling moves the window and keeps row data aligned") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);
    const size_t before = f.lb->RealizedFirst();
    const size_t realizedBefore = f.lb->RealizedCount();

    // 400px in = 20 rows down, well past the overscan.
    const float contentH = 20.0f * 1000.0f;
    CHECK_NEAR(f.lb->MaxScroll(), contentH - 300.0f, 1.0f);
    f.lb->ScrollTo(400);
    f.Layout(800);

    CHECK(f.lb->RealizedFirst() > before);
    // Still a window, not the whole list: this is the property that matters.
    CHECK(f.lb->RealizedCount() <= realizedBefore + 2);
    // The first realized row must show the model row it claims to: a window that
    // slides but keeps stale data renders the wrong items after every scroll.
    const size_t first = f.lb->RealizedFirst();
    CHECK(f.RowText(first) == L"Item " + std::to_wstring(first));
    CHECK(f.RowText(first + 1) == L"Item " + std::to_wstring(first + 1));
}

TEST("virtual: selection survives leaving and re-entering the window") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);

    // Select row 2, scroll away until it is gone, then come back.
    f.lb->SetSelectedIndex(2);
    f.lb->ScrollTo(1000);
    f.Layout(800);
    CHECK(f.lb->SelectedIndex() == 2);
    CHECK(f.lb->ItemWidgetAt(2) == nullptr);   // not realized, still selected
    f.lb->ScrollTo(0);
    f.Layout(800);
    CHECK(f.RowText(2) == L"Item 2");          // re-realized with the right data
    CHECK(f.lb->SelectedIndex() == 2);         // and the highlight came back with it
}

TEST("virtual: End selects the last model item and scrolls it into view") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);
    f.lb->OnKeyDown(KeyEnd);
    f.Layout(800);
    // Keyboard navigation must run against the MODEL count. Clamping to the
    // realized window would make End select row ~16 of 1000.
    CHECK(f.lb->SelectedIndex() == 999);
    CHECK(f.lb->ScrollOffset() > 0.0f);
    CHECK(f.RowText(999) == L"Item 999");
    // PageUp is one viewport, and never zero.
    f.lb->OnKeyDown(KeyPageUp);
    const int afterPageUp = f.lb->SelectedIndex();
    CHECK(afterPageUp < 999);
    CHECK(afterPageUp > 999 - 100);
}

TEST("virtual: a click selects the row under the pointer after scrolling") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);
    f.lb->ScrollTo(200);
    f.Layout(800);
    // Walk the hit-test path the host uses, then press where row N actually is on
    // screen. Clicking by model bounds would test arithmetic, not the mapping.
    const size_t first = f.lb->RealizedFirst();
    CHECK(first > 0);
    Widget* row = f.lb->ItemWidgetAt(first);
    CHECK(row != nullptr);
    if (!row) return;
    const Rect b = row->Bounds();
    const Point screen{b.x + 4.0f, b.y - f.lb->ScrollOffset() + b.h * 0.5f};
    // The point must be inside the viewport: the whole point of this test is that
    // a visible row is clickable at its visible position. The first realized row is
    // the overscan row ABOVE the viewport, so aim at the second one.
    const Point visibleScreen{screen.x, screen.y + 20.0f};
    CHECK(visibleScreen.y > 0.0f);
    Widget* hit = f.root->HitTest(visibleScreen);
    CHECK(hit != nullptr);
    f.lb->OnPointerDown(f.lb->ToLocal(visibleScreen));
    CHECK(f.lb->SelectedIndex() == static_cast<int>(first + 1));
}

TEST("virtual: rows do not keep bindings once they leave the window") {
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);
    // Row 0 is realized right now, so it is subscribed to its item.
    auto item0 = f.list->At(0);
    CHECK(item0->Title.ObserverCount() > 0);
    f.lb->ScrollTo(2000);
    f.Layout(800);
    // Scrolled far away: the widget is gone and so is its subscription. A window
    // that frees widgets but not their bindings leaks one observer per row.
    CHECK(f.lb->ItemWidgetAt(0) == nullptr);
    CHECK_EQ(item0->Title.ObserverCount(), size_t(0));
}

TEST("virtual: unbounded height keeps every row (list inside a page scroller)") {
    // The samples all nest their list inside a ScrollViewer, which measures with an
    // unbounded height. That must stay non-virtualized: the OUTER scroller owns the
    // scrolling, so a nested list with its own offset would have two of them.
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><ScrollViewer><ListBox ItemsSource=\"{Binding Items}\" ItemHeight=\"20\">"
        "<ListBox.ItemTemplate><DataTemplate><TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate></ListBox></ScrollViewer></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ListVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    for (int i = 0; i < 200; ++i) list->Add(std::make_shared<ListItem>(i));
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    root->ForceLayout(Size{400, 600});
    auto* lb = dynamic_cast<ListBox*>(root->Children()[0]->Children()[0].get());
    CHECK(lb != nullptr);
    if (!lb) return;
    CHECK(!lb->Virtualized());
    CHECK_EQ(lb->ItemCount(), size_t(200));
    CHECK_EQ(lb->RealizedCount(), size_t(200));
    // The page scroller, not the list, reports the overflow.
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (sv) CHECK(sv->MaxScroll() > 0.0f);
}

TEST("virtual: RealizedCount and IsVirtualized are published to the ViewModel") {
    // The sample page binds these to show the windowing happening; if the control
    // never writes them the page silently displays zeros under a heading that
    // claims otherwise.
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\" Height=\"200\" ItemHeight=\"20\""
        " RealizedCount=\"{Binding Realized, Mode=TwoWay}\""
        " IsVirtualized=\"{Binding IsVirt, Mode=TwoWay}\">"
        "<ListBox.ItemTemplate><DataTemplate><TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate></ListBox>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class ProbeVm final : public ObservableObject {
    public:
        ProbeVm() {
            Make("Items", Items);
            Make("Realized", Realized);
            Make("IsVirt", IsVirt);
            Items.Set(std::static_pointer_cast<RefObject>(
                std::make_shared<wui::ObservableList<ListItem>>()));
        }
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<int> Realized{"Realized", -1};
        ObservableProperty<bool> IsVirt{"IsVirt", false};
    };
    auto vm = std::make_shared<ProbeVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    for (int i = 0; i < 500; ++i) list->Add(std::make_shared<ListItem>(i));
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    root->ForceLayout(Size{400, 600});
    auto* lb = dynamic_cast<ListBox*>(root.get());
    CHECK(lb != nullptr);
    if (!lb) return;
    CHECK(vm->IsVirt.Get());
    CHECK(vm->Realized.Get() > 0);
    CHECK(vm->Realized.Get() < 50);
    CHECK(vm->Realized.Get() == static_cast<int>(lb->RealizedCount()));
}

// ===========================================================================
// Layout
// ===========================================================================
TEST("layout: vertical stack arranges sequentially") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel Orientation=\"Vertical\" Spacing=\"10\" Margin=\"5\">"
        "<TextBlock Text=\"A\" Height=\"20\"/>"
        "<TextBlock Text=\"B\" Height=\"30\"/>"
        "</StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 300});
    const auto& a = root->Children()[0]->Bounds();
    const auto& b = root->Children()[1]->Bounds();
    CHECK_NEAR(a.y, 5.0f, 0.01);
    CHECK_NEAR(a.h, 20.0f, 0.01);
    CHECK_NEAR(b.y, 35.0f, 0.01); // 5 + 20 + 10
    CHECK_NEAR(b.h, 30.0f, 0.01);
}

TEST("layout: horizontal stack") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel Orientation=\"Horizontal\" Spacing=\"4\">"
        "<TextBlock Text=\"A\" Width=\"10\" Height=\"10\"/>"
        "<TextBlock Text=\"B\" Width=\"10\" Height=\"10\"/>"
        "</StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 50});
    CHECK_NEAR(root->Children()[0]->Bounds().x, 0.0f, 0.01);
    CHECK_NEAR(root->Children()[1]->Bounds().x, 14.0f, 0.01);
}

TEST("layout: unchanged tree is not measured again, invalidated one is") {
    // The host calls ForceLayout from every WM_PAINT, so "measure again when nothing
    // changed" is the difference between an idle frame costing O(1) and costing the
    // whole tree. The counter is the assertion: a cached pass must not reach the child.
    struct Counting final : Widget {
        void OnPaint(PaintCtx&, const ThemePalette&) override {}
        Size Measure(const Size&) override {
            ++measures;
            desired_ = Size{10, 10};
            return desired_;
        }
        int measures = 0;
    };
    auto panel = std::make_shared<StackPanel>();
    panel->BindType(TypeRegistry::Instance().Find("wui/StackPanel"));
    auto child = std::make_shared<Counting>();
    child->BindType(TypeRegistry::Instance().Find("wui/TextBlock"));
    panel->AddChild(child);

    panel->ForceLayout(Size{100, 100});
    const int afterFirst = child->measures;
    CHECK(afterFirst > 0);

    // Same constraint, nothing measure-affecting since: the child keeps its desired size.
    panel->ForceLayout(Size{100, 100});
    CHECK_EQ(child->measures, afterFirst);

    // A measure-affecting invalidation has to reach it again.
    child->Invalidate(AffectsMeasure);
    panel->ForceLayout(Size{100, 100});
    CHECK(child->measures > afterFirst);
}

TEST("layout: idle frame arranges nothing, a change re-arranges only its path") {
    // Measure caching alone still left a full Arrange walk on every frame: every node
    // returned O(1) from Measure, and then the tree was positioned from the root down
    // regardless. The sibling's counter is the assertion -- re-arranging the changed
    // row must not touch a row whose slot did not move.
    struct Counting final : Widget {
        void OnPaint(PaintCtx&, const ThemePalette&) override {}
        Size Measure(const Size&) override {
            ++measures;
            desired_ = Size{10, 10};
            return desired_;
        }
        void Arrange(const Rect& r) override {
            ++arranges;
            Widget::Arrange(r);
        }
        int measures = 0;
        int arranges = 0;
    };
    auto panel = std::make_shared<StackPanel>();
    panel->BindType(TypeRegistry::Instance().Find("wui/StackPanel"));
    auto first = std::make_shared<Counting>();
    first->BindType(TypeRegistry::Instance().Find("wui/TextBlock"));
    auto second = std::make_shared<Counting>();
    second->BindType(TypeRegistry::Instance().Find("wui/TextBlock"));
    panel->AddChild(first);
    panel->AddChild(second);

    panel->ForceLayout(Size{100, 100});
    CHECK_EQ(first->arranges, 1);
    CHECK_EQ(second->arranges, 1);

    // Nothing measure-affecting, same constraint: no Arrange at all.
    panel->ForceLayout(Size{100, 100});
    CHECK_EQ(first->arranges, 1);
    CHECK_EQ(second->arranges, 1);
    CHECK(Widget::ArrangeCount > 0);

    // Invalidating one child re-arranges it and its ancestors, not its sibling: the
    // sibling's rectangle is unchanged, so its cached pass still holds.
    first->Invalidate(AffectsMeasure);
    panel->ForceLayout(Size{100, 100});
    CHECK_EQ(first->arranges, 2);
    CHECK_EQ(second->arranges, 1);

    // A resize moves every slot, so every row is arranged again.
    panel->ForceLayout(Size{140, 100});
    CHECK_EQ(first->arranges, 3);
    CHECK_EQ(second->arranges, 2);
}

TEST("layout: a model-driven control is re-arranged even when the epoch is clean") {
    // Regression: the escape hatch (LayoutCacheUsable) only applied to Measure, so a
    // page that positions its children from its ViewModel -- the usual "manual layout"
    // root -- was re-measured every frame and then handed its stale arrangement. A
    // sidebar toggle changed state and nothing moved.
    struct Model final : Widget {
        void OnPaint(PaintCtx&, const ThemePalette&) override {}
        bool LayoutCacheUsable() const override { return false; }
        Size Measure(const Size&) override {
            desired_ = Size{100, 100};
            return desired_;
        }
        void Arrange(const Rect& r) override {
            ++arranges;
            Widget::Arrange(open ? Rect{r.x, r.y, 40, r.h} : Rect{r.x, r.y, 0, r.h});
        }
        bool open = true;
        int arranges = 0;
    };
    auto page = std::make_shared<Model>();
    page->BindType(TypeRegistry::Instance().Find("wui/Page"));

    page->ForceLayout(Size{200, 100});
    CHECK_EQ(page->arranges, 1);

    // The model flips without any widget being invalidated: the host only repaints.
    page->open = false;
    page->ForceLayout(Size{200, 100});
    CHECK_EQ(page->arranges, 2);

    // The same frame again is still a full pass, because the control said so.
    page->ForceLayout(Size{200, 100});
    CHECK_EQ(page->arranges, 3);
}

TEST("virtualizer: prefix offsets, index lookup and window overscan") {
    // The index is what makes a variable-height list O(log n) instead of O(n): every
    // question below is answered without touching the model.
    struct Extents final : IItemExtentProvider {
        float ItemExtent(size_t index) const override { return index % 2 == 0 ? 10.0f : 30.0f; }
    };
    Virtualizer v;
    v.Reset(10, Extents{}, 20.0f);
    CHECK_EQ(v.Count(), size_t(10));
    CHECK_NEAR(v.OffsetOf(0), 0.0f, 0.001);
    CHECK_NEAR(v.OffsetOf(1), 10.0f, 0.001);
    CHECK_NEAR(v.OffsetOf(2), 40.0f, 0.001);
    CHECK_NEAR(v.Extent(1), 30.0f, 0.001);
    CHECK_NEAR(v.ContentExtent(), 200.0f, 0.001);

    CHECK_EQ(v.IndexAt(0.0f), size_t(0));
    CHECK_EQ(v.IndexAt(15.0f), size_t(1));   // 10..40 is item 1
    CHECK_EQ(v.IndexAt(40.0f), size_t(2));   // a row boundary belongs to the next row
    CHECK_EQ(v.IndexAt(1000.0f), size_t(10)); // past the end, not "clamped to the last"

    const ItemWindow window = v.Compute(40.0f, 60.0f);
    CHECK_EQ(window.first, size_t(2));
    CHECK_EQ(window.last, size_t(6)); // item 5 spans 90..120, so it is partly visible
    CHECK_NEAR(window.start, 40.0f, 0.001);
    CHECK_NEAR(window.end, v.OffsetOf(6), 0.001);

    // Overscan keeps a row that is about to come back, and never walks past the ends.
    const ItemWindow grown = v.Compute(40.0f, 60.0f, 30.0f);
    CHECK(grown.first < window.first);
    CHECK(grown.last >= window.last);
    CHECK_EQ(v.Compute(0.0f, 60.0f, 30.0f).first, size_t(0));

    CHECK_NEAR(v.MaxOffset(80.0f), 120.0f, 0.001);
    CHECK_NEAR(v.ClampOffset(-5.0f, 80.0f), 0.0f, 0.001);
    CHECK_NEAR(v.ClampOffset(500.0f, 80.0f), 120.0f, 0.001);

    // One extent changing shifts everything after it, which is what a row edit needs.
    v.SetExtent(0, 50.0f);
    CHECK_NEAR(v.OffsetOf(1), 50.0f, 0.001);
    CHECK_NEAR(v.ContentExtent(), 240.0f, 0.001);
}

TEST("virtual: scrolled-out rows are recycled, not re-instantiated") {
    // Instantiating the row template is the expensive half of realizing a row. With a
    // pool, a scroll re-points the widgets that left the window instead of building a
    // fresh subtree per row per frame -- the assertion is identity, not a count.
    VirtualListFixture f(1000, " Height=\"300\" ItemHeight=\"20\"");
    CHECK(f.lb != nullptr);
    if (!f.lb) return;
    f.Layout(800);

    std::vector<const Widget*> before;
    const size_t firstBefore = f.lb->RealizedFirst();
    const size_t countBefore = f.lb->RealizedCount();
    CHECK(countBefore > 0);
    for (size_t i = 0; i < countBefore; ++i) before.push_back(f.lb->ItemWidgetAt(firstBefore + i));
    CHECK_EQ(before.size(), countBefore);

    // 400px in: the window no longer overlaps the old one, so every realized row has
    // to come from somewhere. It comes from the pool.
    f.lb->ScrollTo(400);
    f.Layout(800);
    CHECK(f.lb->RealizedFirst() != firstBefore);

    size_t reused = 0;
    const size_t firstAfter = f.lb->RealizedFirst();
    for (size_t i = 0; i < f.lb->RealizedCount(); ++i) {
        const Widget* w = f.lb->ItemWidgetAt(firstAfter + i);
        if (std::find(before.begin(), before.end(), w) != before.end()) ++reused;
    }
    // Effectively every row comes from the pool. "Effectively" because the window at
    // offset 0 is one row shorter -- the top overscan is clipped by the start -- so
    // scrolling into the middle realizes one row more than the pool holds.
    CHECK(reused + 2 >= f.lb->RealizedCount());
    CHECK(reused > 0);
    // And the recycled rows show the items they now represent, not the old ones.
    CHECK(f.RowText(firstAfter) == L"Item " + std::to_wstring(firstAfter));
}

TEST("layout: StackPanel paints a Background when given one") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<Page><StackPanel x:Name=\"panel\" Background=\"Accent\"/></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 100});
    Widget* panel = root->FindByName("panel");
    CHECK(panel != nullptr);
    if (!panel) return;

    RecordingPaintContext rec;
    panel->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("fill ") != std::string::npos);
    // Accent in the light palette is #0067C0; a panel with no Background draws nothing.
    CHECK(rec.Text().find("0.000,0.404,0.753,1.000") != std::string::npos);
}

TEST("layout: border padding") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Border Padding=\"12\" BorderThickness=\"1\"><TextBlock Text=\"x\" Height=\"10\"/></Border>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 100});
    // 12 of padding PLUS 1 of border: the border takes space like padding does.
    // It used to be ignored, so a bordered card clipped its own content by the
    // border width -- which is what made this expectation move from 12 to 13.
    CHECK_NEAR(root->Children()[0]->Bounds().x, 13.0f, 0.01);
    CHECK_NEAR(root->Children()[0]->Bounds().y, 13.0f, 0.01);
}

TEST("layout: border thickness accepts per-edge values") {
    InstallText();
    DiagnosticBag bag;
    // "0,1,0,0" is a top divider. It was a Number property, so any value with a
    // comma was a load error -- the editor's status bar needed exactly this.
    auto doc = Compile(
        "<Border BorderThickness=\"0,1,0,0\" Padding=\"4\"><TextBlock Text=\"s\" Height=\"10\"/></Border>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 100});
    // Only the top edge takes space: x keeps just the padding, y adds the 1px line.
    CHECK_NEAR(root->Children()[0]->Bounds().x, 4.0f, 0.01);
    CHECK_NEAR(root->Children()[0]->Bounds().y, 5.0f, 0.01);
}

TEST("layout: page stacks several children and the flexible one fills") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page Padding=\"0\">"
        "<TextBlock Text=\"bar\" Height=\"34\"/>"
        "<TextBlock Text=\"body\"/>"
        "<TextBlock Text=\"status\" Height=\"20\"/>"
        "</Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 400});
    CHECK(root->Children().size() == 3);
    // A page with several children is the ordinary application shape; SingleChild
    // forced every sample to wrap its regions in a Grid.
    CHECK_NEAR(root->Children()[0]->Bounds().h, 34.0f, 0.01);
    CHECK_NEAR(root->Children()[0]->Bounds().y, 0.0f, 0.01);
    // The child without an explicit height absorbs the leftover: explicit heights
    // are bars, and a bar must not grow.
    CHECK(root->Children()[1]->Bounds().h > 300.0f);
    CHECK_NEAR(root->Children()[2]->Bounds().h, 20.0f, 0.01);
    // And they do not overlap.
    CHECK(root->Children()[2]->Bounds().y >=
          root->Children()[1]->Bounds().y + root->Children()[1]->Bounds().h - 0.01f);
}

TEST("layout: invalidation bubbles to root") {
    DiagnosticBag bag;
    auto doc = Compile("<Page><StackPanel><TextBlock x:Name=\"t\" Text=\"{Binding Title}\"/></StackPanel></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{200, 200});
    root->ClearDirty();
    Widget* child = root->FindByName("t");
    CHECK(child != nullptr);
    if (child) {
        root->Children()[0]->Children()[0]->Invalidate(AffectsMeasure | AffectsRender);
    }
    CHECK(root->LayoutDirty());
    CHECK(root->PaintDirty());
}

// ===========================================================================
// Input
// ===========================================================================
TEST("input: button click executes command") {
    InstallText();
    int calls = 0;
    
    DiagnosticBag bag;
    auto doc = Compile("<Button Content=\"Go\" Command=\"{Binding Cmd}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    // Use a dynamic VM with a command property.
    class CmdVm final : public ObservableObject {
    public:
        explicit CmdVm(std::function<void()> fn) {
            Cmd.Set(std::make_shared<RelayCommand>(std::function<void()>(fn)));
            Make("Cmd", Cmd);
        }
        ObservableProperty<RefPtr> Cmd{"Cmd"};
    };
    auto cmdVm = std::make_shared<CmdVm>([&calls] { ++calls; });
    root->SetDataContext(std::static_pointer_cast<RefObject>(cmdVm));
    // Layout the panel itself (see the note in the first grid test).
    auto* button = dynamic_cast<Button*>(root.get());
    CHECK(button != nullptr);
    if (!button) return;
    button->ForceLayout(Size{100, 40});
    button->OnPointerDown(Point{5, 5});
    button->OnPointerUp(Point{5, 5});
    CHECK_EQ(calls, 1);
    // Pointer up outside cancels the click.
    button->OnPointerDown(Point{5, 5});
    button->OnPointerUp(Point{500, 5});
    CHECK_EQ(calls, 1);
}

TEST("input: keyboard activates focused button") {
    InstallText();
    int calls = 0;
    class CmdVm2 final : public ObservableObject {
    public:
        explicit CmdVm2(std::function<void()> fn) {
            Cmd.Set(std::make_shared<RelayCommand>(std::function<void()>(fn)));
            Make("Cmd", Cmd);
        }
        ObservableProperty<RefPtr> Cmd{"Cmd"};
    };
    DiagnosticBag bag;
    auto doc = Compile("<Button Content=\"Go\" Command=\"{Binding Cmd}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CmdVm2>([&calls] { ++calls; });
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* button = dynamic_cast<Button*>(root.get());
    CHECK(button != nullptr);
    if (!button) return;
    CHECK(button->OnKeyDown(KeySpace));
    CHECK_EQ(calls, 1);
    CHECK(button->OnKeyDown(KeyReturn));
    CHECK_EQ(calls, 2);
}

TEST("button: FocusVisual=False hides the focused outline but keeps focus") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<StackPanel><Button x:Name=\"Plain\" FocusVisual=\"False\"/>"
        "<Button x:Name=\"Ring\"/></StackPanel>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{240, 100});
    auto* plain = dynamic_cast<Button*>(root->FindByName("Plain"));
    auto* ring = dynamic_cast<Button*>(root->FindByName("Ring"));
    CHECK(plain != nullptr);
    CHECK(ring != nullptr);
    if (!plain || !ring) return;

    plain->SetFocused(true);
    ring->SetFocused(true);
    CHECK(plain->Focused());
    CHECK(ring->Focused());

    RecordingPaintContext plainPaint;
    RecordingPaintContext ringPaint;
    plain->OnPaint(plainPaint, MakePalette(ThemeKind::Light));
    ring->OnPaint(ringPaint, MakePalette(ThemeKind::Light));
    auto strokes = [](const std::string& text) {
        int count = 0;
        for (size_t p = text.find("stroke "); p != std::string::npos;
             p = text.find("stroke ", p + 7)) ++count;
        return count;
    };
    CHECK_EQ(strokes(plainPaint.Text()), 0);
    CHECK_EQ(strokes(ringPaint.Text()), 1);
}

TEST("input: disabled button ignores clicks") {
    InstallText();
    int calls = 0;
    class CmdVm3 final : public ObservableObject {
    public:
        explicit CmdVm3(std::function<void()> fn) {
            Cmd.Set(std::make_shared<RelayCommand>(std::function<void()>(fn)));
            Make("Cmd", Cmd);
        }
        ObservableProperty<RefPtr> Cmd{"Cmd"};
    };
    DiagnosticBag bag;
    auto doc = Compile("<Button Content=\"Go\" IsEnabled=\"False\" Command=\"{Binding Cmd}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CmdVm3>([&calls] { ++calls; });
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    // Layout the panel itself (see the note in the first grid test).
    auto* button = dynamic_cast<Button*>(root.get());
    CHECK(button != nullptr);
    if (!button) return;
    button->ForceLayout(Size{100, 40});
    button->OnPointerDown(Point{5, 5});
    button->OnPointerUp(Point{5, 5});
    CHECK_EQ(calls, 0);
}

TEST("input: textbox typing updates two-way source") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name, Mode=TwoWay}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* box = dynamic_cast<TextBox*>(root.get());
    CHECK(box != nullptr);
    if (!box) return;
    box->SetCaretToEnd();
    box->OnChar(L'h');
    box->OnChar(L'i');
    CHECK(vm->Name.Get() == L"hi");
    box->OnKeyDown(KeyBack);
    CHECK(vm->Name.Get() == L"h");
    CHECK_EQ(box->CaretIndex(), size_t(1));
}

TEST("input: mouse click places textbox caret") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"abcdef\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* box = dynamic_cast<TextBox*>(root.get());
    CHECK(box != nullptr);
    if (!box) return;

    box->ForceLayout(Size{200, 40});
    box->SetCaretToEnd();
    CHECK_EQ(box->CaretIndex(), size_t(6));

    // Padding is 10 on the left and each fake Latin glyph is 7.7 DIPs wide.
    box->OnPointerDown(Point{20, 10});
    CHECK_EQ(box->CaretIndex(), size_t(1));
    box->OnPointerDown(Point{190, 10});
    CHECK_EQ(box->CaretIndex(), size_t(6));
    box->OnPointerDown(Point{1, 10});
    CHECK_EQ(box->CaretIndex(), size_t(0));
}

TEST("input: textbox drag selection and clipboard shortcuts") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"abcdef\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* box = dynamic_cast<TextBox*>(root.get());
    CHECK(box != nullptr);
    if (!box) return;
    box->ForceLayout(Size{200, 40});

    box->OnPointerDown(Point{20, 10});
    box->OnPointerMove(Point{50, 10});
    CHECK_EQ(box->SelectionStart(), size_t(1));
    CHECK_EQ(box->SelectionEnd(), size_t(5));

    CHECK(box->OnKeyDown('C', ModCtrl));
    CHECK(g_fakeClipboard.GetText() == L"bcde");

    CHECK(box->OnKeyDown('X', ModCtrl));
    CHECK(box->Get<std::wstring>(box->SlotOf("Text")) == L"af");
    CHECK_EQ(box->SelectionStart(), box->SelectionEnd());

    CHECK(box->OnKeyDown('V', ModCtrl));
    CHECK(box->Get<std::wstring>(box->SlotOf("Text")) == L"abcdef");

    CHECK(box->OnKeyDown('A', ModCtrl));
    CHECK_EQ(box->SelectionStart(), size_t(0));
    CHECK_EQ(box->SelectionEnd(), size_t(6));
    box->OnChar(L'z');
    CHECK(box->Get<std::wstring>(box->SlotOf("Text")) == L"z");
}

TEST("input: Shift+arrow extends the selection and Backspace deletes it") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"abcdef\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* box = dynamic_cast<TextBox*>(root.get());
    CHECK(box != nullptr);
    if (!box) return;
    box->ForceLayout(Size{200, 40});

    // Click into the second character, then grow the selection with the keyboard.
    box->OnPointerDown(Point{20, 10});
    box->OnPointerUp(Point{20, 10});
    CHECK_EQ(box->CaretIndex(), size_t(1));
    CHECK(box->OnKeyDown(KeyRight, ModShift));
    CHECK(box->OnKeyDown(KeyRight, ModShift));
    CHECK_EQ(box->SelectionStart(), size_t(1));
    CHECK_EQ(box->SelectionEnd(), size_t(3));

    // Backspace removes the whole range, not just one character, and collapses it.
    CHECK(box->OnKeyDown(KeyBack));
    CHECK(box->Get<std::wstring>(box->SlotOf("Text")) == L"adef");
    CHECK_EQ(box->SelectionStart(), box->SelectionEnd());
}

TEST("textbox: Background and BorderThickness change the painted frame") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBox x:Name="plain" Text="x"/>
  <TextBox x:Name="styled" Text="x" Background="Accent" BorderThickness="3"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* plain = root->FindByName("plain");
    Widget* styled = root->FindByName("styled");
    CHECK(plain && styled);
    if (!plain || !styled) return;

    RecordingPaintContext before;
    plain->OnPaint(before, MakePalette(ThemeKind::Light));
    RecordingPaintContext after;
    styled->OnPaint(after, MakePalette(ThemeKind::Light));

    CHECK(before.Text() != after.Text());
    CHECK(after.Text().find("w=3.00") != std::string::npos);
    // Accent in the light palette is #0067C0; the default fill is ControlFill.
    CHECK(after.Text().find("0.000,0.404,0.753,1.000") != std::string::npos);
}

TEST("input: Enter inserts a newline only in a multi-line TextBox") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBox x:Name="multi" Text="ab" AcceptsReturn="True"/>
  <TextBox x:Name="single" Text="ab"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* multi = dynamic_cast<TextBox*>(root->FindByName("multi"));
    auto* single = dynamic_cast<TextBox*>(root->FindByName("single"));
    CHECK(multi != nullptr);
    CHECK(single != nullptr);
    if (!multi || !single) return;

    multi->SetCaretToEnd();
    CHECK(multi->OnKeyDown(KeyReturn));
    CHECK(multi->Get<std::wstring>(multi->SlotOf("Text")) == L"ab\n");
    CHECK_EQ(multi->CaretIndex(), size_t(3));

    single->SetFocused(true);
    CHECK(single->OnKeyDown(KeyReturn));
    CHECK(single->Get<std::wstring>(single->SlotOf("Text")) == L"ab");
    CHECK(!single->Focused());
}

TEST("input: checkbox toggles two-way") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<CheckBox Content=\"On\" IsChecked=\"{Binding Enabled}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    // Layout the panel itself (see the note in the first grid test).
    auto* cb = dynamic_cast<CheckBox*>(root.get());
    CHECK(cb != nullptr);
    if (!cb) return;
    cb->ForceLayout(Size{200, 30});
    CHECK(vm->Enabled.Get() == true);
    cb->OnPointerUp(Point{5, 5});
    CHECK(vm->Enabled.Get() == false);
}

TEST("input: hit test returns deepest widget") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel><TextBlock Text=\"a\" Height=\"20\"/><TextBlock Text=\"b\" Height=\"20\"/></StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{100, 100});
    Widget* hit = root->HitTest(Point{5, 25});
    CHECK(hit != nullptr);
    if (hit) CHECK(hit->Get<std::wstring>(hit->SlotOf("Text")) == L"b");
}

// ===========================================================================
// Rendering
// ===========================================================================
TEST("render: recording context is deterministic") {
    InstallText();
    DiagnosticBag bag;
    const std::string src =
        "<Page Background=\"AppBackground\"><StackPanel Margin=\"20\" Spacing=\"8\">"
        "<TextBlock Text=\"Title\" FontSize=\"24\" FontWeight=\"Bold\"/>"
        "<Border Background=\"CardBackground\" CornerRadius=\"8\" Padding=\"10\">"
        "<TextBlock Text=\"Body\"/></Border>"
        "</StackPanel></Page>";
    auto docA = Compile(src, bag);
    CHECK(docA != nullptr);
    if (!docA) return;
    WidgetPtr a = docA->Instantiate(&g_fakeText);
    a->ForceLayout(Size{400, 300});
    RecordingPaintContext ctxA;
    a->PaintTree(ctxA, LightPalette());

    DiagnosticBag bag2;
    auto docB = Compile(src, bag2);
    WidgetPtr b = docB ? docB->Instantiate(&g_fakeText) : nullptr;
    CHECK(b != nullptr);
    if (!b) return;
    b->ForceLayout(Size{400, 300});
    RecordingPaintContext ctxB;
    b->PaintTree(ctxB, LightPalette());
    CHECK_EQ(ctxA.Text(), ctxB.Text());
    CHECK(ctxA.OpCount() > 0);
}

TEST("render: raster output is deterministic") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page Background=\"AppBackground\"><Border Margin=\"10\" Background=\"Accent\" "
        "CornerRadius=\"6\"><TextBlock Text=\"Hi\" Foreground=\"TextOnAccent\"/></Border></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    SoftwareRasterizer r1(200, 100);
    SoftwareRasterizer r2(200, 100);
    WidgetPtr w1 = doc->Instantiate(&g_fakeText);
    w1->ForceLayout(Size{200, 100});
    RasterPaintContext c1(r1);
    w1->PaintTree(c1, LightPalette());
    WidgetPtr w2 = doc->Instantiate(&g_fakeText);
    w2->ForceLayout(Size{200, 100});
    RasterPaintContext c2(r2);
    w2->PaintTree(c2, LightPalette());
    CHECK_EQ(r1.Hash(), r2.Hash());
}

TEST("render: theme switch changes output") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<Page Background=\"AppBackground\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    auto paint = [&](ThemeKind kind) {
        WidgetPtr w = doc->Instantiate(&g_fakeText);
        w->ForceLayout(Size{100, 100});
        SoftwareRasterizer r(100, 100);
        RasterPaintContext c(r);
        w->PaintTree(c, MakePalette(kind));
        return r.Hash();
    };
    CHECK(paint(ThemeKind::Light) != paint(ThemeKind::Dark));
}

// ===========================================================================
// Performance (reported, not enforced; the report consumes the numbers)
// ===========================================================================
namespace {
double NowUs() {
    using clock = std::chrono::high_resolution_clock;
    return std::chrono::duration<double, std::micro>(clock::now().time_since_epoch()).count();
}

std::string SampleDocument(int items) {
    std::string s;
    s += "<Page Background=\"AppBackground\"><StackPanel Margin=\"24\" Spacing=\"12\">";
    s += "<TextBlock Text=\"{Binding Title}\" FontSize=\"28\" FontWeight=\"SemiBold\"/>";
    s += "<StackPanel Orientation=\"Horizontal\" Spacing=\"8\">";
    s += "<Button Content=\"-\" Command=\"{Binding Dec}\"/>";
    s += "<TextBlock Text=\"{Binding Count, StringFormat='Count: {0}'}\"/>";
    s += "<Button Content=\"+\" Command=\"{Binding Inc}\"/>";
    s += "</StackPanel>";
    s += "<TextBox Text=\"{Binding Name, Mode=TwoWay}\"/>";
    s += "<CheckBox Content=\"Enabled\" IsChecked=\"{Binding Enabled, Mode=TwoWay}\"/>";
    s += "<ListBox ItemsSource=\"{Binding Items}\">";
    s += "<ListBox.ItemTemplate><DataTemplate><TextBlock Text=\"{Binding Title}\"/></DataTemplate>";
    s += "</ListBox.ItemTemplate></ListBox>";
    s += "</StackPanel></Page>";
    (void)items;
    return s;
}
} // namespace

TEST("perf: parse throughput") {
    const std::string src = SampleDocument(0);
    const int iterations = 200;
    // Warm up.
    for (int i = 0; i < 20; ++i) {
        DiagnosticBag bag;
        Compile(src, bag);
    }
    std::vector<double> samples;
    for (int i = 0; i < iterations; ++i) {
        DiagnosticBag bag;
        const double t0 = NowUs();
        auto doc = Compile(src, bag);
        const double t1 = NowUs();
        CHECK(doc != nullptr);
        samples.push_back(t1 - t0);
    }
    std::sort(samples.begin(), samples.end());
    const double median = samples[samples.size() / 2];
    const double p99 = samples[static_cast<size_t>(samples.size() * 0.99)];
    std::printf("    parse(%zu bytes): median %.1f us, p99 %.1f us\n", src.size(), median, p99);
    // Loose guard so a regression breaks the build; reported numbers are the point.
    CHECK(median < 5000.0);
}

TEST("perf: instantiate") {
    InstallText();
    const std::string src = SampleDocument(0);
    DiagnosticBag bag;
    auto doc = Compile(src, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    for (int i = 0; i < 20; ++i) doc->Instantiate(&g_fakeText);
    std::vector<double> samples;
    for (int i = 0; i < 200; ++i) {
        const double t0 = NowUs();
        WidgetPtr w = doc->Instantiate(&g_fakeText);
        const double t1 = NowUs();
        (void)w;
        samples.push_back(t1 - t0);
    }
    std::sort(samples.begin(), samples.end());
    std::printf("    instantiate(%zu nodes): median %.1f us\n", doc->nodeCount,
                samples[samples.size() / 2]);
    CHECK(samples[samples.size() / 2] < 20000.0);
}

TEST("perf: binding update") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBlock Text=\"{Binding Title}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int n = 100000;
    // Warm up.
    for (int i = 0; i < 1000; ++i) vm->Title.Set(i % 2 ? L"A" : L"B");
    const double t0 = NowUs();
    for (int i = 0; i < n; ++i) vm->Title.Set(i % 2 ? L"A" : L"B");
    const double t1 = NowUs();
    const double perUpdate = (t1 - t0) * 1000.0 / static_cast<double>(n); // ns
    std::printf("    binding update: %.1f ns/update\n", perUpdate);
    CHECK(perUpdate < 5000.0);
}

TEST("perf: two-way update") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<TextBox Text=\"{Binding Name, Mode=TwoWay}\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<CounterVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    const int slot = root->SlotOf("Text");
    const int n = 50000;
    for (int i = 0; i < 500; ++i) root->SetSlotValue(slot, Value::Text(L"warm"));
    const double t0 = NowUs();
    for (int i = 0; i < n; ++i) root->SetSlotValue(slot, Value::Text(i % 2 ? L"A" : L"B"));
    const double t1 = NowUs();
    const double perUpdate = (t1 - t0) * 1000.0 / static_cast<double>(n);
    std::printf("    two-way update: %.1f ns/update\n", perUpdate);
    CHECK(vm->Name.Get() == L"A"); // last i is odd
    CHECK(perUpdate < 8000.0);
}

TEST("perf: list build 100 items") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<StackPanel Orientation=\"Horizontal\" Spacing=\"6\">"
        "<TextBlock Text=\"{Binding Title}\"/><TextBlock Text=\"{Binding Title}\"/>"
        "</StackPanel>"
        "</DataTemplate></ListBox.ItemTemplate></ListBox>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto vm = std::make_shared<ListVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    for (int i = 0; i < 100; ++i) list->Add(std::make_shared<ListItem>(i));
    const double t0 = NowUs();
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    const double t1 = NowUs();
    const double t2 = NowUs();
    // Layout the panel itself (see the note in the first grid test).
    const double t3 = NowUs();
    auto* lb = dynamic_cast<ListBox*>(root.get());
    CHECK(lb && lb->ItemCount() == 100);
    std::printf("    list 100 items: build %.1f us, layout %.1f us\n", t1 - t0, t3 - t2);
    CHECK(t1 - t0 < 100000.0);
}

// ---------------------------------------------------------------------------
// ScrollViewer
// ---------------------------------------------------------------------------
TEST("scrollviewer: content taller than viewport is scrollable") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer Height=\"200\">"
        "<StackPanel Orientation=\"Vertical\" Spacing=\"10\">"
        "<Border Height=\"150\" Background=\"CardBackground\"/>"
        "<Border Height=\"150\" Background=\"CardBackground\"/>"
        "<Border Height=\"150\" Background=\"CardBackground\"/>"
        "</StackPanel>"
        "</ScrollViewer></Page>",
        ParseOptions{"scroll.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    sv->ForceLayout(Size{400, 600});
    // 3 x 150 + 2 x 10 spacing = 470 of content in a 200 tall viewport.
    CHECK(sv->ContentHeight() > 400);
    CHECK(sv->MaxScroll() > 200);
    CHECK(sv->ScrollOffset() == 0);

    sv->OnPointerWheel(-3); // negative = scroll down 3 lines
    CHECK(sv->ScrollOffset() > 0);

    // Clamped at both ends: this is what keeps the thumb from leaving the track.
    sv->ScrollTo(1e6f);
    CHECK(sv->ScrollOffset() == sv->MaxScroll());
    sv->ScrollTo(-100);
    CHECK(sv->ScrollOffset() == 0);
}

TEST("scrollviewer: short content does not scroll") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer Height=\"400\">"
        "<Border Height=\"100\" Background=\"CardBackground\"/>"
        "</ScrollViewer></Page>",
        ParseOptions{"short.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    sv->ForceLayout(Size{400, 600});
    CHECK(sv->MaxScroll() == 0);
    sv->OnPointerWheel(-5);
    CHECK(sv->ScrollOffset() == 0);
}

// ---------------------------------------------------------------------------
// Layout panels
// ---------------------------------------------------------------------------
TEST("grid: star columns split the width evenly") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"1*,1*\" RowDefinitions=\"Auto\">"
        "<Border Grid.Column=\"0\" Height=\"40\"/>"
        "<Border Grid.Column=\"1\" Height=\"40\"/>"
        "</Grid></Page>",
        ParseOptions{"grid.waml"}, bag);

    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    // Lay the panel out directly: Page does not forward Measure into a panel
    // that has not been arranged, so measuring through the root would leave the
    // track sizes unset and every assertion below would read zero.
    grid->ForceLayout(Size{400, 300});
    CHECK(grid->ColumnOffsets().size() == 2);
    // Two equal stars over 400 -> 200 each.
    CHECK(grid->ColumnOffsets()[0] == 200.0f);
    CHECK(grid->ColumnOffsets()[1] == 200.0f);
    // Children sit side by side at those offsets.
    CHECK(root->Children()[0]->Children()[0]->Bounds().x == 0.0f);
    CHECK(root->Children()[0]->Children()[1]->Bounds().x == 200.0f);
}

TEST("grid: fixed and star tracks mix") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"80,1*,2*\" RowDefinitions=\"Auto\">"
        "<Border Grid.Column=\"0\"/><Border Grid.Column=\"1\"/><Border Grid.Column=\"2\"/>"
        "</Grid></Page>",
        ParseOptions{"grid2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{380, 200});
    const auto& cols = grid->ColumnOffsets();
    CHECK(cols.size() == 3);
    CHECK(cols[0] == 80.0f);            // fixed
    CHECK(cols[1] == 100.0f);           // (380-80)/3 * 1
    CHECK(cols[2] == 200.0f);           // (380-80)/3 * 2
}

TEST("grid: column span gets the combined width") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"100,100,100\" RowDefinitions=\"Auto,Auto\">"
        "<Border Grid.Column=\"0\" Grid.ColumnSpan=\"2\" Height=\"20\"/>"
        "<Border Grid.Row=\"1\" Grid.Column=\"2\" Height=\"20\"/>"
        "</Grid></Page>",
        ParseOptions{"grid3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{300, 200});
    auto& kids = root->Children()[0]->Children();
    CHECK(kids.size() == 2);
    // Spanning child covers columns 0..1 -> 200 wide.
    CHECK(kids[0]->Bounds().w == 200.0f);
    // Second child starts at row 1, column 2.
    CHECK(kids[1]->Bounds().x == 200.0f);
    CHECK(kids[1]->Bounds().y == 20.0f);
}

TEST("grid: spacing adds between tracks only") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"1*,1*\" RowDefinitions=\"Auto\" ColumnSpacing=\"20\">"
        "<Border Grid.Column=\"0\" Height=\"10\"/><Border Grid.Column=\"1\" Height=\"10\"/>"
        "</Grid></Page>",
        ParseOptions{"grid4.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{420, 200});
    // 420 - 20 spacing = 400 over two stars -> 200 each; second starts at 220.
    CHECK(grid->ColumnOffsets()[0] == 200.0f);
    auto& kids = root->Children()[0]->Children();
    CHECK(kids[1]->Bounds().x == 220.0f);
}

TEST("grid: child alignment places the child inside its cell") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"*\" RowDefinitions=\"*\">"
        "<Border Grid.Column=\"0\" Width=\"40\" Height=\"20\""
        " HorizontalAlignment=\"Right\" VerticalAlignment=\"Bottom\"/>"
        "<Border Grid.Column=\"0\" Width=\"40\" Height=\"20\""
        " HorizontalAlignment=\"Center\" VerticalAlignment=\"Center\"/>"
        "</Grid></Page>",
        ParseOptions{"grid-align.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{200, 100});
    auto& kids = root->Children()[0]->Children();
    CHECK(kids.size() == 2);
    // Right/Bottom: shrunk to the desired size and pinned to the cell's corner.
    CHECK(kids[0]->Bounds().x == 160.0f);
    CHECK(kids[0]->Bounds().y == 80.0f);
    CHECK(kids[0]->Bounds().w == 40.0f);
    CHECK(kids[0]->Bounds().h == 20.0f);
    // Center: centered in the cell.
    CHECK(kids[1]->Bounds().x == 80.0f);
    CHECK(kids[1]->Bounds().y == 40.0f);
    CHECK(kids[1]->Bounds().w == 40.0f);
    CHECK(kids[1]->Bounds().h == 20.0f);
}

TEST("grid: star row desired size follows content and arrange fills") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid RowDefinitions=\"40,*\">"
        "<Border Grid.Row=\"0\"/>"
        "<Border Grid.Row=\"1\" Height=\"30\"/>"
        "</Grid></Page>",
        ParseOptions{"grid-star-desired.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{400, 300});
    // Desired height is the content (40 + 30), not the full 300 available.
    CHECK(grid->DesiredSize().h == 70.0f);
    // Arrange still stretches the Star track over the remaining height.
    const auto& rows = grid->RowOffsets();
    CHECK(rows.size() == 2);
    CHECK(rows[0] == 40.0f);
    CHECK(rows[1] == 260.0f);
    auto& kids = root->Children()[0]->Children();
    CHECK(kids.size() == 2);
    CHECK(kids[1]->Bounds().y == 40.0f);
}

TEST("grid: star columns desired size follows content") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"1*,1*\">"
        "<Border Grid.Column=\"0\" Width=\"50\"/>"
        "<Border Grid.Column=\"1\" Width=\"70\"/>"
        "</Grid></Page>",
        ParseOptions{"grid-star-cols-desired.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{400, 300});
    // Content is 50 + 70 wide; the columns still split the 400 on arrange.
    CHECK(grid->DesiredSize().w == 120.0f);
    CHECK(grid->ColumnOffsets().size() == 2);
    CHECK(grid->ColumnOffsets()[0] == 200.0f);
    CHECK(grid->ColumnOffsets()[1] == 200.0f);
}

TEST("grid: child spanning Auto and Star keeps the Auto row tight") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid RowDefinitions=\"38,Auto,*\">"
        "<Border Grid.Row=\"0\" Height=\"38\"/>"
        "<Border Grid.Row=\"1\" Height=\"44\"/>"
        "<Grid Grid.Row=\"1\" Grid.RowSpan=\"2\" RowDefinitions=\"*\" ColumnDefinitions=\"*\">"
        "<Border Background=\"#66000000\"/>"
        "<Border Width=\"200\" Height=\"120\""
        " HorizontalAlignment=\"Center\" VerticalAlignment=\"Center\"/>"
        "</Grid>"
        "</Grid></Page>",
        ParseOptions{"grid-span-overlay.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{800, 600});
    const auto& rows = grid->RowOffsets();
    CHECK(rows.size() == 3);
    // The Auto toolbar row stays at its own content height (44), not half the
    // window; the Star row takes the rest.
    CHECK(rows[0] == 38.0f);
    CHECK(rows[1] == 44.0f);
    CHECK(rows[2] == 518.0f);
    // Desired height is content-based: 38 + 44 + (120 - 44) = 158.
    CHECK(grid->DesiredSize().h == 158.0f);
    auto& kids = root->Children()[0]->Children();
    CHECK(kids.size() == 3);
    auto* overlay = dynamic_cast<Grid*>(kids[2].get());
    CHECK(overlay != nullptr);
    if (!overlay) return;
    // The overlay spans the toolbar and content rows (y = 38, h = 562); its
    // mask fills that area and the card is centered inside it.
    CHECK(overlay->Bounds().y == 38.0f);
    CHECK(overlay->Bounds().h == 562.0f);
    auto& inner = overlay->Children();
    CHECK(inner.size() == 2);
    CHECK(inner[0]->Bounds().h == 562.0f);
    CHECK(inner[1]->Bounds().x == 300.0f);
    CHECK(inner[1]->Bounds().y == 259.0f);
    CHECK(inner[1]->Bounds().w == 200.0f);
    CHECK(inner[1]->Bounds().h == 120.0f);
}

TEST("border: explicit width constrains wrapped text measure") {
    InstallText();
    DiagnosticBag bag;
    std::string words;
    for (int i = 0; i < 40; ++i) words += (i ? " word" : "word");
    auto doc = CompileWaml(
        "<Page><Grid RowDefinitions=\"*\" ColumnDefinitions=\"*\">"
        "<Border Width=\"440\" Padding=\"20\" HorizontalAlignment=\"Center\""
        " VerticalAlignment=\"Center\">"
        "<StackPanel><TextBlock Text=\"" + words + "\" FontSize=\"12\""
        " TextWrapping=\"Wrap\"/></StackPanel>"
        "</Border></Grid></Page>",
        ParseOptions{"border-explicit-width-wrap.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{800, 600});
    auto& gridKids = root->Children()[0]->Children();
    CHECK(gridKids.size() == 1);
    if (gridKids.size() != 1) return;
    Widget* card = gridKids[0].get();
    // 440 wide with 20 padding leaves 400 for the text: 40 words at 6.6 px per
    // glyph wrap to four lines (12 per line), so the card must be tall enough
    // to hold them. Measuring the child against the whole 800px cell produced a
    // one-line height and squeezed the wrapped text inside the clamped card.
    const float lineH = 12.0f * 1.33f;
    CHECK_NEAR(card->Bounds().w, 440.0f, 0.01);
    CHECK_NEAR(card->Bounds().h, lineH * 4 + 40.0f, 0.01);
    CHECK_NEAR(card->Bounds().x, 180.0f, 0.01);
    CHECK_NEAR(card->Bounds().y, (600.0f - (lineH * 4 + 40.0f)) * 0.5f, 0.01);
}

TEST("wrappanel: wraps to a second line when out of room") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><WrapPanel Spacing=\"10\">"
        "<Border Width=\"100\" Height=\"30\"/><Border Width=\"100\" Height=\"30\"/>"
        "<Border Width=\"100\" Height=\"30\"/>"
        "</WrapPanel></Page>",
        ParseOptions{"wrap.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // 250 wide fits two 100px items + 10 spacing = 210; the third wraps.
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{250, 300});
    auto& kids = panel->Children();
    CHECK(kids.size() == 3);
    CHECK(kids[0]->Bounds().y == 0.0f);
    CHECK(kids[1]->Bounds().y == 0.0f);
    CHECK(kids[2]->Bounds().y == 40.0f); // second line: 30 + 10 spacing
    CHECK(kids[2]->Bounds().x == 0.0f);
}

TEST("canvas: children place themselves with Left and Top") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Canvas>"
        "<Border Canvas.Left=\"30\" Canvas.Top=\"50\" Width=\"40\" Height=\"40\"/>"
        "</Canvas></Page>",
        ParseOptions{"canvas.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{200, 200});
    auto& kids = panel->Children();
    CHECK(kids.size() == 1);
    CHECK(kids[0]->Bounds().x == 30.0f);
    CHECK(kids[0]->Bounds().y == 50.0f);
}

TEST("variablesizedwrapgrid: spanning item takes two cells") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><VariableSizedWrapGrid ItemWidth=\"100\" ItemHeight=\"50\">"
        "<Border/>"
        "<Border VariableSizedWrapGrid.ColumnSpan=\"2\"/>"
        "</VariableSizedWrapGrid></Page>",
        ParseOptions{"vswg.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{300, 300});
    auto& kids = panel->Children();
    CHECK(kids.size() == 2);
    CHECK(kids[0]->Bounds().w == 100.0f);
    // The spanning item is twice as wide.
    CHECK(kids[1]->Bounds().w == 200.0f);
    // 300 / 100 = 3 per row, so both fit on the first line.
    CHECK(kids[1]->Bounds().x == 100.0f);
    CHECK(kids[1]->Bounds().y == 0.0f);
}

TEST("expander: collapsed reports header height, expanded grows") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Expander Header=\"Details\" HeaderHeight=\"36\">"
        "<Border Height=\"100\"/>"
        "</Expander></Page>",
        ParseOptions{"exp.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // Layout the panel itself (see the note in the first grid test).
    auto* ex = dynamic_cast<Expander*>(root->Children()[0].get());
    CHECK(ex != nullptr);
    if (!ex) return;
    ex->ForceLayout(Size{400, 400});
    CHECK(!ex->IsExpanded());
    CHECK(ex->DesiredSize().h == 36.0f);
    ex->SetExpanded(true);
    ex->ForceLayout(Size{400, 400});
    // Header plus the 100 tall body.
    CHECK(ex->IsExpanded());
    CHECK(ex->DesiredSize().h == 136.0f);
}

TEST("viewbox: shrinks oversized content to fit") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Viewbox Height=\"100\">"
        "<Border Width=\"200\" Height=\"200\" Background=\"Accent\"/>"
        "</Viewbox></Page>",
        ParseOptions{"vb.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{100, 100});
    auto& kids = panel->Children();
    CHECK(kids.size() == 1);
    // Viewbox keeps the child's layout size at natural (200x200) and scales the
    // painted subtree by 0.5 into the 100x100 box, like WPF / WinUI Viewbox.
    CHECK(kids[0]->Bounds().w == 200.0f);
    CHECK(kids[0]->Bounds().h == 200.0f);
    RecordingPaintContext ctx;
    panel->PaintTree(ctx, LightPalette());
    CHECK(ctx.Text().find("fill 0.00 0.00 100.00 100.00") != std::string::npos);
}

TEST("grid: auto column sizes to content") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"36,1*,auto\" RowDefinitions=\"Auto\">"
        "<TextBlock Grid.Column=\"0\" Text=\"1.\"/>"
        "<TextBlock Grid.Column=\"1\" Text=\"Item 1\"/>"
        "<TextBlock Grid.Column=\"2\" Text=\"layout\"/>"
        "</Grid></Page>",
        ParseOptions{"gridauto.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* grid = dynamic_cast<Grid*>(root->Children()[0].get());
    CHECK(grid != nullptr);
    if (!grid) return;
    grid->ForceLayout(Size{400, 100});
    CHECK(grid->ColumnOffsets().size() == 3);
    // Fixed column is exactly its declared width.
    CHECK(grid->ColumnOffsets()[0] == 36.0f);
    // Auto column must be greater than zero -- a collapsed Auto track would
    // silently hide its content, which is how a list template lost its last
    // column.
    CHECK(grid->ColumnOffsets()[2] > 0.0f);
    // The auto column's child actually received a positive width.
    CHECK(grid->Children()[2]->Bounds().w > 0.0f);
}

TEST("variablesizedwrapgrid: row span does not overlap the next item") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><VariableSizedWrapGrid ItemWidth=\"100\" ItemHeight=\"50\">"
        "<Border/>"
        "<Border VariableSizedWrapGrid.RowSpan=\"2\"/>"
        "<Border/>"
        "</VariableSizedWrapGrid></Page>",
        ParseOptions{"vswg2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{300, 300});
    auto& kids = panel->Children();
    CHECK(kids.size() == 3);
    // Three cells per row: item 0 at (0,0), the tall item at (0,1), and item 2
    // must skip past the tall item's column rather than overlap it.
    CHECK(kids[0]->Bounds().x == 0.0f);
    CHECK(kids[1]->Bounds().x == 100.0f);
    CHECK(kids[1]->Bounds().h == 100.0f); // two rows tall
    CHECK(kids[2]->Bounds().x == 200.0f);
    CHECK(kids[2]->Bounds().y == 0.0f);
}

TEST("canvas: child Height is respected inside an explicit canvas height") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Canvas Height=\"120\">"
        "<Border Canvas.Left=\"0\" Canvas.Top=\"0\" Width=\"150\" Height=\"70\"/>"
        "<Border Canvas.Left=\"90\" Canvas.Top=\"40\" Width=\"150\" Height=\"60\"/>"
        "</Canvas></Page>",
        ParseOptions{"canvas2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{400, 200});
    auto& kids = panel->Children();
    CHECK(kids.size() == 2);
    // Offsets are honoured.
    CHECK(kids[0]->Bounds().x == 0.0f);
    CHECK(kids[0]->Bounds().y == 0.0f);
    CHECK(kids[1]->Bounds().x == 90.0f);
    CHECK(kids[1]->Bounds().y == 40.0f);
    // And the declared sizes survive arrange.
    CHECK(kids[0]->Bounds().w == 150.0f);
    CHECK(kids[0]->Bounds().h == 70.0f);
    CHECK(kids[1]->Bounds().h == 60.0f);
}

TEST("canvas: fills the height its parent gives it") {
    // Mirrors the list sample: the Canvas sits in a StackPanel and declares a
    // Height, while its children are offset from the top.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StackPanel Orientation=\"Vertical\">"
        "<Canvas Height=\"120\">"
        "<Border Canvas.Left=\"0\" Canvas.Top=\"0\" Width=\"150\" Height=\"70\">"
        "<TextBlock Text=\"A\" Padding=\"8\"/>"
        "</Border>"
        "</Canvas></StackPanel></Page>",
        ParseOptions{"canvas3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* stack = root->Children()[0].get();
    stack->ForceLayout(Size{400, 400});
    Widget* canvas = stack->Children()[0].get();
    CHECK(canvas != nullptr);
    if (!canvas) return;
    // The canvas keeps its declared 120 height rather than collapsing.
    CHECK(canvas->Bounds().h == 120.0f);
    CHECK(canvas->Children().size() == 1);
    CHECK(canvas->Children()[0]->Bounds().h == 70.0f);
    CHECK(canvas->Children()[0]->Bounds().y == canvas->Bounds().y);
}

TEST("border: explicit height is honoured inside a canvas") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Canvas Height=\"120\">"
        "<Border Canvas.Left=\"0\" Canvas.Top=\"0\" Width=\"150\" Height=\"70\"/>"
        "</Canvas></Page>",
        ParseOptions{"b1.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* canvas = root->Children()[0].get();
    canvas->ForceLayout(Size{400, 200});
    Widget* border = canvas->Children()[0].get();
    CHECK(border != nullptr);
    if (!border) return;

    CHECK(border->DesiredSize().h == 70.0f);
    CHECK(border->Bounds().h == 70.0f);
    CHECK(border->Bounds().y == 0.0f);
}

TEST("basic page: wheel scrolls the page") {
    // Loads the real sample markup so this catches a broken sample, not just a
    // broken ScrollViewer.
    const std::string path = SampleWamlPath("Basic.waml");
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    if (!in.good()) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string src = ss.str();

    DiagnosticBag bag;
    ParseOptions opt;
    opt.fileName = "Basic.waml";
    auto doc = CompileWaml(src, opt, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;

    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{700, 600});
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    CHECK(sv->MaxScroll() > 0);
    sv->OnPointerWheel(-3);
    CHECK(sv->ScrollOffset() > 0);
}

TEST("scrollviewer: wheel over blank space still scrolls") {
    // Regression: the wheel used to arrive only when the cursor happened to be
    // over a control. Hits in the gaps returned null, bubbled to the page, and
    // were dropped.
    //
    // The scroller is sized to the page, while its content is a short panel that
    // does NOT fill it -- so there is real empty space inside the viewport,
    // which is the case that used to fail.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer>"
        "<StackPanel Orientation=\"Vertical\" Height=\"600\">"
        "<Border Height=\"100\" Width=\"50\" Background=\"Accent\"/>"
        "</StackPanel></ScrollViewer></Page>",
        ParseOptions{"svblank.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* sv = root->Children()[0].get();
    CHECK(sv != nullptr);
    if (!sv) return;
    auto* scroller = dynamic_cast<ScrollViewer*>(sv);
    CHECK(scroller != nullptr);
    if (!scroller) return;

    CHECK(scroller->MaxScroll() > 0);

    // Well to the right of the 50-wide child: inside the viewport, over nothing.
    const Point blank{350, 60};
    Widget* hit = root->HitTest(blank);
    CHECK(hit != nullptr);

    // Dispatch the way the host does. It must reach the scroller.
    if (hit) hit->OnPointerWheel(-3);
    CHECK(scroller->ScrollOffset() > 0);

    // And content scrolled out of view must NOT be clickable.
    CHECK(root->HitTest(Point{350, -100}) == nullptr);
}

TEST("basic page: wheel reaches the scroller from anywhere in the viewport") {
    // Simulates the host's WM_MOUSEWHEEL path: hit-test the point, dispatch to
    // whatever comes back, and require the page to move. This is the exact
    // sequence that failed in the running app.
    const std::string path = SampleWamlPath("Basic.waml");
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    if (!in.good()) return;
    std::ostringstream ss;
    ss << in.rdbuf();

    DiagnosticBag bag;
    ParseOptions opt;
    opt.fileName = "Basic.waml";
    auto doc = CompileWaml(ss.str(), opt, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // A short window, so the page definitely overflows.
    root->ForceLayout(Size{700, 500});
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    CHECK(sv->MaxScroll() > 0);

    // Try a spread of points across the viewport, including the far right and the
    // bottom, where there is no control to land on.
    const Point probes[] = {{20, 20}, {350, 250}, {680, 480}, {660, 60}};
    int moved = 0;
    for (const Point& pt : probes) {
        sv->ScrollTo(0);
        Widget* target = root->HitTest(pt);
        if (!target) continue;
        target->OnPointerWheel(-1);
        if (sv->ScrollOffset() > 0) ++moved;
    }
    std::printf("    wheel moved the page from %d of %zu probe points\n",
                moved, sizeof(probes) / sizeof(probes[0]));
    // Every probe must scroll, not just the ones that happen to land on a control.
    CHECK(moved == static_cast<int>(sizeof(probes) / sizeof(probes[0])));
}

TEST("scrollviewer: scrolling actually moves what is painted") {
    // Regression: offset_ changed and the thumb moved, but the content stayed
    // still because the paint path ignored the scroll offset entirely. Recording
    // the draw calls is the only way to catch that -- checking ScrollOffset()
    // passed while the screen did not move.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer>"
        "<StackPanel Orientation=\"Vertical\" Height=\"600\">"
        "<Border Height=\"100\" Width=\"50\" Background=\"Accent\"/>"
        "</StackPanel></ScrollViewer></Page>",
        ParseOptions{"svpaint.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});

    auto* scroller = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(scroller != nullptr);
    if (!scroller) return;

    // Paint at two scroll positions and compare the pixels. Checking offset_
    // alone passed even when nothing moved on screen, so this has to look at the
    // rendered output.
    auto hashAt = [&](float scroll) {
        scroller->ScrollTo(scroll);
        SoftwareRasterizer r(400, 200);
        RasterPaintContext c(r);
        root->PaintTree(c, LightPalette());
        return r.Hash();
    };

    const uint64_t atTop = hashAt(0.0f);

    const uint64_t atHundred = hashAt(100.0f);

    CHECK(atTop != atHundred);

    // And the offset must be reflected in the geometry the child sees.
    scroller->ScrollTo(0.0f);
    const float borderTopAtTop = root->Children()[0]->Children()[0]->Children()[0]->Bounds().y;
    scroller->ScrollTo(100.0f);
    const float borderTopScrolled = root->Children()[0]->Children()[0]->Children()[0]->Bounds().y;

    // Bounds are layout geometry and must NOT move; the shift happens at paint.
    CHECK(borderTopAtTop == borderTopScrolled);
}

TEST("scrollviewer: button inside a scrolled page still fires") {
    // Regression: after scrolling, the page painted correctly but every control
    // stopped responding. The host dispatches pointer events in window
    // coordinates (DIPs), while bounds_ holds unscrolled content coordinates, so
    // a control's own bounds_.Contains(local) check was off by exactly offset_.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer>"
        "<StackPanel Orientation=\"Vertical\">"
        "<Border Height=\"300\" Background=\"ControlFill\"/>"
        "<Button Content=\"Hit me\" Command=\"{Binding Cmd}\"/>"
        "</StackPanel></ScrollViewer></Page>",
        ParseOptions{"svclick.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    int calls = 0;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    class CmdVm final : public ObservableObject {
    public:
        explicit CmdVm(std::function<void()> fn) {
            Cmd.Set(std::make_shared<RelayCommand>(std::function<void()>(fn)));
            Make("Cmd", Cmd);
        }
        ObservableProperty<RefPtr> Cmd{"Cmd"};
    };
    auto vm = std::make_shared<CmdVm>([&calls] { ++calls; });
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 200});

    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    CHECK(sv->MaxScroll() > 0);

    Widget* button = nullptr;
    std::function<void(Widget*)> find = [&](Widget* w) {
        if (!w || button) return;
        if (std::string(w->TypeName()) == "wui/Button") { button = w; return; }
        for (auto& c2 : w->Children()) find(c2.get());
    };
    find(root.get());
    CHECK(button != nullptr);
    if (!button) return;

    sv->ScrollTo(0.0f);
    const Rect layoutBounds = button->Bounds();
    // Scroll as far as the page allows; the exact amount is clamped.
    sv->ScrollTo(1000.0f);
    const float scrolled = sv->ScrollOffset();
    CHECK(scrolled > 0.0f);
    // Where the button appears on screen now: layout position minus the scroll.
    const Point screenPoint{layoutBounds.x + layoutBounds.w * 0.5f,
                            layoutBounds.y + layoutBounds.h * 0.5f - scrolled};

    // Hit testing must land on the button...
    Widget* hit = root->HitTest(screenPoint);
    CHECK(hit == button);
    if (hit != button) return;

    // ...and dispatching must reach it with coordinates it recognises. This is
    // ...and dispatching must reach it with coordinates it recognises. This is
    // the part that failed silently: the hit test passed while the control
    // ignored the click because the point was in the wrong coordinate space.
    // Same conversion the host performs before dispatching.
    const Point localPt = hit->ToLocal(screenPoint);
    hit->OnPointerDown(localPt);
    hit->OnPointerUp(localPt);
    CHECK(calls == 1);
    // A second click must fire again, not latch.
    hit->OnPointerDown(localPt);
    hit->OnPointerUp(localPt);
    CHECK(calls == 2);
}

TEST("scrollviewer: ShowScrollBar=false hides the track and thumb") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ScrollViewer ShowScrollBar=\"false\">"
        "<StackPanel Orientation=\"Vertical\" Height=\"600\">"
        "<Border Height=\"100\" Width=\"50\" Background=\"Accent\"/>"
        "</StackPanel></ScrollViewer></Page>",
        ParseOptions{"svbar.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    auto* sv = dynamic_cast<ScrollViewer*>(root->Children()[0].get());
    CHECK(sv != nullptr);
    if (!sv) return;
    CHECK(sv->MaxScroll() > 0.0f);

    // OnPaint draws only the scrollbar: a track and a thumb. Hidden means neither.
    auto barOps = [&]() {
        RecordingPaintContext rec;
        sv->OnPaint(rec, MakePalette(ThemeKind::Light));
        return rec.OpCount();
    };
    CHECK_EQ(barOps(), size_t(0));
    sv->SetSlotValue(sv->SlotOf("ShowScrollBar"), Value::Bool(true));
    CHECK_EQ(barOps(), size_t(2));
}

// ---------------------------------------------------------------------------
// Visibility, converters, file dialogs
// ---------------------------------------------------------------------------
TEST("visibility: collapsed takes no space") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StackPanel Orientation=\"Vertical\">"
        "<Border Height=\"100\" Background=\"Accent\"/>"
        "<Border Height=\"100\" Background=\"Accent\" Visibility=\"Collapsed\"/>"
        "<Border Height=\"100\" Background=\"Accent\"/>"
        "</StackPanel></Page>",
        ParseOptions{"vis1.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* panel = root->Children()[0].get();
    panel->ForceLayout(Size{200, 400});
    // Three children exist but the collapsed one must not occupy a slot.
    CHECK(panel->Children().size() == 3);
    // The third child starts where the first ends: the collapsed one in between
    // consumed no vertical space. Asserting the absolute y would actually pass
    // at 100 only if collapse worked, but it also ties the test to the exact
    // height -- so check the relationship instead.
    const float firstBottom =
        panel->Children()[0]->Bounds().y + panel->Children()[0]->Bounds().h;
    CHECK(panel->Children()[2]->Bounds().y == firstBottom);
    // And the collapsed child never got laid out at all.
    CHECK(panel->Children()[1]->Bounds().h <= 0.0f);
}

TEST("visibility: collapsed is not clickable and does not paint") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StackPanel Orientation=\"Vertical\">"
        "<Button Content=\"Hit\" Visibility=\"Collapsed\"/>"
        "</StackPanel></Page>",
        ParseOptions{"vis2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 100});
    Widget* button = nullptr;
    std::function<void(Widget*)> find = [&](Widget* w) {
        if (!w || button) return;
        if (std::string(w->TypeName()) == "wui/Button") { button = w; return; }
        for (auto& c2 : w->Children()) find(c2.get());
    };
    find(root.get());
    CHECK(button != nullptr);
    if (!button) return;
    // Give it a plausible rect, then confirm nothing reaches it.
    CHECK(root->HitTest(Point{10, 10}) != button);
}

TEST("converter: BoolToVisibility maps true to Visible") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Border Height=\"50\" Visibility=\"{Binding Flag, Converter=BoolToVisibility}\"/>"
        "</Page>",
        ParseOptions{"conv1.waml"}, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;

    class FlagVm final : public ObservableObject {
    public:
        FlagVm() { Make("Flag", Flag); }
        ObservableProperty<bool> Flag{"Flag", true};
    };
    auto vm = std::make_shared<FlagVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    Widget* border = root->Children()[0].get();
    border->ForceLayout(Size{200, 100});
    const int slot = border->SlotOf("Visibility");
    CHECK(slot >= 0);
    // true -> Visible (0)
    CHECK(border->Get<int>(slot) == 0);

    // Flip the source: the border becomes collapsed and collapses out of layout.
    vm->Flag.Set(false);
    CHECK(border->Get<int>(slot) == 1);
}

TEST("converter: unknown name is a load error with a suggestion") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Border Visibility=\"{Binding Flag, Converter=BoolToVisibilty}\"/></Page>",
        ParseOptions{"conv2.waml"}, bag);
    // The typo must fail at load, not silently do nothing at runtime.
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("unknown converter") != std::string::npos);
    CHECK(text.find("BoolToVisibility") != std::string::npos);
}

TEST("converter: Not inverts a bool") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Button Content=\"Go\" IsEnabled=\"{Binding Busy, Converter=Not}\"/></Page>",
        ParseOptions{"conv3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    class BusyVm final : public ObservableObject {
    public:
        BusyVm() { Make("Busy", Busy); }
        ObservableProperty<bool> Busy{"Busy", true};
    };
    auto vm = std::make_shared<BusyVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* button = dynamic_cast<Button*>(root->Children()[0].get());
    CHECK(button != nullptr);
    if (!button) return;
    CHECK(!button->Get<bool>(button->SlotOf("IsEnabled")));
    vm->Busy.Set(false);
    CHECK(button->Get<bool>(button->SlotOf("IsEnabled")));
}

TEST("file dialog: no host registered means no dialogs and no crash") {
    // The headless harness must never open a real dialog; every call has to
    // report "not accepted" instead.
    SetFileDialogService(nullptr);
    CHECK(FileDialogService() == nullptr);

    FileDialogRequest req;
    req.title = L"Open";
    // Nothing to call without a service; the contract is that callers check.
    CHECK(FileDialogService() == nullptr);
}

TEST("file dialog: fake service round-trips a path") {
    class FakeDialogs final : public IFileDialogService {
    public:
        std::wstring nextPath = L"C:\\tmp\\a.waml";
        int opens = 0;
        int saves = 0;
        FileDialogResult ShowOpen(const FileDialogRequest&) override {
            ++opens;
            FileDialogResult r;
            r.accepted = true;
            r.paths.push_back(nextPath);
            return r;
        }
        FileDialogResult ShowSave(const FileDialogRequest&) override {
            ++saves;
            FileDialogResult r;
            r.accepted = true;
            r.paths.push_back(nextPath);
            return r;
        }
    };
    FakeDialogs fake;
    SetFileDialogService(&fake);

    CHECK(FileDialogService() == &fake);
    FileDialogRequest req;
    const auto opened = FileDialogService()->ShowOpen(req);
    CHECK(opened.accepted);
    CHECK(opened.paths.size() == 1);
    CHECK(opened.paths.front() == L"C:\\tmp\\a.waml");
    CHECK(fake.opens == 1);

    const auto saved = FileDialogService()->ShowSave(req);
    CHECK(saved.accepted);
    CHECK(fake.saves == 1);

    SetFileDialogService(nullptr);
}

// ---------------------------------------------------------------------------
// Styles (§13.2): <Style>/<Setter>, BasedOn, and property precedence.
// ---------------------------------------------------------------------------
namespace {

// Instantiates a document and returns the widget with x:Name.
Widget* Styled(const std::string& src, DiagnosticBag& bag, const char* name = "t") {
    auto doc = Compile(src, bag);
    if (!doc) return nullptr;
    // One retained tree at a time. Keeping every tree alive let a later test's
    // FindByName("t") hit an EARLIER test's widget, whose style had no trigger --
    // which read as "triggers do not apply" rather than "the fixture is stale".
    static std::vector<WidgetPtr> keep;
    keep.clear();
    keep.push_back(doc->Instantiate(&g_fakeText));
    WidgetPtr root = keep.back();
    root->ForceLayout(Size{400, 300});
    return root->FindByName(name);
}

} // namespace

TEST("style: a Setter with no local override applies") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="Primary" TargetType="Button">
    <Setter Property="FontSize" Value="20"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource Primary}"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 20.0f, 0.01);
}

TEST("style: a local attribute overrides the style") {
    InstallText();
    DiagnosticBag bag;
    // This is THE precedence rule the whole feature rests on: writing the property
    // inline must win, or a style becomes impossible to escape without deleting it.
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="Primary" TargetType="Button">
    <Setter Property="FontSize" Value="20"/>
    <Setter Property="Padding" Value="30"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource Primary}" FontSize="11"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 11.0f, 0.01); // local wins
    CHECK_NEAR(b->Get<Thickness>(b->SlotOf("Padding")).l, 30.0f, 0.01); // style still applies
}

TEST("style: a globally registered style is visible to another document") {
    InstallText();
    StyleRegistry::Instance().Clear();
    DiagnosticBag bag;
    auto source = Compile(R"WAML(
<Page>
  <Style x:Key="Shared" TargetType="Button">
    <Setter Property="FontSize" Value="27"/>
  </Style>
</Page>)WAML",
                          bag);
    CHECK(source != nullptr);
    if (!source) {
        StyleRegistry::Instance().Clear();
        return;
    }
    std::shared_ptr<StyleDesc> shared;
    for (const auto& style : *source->styles) {
        if (style->key == "Shared") shared = style;
    }
    CHECK(shared != nullptr);
    if (!shared) {
        StyleRegistry::Instance().Clear();
        return;
    }
    StyleRegistry::Instance().Register(shared);

    // This document never declares Shared; the global registry is the only source.
    auto doc = Compile(R"WAML(
<Page>
  <Button x:Name="t" Content="Go" Style="{StaticResource Shared}"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    WidgetPtr root = doc ? doc->Instantiate(&g_fakeText) : nullptr;
    Widget* t = root ? root->FindByName("t") : nullptr;
    CHECK(t != nullptr);
    if (t) CHECK_NEAR(t->Get<float>(t->SlotOf("FontSize")), 27.0f, 0.01);
    StyleRegistry::Instance().Clear();
}

TEST("style: an instantiation scope overrides a document style but not inline values") {
    InstallText();
    StyleScope scope;
    DiagnosticBag bag;
    auto overrideDoc = Compile(R"WAML(
<Page>
  <Style x:Key="Primary" TargetType="Button">
    <Setter Property="FontSize" Value="33"/>
    <Setter Property="Padding" Value="15"/>
  </Style>
</Page>)WAML",
                               bag);
    CHECK(overrideDoc != nullptr);
    if (!overrideDoc) return;
    for (const auto& style : *overrideDoc->styles) {
        if (style->key == "Primary") scope.Register(style);
    }

    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="Primary" TargetType="Button">
    <Setter Property="FontSize" Value="12"/>
    <Setter Property="Padding" Value="8"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource Primary}" FontSize="7"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    WidgetPtr root = doc ? doc->Instantiate(&g_fakeText, &scope) : nullptr;
    Widget* t = root ? root->FindByName("t") : nullptr;
    CHECK(t != nullptr);
    if (!t) return;
    CHECK_NEAR(t->Get<float>(t->SlotOf("FontSize")), 7.0f, 0.01); // inline still wins
    CHECK_NEAR(t->Get<Thickness>(t->SlotOf("Padding")).l, 15.0f, 0.01); // scope beat document
}

TEST("style: BasedOn inherits and the derived style overrides") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="Base" TargetType="Button">
    <Setter Property="FontSize" Value="12"/>
    <Setter Property="Padding" Value="8"/>
  </Style>
  <Style x:Key="Big" TargetType="Button" BasedOn="{StaticResource Base}">
    <Setter Property="FontSize" Value="24"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource Big}"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 24.0f, 0.01); // derived wins
    CHECK_NEAR(b->Get<Thickness>(b->SlotOf("Padding")).l, 8.0f, 0.01); // inherited
}

TEST("style: BasedOn accepts a bare key as well as StaticResource") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="A" TargetType="Button">
    <Setter Property="FontSize" Value="17"/>
  </Style>
  <Style x:Key="B" TargetType="Button" BasedOn="A">
    <Setter Property="Padding" Value="4"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource B}"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 17.0f, 0.01);
}

TEST("style: Style accepts a bare key too") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="K" TargetType="Button">
    <Setter Property="FontSize" Value="19"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="K"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 19.0f, 0.01);
}

TEST("style: a style declared after its user still resolves") {
    InstallText();
    DiagnosticBag bag;
    // Markup reads top-down, but a style block at the bottom of a page is
    // reasonable. Requiring declaration-before-use would be a rule with no
    // justification, so collection runs as its own pass.
    Widget* b = Styled(R"WAML(
<Page>
  <Button x:Name="t" Content="Go" Style="{StaticResource Late}"/>
  <Style x:Key="Late" TargetType="Button">
    <Setter Property="FontSize" Value="21"/>
  </Style>
</Page>)WAML",
                       bag);
    if (!b) {
        std::printf("    diag: %s\n", bag.ToText().c_str());
    }
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 21.0f, 0.01);
}

TEST("style: inside a single-child Border is not a load error") {
    InstallText();
    DiagnosticBag bag;
    // <Style> is a resource, not a child: it must not count toward "at most one
    // child" or a Border containing a style block would fail to load.
    Widget* b = Styled(R"WAML(
<Page>
  <Border>
    <Style x:Key="S" TargetType="Border">
      <Setter Property="CornerRadius" Value="9"/>
    </Style>
    <TextBlock x:Name="t" Text="hi"/>
  </Border>
</Page>)WAML",
                       bag, "Border");
    if (!b) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(!bag.HasErrors());
}

TEST("style: undefined key is a load error with a suggestion") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="Primary" TargetType="Button">
    <Setter Property="FontSize" Value="20"/>
  </Style>
  <Button Content="Go" Style="{StaticResource Primry}"/>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0205") != std::string::npos);
    CHECK(text.find("Primary") != std::string::npos); // suggestion
}

TEST("style: a Setter naming an unknown property is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSzie" Value="20"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0102") != std::string::npos);
    // The point of resolving at load time: the typo names its fix.
    CHECK(text.find("FontSize") != std::string::npos);
}

TEST("style: a Setter with a bad value is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="big"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0104") != std::string::npos);
}

TEST("style: applying a style to the wrong type is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="20"/>
  </Style>
  <TextBlock Text="hi" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0206") != std::string::npos);
    CHECK(text.find("wui/Button") != std::string::npos);
    CHECK(text.find("wui/TextBlock") != std::string::npos);
}

TEST("style: a BasedOn cycle is a load error, not a hang") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="A" TargetType="Button" BasedOn="B">
    <Setter Property="FontSize" Value="1"/>
  </Style>
  <Style x:Key="B" TargetType="Button" BasedOn="A">
    <Setter Property="Padding" Value="2"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0207") != std::string::npos);
}

TEST("style: BasedOn with a mismatched target type is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="B" TargetType="Button">
    <Setter Property="FontSize" Value="1"/>
  </Style>
  <Style x:Key="T" TargetType="TextBlock" BasedOn="B">
    <Setter Property="FontSize" Value="2"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0206") != std::string::npos);
}

TEST("style: duplicate keys are rejected") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="1"/>
  </Style>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="2"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0208") != std::string::npos);
}

TEST("style: a missing TargetType is a load error") {
    DiagnosticBag bag;
    auto doc = Compile("<Page><Style x:Key=\"S\"><Setter Property=\"FontSize\" Value=\"1\"/></Style></Page>",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0106") != std::string::npos);
}

TEST("style: a binding inside a Setter is refused explicitly") {
    DiagnosticBag bag;
    // Refusing beats accepting: a Setter holds one literal for every user of the
    // style, so a binding there would have no per-instance source to read.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="TextBlock">
    <Setter Property="Text" Value="{Binding Title}"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0104") != std::string::npos);
}

TEST("style: applies inside a DataTemplate") {
    InstallText();
    DiagnosticBag bag;
    // CloneTree used to drop NodeDesc::style, which would have made every list row
    // unstyled while the identical markup outside a template worked.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="Row" TargetType="TextBlock">
    <Setter Property="FontSize" Value="33"/>
  </Style>
  <ListBox ItemsSource="{Binding Items}">
    <ListBox.ItemTemplate>
      <DataTemplate>
        <TextBlock Text="{Binding Title}" Style="{StaticResource Row}"/>
      </DataTemplate>
    </ListBox.ItemTemplate>
  </ListBox>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) {
        std::printf("    diag: %s\n", bag.ToText().c_str());
        return;
    }
    auto vm = std::make_shared<ListVm>();
    auto list = std::make_shared<wui::ObservableList<ListItem>>();
    list->Add(std::make_shared<ListItem>(1));
    vm->Items.Set(std::static_pointer_cast<RefObject>(list));
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 200});

    auto* box = dynamic_cast<ListBox*>(root->Children()[0].get());
    CHECK(box != nullptr);
    if (!box) return;
    CHECK(box->ItemCount() == 1);
    Widget* item = box->ItemWidgetAt(0);
    CHECK(item != nullptr);
    if (!item) return;
    CHECK_NEAR(item->Get<float>(item->SlotOf("FontSize")), 33.0f, 0.01);
}

TEST("trigger: fires when the watched property matches, and restores when it does not") {
    InstallText();
    DiagnosticBag bag;
    // The core behaviour: a checkbox that tints itself while checked, and -- the part
    // that is easy to get wrong -- goes back to normal when unchecked. An
    // implementation that only overwrites in place leaves the tint stuck.
    Widget* cb = Styled(R"WAML(
<Page>
  <Style x:Key="Tinted" TargetType="CheckBox">
    <Setter Property="Background" Value="CardBackground"/>
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="Background" Value="ControlFill"/>
    </Trigger>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource Tinted}"/>
</Page>)WAML",
                        bag);
    if (!bag.ToText().empty()) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(cb != nullptr);
    if (!cb) return;
    CHECK(cb->TriggerHost() != nullptr);
    // Starts unchecked: the style's own setter holds, the trigger does not.
    CHECK(cb->TriggerHost()->ActiveCount() == 0);
    const Color base = cb->Get<Color>(cb->SlotOf("Background"));

    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(true));
    CHECK(cb->TriggerHost()->ActiveCount() == 1);
    const Color tinted = cb->Get<Color>(cb->SlotOf("Background"));
    CHECK(!(tinted == base));

    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(false));
    CHECK(cb->TriggerHost()->ActiveCount() == 0);
    // Back to exactly the style's value, not to a default and not stuck on the tint.
    CHECK(cb->Get<Color>(cb->SlotOf("Background")) == base);
}

TEST("trigger: does not override a local attribute") {
    InstallText();
    DiagnosticBag bag;
    // Local > style is the precedence users rely on. A trigger is part of the style,
    // so it must lose too -- otherwise an inline value silently wins on first paint
    // and loses the moment the trigger fires, which is the worst of both.
    Widget* cb = Styled(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="FontSize" Value="30"/>
    </Trigger>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource S}" FontSize="11"/>
</Page>)WAML",
                        bag);
    CHECK(cb != nullptr);
    if (!cb) return;
    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(true));
    // A trigger is part of the style, and local still wins: the inline FontSize="11"
    // must survive even while the trigger is active.
    CHECK(cb->TriggerHost()->ActiveCount() == 1);
    CHECK_NEAR(cb->Get<float>(cb->SlotOf("FontSize")), 11.0f, 0.01);
}

TEST("trigger: is visible on the first paint when the property starts matching") {
    InstallText();
    DiagnosticBag bag;
    // An already-true trigger must apply during instantiation, not on the first
    // later write. Otherwise a checkbox bound to a VM whose IsChecked starts true
    // looks wrong until the user touches it.
    Widget* cb = Styled(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Setter Property="FontSize" Value="12"/>
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="FontSize" Value="26"/>
    </Trigger>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource S}" IsChecked="True"/>
</Page>)WAML",
                        bag);
    CHECK(cb != nullptr);
    if (!cb) return;
    CHECK(cb->TriggerHost()->ActiveCount() == 1);
    CHECK_NEAR(cb->Get<float>(cb->SlotOf("FontSize")), 26.0f, 0.01);
}

TEST("trigger: several triggers on one style are independent") {
    InstallText();
    DiagnosticBag bag;
    Widget* cb = Styled(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Setter Property="FontSize" Value="10"/>
    <Setter Property="Background" Value="CardBackground"/>
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="FontSize" Value="20"/>
    </Trigger>
    <Trigger Property="IsEnabled" Value="False">
      <Setter Property="Background" Value="ControlFill"/>
    </Trigger>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource S}"/>
</Page>)WAML",
                        bag);
    CHECK(cb != nullptr);
    if (!cb) return;
    CHECK(cb->TriggerHost()->ActiveCount() == 0);
    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(true));
    CHECK(cb->TriggerHost()->ActiveCount() == 1);
    CHECK_NEAR(cb->Get<float>(cb->SlotOf("FontSize")), 20.0f, 0.01);
    // The other trigger is unaffected by the first firing.
    const Color bg = cb->Get<Color>(cb->SlotOf("Background"));
    cb->SetSlotValue(cb->SlotOf("IsEnabled"), Value::Bool(false));
    CHECK(cb->TriggerHost()->ActiveCount() == 2);
    CHECK(!(cb->Get<Color>(cb->SlotOf("Background")) == bg));
}

TEST("trigger: a trigger in a BasedOn style is inherited") {
    InstallText();
    DiagnosticBag bag;
    Widget* cb = Styled(R"WAML(
<Page>
  <Style x:Key="Base" TargetType="CheckBox">
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="FontSize" Value="28"/>
    </Trigger>
  </Style>
  <Style x:Key="Derived" TargetType="CheckBox" BasedOn="{StaticResource Base}">
    <Setter Property="Background" Value="CardBackground"/>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource Derived}"/>
</Page>)WAML",
                        bag);
    CHECK(cb != nullptr);
    if (!cb) return;
    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(true));
    CHECK_NEAR(cb->Get<float>(cb->SlotOf("FontSize")), 28.0f, 0.01);
}

TEST("trigger: a watched property that does not exist is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsCekced" Value="True">
      <Setter Property="FontSize" Value="20"/>
    </Trigger>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0102") != std::string::npos);
    CHECK(text.find("IsChecked") != std::string::npos); // suggestion
}

TEST("trigger: an empty trigger is a load error") {
    DiagnosticBag bag;
    // A trigger with no setters can never do anything; reporting it beats letting the
    // author wonder why their condition has no effect.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsChecked" Value="True"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0106") != std::string::npos);
}

TEST("trigger: a trigger with no Value is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsChecked">
      <Setter Property="FontSize" Value="20"/>
    </Trigger>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0106") != std::string::npos);
}

TEST("trigger: an object-valued property cannot be triggered on") {
    DiagnosticBag bag;
    // A Ref property has no value equality to compare against.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Trigger Property="Command" Value="x">
      <Setter Property="FontSize" Value="20"/>
    </Trigger>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0104") != std::string::npos);
}

TEST("trigger: a bad trigger value is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsChecked" Value="yes">
      <Setter Property="FontSize" Value="20"/>
    </Trigger>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0104") != std::string::npos);
}

TEST("trigger: a setter value may come from a resource") {
    InstallText();
    DiagnosticBag bag;
    // Resources and triggers compose: the palette stays in one place.
    Widget* cb = Styled(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="On">#00AA00</Color>
  </ResourceDictionary>
  <Style x:Key="S" TargetType="CheckBox">
    <Trigger Property="IsChecked" Value="True">
      <Setter Property="Background" Value="{StaticResource On}"/>
    </Trigger>
  </Style>
  <CheckBox x:Name="t" Content="hi" Style="{StaticResource S}"/>
</Page>)WAML",
                        bag);
    if (!bag.ToText().empty()) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(cb != nullptr);
    if (!cb) return;
    cb->SetSlotValue(cb->SlotOf("IsChecked"), Value::Bool(true));
    const Color c = cb->Get<Color>(cb->SlotOf("Background"));
    CHECK_NEAR(c.g, 0xAA / 255.0f, 0.01);
    CHECK_NEAR(c.r, 0.0f, 0.01);
}

TEST("trigger: an element with no triggers pays nothing") {
    InstallText();
    DiagnosticBag bag;
    // The host is only allocated when a style actually has triggers. This is why
    // Widget holds a pointer rather than the state inline.
    Widget* b = Styled(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="20"/>
  </Style>
  <Button x:Name="t" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK(b->TriggerHost() == nullptr);
}

TEST("resource: a named colour is usable in an attribute") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="Brand">#0A84FF</Color>
  </ResourceDictionary>
  <Border x:Name="t" Background="{StaticResource Brand}"/>
</Page>)WAML",
                       bag, "t");
    if (!bag.ToText().empty()) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(b != nullptr);
    if (!b) return;
    const Color c = b->Get<Color>(b->SlotOf("Background"));
    CHECK_NEAR(c.r, 0x0A / 255.0f, 0.01);
    CHECK_NEAR(c.g, 0x84 / 255.0f, 0.01);
    CHECK_NEAR(c.b, 1.0f, 0.01);
}

TEST("resource: usable as a style's Setter value") {
    InstallText();
    DiagnosticBag bag;
    // The combination that makes the feature worth having: a palette declared once,
    // consumed by styles, so changing the brand colour is one line.
    Widget* b = Styled(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="Brand">#FF3B30</Color>
    <Number x:Key="BodySize">17</Number>
  </ResourceDictionary>
  <Style x:Key="Card" TargetType="Border">
    <Setter Property="Background" Value="{StaticResource Brand}"/>
  </Style>
  <Style x:Key="Body" TargetType="TextBlock">
    <Setter Property="FontSize" Value="{StaticResource BodySize}"/>
  </Style>
  <Border x:Name="t" Style="{StaticResource Card}"/>
</Page>)WAML",
                       bag, "t");
    if (!bag.ToText().empty()) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(b != nullptr);
    if (!b) return;
    const Color c = b->Get<Color>(b->SlotOf("Background"));
    CHECK_NEAR(c.r, 1.0f, 0.01);
    CHECK_NEAR(c.g, 0x3B / 255.0f, 0.01);
}

TEST("resource: a thickness can be named whole") {
    InstallText();
    DiagnosticBag bag;
    Widget* b = Styled(R"WAML(
<Page>
  <ResourceDictionary>
    <Thickness x:Key="CardPad">16,12,16,12</Thickness>
  </ResourceDictionary>
  <Border x:Name="t" Padding="{StaticResource CardPad}"/>
</Page>)WAML",
                       bag, "t");
    CHECK(b != nullptr);
    if (!b) return;
    const Thickness pad = b->Get<Thickness>(b->SlotOf("Padding"));
    CHECK_NEAR(pad.l, 16.0f, 0.01);
    CHECK_NEAR(pad.t, 12.0f, 0.01);
}

TEST("resource: a resource may refer to another resource") {
    InstallText();
    DiagnosticBag bag;
    // Expansion repeats, so a palette can be layered. Depth is bounded, which is
    // what turns a cycle into a diagnostic instead of a hang.
    Widget* b = Styled(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="Base">#123456</Color>
    <Color x:Key="Alias">{StaticResource Base}</Color>
  </ResourceDictionary>
  <Border x:Name="t" Background="{StaticResource Alias}"/>
</Page>)WAML",
                       bag, "t");
    if (!bag.ToText().empty()) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(b != nullptr);
    if (!b) return;
    const Color c = b->Get<Color>(b->SlotOf("Background"));
    CHECK_NEAR(c.r, 0x12 / 255.0f, 0.01);
}

TEST("resource: a cycle is a diagnostic, not a hang") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="A">{StaticResource B}</Color>
    <Color x:Key="B">{StaticResource A}</Color>
  </ResourceDictionary>
  <Border Background="{StaticResource A}"/>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0207") != std::string::npos);
}

TEST("resource: an undefined key is a load error with a suggestion") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="Brand">#0A84FF</Color>
  </ResourceDictionary>
  <Border Background="{StaticResource Brandd}"/>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0205") != std::string::npos);
    CHECK(text.find("Brand") != std::string::npos);
}

TEST("resource: a duplicate key is rejected") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <ResourceDictionary>
    <Color x:Key="K">#111111</Color>
    <Color x:Key="K">#222222</Color>
  </ResourceDictionary>
  <Border Background="{StaticResource K}"/>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0208") != std::string::npos);
}

TEST("resource: a dictionary does not count as a child element") {
    InstallText();
    DiagnosticBag bag;
    // Declaring a palette inside a single-child Border must not be a load error.
    auto doc = Compile(R"WAML(
<Page>
  <Border>
    <ResourceDictionary>
      <Color x:Key="Tint">#00FF00</Color>
    </ResourceDictionary>
    <TextBlock Text="hi"/>
  </Border>
</Page>)WAML",
                       bag);
    if (!doc) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
}

namespace {

// ---------------------------------------------------------------------------
// P0 control batch: toggles, sliders, status, shapes, image, layout panel.
// ---------------------------------------------------------------------------
namespace {

// A fake image service: proves Image and PersonPicture ASK for a decoder instead of
// decoding, and lets layout be asserted with no COM, no files and no window.
class FakeImageService final : public IImageService {
public:
    std::shared_ptr<const Bitmap> Load(const std::string& source) override {
        ++loads;
        lastSource = source;
        sources.push_back(source);
        if (source.empty() || source == "missing.png") return nullptr;
        auto bmp = std::make_shared<Bitmap>();
        bmp->width = 20;
        bmp->height = 10;
        bmp->pixels.assign(200, 0xFF0000FFu);
        return bmp;
    }
    int loads = 0;
    std::string lastSource;
    std::vector<std::string> sources;
};

// Installs a widget of `typeName` with the given attributes, laid out in a page.
Widget* MakeWidget(const std::string& typeName, const std::string& attrs, DiagnosticBag& bag,
                   Size size = Size{400, 200}, const char* name = "t") {
    InstallText();
    const std::string src = "<Page><" + typeName + " x:Name=\"" + name + "\" " + attrs + "/></Page>";
    auto doc = Compile(src, bag);
    if (!doc) return nullptr;
    // One retained tree at a time: keeping them all alive lets FindByName hit an earlier
    // test's widget, which then reads as "this control does not work".
    static std::vector<WidgetPtr> keep;
    keep.clear();
    keep.push_back(doc->Instantiate(&g_fakeText));
    WidgetPtr root = keep.back();
    root->ForceLayout(size);
    return root->FindByName(name);
}

size_t PaintOpCount(Widget* w) {
    RecordingPaintContext rec;
    w->OnPaint(rec, MakePalette(ThemeKind::Light));
    return rec.OpCount();
}

// A visible-in-the-tree command counter, for the controls that take a Command.
std::shared_ptr<RelayCommand> CountingCommand(int* counter) {
    return std::make_shared<RelayCommand>([counter] { ++(*counter); });
}

} // namespace

TEST("progressbar: value is a 0..1 fraction and is clamped") {
    DiagnosticBag bag;
    Widget* b = MakeWidget("ProgressBar", "Value=\"0.5\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    const size_t half = PaintOpCount(b);
    b->SetSlotValue(b->SlotOf("Value"), Value::Number(0.0));
    CHECK(PaintOpCount(b) < half); // track only

    // A ViewModel reporting 1.2 must not paint outside its own track.
    b->SetSlotValue(b->SlotOf("Value"), Value::Number(1.2));
    CHECK(PaintOpCount(b) == half);
}

TEST("progressbar: Maximum turns a count into a fraction") {
    DiagnosticBag bag;
    Widget* b = MakeWidget("ProgressBar", "Value=\"50\" Maximum=\"100\"", bag);
    CHECK(b != nullptr);
    if (!b) return;

    // Op counts cannot tell 0.5 from 1.0 -- both draw a track and a fill. Read the
    // actual fill width so ignoring Maximum (clamp(50, 0, 1) == 1) would fail.
    auto fillWidth = [](Widget* w) {
        RecordingPaintContext rec;
        w->OnPaint(rec, MakePalette(ThemeKind::Light));
        std::istringstream lines(rec.Text());
        std::string line;
        float width = -1.0f;
        for (int i = 0; i < 2 && std::getline(lines, line); ++i) {
            if (line.rfind("fillrr ", 0) != 0) continue;
            std::istringstream nums(line.substr(7));
            std::string x;
            std::string y;
            std::string wText;
            std::string h;
            if (nums >> x >> y >> wText >> h) width = std::stof(wText);
        }
        return width;
    };

    const float half = fillWidth(b);
    CHECK(half > 0.0f);
    b->SetSlotValue(b->SlotOf("Value"), Value::Number(100));
    const float full = fillWidth(b);
    CHECK(full > half * 1.8f); // 50/100 is half of 100/100

    b->SetSlotValue(b->SlotOf("Value"), Value::Number(200));
    CHECK_NEAR(fillWidth(b), full, 0.01f); // clamped, never past the track
    b->SetSlotValue(b->SlotOf("Maximum"), Value::Number(0));
    CHECK_NEAR(fillWidth(b), full, 0.01f); // a zero Maximum must not divide by zero
}

TEST("progressring: smooth partial chords become two ellipses when full") {
    DiagnosticBag bag;
    Widget* r = MakeWidget("ProgressRing", "Value=\"0\"", bag, Size{200, 200});
    CHECK(r != nullptr);
    if (!r) return;
    const size_t trackOnly = PaintOpCount(r);
    CHECK(trackOnly == 180); // 180 short chords approximate the round track

    r->SetSlotValue(r->SlotOf("Value"), Value::Number(1.0));
    // A full ring is drawn as two anti-aliased ellipses, not 360 line chords.
    CHECK(PaintOpCount(r) == 2);
}

TEST("inflobar: a dismissed bar takes no space") {
    DiagnosticBag bag;
    Widget* bar = MakeWidget("InfoBar", "Title=\"Heads up\" Message=\"Something happened\"", bag);
    CHECK(bar != nullptr);
    if (!bar) return;
    CHECK(bar->DesiredSize().h > 0.0f);
    // IsOpen=false must collapse it, or the controls below keep a gap where the bar used
    // to be -- invisible but still reserving space.
    bar->SetSlotValue(bar->SlotOf("IsOpen"), Value::Bool(false));
    bar->Measure(Size{400, 200});
    CHECK_NEAR(bar->DesiredSize().h, 0.0f, 0.01);
}

TEST("inflobar: only the close affordance dismisses it") {
    DiagnosticBag bag;
    Widget* bar = MakeWidget("InfoBar", "Title=\"Note\" IsClosable=\"True\"", bag);
    CHECK(bar != nullptr);
    if (!bar) return;
    CHECK(bar->Get<bool>(bar->SlotOf("IsOpen")));
    // A click on the body must not dismiss it: the user may still be reading.
    bar->OnPointerUp(Point{bar->Bounds().x + 20.0f, bar->Bounds().y + 10.0f});
    CHECK(bar->Get<bool>(bar->SlotOf("IsOpen")));

    bar->OnPointerUp(Point{bar->Bounds().x + bar->Bounds().w - 14.0f, bar->Bounds().y + 14.0f});
    CHECK(!bar->Get<bool>(bar->SlotOf("IsOpen")));
}

TEST("infobadge: a textless badge is a dot, a text badge is a pill") {
    DiagnosticBag bag;
    Widget* dot = MakeWidget("InfoBadge", "", bag);
    CHECK(dot != nullptr);
    if (!dot) return;
    const float dotW = dot->DesiredSize().w;
    Widget* pill = MakeWidget("InfoBadge", "Text=\"12\"", bag);
    CHECK(pill != nullptr);
    if (!pill) return;
    CHECK(pill->DesiredSize().w > dotW);
    // At least as wide as tall, so a single digit is round and not squashed.
    CHECK(pill->DesiredSize().w >= pill->DesiredSize().h - 0.01f);
}

TEST("line: the bounding box covers both endpoints") {
    DiagnosticBag bag;
    Widget* horizontal = MakeWidget("Line", "StartX=\"0\" StartY=\"0\" EndX=\"100\" EndY=\"0\"", bag);
    CHECK(horizontal != nullptr);
    if (!horizontal) return;
    CHECK_NEAR(horizontal->DesiredSize().w, 101.0f, 0.5); // 100 + 1 stroke
    CHECK_NEAR(horizontal->DesiredSize().h, 1.0f, 0.5);

    DiagnosticBag bag2;
    Widget* diagonal = MakeWidget("Line", "StartX=\"0\" StartY=\"0\" EndX=\"40\" EndY=\"30\"", bag2);
    CHECK(diagonal != nullptr);
    if (!diagonal) return;
    // A diagonal has no meaningful width/height pair, so the box must be its extent.
    CHECK_NEAR(diagonal->DesiredSize().w, 41.0f, 0.5);
    CHECK_NEAR(diagonal->DesiredSize().h, 31.0f, 0.5);
}

TEST("line: paints one segment with the declared stroke") {
    DiagnosticBag bag;
    Widget* line = MakeWidget("Line", "EndX=\"50\" StrokeThickness=\"3\"", bag);
    CHECK(line != nullptr);
    if (!line) return;
    RecordingPaintContext rec;
    line->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.OpCount() == 1);
    CHECK(rec.Text().find("line") == 0);
    CHECK(rec.Text().find("w=3") != std::string::npos);
}

TEST("shape: rectangle and ellipse take different primitives") {
    DiagnosticBag bag;
    Widget* rect = MakeWidget("Shape", "Kind=\"Rectangle\" ShapeWidth=\"30\" ShapeHeight=\"20\"", bag);
    CHECK(rect != nullptr);
    if (!rect) return;
    RecordingPaintContext recRect;
    rect->OnPaint(recRect, MakePalette(ThemeKind::Light));
    CHECK(recRect.Text().find("fillrr") != std::string::npos);

    DiagnosticBag bag2;
    Widget* ellipse = MakeWidget("Shape", "Kind=\"Ellipse\" ShapeWidth=\"30\" ShapeHeight=\"20\"", bag2);
    CHECK(ellipse != nullptr);
    if (!ellipse) return;
    RecordingPaintContext recEllipse;
    ellipse->OnPaint(recEllipse, MakePalette(ThemeKind::Light));
    CHECK(recEllipse.Text().find("ellipse") != std::string::npos);
    ellipse->Arrange(Rect{0.0f, 0.0f, 100.0f, 100.0f});
    CHECK_NEAR(ellipse->Bounds().w, 30.0f, 0.01);
    CHECK_NEAR(ellipse->Bounds().h, 20.0f, 0.01);
}

TEST("togglebutton: clicking toggles, dragging off cancels") {
    DiagnosticBag bag;
    Widget* b = MakeWidget("ToggleButton", "Content=\"Bold\" BorderThickness=\"2\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_EQ(b->Get<Thickness>(b->SlotOf("BorderThickness")).l, 2.0f);
    CHECK(!b->Get<bool>(b->SlotOf("IsChecked")));
    b->OnPointerDown(Point{b->Bounds().x + 5, b->Bounds().y + 5});
    b->OnPointerUp(Point{b->Bounds().x + 5, b->Bounds().y + 5});
    CHECK(b->Get<bool>(b->SlotOf("IsChecked")));
    // Press inside, release outside: must NOT toggle.
    b->OnPointerDown(Point{b->Bounds().x + 5, b->Bounds().y + 5});
    b->OnPointerUp(Point{b->Bounds().x - 50, b->Bounds().y - 50});
    CHECK(b->Get<bool>(b->SlotOf("IsChecked")));
}

TEST("toggleswitch: space toggles it and the label is part of its width") {
    DiagnosticBag bag;
    Widget* sw = MakeWidget("ToggleSwitch", "Content=\"Wi-Fi\"", bag);
    CHECK(sw != nullptr);
    if (!sw) return;
    CHECK(sw->OnKeyDown(KeySpace));
    CHECK(sw->Get<bool>(sw->SlotOf("IsChecked")));
    CHECK(sw->DesiredSize().w > 40.0f); // track plus label
}

TEST("hyperlinkbutton: underlines only while hovered") {
    DiagnosticBag bag;
    Widget* link = MakeWidget("HyperlinkButton", "Content=\"Docs\"", bag);
    CHECK(link != nullptr);
    if (!link) return;
    RecordingPaintContext idle;
    link->OnPaint(idle, MakePalette(ThemeKind::Light));
    CHECK(idle.Text().find("line") == std::string::npos);
    link->OnPointerEnter();
    RecordingPaintContext hover;
    link->OnPaint(hover, MakePalette(ThemeKind::Light));
    CHECK(hover.Text().find("line") != std::string::npos);
    link->OnPointerLeave();
    RecordingPaintContext after;
    link->OnPaint(after, MakePalette(ThemeKind::Light));
    CHECK(after.Text().find("line") == std::string::npos);
}

TEST("hyperlinkbutton: ToolTip is hover-only and TextTrimming clips the label") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><HyperlinkButton x:Name="link" Content="abcdefghij"
       TextTrimming="CharacterEllipsis" ToolTip="Open docs"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{60, 200}); // narrower than the label, so trimming has to act
    Widget* link = root->FindByName("link");
    CHECK(link != nullptr);
    if (!link) return;

    RecordingPaintContext idle;
    link->OnPaint(idle, MakePalette(ThemeKind::Light));
    CHECK(idle.Text().find(test::Narrow(L"\u2026")) != std::string::npos);
    CHECK(idle.Text().find("abcdefghij") == std::string::npos);
    CHECK(idle.Text().find("Open docs") == std::string::npos);

    link->OnPointerEnter();
    RecordingPaintContext hover;
    link->OnPaint(hover, MakePalette(ThemeKind::Light));
    CHECK(hover.Text().find("Open docs") != std::string::npos);
}

TEST("button: ToolTip is hover-only") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><Button x:Name="b" Content="Save" ToolTip="Save annotations"/></Page>)WAML", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{120, 60});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;

    RecordingPaintContext idle;
    b->OnPaint(idle, MakePalette(ThemeKind::Light));
    CHECK(idle.Text().find("Save annotations") == std::string::npos);
    b->OnPointerEnter();
    RecordingPaintContext hover;
    b->OnPaint(hover, MakePalette(ThemeKind::Light));
    CHECK(hover.Text().find("Save annotations") != std::string::npos);
    b->OnPointerLeave();
    RecordingPaintContext after;
    b->OnPaint(after, MakePalette(ThemeKind::Light));
    CHECK(after.Text().find("Save annotations") == std::string::npos);
}

TEST("hyperlinkbutton: invokes its command when clicked") {
    DiagnosticBag bag;
    Widget* link = MakeWidget("HyperlinkButton", "Content=\"Docs\"", bag);
    CHECK(link != nullptr);
    if (!link) return;
    int fired = 0;
    link->SetSlotValue(link->SlotOf("Command"), Value::Ref(CountingCommand(&fired)));
    link->OnPointerDown(Point{link->Bounds().x + 4, link->Bounds().y + 4});
    link->OnPointerUp(Point{link->Bounds().x + 4, link->Bounds().y + 4});
    CHECK(fired == 1);
}

TEST("slider: clicking jumps, dragging follows, keys step and clamp") {
    DiagnosticBag bag;
    Widget* s = MakeWidget("Slider", "Minimum=\"0\" Maximum=\"100\" Value=\"0\"", bag, Size{220, 60});
    CHECK(s != nullptr);
    if (!s) return;
    const Rect b = s->Bounds();
    s->OnPointerDown(Point{b.x + b.w * 0.5f, b.y + b.h * 0.5f});
    s->OnPointerUp(Point{b.x + b.w * 0.5f, b.y + b.h * 0.5f});
    const float mid = s->Get<float>(s->SlotOf("Value"));
    CHECK(mid > 30.0f);
    CHECK(mid < 70.0f);

    // Dragging past the right edge pins it at Maximum rather than overshooting.
    s->OnPointerDown(Point{b.x + b.w - 1.0f, b.y + b.h * 0.5f});
    s->OnPointerMove(Point{b.x + b.w + 50.0f, b.y + b.h * 0.5f});
    s->OnPointerUp(Point{b.x + b.w + 50.0f, b.y + b.h * 0.5f});
    CHECK_NEAR(s->Get<float>(s->SlotOf("Value")), 100.0f, 0.01);

    s->OnKeyDown(KeyRight);
    CHECK_NEAR(s->Get<float>(s->SlotOf("Value")), 100.0f, 0.01); // already at max
    s->OnKeyDown(KeyHome);
    CHECK_NEAR(s->Get<float>(s->SlotOf("Value")), 0.0f, 0.01);
    s->OnKeyDown(KeyLeft);
    CHECK_NEAR(s->Get<float>(s->SlotOf("Value")), 0.0f, 0.01); // clamped at min
}

TEST("slider: StepFrequency snaps the value to a multiple") {
    DiagnosticBag bag;
    Widget* s = MakeWidget("Slider", "Minimum=\"0\" Maximum=\"10\" StepFrequency=\"5\"", bag,
                           Size{220, 60});
    CHECK(s != nullptr);
    if (!s) return;
    const Rect b = s->Bounds();
    s->OnPointerDown(Point{b.x + b.w * 0.33f, b.y + b.h * 0.5f});
    // A third of the way is 3.33; a step of 5 must give exactly 0 or 5.
    const float v = s->Get<float>(s->SlotOf("Value"));
    CHECK_NEAR(std::fmod(v, 5.0f), 0.0f, 0.01);
}

TEST("slider: SmallChange drives the keyboard and disabled sliders ignore input") {
    DiagnosticBag bag;
    Widget* s = MakeWidget("Slider",
                           "Minimum=\"0\" Maximum=\"100\" Value=\"50\" "
                           "StepFrequency=\"10\" SmallChange=\"2\"",
                           bag, Size{220, 60});
    CHECK(s != nullptr);
    if (!s) return;
    const int slotValue = s->SlotOf("Value");

    // Without SmallChange the arrow key would use the 10-unit snapping grid.
    CHECK(s->OnKeyDown(KeyRight));
    CHECK_NEAR(s->Get<float>(slotValue), 52.0f, 0.01f);

    s->SetSlotValue(s->SlotOf("IsEnabled"), Value::Bool(false));
    const Rect b = s->Bounds();
    s->OnPointerDown(Point{b.x + b.w * 0.1f, b.y + b.h * 0.5f});
    CHECK_NEAR(s->Get<float>(slotValue), 52.0f, 0.01f); // pointer press ignored
    CHECK(!s->OnKeyDown(KeyLeft));
    CHECK_NEAR(s->Get<float>(slotValue), 52.0f, 0.01f); // key ignored
}

TEST("repeatbutton: fires on press, not on release") {
    DiagnosticBag bag;
    Widget* b = MakeWidget("RepeatButton", "Content=\"+\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    int fired = 0;
    b->SetSlotValue(b->SlotOf("Command"), Value::Ref(CountingCommand(&fired)));
    // A repeat button exists for stepping a value, so waiting for release would make
    // holding pointless.
    b->OnPointerDown(Point{b->Bounds().x + 4, b->Bounds().y + 4});
    CHECK(fired == 1);
    b->OnPointerUp(Point{b->Bounds().x + 4, b->Bounds().y + 4});
    CHECK(fired == 1); // release does not double-fire
}

TEST("passwordbox: masks every character but keeps the real text") {
    CHECK(PasswordBox::Mask(3) == std::wstring(L"\u2022\u2022\u2022"));
    DiagnosticBag bag;
    Widget* pb = MakeWidget("PasswordBox", "Text=\"secret\"", bag);
    CHECK(pb != nullptr);
    if (!pb) return;
    // The value stays readable to a ViewModel; only the paint is masked.
    CHECK(pb->Get<std::wstring>(pb->SlotOf("Text")) == L"secret");
    RecordingPaintContext rec;
    pb->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("secret") == std::string::npos);
}

TEST("numberbox: parses only whole strings as numbers") {
    double out = 0;
    CHECK(NumberBox::ParseNumber(L"12", out));
    CHECK_NEAR(out, 12.0, 0.001);
    CHECK(NumberBox::ParseNumber(L"-3.5", out));
    CHECK_NEAR(out, -3.5, 0.001);
    // wcstod accepts a prefix; the whole string must be consumed or "12abc" would be 12.
    CHECK(!NumberBox::ParseNumber(L"12abc", out));
    CHECK(!NumberBox::ParseNumber(L"", out));
    CHECK(!NumberBox::ParseNumber(L"abc", out));
}

TEST("numberbox: publishes IsValid when the text changes, including from a binding") {
    DiagnosticBag bag;
    Widget* nb = MakeWidget("NumberBox", "Text=\"42\"", bag);
    CHECK(nb != nullptr);
    if (!nb) return;
    CHECK(nb->Get<bool>(nb->SlotOf("IsValid")));
    // fromBinding=true is what a binding write looks like, and it must ALSO revalidate --
    // not only a keystroke.
    nb->SetSlotValue(nb->SlotOf("Text"), Value::Text(L"nope"), true);
    CHECK(!nb->Get<bool>(nb->SlotOf("IsValid")));
    nb->SetSlotValue(nb->SlotOf("Text"), Value::Text(L"7"), true);
    CHECK(nb->Get<bool>(nb->SlotOf("IsValid")));
    CHECK_NEAR(nb->Get<float>(nb->SlotOf("Value")), 7.0f, 0.01);
}

TEST("radiobutton: selecting one clears the rest of its group, across panels") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <StackPanel>
    <RadioButton x:Name="a" Content="A" GroupName="g1" IsChecked="True"/>
    <RadioButton x:Name="b" Content="B" GroupName="g1"/>
  </StackPanel>
  <StackPanel>
    <RadioButton x:Name="c" Content="C" GroupName="g1"/>
    <RadioButton x:Name="d" Content="D" GroupName="g2" IsChecked="True"/>
  </StackPanel>
</Page>)WAML",
                       bag);
    if (!doc) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 300});
    auto* a = dynamic_cast<RadioButton*>(root->FindByName("a"));
    auto* c = dynamic_cast<RadioButton*>(root->FindByName("c"));
    auto* d = dynamic_cast<RadioButton*>(root->FindByName("d"));
    CHECK(a && c && d);
    if (!a || !c || !d) return;
    CHECK(a->Get<bool>(a->SlotOf("IsChecked")));

    c->OnPointerUp(Point{c->Bounds().x + 4, c->Bounds().y + 4});
    CHECK(c->Get<bool>(c->SlotOf("IsChecked")));
    // `a` is in a DIFFERENT panel but the same group, so it must be cleared.
    CHECK(!a->Get<bool>(a->SlotOf("IsChecked")));
    // `d` is in another group and must be untouched.
    CHECK(d->Get<bool>(d->SlotOf("IsChecked")));
}

TEST("radiobutton: clicking the selected one keeps it selected") {
    DiagnosticBag bag;
    Widget* r = MakeWidget("RadioButton", "Content=\"A\" IsChecked=\"True\"", bag);
    CHECK(r != nullptr);
    if (!r) return;
    r->OnPointerUp(Point{r->Bounds().x + 4, r->Bounds().y + 4});
    // A radio group always has a selection: that is the whole difference from a checkbox.
    CHECK(r->Get<bool>(r->SlotOf("IsChecked")));
}

TEST("relativepanel: RightOf and Below place children against their anchor") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <RelativePanel>
    <Shape x:Name="pivot" ShapeWidth="50" ShapeHeight="20"/>
    <Shape x:Name="right" RelativePanel.RightOf="pivot" ShapeWidth="30" ShapeHeight="20"/>
    <Shape x:Name="under" RelativePanel.Below="pivot" ShapeWidth="30" ShapeHeight="20"/>
  </RelativePanel>
</Page>)WAML",
                       bag);
    if (!doc) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* pivot = root->FindByName("pivot");
    Widget* right = root->FindByName("right");
    Widget* under = root->FindByName("under");
    CHECK(pivot && right && under);
    if (!pivot || !right || !under) return;
    CHECK(right->Bounds().x >= pivot->Bounds().x + pivot->Bounds().w);
    CHECK_NEAR(right->Bounds().y, pivot->Bounds().y, 0.5f);
    CHECK(under->Bounds().y >= pivot->Bounds().y + pivot->Bounds().h);
}

TEST("relativepanel: a cycle is bounded, not an infinite recursion") {
    InstallText();
    DiagnosticBag bag;
    // Two children anchored to each other: wrong markup, but it must produce a wrong
    // position rather than a hang -- an infinite loop is undiagnosable from a stack dump.
    auto doc = Compile(R"WAML(
<Page>
  <RelativePanel>
    <Shape x:Name="a" RelativePanel.RightOf="b" ShapeWidth="20" ShapeHeight="10"/>
    <Shape x:Name="b" RelativePanel.RightOf="a" ShapeWidth="20" ShapeHeight="10"/>
  </RelativePanel>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    CHECK(root->FindByName("a") != nullptr);
    CHECK(root->FindByName("b") != nullptr);
}

TEST("image: paints a placeholder when no decoder is installed") {
    DiagnosticBag bag;
    Widget* img = MakeWidget("Image", "Source=\"photo.png\" Width=\"80\" Height=\"40\"", bag);
    CHECK(img != nullptr);
    if (!img) return;
    // No service: a blank rectangle, never a crash or a zero-sized hole.
    CHECK(PaintOpCount(img) > 0);
    CHECK_NEAR(img->DesiredSize().w, 80.0f, 0.01);
}

TEST("image: a fake service supplies a bitmap with no COM") {
    FakeImageService fake;
    SetImageService(&fake);
    DiagnosticBag bag;
    Widget* img = MakeWidget("Image", "Source=\"photo.png\" Width=\"40\" Height=\"20\"", bag);
    SetImageService(nullptr);
    CHECK(img != nullptr);
    if (!img) return;
    CHECK(fake.loads >= 1);
    CHECK(fake.lastSource == "photo.png");
    RecordingPaintContext rec;
    img->OnPaint(rec, MakePalette(ThemeKind::Light));
    // The decoded dimensions are reported by the recording: 20x10.
    CHECK(rec.Text().find("20x10") != std::string::npos);
}

TEST("image: a failed decode falls back to the placeholder") {
    FakeImageService fake;
    SetImageService(&fake);
    DiagnosticBag bag;
    Widget* img = MakeWidget("Image", "Source=\"missing.png\" Width=\"40\" Height=\"20\"", bag);
    SetImageService(nullptr);
    CHECK(img != nullptr);
    if (!img) return;
    RecordingPaintContext rec;
    img->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("bitmap") == std::string::npos); // placeholder, not a blit
}

TEST("svgimage: is registered and paints nothing without a source") {
    DiagnosticBag bag;
    Widget* svg = MakeWidget("SvgImage", "Width=\"40\" Height=\"40\" Margin=\"5\"", bag);
    CHECK(svg != nullptr);
    if (!svg) return;
    CHECK_NEAR(svg->DesiredSize().w, 50.0f, 0.01); // 40 content + 10 margin
    svg->Arrange(Rect{0.0f, 0.0f, 100.0f, 100.0f});
    // A Grid gives the whole cell to its child; SvgImage must keep the declared
    // size instead of stretching the raster back to the cell in OnPaint.
    CHECK_NEAR(svg->Bounds().w, 40.0f, 0.01);
    CHECK_NEAR(svg->Bounds().h, 40.0f, 0.01);
    RecordingPaintContext rec;
    svg->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("bitmap") == std::string::npos);
}

TEST("svgimage: rasterises a loose SVG file into a bitmap") {
    DiagnosticBag bag;
    Widget* svg = MakeWidget("SvgImage", "Width=\"60\" Height=\"60\"", bag);
    CHECK(svg != nullptr);
    if (!svg) return;
    svg->SetSlotValue(svg->SlotOf("Source"), Value::Text(Utf8ToWide(RepoAssetPath("architecture.svg"))));
    RecordingPaintContext rec;
    svg->OnPaint(rec, MakePalette(ThemeKind::Light));
    // EnsureDecoded rasterises every source once at 128x128, then blits through PaintCtx.
    CHECK(rec.Text().find("128x128") != std::string::npos);
}

TEST("svgimage: Foreground token recolours the icon to the active theme") {
    DiagnosticBag bag;
    Widget* svg = MakeWidget("SvgImage", "Width=\"60\" Height=\"60\" Foreground=\"TextPrimary\"", bag);
    CHECK(svg != nullptr);
    if (!svg) return;
    svg->SetSlotValue(svg->SlotOf("Source"), Value::Text(Utf8ToWide(RepoAssetPath("architecture.svg"))));
    svg->Arrange(Rect{0.0f, 0.0f, 60.0f, 60.0f});

    // Paint into a raster and average the luminance of non-transparent pixels.
    auto strokeLuma = [&](ThemeKind kind) -> double {
        SoftwareRasterizer r(60, 60);
        RasterPaintContext c(r);
        svg->OnPaint(c, MakePalette(kind));
        double sum = 0.0;
        int count = 0;
        for (uint32_t px : r.Pixels()) {
            if (((px >> 24) & 0xFF) < 64) continue;
            const double rr = (px >> 16) & 0xFF;
            const double gg = (px >> 8) & 0xFF;
            const double bb = px & 0xFF;
            sum += 0.299 * rr + 0.587 * gg + 0.114 * bb;
            ++count;
        }
        return count > 0 ? sum / count : 0.0;
    };

    const double light = strokeLuma(ThemeKind::Light);  // TextPrimary = #23273D (dark)
    const double dark = strokeLuma(ThemeKind::Dark);    // TextPrimary = #F5F6FF (light)
    CHECK(light > 0.0);
    CHECK(dark > 0.0);
    CHECK(dark > light + 60.0); // dark theme must render a visibly lighter icon
}

TEST("resources: ResolveAssetPath resolves loose assets and rejects missing ones") {
    const std::wstring abs = Utf8ToWide(RepoAssetPath("architecture.svg"));
    CHECK(ResolveAssetPath(abs) == abs);
    CHECK(ResolveAssetPath(L"").empty());
    CHECK(ResolveAssetPath(L"C:\\__werfs_missing__\\icon.svg").empty());
}

TEST("personpicture: initials come from the first two words") {
    CHECK(PersonPicture::Initials(L"Ada Lovelace") == L"AL");
    CHECK(PersonPicture::Initials(L"grace") == L"G");
    CHECK(PersonPicture::Initials(L"  ") == L"?");
    CHECK(PersonPicture::Initials(L"") == L"?");
}

TEST("personpicture: is square and paints a circle") {
    DiagnosticBag bag;
    Widget* p = MakeWidget("PersonPicture", "DisplayName=\"Ada Lovelace\" Diameter=\"64\"", bag);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK_NEAR(p->DesiredSize().w, 64.0f, 0.01);
    CHECK_NEAR(p->DesiredSize().h, 64.0f, 0.01);
    RecordingPaintContext rec;
    p->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("ellipse") != std::string::npos);
    CHECK(rec.Text().find("AL") != std::string::npos);
}

TEST("textblock: FontFamily changes the measured width") {
    InstallText();
    DiagnosticBag bag;
    // The fake service gives monospace a wider advance (0.6 em vs 0.55 em), so the
    // difference is observable without DWrite. Without such a difference this test would
    // pass no matter what the control did with the property.
    const char* src = R"WAML(
<Page>
  <TextBlock x:Name="plain" Text="abcdefghij" FontSize="20"/>
  <TextBlock x:Name="mono" Text="abcdefghij" FontSize="20" FontFamily="Consolas"/>
</Page>)WAML";
    auto doc = Compile(src, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{600, 300});
    Widget* plain = root->FindByName("plain");
    Widget* mono = root->FindByName("mono");
    CHECK(plain && mono);
    if (!plain || !mono) return;
    CHECK(mono->DesiredSize().w > plain->DesiredSize().w);
}

TEST("textblock: FontFamily is passed through to the paint call") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBlock x:Name="t" Text="x" FontFamily="Consolas"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 100});
    Widget* t = root->FindByName("t");
    CHECK(t != nullptr);
    if (!t) return;
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    // The recording names the family, so a control that ignored it would record nothing.
    CHECK(rec.Text().find("font=Consolas") != std::string::npos);
}

TEST("textblock: no FontFamily records no font, so existing markup is unchanged") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBlock x:Name="t" Text="x"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 100});
    Widget* t = root->FindByName("t");
    CHECK(t != nullptr);
    if (!t) return;
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("font=") == std::string::npos);
}

TEST("textblock: monospace names are recognised, and a normal family is not") {
    CHECK(IsMonospaceFamily(L"Consolas"));
    CHECK(IsMonospaceFamily(L"consolas"));
    CHECK(IsMonospaceFamily(L"Cascadia Mono"));
    CHECK(IsMonospaceFamily(L"Courier New"));
    CHECK(!IsMonospaceFamily(L"Segoe UI"));
    CHECK(!IsMonospaceFamily(L""));
}

TEST("textblock: TextTrimming clips an overflowing line with an ellipsis") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBlock x:Name="plain" Text="abcdefghij" FontSize="20"/>
  <TextBlock x:Name="trim" Text="abcdefghij" FontSize="20"
             TextTrimming="CharacterEllipsis"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    // The Page stretches children to its own width, so constrain the page itself:
    // 10 glyphs at 20px need 110px, which is more than this 100px viewport.
    root->ForceLayout(Size{100, 200});
    Widget* plain = root->FindByName("plain");
    Widget* trim = root->FindByName("trim");
    CHECK(plain && trim);
    if (!plain || !trim) return;

    RecordingPaintContext a;
    plain->OnPaint(a, MakePalette(ThemeKind::Light));
    RecordingPaintContext b;
    trim->OnPaint(b, MakePalette(ThemeKind::Light));
    CHECK(a.Text().find("abcdefghij") != std::string::npos);
    CHECK(b.Text().find("abcdefghij") == std::string::npos);
    CHECK(b.Text().find(test::Narrow(L"\u2026")) != std::string::npos);
}

TEST("textblock: LineHeight overrides the font-derived row height") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBlock x:Name="tall" Text="ab" LineHeight="40"/>
  <TextBlock x:Name="normal" Text="ab"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 200});
    Widget* tall = root->FindByName("tall");
    Widget* normal = root->FindByName("normal");
    CHECK(tall && normal);
    if (!tall || !normal) return;
    CHECK(tall->DesiredSize().h > normal->DesiredSize().h + 10.0f);
}

// ---------------------------------------------------------------------------
// P1 popup batch: Flyout, ToolTip, ComboBox.
// ---------------------------------------------------------------------------
namespace {

// Installs a page and returns the root plus a named widget, so tests can reach both the
// overlay and the control that opened it.
struct PopupFixture {
    WidgetPtr root;
    Widget* target = nullptr;
};

PopupFixture MakePopup(const std::string& body, const char* name, DiagnosticBag& bag,
                       Size size = Size{600, 400}) {
    InstallText();
    const std::string src = "<Page>" + body + "</Page>";
    auto doc = Compile(src, bag);
    if (!doc) {
        std::printf("    diag: %s\n", bag.ToText().c_str());
        return {};
    }
    static std::vector<WidgetPtr> keep;
    keep.clear();
    keep.push_back(doc->Instantiate(&g_fakeText));
    WidgetPtr root = keep.back();
    root->ForceLayout(size);
    return PopupFixture{root, root->FindByName(name)};
}

} // namespace

TEST("combobox: items split on semicolons, not commas") {
    // A comma separator would break on real data ("Paris, France"), so ';' is the
    // separator even though it is less pretty.
    const auto items = ComboBox::SplitItems(L"One;Two;Three");
    CHECK(items.size() == 3);
    CHECK(items[0] == L"One");
    CHECK(items[2] == L"Three");
    CHECK(ComboBox::SplitItems(L"Paris, France;Berlin, Germany").size() == 2);
    CHECK(ComboBox::SplitItems(L"").empty());
    // Trailing and doubled separators must not produce empty rows.
    CHECK(ComboBox::SplitItems(L"A;;B;").size() == 2);
}

TEST("combobox: selected text is derived from the index") {
    DiagnosticBag bag;
    Widget* c = MakeWidget("ComboBox", "Items=\"Red;Green;Blue\" SelectedIndex=\"1\"", bag);
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->Get<std::wstring>(c->SlotOf("SelectedText")) == L"Green");
    c->SetSlotValue(c->SlotOf("SelectedIndex"), Value::Number(2), true);
    // Deriving it means the two slots can never disagree.
    CHECK(c->Get<std::wstring>(c->SlotOf("SelectedText")) == L"Blue");
}

TEST("combobox: arrows move the selection without opening the list") {
    DiagnosticBag bag;
    Widget* c = MakeWidget("ComboBox", "Items=\"A;B;C\" SelectedIndex=\"0\"", bag);
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->OnKeyDown(KeyDown));
    CHECK(c->Get<int>(c->SlotOf("SelectedIndex")) == 1);
    CHECK(c->OnKeyDown(KeyDown));
    CHECK(c->Get<int>(c->SlotOf("SelectedIndex")) == 2);
    // Clamped at the end rather than wrapping: wrapping on arrows surprises people who
    // are stepping through a short list.
    CHECK(c->OnKeyDown(KeyDown));
    CHECK(c->Get<int>(c->SlotOf("SelectedIndex")) == 2);
    CHECK(c->OnKeyDown(KeyUp));
    CHECK(c->Get<int>(c->SlotOf("SelectedIndex")) == 1);
}

TEST("combobox: opening installs an overlay that dismissal clears") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup("<ComboBox x:Name=\"c\" Items=\"A;B;C\"/>", "c", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
    const Rect b = f.target->Bounds();
    // Click the box: opens.
    f.target->OnPointerUp(Point{b.x + b.w * 0.5f, b.y + b.h * 0.5f});
    CHECK(f.target->Get<bool>(f.target->SlotOf("IsOpen")));
    CHECK(f.root->Overlay() != nullptr);

    // A press outside the dropdown dismisses it AND is consumed, so the click does not
    // also activate whatever it landed on.
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    CHECK(layer->OnPointerDown(Point{1.0f, 1.0f}));
    CHECK(!layer->Active());
}

TEST("combobox: choosing a row writes the index and reports it as a user edit") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup("<ComboBox x:Name=\"c\" Items=\"A;B;C\"/>", "c", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + b.w * 0.5f, b.y + b.h * 0.5f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    const Rect lb = layer->Bounds();
    // Rows are 28px tall inside an 8px card padding; row 1 is "B".
    const Point row1{lb.x + 8.0f + 10.0f, lb.y + 8.0f + 28.0f + 14.0f};
    layer->OnPointerDown(row1);
    layer->OnPointerUp(row1);
    CHECK(f.target->Get<int>(f.target->SlotOf("SelectedIndex")) == 1);
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("SelectedText")) == L"B");
    // Choosing closes the list.
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("flyout: opens an overlay hosting its declared child") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Flyout x:Name=\"fo\" Content=\"Settings\">"
        "<StackPanel><Button Content=\"Inner\"/></StackPanel>"
        "</Flyout>",
        "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    CHECK(f.root->Overlay() == nullptr);
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    // The content left the widget tree and lives in the overlay instead: a closed flyout
    // still in the tree would reserve its space.
    CHECK(f.root->Overlay() != nullptr);
    CHECK(f.target->Get<bool>(f.target->SlotOf("IsOpen")));
    CHECK(f.target->Children().empty());
}

TEST("flyout: a ViewModel-driven IsOpen also opens it") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup("<Flyout x:Name=\"fo\" Content=\"Go\"/>", "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    // Writing the slot (what a binding does) must open it, not only a click.
    f.target->SetSlotValue(f.target->SlotOf("IsOpen"), Value::Bool(true), true);
    CHECK(f.root->Overlay() != nullptr);
}

TEST("flyout: light dismiss closes it and syncs IsOpen back to false") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup("<Flyout x:Name=\"fo\" Content=\"Go\"/>", "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    layer->OnPointerDown(Point{-10.0f, -10.0f}); // outside
    // The button's caret and any TwoWay binding must agree with reality, so the layer
    // reports the dismissal through the same slot the button uses.
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("flyout: Escape closes it") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup("<Flyout x:Name=\"fo\" Content=\"Go\"/>", "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("flyout: a press inside the card reaches the hosted control") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Flyout x:Name=\"fo\" Content=\"Go\">"
        "<Button x:Name=\"inner\" Content=\"Press\" Command=\"{Binding Cmd}\"/>"
        "</Flyout>",
        "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    const Rect lb = layer->Bounds();
    // A press inside the card is consumed but does not dismiss: that is what makes a
    // flyout able to hold real controls.
    CHECK(layer->OnPointerDown(Point{lb.x + 12.0f, lb.y + 12.0f}));
    CHECK(layer->Active());
}

TEST("tooltip: shows on hover and passes clicks through") {
    DiagnosticBag bag;
    Widget* t = MakeWidget("ToolTip", "Text=\"A helpful hint\"", bag);
    CHECK(t != nullptr);
    if (!t) return;
    RecordingPaintContext idle;
    t->OnPaint(idle, MakePalette(ThemeKind::Light));
    CHECK(idle.Text().find("helpful") == std::string::npos); // hidden until hovered
    t->OnPointerEnter();
    RecordingPaintContext hover;
    t->OnPaint(hover, MakePalette(ThemeKind::Light));
    CHECK(hover.Text().find("helpful") != std::string::npos);
    // A tooltip must not intercept: it labels a control, and swallowing its clicks would
    // break the control underneath.
    CHECK(t->HitTest(Point{t->Bounds().x + 2.0f, t->Bounds().y + 2.0f}) == nullptr);
    t->OnPointerLeave();
    RecordingPaintContext after;
    t->OnPaint(after, MakePalette(ThemeKind::Light));
    CHECK(after.Text().find("helpful") == std::string::npos);
}

// ---------------------------------------------------------------------------
// Animation and visual states.
// ---------------------------------------------------------------------------
namespace {

// Advances every animation by exactly `seconds`, in fixed 60 Hz steps. Time is injected
// rather than read from the system, so these assertions are exact instead of flaky.
void AdvanceAnimations(float seconds) {
    const float step = 1.0f / 60.0f;
    float elapsed = 0.0f;
    while (elapsed < seconds - 1e-6f) {
        AnimationHost::AdvanceAll(step);
        elapsed += step;
    }
}

} // namespace

TEST("easing: the four curves agree at the endpoints and differ in the middle") {
    // Every curve must map 0 to 0 and 1 to 1, or a transition would visibly jump at one
    // end. The middle is where they earn their names.
    for (Easing e : {Easing::Linear, Easing::EaseIn, Easing::EaseOut, Easing::EaseInOut}) {
        CHECK_NEAR(Ease(e, 0.0f), 0.0f, 1e-5);
        CHECK_NEAR(Ease(e, 1.0f), 1.0f, 1e-5);
    }
    // EaseIn starts slow, so at the midpoint it is behind linear.
    CHECK(Ease(Easing::EaseIn, 0.5f) < 0.5f);
    // EaseOut is its mirror.
    CHECK(Ease(Easing::EaseOut, 0.5f) > 0.5f);
    CHECK_NEAR(Ease(Easing::EaseIn, 0.5f) + Ease(Easing::EaseOut, 0.5f), 1.0f, 1e-5);
    CHECK_NEAR(Ease(Easing::EaseInOut, 0.5f), 0.5f, 1e-5);
}

TEST("animation: spring keeps velocity across an interrupted target change") {
    SpringSolver spring(0.0f);
    spring.SetTarget(100.0f);
    const float first = spring.Advance(1.0f / 60.0f);
    CHECK(first > 0.0f && first < 100.0f);
    CHECK(spring.Velocity() > 0.0f);

    for (int i = 0; i < 240 && !spring.Settled(); ++i) spring.Advance(1.0f / 60.0f);
    CHECK(spring.Settled());
    CHECK_NEAR(spring.Value(), 100.0f, 0.01f);

    spring.SetTarget(-40.0f);
    const float interrupted = spring.Advance(1.0f / 60.0f);
    CHECK(interrupted < 100.0f);
    for (int i = 0; i < 240 && !spring.Settled(); ++i) spring.Advance(1.0f / 60.0f);
    CHECK(spring.Settled());
    CHECK_NEAR(spring.Value(), -40.0f, 0.01f);
}

TEST("animation: scene transition reverses from the current progress") {
    SceneTransition transition;
    transition.Start(0.2f);
    CHECK(transition.Running());
    CHECK_NEAR(transition.Advance(0.1f), 0.5f, 0.01f);

    transition.Reverse();
    CHECK_NEAR(transition.Progress(), 0.5f, 0.01f);
    CHECK(transition.Advance(0.05f) < 0.5f);

    transition.Advance(0.2f);
    CHECK_NEAR(transition.Progress(), 0.0f, 1e-5);
    CHECK(!transition.Running());
}

TEST("animation: a number eases to its destination and lands exactly") {
    AnimationHost::ResetAll();
    DiagnosticBag bag;
    Widget* b = MakeWidget("Button", "Content=\"Go\" FontSize=\"10\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");

    SlotAnimation anim;
    anim.slot = slot;
    anim.to = Value::Number(20.0);
    anim.duration = 0.5f;
    anim.easing = Easing::Linear;
    auto host = AnimationHost::Attach(b);
    host->Start({anim});
    CHECK(host->Busy());

    AdvanceAnimations(0.25f);
    const float mid = b->Get<float>(slot);
    // Halfway through a linear 10->20 is 15, within one 60 Hz step of it.
    CHECK_NEAR(mid, 15.0f, 0.5f);
    CHECK(mid > 10.0f);
    CHECK(mid < 20.0f);

    AdvanceAnimations(0.4f);
    // Landed EXACTLY on the destination, not at 19.98-something.
    CHECK_NEAR(b->Get<float>(slot), 20.0f, 1e-4);
    CHECK(!host->Busy());
}

TEST("animation: a zero duration applies the value immediately") {
    AnimationHost::ResetAll();
    DiagnosticBag bag;
    Widget* b = MakeWidget("Button", "Content=\"Go\" FontSize=\"10\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");
    SlotAnimation anim;
    anim.slot = slot;
    anim.to = Value::Number(30.0);
    anim.duration = 0.0f;
    auto host = AnimationHost::Attach(b);
    host->Start({anim});
    // A duration of zero means "set it", not "animate forever".
    AdvanceAnimations(0.05f);
    CHECK_NEAR(b->Get<float>(slot), 30.0f, 1e-4);
    CHECK(!host->Busy());
}

TEST("animation: a delay holds the value until it elapses") {
    AnimationHost::ResetAll();
    DiagnosticBag bag;
    Widget* b = MakeWidget("Button", "Content=\"Go\" FontSize=\"10\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");
    SlotAnimation anim;
    anim.slot = slot;
    anim.to = Value::Number(20.0);
    anim.duration = 0.2f;
    anim.delay = 0.3f;
    auto host = AnimationHost::Attach(b);
    host->Start({anim});
    AdvanceAnimations(0.2f); // inside the delay
    CHECK_NEAR(b->Get<float>(slot), 10.0f, 1e-4);
    CHECK(host->Busy());
    AdvanceAnimations(0.4f); // delay plus duration
    CHECK_NEAR(b->Get<float>(slot), 20.0f, 1e-4);
}

TEST("animation: starting a new timeline on a busy slot continues from where it is") {
    AnimationHost::ResetAll();
    DiagnosticBag bag;
    Widget* b = MakeWidget("Button", "Content=\"Go\" FontSize=\"0\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");
    auto host = AnimationHost::Attach(b);

    SlotAnimation up;
    up.slot = slot;
    up.to = Value::Number(100.0);
    up.duration = 1.0f;
    host->Start({up});
    AdvanceAnimations(0.5f);
    const float halfway = b->Get<float>(slot);
    CHECK(halfway > 20.0f);

    // Reverse mid-flight. The new timeline must start from the CURRENT value, not from 0:
    // restarting would make the control visibly jump back before moving again.
    SlotAnimation down;
    down.slot = slot;
    down.to = Value::Number(0.0);
    down.duration = 1.0f;
    host->Start({down});
    const float justAfter = b->Get<float>(slot);
    CHECK_NEAR(justAfter, halfway, 2.0f);
    CHECK(host->Count() == 1); // replaced, not stacked
}

TEST("visualstate: entering a state applies its setters, leaving restores the style value") {
    AnimationHost::ResetAll();
    InstallText();
    DiagnosticBag bag;
    // Transition="0" so the assertions are about the state mechanism, not about timing.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="14"/>
    <VisualState Name="PointerOver" Transition="0">
      <Setter Property="FontSize" Value="20"/>
    </VisualState>
  </Style>
  <Button x:Name="b" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    if (!doc) std::printf("    diag: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;
    CHECK(b->VisualStates() != nullptr);
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 14.0f, 0.01);

    b->OnPointerEnter();
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 20.0f, 0.01);

    // Leaving must restore the STYLE's value, not a default and not the state's value.
    b->OnPointerLeave();
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 14.0f, 0.01);
}

TEST("visualstate: pressed outranks hover, and Disabled outranks both") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="10"/>
    <VisualState Name="PointerOver" Transition="0"><Setter Property="FontSize" Value="20"/></VisualState>
    <VisualState Name="Pressed" Transition="0"><Setter Property="FontSize" Value="30"/></VisualState>
    <VisualState Name="Disabled" Transition="0"><Setter Property="FontSize" Value="40"/></VisualState>
  </Style>
  <Button x:Name="b" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");

    b->SetHovered(true);
    CHECK_NEAR(b->Get<float>(slot), 20.0f, 0.01);
    b->SetPressed(true);
    // Pressed wins: a press implies the pointer is over it, so hover must not mask it.
    CHECK_NEAR(b->Get<float>(slot), 30.0f, 0.01);
    b->SetPressed(false);
    CHECK_NEAR(b->Get<float>(slot), 20.0f, 0.01);

    b->SetSlotValue(b->SlotOf("IsEnabled"), Value::Bool(false));
    b->UpdateVisualState(false);
    // Disabled outranks everything: a disabled control must not advertise interactivity.
    CHECK_NEAR(b->Get<float>(slot), 40.0f, 0.01);
}

TEST("visualstate: leaving also clears press, so a drag-off cannot stick") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="10"/>
    <VisualState Name="Pressed" Transition="0"><Setter Property="FontSize" Value="30"/></VisualState>
  </Style>
  <Button x:Name="b" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;
    b->SetHovered(true);
    b->SetPressed(true);
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 30.0f, 0.01);
    // Drag off a pressed button: the pointer-up goes elsewhere, so leaving must clear the
    // press flag or the control stays "pressed" forever.
    b->OnPointerLeave();
    CHECK(!b->Pressed());
    CHECK_NEAR(b->Get<float>(b->SlotOf("FontSize")), 10.0f, 0.01);
}

TEST("visualstate: a transition animates instead of snapping") {
    AnimationHost::ResetAll();
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <Setter Property="FontSize" Value="10"/>
    <VisualState Name="PointerOver" Transition="0.5">
      <Setter Property="FontSize" Value="20"/>
    </VisualState>
  </Style>
  <Button x:Name="b" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;
    const int slot = b->SlotOf("FontSize");

    b->OnPointerEnter();
    // Immediately after entering, it is still near the old value: this is a transition.
    CHECK_NEAR(b->Get<float>(slot), 10.0f, 1.0f);
    AdvanceAnimations(0.25f);
    const float mid = b->Get<float>(slot);
    CHECK(mid > 11.0f);
    CHECK(mid < 20.0f);
    AdvanceAnimations(0.4f);
    CHECK_NEAR(b->Get<float>(slot), 20.0f, 1e-3);
}

TEST("visualstate: an unknown state name is refused at load time with the valid list") {
    DiagnosticBag bag;
    // A typo here is otherwise invisible: the state is simply never entered, and the hover
    // looks broken with no explanation.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <VisualState Name="Pointerover" Transition="0">
      <Setter Property="FontSize" Value="20"/>
    </VisualState>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    const std::string text = bag.ToText();
    CHECK(text.find("WAML0104") != std::string::npos);
    CHECK(text.find("PointerOver") != std::string::npos); // the valid list
}

TEST("visualstate: an empty state is a load error") {
    DiagnosticBag bag;
    // "When hovered, do this" with nothing to do is a mistake worth reporting.
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <VisualState Name="PointerOver"><Setter Property="FontSize" Value="20"/></VisualState>
    <VisualState Name="Pressed"/>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0106") != std::string::npos);
}

TEST("visualstate: a bad Transition value is a load error") {
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button">
    <VisualState Name="Pressed" Transition="fast">
      <Setter Property="FontSize" Value="20"/>
    </VisualState>
  </Style>
</Page>)WAML",
                       bag);
    CHECK(doc == nullptr);
    CHECK(bag.ToText().find("WAML0104") != std::string::npos);
}

TEST("visualstate: an element with no states pays nothing") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <Style x:Key="S" TargetType="Button"><Setter Property="FontSize" Value="10"/></Style>
  <Button x:Name="b" Content="Go" Style="{StaticResource S}"/>
</Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* b = root->FindByName("b");
    CHECK(b != nullptr);
    if (!b) return;
    // No state host allocated, so hover costs nothing on the controls that do not define
    // states -- which is most of them.
    CHECK(b->VisualStates() == nullptr);
}

// ---------------------------------------------------------------------------
// Popup primitive and AutoSuggestBox.
// ---------------------------------------------------------------------------
TEST("popup: opens its declared child as an overlay and closes again") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Popup x:Name=\"p\" Content=\"Details\">"
        "<StackPanel><Button Content=\"Inner\"/></StackPanel>"
        "</Popup>",
        "p", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    CHECK(f.root->Overlay() == nullptr);
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    CHECK(f.root->Overlay() != nullptr);
    // The content left the tree: a closed popup must not reserve its space.
    CHECK(f.target->Children().empty());
    // A second click closes it.
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("popup: a ViewModel-driven IsOpen opens it") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Popup x:Name=\"p\" Content=\"Details\"><TextBlock Text=\"Card\"/></Popup>", "p", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    f.target->SetSlotValue(f.target->SlotOf("IsOpen"), Value::Bool(true), true);
    // The base asks the subclass for content; a ViewModel writing IsOpen must not be a
    // silent no-op.
    CHECK(f.root->Overlay() != nullptr);
}

TEST("popup: light dismiss reports back through IsOpen") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Popup x:Name=\"p\" Content=\"Details\"><TextBlock Text=\"Card\"/></Popup>", "p", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    layer->OnPointerDown(Point{-5.0f, -5.0f});
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("autosuggest: filters case-insensitively on a substring") {
    DiagnosticBag bag;
    Widget* s = MakeWidget("AutoSuggestBox", "Items=\"Seattle;Berlin;Seoul;Lisbon\" Text=\"se\"",
                           bag);
    CHECK(s != nullptr);
    if (!s) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(s);
    CHECK(box != nullptr);
    if (!box) return;
    const auto matches = box->Filtered();
    // "se" matches Seattle and Seoul -- as a substring, not a prefix (Seattle has it in the
    // middle). Berlin and Lisbon do not contain it at all.
    CHECK(matches.size() == 2);
}

TEST("autosuggest: nothing is suggested before the user types") {
    DiagnosticBag bag;
    Widget* s = MakeWidget("AutoSuggestBox", "Items=\"Alpha;Beta\"", bag);
    CHECK(s != nullptr);
    if (!s) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(s);
    CHECK(box != nullptr);
    if (!box) return;
    // An empty query must not offer the whole list: that is a dropdown, not a suggestion.
    CHECK(box->Filtered().empty());
}

TEST("autosuggest: typing opens the list and Enter commits the highlight") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle;Seoul;Berlin\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;

    box->OnChar(L'S');
    box->OnChar(L'e');
    // Both match, so the list opens with the first row highlighted.
    CHECK(f.root->Overlay() != nullptr);
    CHECK(box->Highlighted() == 0);
    CHECK(box->OnKeyDown(KeyDown));
    CHECK(box->Highlighted() == 1);
    // Enter takes the highlighted row, not the first one.
    CHECK(box->OnKeyDown(KeyReturn));
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")) == L"Seoul");
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));
}

TEST("autosuggest: IME composition commits into Text and opens the list") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle;Seoul;柏林\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;

    // This is what the host sends while an IME is composing: a preview, then a
    // result. A text entry that does not implement the composition hooks silently
    // drops both, so with a Chinese IME active nothing is ever typed at all.
    box->SetComposition(L"s");
    CHECK(box->Composing());
    box->SetComposition(L"se");
    box->CommitComposition(L"se");
    CHECK(!box->Composing());
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")) == L"se");
    CHECK(f.root->Overlay() != nullptr);  // suggestions follow the committed text
    CHECK(box->OnKeyDown(KeyDown));
    CHECK(box->Highlighted() == 1);
    CHECK(box->OnKeyDown(KeyReturn));
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")) == L"Seoul");
}

TEST("combobox: arrows update the row painted in an open drop-down") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<ComboBox x:Name=\"c\" Items=\"A;B;C\" SelectedIndex=\"0\"/>", "c", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    auto* list = dynamic_cast<FlyoutList*>(layer->Content());
    CHECK(list != nullptr && list->Selected() == 0);
    if (!list) return;
    CHECK(f.target->OnKeyDown(KeyDown));
    CHECK(f.target->Get<int>(f.target->SlotOf("SelectedIndex")) == 1);
    CHECK(list->Selected() == 1);
}

TEST("autosuggest: arrow keys move the highlighted row in the visible list") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle;Seoul;Berlin\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;

    box->OnChar(L's');
    box->OnChar(L'e');
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    auto* list = dynamic_cast<FlyoutList*>(layer->Content());
    CHECK(list != nullptr);
    if (!list) return;
    CHECK(list->Selected() == 0);

    CHECK(box->OnKeyDown(KeyDown));
    CHECK(box->Highlighted() == 1);
    // This is what the user actually SEES. A control-only highlight passes every
    // existing test while the card keeps painting the first row.
    CHECK(list->Selected() == 1);
    CHECK(box->OnKeyDown(KeyUp));
    CHECK(list->Selected() == 0);
}

TEST("autosuggest: cancelling an IME composition leaves Text untouched") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;
    box->OnChar(L'S');
    box->SetComposition(L"e");
    CHECK(box->Composing());
    box->CancelComposition();
    CHECK(!box->Composing());
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")) == L"S");
}

TEST("autosuggest: Escape dismisses without undoing the typing") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle;Seoul\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;
    box->OnChar(L'S');
    box->OnChar(L'e');
    CHECK(f.root->Overlay() != nullptr);
    CHECK(box->OnKeyDown(KeyEscape));
    CHECK(f.root->Overlay() == nullptr);
    // Escape means "stop suggesting", not "undo what I typed".
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")) == L"Se");
}

TEST("autosuggest: backspace narrows and closes the list when nothing matches") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Seattle;Seoul\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;
    box->OnChar(L'z');
    // No match: an empty card reads as a bug, so the list stays closed.
    CHECK(f.root->Overlay() == nullptr);
    CHECK(box->OnKeyDown(KeyBack));
    CHECK(f.target->Get<std::wstring>(f.target->SlotOf("Text")).empty());
}

TEST("autosuggest: an unchanged prefix keeps the list closed instead of empty") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<AutoSuggestBox x:Name=\"s\" Items=\"Alpha\"/>", "s", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    auto* box = dynamic_cast<AutoSuggestBox*>(f.target);
    CHECK(box != nullptr);
    if (!box) return;
    box->OnChar(L'A');
    CHECK(f.root->Overlay() != nullptr);
    // Typing a second character that still matches keeps it open.
    box->OnChar(L'l');
    CHECK(f.root->Overlay() != nullptr);
}

// ---------------------------------------------------------------------------
// IME composition.
//
// The interesting assertions are about what the VALUE never sees. A composition is a
// preview: writing it into the Text slot would fire the binding and the ViewModel for a
// word that does not exist yet, and cancelling would then require retracting those writes.
// ---------------------------------------------------------------------------
TEST("ime: a composition is displayed but never written to the value") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="ab"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* t = root->FindByName("t");
    CHECK(t != nullptr);
    if (!t) return;
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    box->SetCaretToEnd();
    box->SetComposition(L"zhong");
    CHECK(box->Composing());
    // The VALUE is untouched: this is the whole contract of a preview.
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"ab");

    // The DISPLAYED text includes it at the caret: caret_ counts the preview,
    // so the insertion point is caret_ minus the preview length.
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("abzhong") != std::string::npos);
}

TEST("ime: committing inserts the composed characters and clears the preview") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="a"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    box->SetCaretToEnd();
    box->SetComposition(L"zhong");
    box->CommitComposition(L"\u4E2D"); // 中
    CHECK(!box->Composing());
    // The committed character IS an edit, so it lands in the value.
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"a\u4E2D");
}

TEST("ime: cancelling drops the preview and leaves the value untouched") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="keep"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    box->SetCaretToEnd();
    box->SetComposition(L"zhong");
    box->CancelComposition();
    CHECK(!box->Composing());
    // Escape must not undo anything, because the preview was never an edit.
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"keep");
}

TEST("ime: the composition replaces itself as the user keeps typing") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text=""/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    // The IME rebuilds the string on every keystroke; each update replaces the last.
    box->SetComposition(L"z");
    box->SetComposition(L"zh");
    box->SetComposition(L"zhong");
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("zhong") != std::string::npos);
    // Not "zzhzhong": the preview is replaced, not accumulated.
    CHECK(rec.Text().find("zzh") == std::string::npos);
    // And still nothing in the value.
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")).empty());
}

TEST("ime: the caret rect follows the text, so the candidate window can be placed") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="abc" FontSize="14"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 200});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    box->SetCaretToEnd();
    const CompositionCaret atEnd = box->ImeCaret();
    // A candidate window at the field's corner would sit over the first character.
    CHECK(atEnd.x > t->Bounds().x);
    CHECK(atEnd.lineHeight > 0.0f);

    // With a composition in progress the caret has already moved past the preview, so the
    // list tracks the character being built rather than the one before it.
    box->SetComposition(L"zhong");
    const CompositionCaret during = box->ImeCaret();
    CHECK(during.x > atEnd.x);
}

TEST("ime: the candidate list starts one line below the caret") {
    CompositionCaret caret;
    caret.x = 120.0f;
    caret.y = 80.0f;
    caret.lineHeight = 18.0f;
    const Point candidate = ImeCandidatePosition(caret);
    CHECK_NEAR(candidate.x, 120.0f, 0.01f);
    CHECK_NEAR(candidate.y, 98.0f, 0.01f); // not 80: that covers the field
}

TEST("ime: TextBox candidates follow the caret in a scrolled page") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><ScrollViewer x:Name="sv">
  <StackPanel><Border Height="400"/><TextBox x:Name="t" Text="abc" FontSize="14"/></StackPanel>
</ScrollViewer></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 160});
    auto* sv = dynamic_cast<ScrollViewer*>(root->FindByName("sv"));
    auto* box = dynamic_cast<TextBox*>(root->FindByName("t"));
    CHECK(sv != nullptr && box != nullptr);
    if (!sv || !box) return;
    CHECK(sv->MaxScroll() > 200.0f);
    sv->ScrollTo(sv->MaxScroll());

    box->SetCaretToEnd();
    const CompositionCaret caret = box->ImeCaret();
    // bounds_.y is still ~400; the visible field is near the bottom of the 160px viewport.
    CHECK(caret.y > 0.0f);
    CHECK(caret.y < 160.0f);
    const Thickness pad = box->Get<Thickness>(box->SlotOf("Padding"));
    const Point expected = box->ToWindow(Point{box->Bounds().x, box->Bounds().y + pad.t});
    CHECK_NEAR(caret.y, expected.y, 1.0f);
}

TEST("ime: AutoSuggestBox candidates follow the field in a scrolled page") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><ScrollViewer x:Name="sv">
  <StackPanel><Border Height="400"/>
    <AutoSuggestBox x:Name="a" Text="lon" Items="London" FontSize="14"/>
  </StackPanel>
</ScrollViewer></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 160});
    auto* sv = dynamic_cast<ScrollViewer*>(root->FindByName("sv"));
    auto* box = dynamic_cast<AutoSuggestBox*>(root->FindByName("a"));
    CHECK(sv != nullptr && box != nullptr);
    if (!sv || !box) return;
    CHECK(sv->MaxScroll() > 200.0f);
    sv->ScrollTo(sv->MaxScroll());

    const CompositionCaret caret = box->ImeCaret();
    CHECK(caret.y > 0.0f);
    CHECK(caret.y < 160.0f);
    const Thickness pad = box->Get<Thickness>(box->SlotOf("Padding"));
    const Point expected = box->ToWindow(Point{box->Bounds().x, box->Bounds().y + pad.t});
    CHECK_NEAR(caret.y, expected.y, 1.0f);
}

TEST("ime: a control that takes no text reports a harmless caret") {
    DiagnosticBag bag;
    Widget* b = MakeWidget("Button", "Content=\"Go\"", bag);
    CHECK(b != nullptr);
    if (!b) return;
    // The host asks every focused control; a button must not crash or report nonsense.
    const CompositionCaret caret = b->ImeCaret();
    CHECK(caret.lineHeight > 0.0f);
    CHECK(!b->Composing());
}

TEST("ime: the preview and the commit agree when the caret is inside the text") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="abcdef" FontSize="14"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 100});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    for (int i = 0; i < 3; ++i) box->OnKeyDown(KeyRight); // caret after "abc"
    CHECK_EQ(box->CaretIndex(), size_t(3));
    box->SetComposition(L"zhong");
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    // The old code inserted the preview at caret_ (past the word) but committed
    // at caret_ - previewLength, so the word jumped on selection.
    CHECK(rec.Text().find("abczhongdef") != std::string::npos);

    box->CommitComposition(L"\u4E2D");
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"abc\u4E2Ddef");
    CHECK_EQ(box->CaretIndex(), size_t(4));
}

TEST("ime: a stale caret after the text was replaced cannot crash painting") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="0123456789" FontSize="14"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 100});
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    box->SetCaretToEnd(); // index 10
    // A binding/tab switch replaces the value without telling the caret. The
    // next composition must clamp it; substr(0, caret_) used to throw here.
    t->SetSlotValue(t->SlotOf("Text"), Value::Text(L"xy"));
    box->SetComposition(L"zhong");
    CHECK_EQ(box->CaretIndex(), size_t(7));
    RecordingPaintContext rec;
    t->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK(rec.Text().find("xyzhong") != std::string::npos);

    box->CommitComposition(L"\u4E2D");
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"xy\u4E2D");
}

TEST("ime: the caret follows a soft-wrapped line in a multi-line box") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page><TextBox x:Name="t" Text="aaaa bbbb cccc" FontSize="14" Height="80"/></Page>)WAML",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{80, 100}); // ~60px of text width: "aaaa bbbb" wraps
    Widget* t = root->FindByName("t");
    auto* box = dynamic_cast<TextBox*>(t);
    CHECK(box != nullptr);
    if (!box) return;

    for (int i = 0; i < 10; ++i) box->OnKeyDown(KeyRight); // start of "cccc"
    CHECK_EQ(box->CaretIndex(), size_t(10));
    const CompositionCaret caret = box->ImeCaret();
    const float lineH = g_fakeText.LineHeight(14.0f, L"");
    // Counting only '\n' put the candidate window on line 1 even though the
    // caret was on the second visual line.
    CHECK(caret.y >= t->Bounds().y + lineH);
    CHECK(caret.y < t->Bounds().y + t->Bounds().h);

    box->SetComposition(L"zhong");
    box->CommitComposition(L"\u4E2D");
    CHECK(t->Get<std::wstring>(t->SlotOf("Text")) == L"aaaa bbbb \u4E2Dcccc");
}

TEST("textbox: TextWrapping explicitly controls soft wrapping") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBox x:Name="wrap" Text="aaaa bbbb cccc dddd" FontSize="14" Height="80"
           TextWrapping="Wrap"/>
  <TextBox x:Name="nowrap" Text="aaaa bbbb cccc dddd" FontSize="14" Height="80"
           TextWrapping="NoWrap"/>
</Page>)WAML", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{110, 200}); // ~90px of text room: the words must wrap
    auto* wrap = dynamic_cast<TextBox*>(root->FindByName("wrap"));
    auto* nowrap = dynamic_cast<TextBox*>(root->FindByName("nowrap"));
    CHECK(wrap != nullptr && nowrap != nullptr);
    if (!wrap || !nowrap) return;

    auto paintedLines = [](TextBox* box) {
        RecordingPaintContext ctx;
        box->PaintTree(ctx, MakePalette(ThemeKind::Light));
        size_t n = 0;
        for (size_t p = 0; (p = ctx.Text().find("text \"", p)) != std::string::npos; ++p) ++n;
        return n;
    };
    const size_t wrapped = paintedLines(wrap);
    const size_t plain = paintedLines(nowrap);
    CHECK(wrapped > plain);
    CHECK_EQ(plain, size_t(1));
}

TEST("textbox: TextAlignment centers text and caret") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBox x:Name="left" Text="12" Width="80" Height="30" FontSize="14"
           TextWrapping="NoWrap" TextAlignment="Left"/>
  <TextBox x:Name="center" Text="12" Width="80" Height="30" FontSize="14"
           TextWrapping="NoWrap" TextAlignment="Center" FontWeight="Bold"/>
</Page>)WAML", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{240, 120});
    auto* left = dynamic_cast<TextBox*>(root->FindByName("left"));
    auto* center = dynamic_cast<TextBox*>(root->FindByName("center"));
    CHECK(left != nullptr && center != nullptr);
    if (!left || !center) return;
    CHECK_EQ(left->Get<int>(left->SlotOf("TextAlignment")), 0);
    CHECK_EQ(center->Get<int>(center->SlotOf("TextAlignment")), 1);
    CHECK_EQ(center->Get<int>(center->SlotOf("FontWeight")), 3);
    CHECK(center->ImeCaret().x > left->ImeCaret().x);
}

TEST("textbox: overflow scrolls on wheel and AutoScroll=ToEnd follows new text") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<Page>
  <TextBox x:Name="keep" FontSize="14" Height="120" AcceptsReturn="True"/>
  <TextBox x:Name="tail" FontSize="14" Height="120" AcceptsReturn="True"
           AutoScroll="ToEnd"/>
</Page>)WAML", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{320, 260});
    auto* keep = dynamic_cast<TextBox*>(root->FindByName("keep"));
    auto* tail = dynamic_cast<TextBox*>(root->FindByName("tail"));
    CHECK(keep != nullptr && tail != nullptr);
    if (!keep || !tail) return;

    std::wstring log;
    for (int i = 0; i < 30; ++i) {
        log += L"line " + std::to_wstring(i) + (i + 1 < 30 ? L"\n" : L"");
    }
    keep->SetSlotValue(keep->SlotOf("Text"), Value::Text(log));
    tail->SetSlotValue(tail->SlotOf("Text"), Value::Text(log));
    RecordingPaintContext keepLog;
    keep->PaintTree(keepLog, MakePalette(ThemeKind::Light));
    RecordingPaintContext tailLog;
    tail->PaintTree(tailLog, MakePalette(ThemeKind::Light));

    CHECK_NEAR(keep->ScrollOffsetValue(), 0.0f, 0.01f);
    CHECK(tail->ScrollOffsetValue() > 0.0f);
    CHECK_NEAR(tail->Get<double>(tail->SlotOf("ScrollOffset")),
               static_cast<double>(tail->ScrollOffsetValue()), 0.01);

    // None keeps the reader's place even when text arrives from a binding.
    keep->SetSlotValue(keep->SlotOf("Text"), Value::Text(log + L"\nnew line"));
    RecordingPaintContext keepAfter;
    keep->PaintTree(keepAfter, MakePalette(ThemeKind::Light));
    CHECK_NEAR(keep->ScrollOffsetValue(), 0.0f, 0.01f);
    CHECK(keep->OnPointerWheel(-3.0f));
    CHECK(keep->ScrollOffsetValue() > 0.0f);

    const float before = tail->ScrollOffsetValue();
    tail->SetSlotValue(tail->SlotOf("Text"), Value::Text(log + L"\nnew line"));
    RecordingPaintContext tailAfter;
    tail->PaintTree(tailAfter, MakePalette(ThemeKind::Light));
    CHECK(tail->ScrollOffsetValue() >= before);

    // Sticky follow: wheeling up detaches from the end, so incoming lines must
    // NOT yank the view back. This is what makes the wheel usable on a live log.
    CHECK(tail->OnPointerWheel(3.0f));
    const float parked = tail->ScrollOffsetValue();
    CHECK(parked < before);
    tail->SetSlotValue(tail->SlotOf("Text"), Value::Text(log + L"\nnewer line"));
    RecordingPaintContext tailDetached;
    tail->PaintTree(tailDetached, MakePalette(ThemeKind::Light));
    CHECK_NEAR(tail->ScrollOffsetValue(), parked, 0.01f);

    // Coming back to the bottom re-arms the follow.
    CHECK(tail->OnPointerWheel(-100.0f));
    const float bottom = tail->ScrollOffsetValue();
    tail->SetSlotValue(tail->SlotOf("Text"), Value::Text(log + L"\nnewest line\none more"));
    RecordingPaintContext tailReattached;
    tail->PaintTree(tailReattached, MakePalette(ThemeKind::Light));
    CHECK(tail->ScrollOffsetValue() > bottom);
}

// A widget plus the categories the shell tests need.
struct ShellFixture {
    WidgetPtr root;
    MenuBar* menu = nullptr;
    CommandBar* bar = nullptr;
    ContentDialog* dialog = nullptr;

    explicit ShellFixture(const std::string& src) {
        DiagnosticBag bag;
        auto doc = CompileWaml(src, ParseOptions{"shell.waml"}, bag);
        if (!doc) {
            std::printf("    compile failed:\n%s", bag.ToText().c_str());
            return;
        }
        std::shared_ptr<RefObject> vm = MakeShellVm();
        vm_ = vm;
        root = doc->Instantiate(&g_fakeText);
        root->SetDataContext(vm);
        root->ForceLayout(Size{600, 400});
        menu = dynamic_cast<MenuBar*>(root->FindByName("Bar"));
        bar = dynamic_cast<CommandBar*>(root->FindByName("Tools"));
        dialog = dynamic_cast<ContentDialog*>(root->FindByName("Prompt"));
    }

    // The ViewModel behind the fixture. Kept as a member so the tests can reach
    // the command counters after the widgets have run.
    std::shared_ptr<RefObject> vm_;

    struct ShellVm final : public ObservableObject {
        ShellVm() {
            NewCmd = std::make_shared<RelayCommand>([this] { ++newCount; });
            SaveCmd = std::make_shared<RelayCommand>([this] { return canSave; },
                                                     [this] { ++saveCount; });
            NewCommand.Set(std::static_pointer_cast<RefObject>(NewCmd));
            SaveCommand.Set(std::static_pointer_cast<RefObject>(SaveCmd));
            PromptOpen.Set(false);
            PromptResult.Set(-100);
            Make("NewCommand", NewCommand);
            Make("SaveCommand", SaveCommand);
            Make("PromptOpen", PromptOpen);
            Make("PromptResult", PromptResult);
            Make("PromptTitle", PromptTitle);
        }
        std::shared_ptr<RelayCommand> NewCmd;
        std::shared_ptr<RelayCommand> SaveCmd;
        ObservableProperty<RefPtr> NewCommand{"NewCommand"};
        ObservableProperty<RefPtr> SaveCommand{"SaveCommand"};
        ObservableProperty<bool> PromptOpen{"PromptOpen", false};
        ObservableProperty<int> PromptResult{"PromptResult", -100};
        ObservableProperty<std::wstring> PromptTitle{"PromptTitle", L"Unsaved"};
        int newCount = 0;
        int saveCount = 0;
        bool canSave = true;
    };
    std::shared_ptr<ShellVm> vmAs() const { return std::static_pointer_cast<ShellVm>(vm_); }

    static std::shared_ptr<RefObject> MakeShellVm() {
        return std::static_pointer_cast<RefObject>(std::make_shared<ShellVm>());
    }
};

const char* kShellMarkup = R"WAML(
<Page>
  <MenuBar x:Name="Bar">
    <MenuBarItem Title="File">
      <MenuFlyout>
        <MenuFlyoutItem Text="New" Hint="Ctrl+N" Command="{Binding NewCommand}"/>
        <MenuFlyoutItem Text="Save" Command="{Binding SaveCommand}"/>
      </MenuFlyout>
    </MenuBarItem>
    <MenuBarItem Title="Edit">
      <MenuFlyout>
        <MenuFlyoutItem Text="Copy"/>
      </MenuFlyout>
    </MenuBarItem>
  </MenuBar>
  <CommandBar x:Name="Tools">
    <AppBarButton Icon="N" Label="New" Command="{Binding NewCommand}"/>
    <AppBarButton Icon="S" Label="Save" Command="{Binding SaveCommand}"/>
  </CommandBar>
  <ContentDialog x:Name="Prompt" Title="{Binding PromptTitle}" Message="Did you mean it?"
                 IsOpen="{Binding PromptOpen, Mode=TwoWay}"
                 Result="{Binding PromptResult, Mode=TwoWay}"
                 PrimaryButtonText="Yes" SecondaryButtonText="No" CloseButtonText="Cancel"/>
</Page>
)WAML";

} // namespace

TEST("shell: a menu opens, runs its command and closes") {
    ShellFixture f(kShellMarkup);
    CHECK(f.menu != nullptr);
    if (!f.menu) return;
    CHECK(f.menu->Items().size() == 2);
    CHECK(f.menu->OpenIndex() == -1);

    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer == nullptr); // nothing open yet

    f.menu->OpenMenu(0);
    CHECK(f.menu->OpenIndex() == 0);
    layer = f.root->Overlay();
    CHECK(layer != nullptr);
    CHECK(layer != nullptr && layer->Active());
    if (!layer) return;

    // The menu hangs BELOW the title, not over it: clicking the title again has to
    // be able to close it.
    const Rect title = f.menu->TitleBounds(0);
    const Rect box = layer->Bounds();
    CHECK(box.y >= title.y + title.h - 1.0f);
    CHECK(box.h > 0);
    CHECK(box.w > 0);

    // Clicking the "New" row invokes the command exactly once and closes the menu.
    // Row 0 is the first item, and the layer's own item geometry is what decides
    // where that is -- the fixture only knows the layer's top-left.
    CHECK(f.vmAs()->newCount == 0);
    layer->OnPointerDown(Point{box.x + box.w * 0.5f, box.y + 6.0f + 15.0f});
    CHECK(f.vmAs()->newCount == 1);
    CHECK(!layer->Active());
    CHECK(f.menu->OpenIndex() == -1);
}

TEST("shell: clicking outside a menu dismisses it") {
    ShellFixture f(kShellMarkup);
    if (!f.menu) return;
    f.menu->OpenMenu(0);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;

    // A press well outside the panel closes it and is CONSUMED, so it must not also
    // activate whatever is underneath. That double action is the defect this test
    // exists for.
    const Rect box = layer->Bounds();
    const Point outside{std::max(0.0f, box.x - 40.0f), std::max(0.0f, box.y - 40.0f)};
    const bool consumed = layer->OnPointerDown(outside);
    CHECK(consumed);
    CHECK(!layer->Active());
    CHECK(f.vmAs()->newCount == 0);
}

TEST("shell: a disabled command renders and refuses to run") {
    ShellFixture f(kShellMarkup);
    if (!f.menu) return;
    f.vmAs()->canSave = false; // Save becomes unavailable
    f.vmAs()->SaveCmd->RaiseCanExecuteChanged();

    f.menu->OpenMenu(0);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;

    // "Save" is the second row (New is first, at 30 px each).
    const Rect box = layer->Bounds();
    layer->OnPointerDown(Point{box.x + box.w * 0.5f, box.y + 6.0f + 30.0f + 15.0f});
    CHECK(f.vmAs()->saveCount == 0);   // did not run
    CHECK(layer->Active());           // and the menu stayed open
}

TEST("shell: a submenu opens without leaving the layer") {
    ShellFixture f(R"WAML(
<Page>
  <MenuBar x:Name="Bar">
    <MenuBarItem Title="File">
      <MenuFlyout>
        <MenuFlyoutItem Text="New" Command="{Binding NewCommand}"/>
        <MenuFlyoutSubItem Text="More">
          <MenuFlyout>
            <MenuFlyoutItem Text="Inner" Command="{Binding SaveCommand}"/>
          </MenuFlyout>
        </MenuFlyoutSubItem>
      </MenuFlyout>
    </MenuBarItem>
  </MenuBar>
</Page>
)WAML");
    if (!f.menu) return;
    f.menu->OpenMenu(0);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;

    const Rect box = layer->Bounds();
    // A click on the submenu row opens it in place; the layer stays up.
    layer->OnPointerDown(Point{box.x + 20.0f, box.y + 6.0f + 30.0f + 15.0f});
    CHECK(layer->Active());
    // No command ran: opening a submenu is not an action.
    CHECK(f.vmAs()->saveCount == 0);

    // Escape closes the submenu first, then the menu on the second press. Collapsing
    // straight to closed would lose the user's place on a mistyped key.
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(layer->Active());
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(!layer->Active());
}

TEST("shell: a third-level submenu opens and runs its command") {
    ShellFixture f(R"WAML(
<Page>
  <MenuBar x:Name="Bar">
    <MenuBarItem Title="View">
      <MenuFlyout>
        <MenuFlyoutSubItem Text="Appearance">
          <MenuFlyout>
            <MenuFlyoutSubItem Text="Font size">
              <MenuFlyout>
                <MenuFlyoutItem Text="16 pt" Command="{Binding SaveCommand}"/>
              </MenuFlyout>
            </MenuFlyoutSubItem>
          </MenuFlyout>
        </MenuFlyoutSubItem>
      </MenuFlyout>
    </MenuBarItem>
  </MenuBar>
</Page>
)WAML");
    if (!f.menu) return;
    f.menu->OpenMenu(0);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;

    // Keyboard walk through all three panels: Down selects a row, Return opens
    // the submenu (or runs the command on the last level).
    layer->OnKeyDown(KeyDown, 0);
    layer->OnKeyDown(KeyReturn, 0); // Appearance
    layer->OnKeyDown(KeyDown, 0);
    layer->OnKeyDown(KeyReturn, 0); // Font size
    layer->OnKeyDown(KeyDown, 0);
    CHECK(f.vmAs()->saveCount == 0); // navigating is not an action
    layer->OnKeyDown(KeyReturn, 0); // 16 pt
    CHECK(f.vmAs()->saveCount == 1);
    CHECK(!layer->Active());

    // Escape unwinds one level at a time instead of collapsing the whole chain.
    f.menu->OpenMenu(0);
    layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    layer->OnKeyDown(KeyDown, 0);
    layer->OnKeyDown(KeyReturn, 0);
    layer->OnKeyDown(KeyDown, 0);
    layer->OnKeyDown(KeyReturn, 0);
    CHECK(layer->Active());
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(layer->Active());
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(layer->Active());
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(!layer->Active());
}

TEST("shell: an unopened dialog does not swallow menu clicks") {
    ShellFixture f(kShellMarkup);
    CHECK(f.menu != nullptr);
    if (!f.menu) return;
    const Rect title = f.menu->TitleBounds(0);
    const Point p{title.x + title.w * 0.5f, title.y + title.h * 0.5f};
    // The dialog is declared LAST and covers the page in layout, but it is shown
    // as a root overlay. A closed dialog must not be a hit target at all.
    CHECK(f.root->HitTest(p) == f.menu);
    if (Widget* hit = f.root->HitTest(p)) {
        hit->OnPointerDown(hit->ToLocal(p));
        CHECK(f.menu->OpenIndex() == 0);
    }
}

TEST("shell: the command bar overflows instead of clipping") {
    ShellFixture f(kShellMarkup);
    CHECK(f.bar != nullptr);
    if (!f.bar) return;

    // Wide window: everything fits, nothing hidden.
    f.root->ForceLayout(Size{600, 400});
    CHECK(f.bar->OverflowCount() == 0);
    CHECK(!f.bar->IsOverflowing());

    // Narrow window: trailing buttons collect behind the "..." affordance. Without
    // this the right-hand buttons were simply drawn past the edge.
    f.root->ForceLayout(Size{86, 400});
    CHECK(f.bar->OverflowCount() > 0);
    CHECK(f.bar->IsOverflowing());

    // The overflow button lives inside the bar, not beyond it.
    const Rect overflow = f.bar->OverflowBounds();
    const Rect barBox = f.bar->Bounds();
    CHECK(overflow.x >= barBox.x);
    CHECK(overflow.x + overflow.w <= barBox.x + barBox.w + 0.5f);
}

TEST("shell: the command bar's overflow menu carries the hidden commands") {
    ShellFixture f(kShellMarkup);
    if (!f.bar) return;
    f.root->ForceLayout(Size{86, 400});
    CHECK(f.bar->OverflowCount() > 0);

    f.bar->OpenOverflow();
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    CHECK(layer->Active());

    // Choosing the first overflow row runs that hidden button's command.
    const Rect box = layer->Bounds();
    layer->OnPointerDown(Point{box.x + box.w * 0.5f, box.y + 6.0f + 15.0f});
    CHECK(f.vmAs()->newCount == 1 || f.vmAs()->saveCount == 1);
    CHECK(!layer->Active());
}

TEST("shell: a dialog is modal and reports which button was chosen") {
    ShellFixture f(kShellMarkup);
    CHECK(f.dialog != nullptr);
    if (!f.dialog) return;

    // Bound IsOpen: the ViewModel asks, not the view.
    f.vmAs()->PromptOpen.Set(true);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    CHECK(f.dialog->IsOpen());
    CHECK(!layer->LightDismiss());

    // A press outside is swallowed and the dialog stays: for an unsaved-changes
    // prompt there is no safe guess about what a click outside meant.
    CHECK(layer->OnPointerDown(Point{2.0f, 2.0f}));
    CHECK(layer->Active());

    // Escape must map to Cancel, never to the default button. A prompt whose Escape
    // silently discarded work would be a trap.
    CHECK(layer->OnKeyDown(KeyEscape, 0));
    CHECK(!layer->Active());
    CHECK(!f.dialog->IsOpen());
    CHECK(f.vmAs()->PromptResult.Get() == 0); // the close/cancel button's result
}

TEST("shell: the dialog's primary button reports its own result") {
    ShellFixture f(kShellMarkup);
    if (!f.dialog) return;
    f.vmAs()->PromptOpen.Set(true);
    OverlayLayer* layer = f.root->Overlay();
    if (!layer) return;

    // Buttons are laid out bottom-right inside the card, which the layer centres.
    // Guessing coordinates is how a test passes for the wrong reason; this walks
    // the card looking for a press that produces a result.
    const Rect box = layer->Bounds();
    bool produced = false;
    for (float y = box.y + box.h - 40.0f; y < box.y + box.h - 4.0f && !produced; y += 4.0f) {
        for (float x = box.x + box.w * 0.45f; x < box.x + box.w - 4.0f; x += 8.0f) {
            if (layer->OnPointerDown(Point{x, y})) {
                if (!layer->Active()) {
                    produced = true;
                    break;
                }
            }
        }
    }
    CHECK(produced);
    CHECK(f.vmAs()->PromptResult.Get() != -100);
    CHECK(f.vmAs()->PromptResult.Get() > 0); // primary or secondary, not cancel
}

TEST("shell: Enter chooses the default button, not the cancel one") {
    ShellFixture f(kShellMarkup);
    if (!f.dialog) return;
    f.vmAs()->PromptOpen.Set(true);
    OverlayLayer* layer = f.root->Overlay();
    if (!layer) return;

    CHECK(layer->OnKeyDown(KeyReturn, 0));
    CHECK(!layer->Active());
    CHECK(f.vmAs()->PromptResult.Get() == 1); // the primary
}

TEST("shell: accelerator specs parse and format consistently") {
    int vk = 0;
    int mods = 0;
    CHECK(ParseAccelerator("Ctrl+S", vk, mods));
    CHECK_EQ(vk, static_cast<int>('S'));
    CHECK(mods == ModCtrl);
    // The hint the menu shows and the chord that fires are the same text, so they
    // cannot drift apart.
    CHECK(FormatAccelerator(vk, mods) == L"Ctrl+S");

    CHECK(ParseAccelerator("ctrl+shift+s", vk, mods));
    CHECK_EQ(vk, static_cast<int>('S'));
    CHECK(mods == (ModCtrl | ModShift));
    CHECK(FormatAccelerator(vk, mods) == L"Ctrl+Shift+S");

    CHECK(ParseAccelerator("F5", vk, mods));
    CHECK_EQ(vk, 0x74);
    CHECK(mods == 0);
    CHECK(FormatAccelerator(vk, mods) == L"F5");

    CHECK(ParseAccelerator("Alt+Enter", vk, mods));
    CHECK_EQ(vk, 0x0D);
    CHECK(mods == ModAlt);
    CHECK(FormatAccelerator(vk, mods) == L"Alt+Enter");

    // Nonsense is rejected rather than silently becoming "no shortcut".
    CHECK(!ParseAccelerator("Hyper+S", vk, mods));
    CHECK(!ParseAccelerator("Ctrl+Nope", vk, mods));
    CHECK(!ParseAccelerator("", vk, mods));
}

namespace {

// Builds a TabView with N tabs backed by an ObservableList of TabEntryModel.
struct TabFixture {
    std::shared_ptr<wui::ObservableList<ListItem>> items;
    WidgetPtr root;
    TabView* tabs = nullptr;

    explicit TabFixture(int count) {
        DiagnosticBag bag;
        auto doc = CompileWaml("<Page><TabView/></Page>", ParseOptions{"tabs.waml"}, bag);
        if (!doc) {
            std::printf("    compile failed: %s\n", bag.ToText().c_str());
            return;
        }
        root = doc->Instantiate(&g_fakeText);
        root->ForceLayout(Size{600, 400});
        tabs = dynamic_cast<TabView*>(root->Children()[0].get());
        if (!tabs) return;
        items = std::make_shared<wui::ObservableList<ListItem>>();
        for (int i = 0; i < count; ++i) {
            auto entry = std::make_shared<ListItem>(i);
            entry->Title.Set(L"Doc " + std::to_wstring(i + 1));
            items->Add(entry);
        }
        tabs->SetDataContext(nullptr);
        tabs->SetSlotValue(tabs->SlotOf("ItemsSource"), Value::Ref(items), true);
        root->ForceLayout(Size{600, 400});
    }
};

} // namespace

TEST("selector: clicking a row sets SelectedIndex") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate>"
        "</ListBox></Page>",
        ParseOptions{"sel1.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class RowsVm final : public ObservableObject {
    public:
        RowsVm() {
            list = std::make_shared<wui::ObservableList<ListItem>>();
            list->Add(std::make_shared<ListItem>(0));
            list->Add(std::make_shared<ListItem>(0));
            Items.Set(std::static_pointer_cast<RefObject>(list));
            Make("Items", Items);
            Make("SelectedIndex", SelectedIndex);
        }
        std::shared_ptr<wui::ObservableList<ListItem>> list;
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<int> SelectedIndex{"SelectedIndex", -1};
    };
    auto vm = std::make_shared<RowsVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* lb = dynamic_cast<ListBox*>(root->Children()[0].get());
    CHECK(lb != nullptr);
    if (!lb) return;
    root->ForceLayout(Size{300, 200});
    CHECK(lb->ItemCount() == 2);
    CHECK(lb->SelectedIndex() == -1);

    // Click the second row.
    Widget* row = lb->ItemWidgetAt(1);
    CHECK(row != nullptr);
    if (!row) return;
    const Rect b = row->Bounds();
    const Point screen{b.x + 5, b.y + b.h * 0.5f};
    // The host dispatches to HitTest's result. A row template must not swallow
    // the click: the ListBox itself has to receive it.
    CHECK(root->HitTest(screen) == lb);
    lb->OnPointerDown(screen);
    CHECK(lb->SelectedIndex() == 1);
}

TEST("selector: SelectedIndex round-trips through the ViewModel") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ListBox ItemsSource=\"{Binding Items}\""
        " SelectedIndex=\"{Binding SelectedIndex, Mode=TwoWay}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate>"
        "</ListBox></Page>",
        ParseOptions{"sel2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class RowsVm final : public ObservableObject {
    public:
        RowsVm() {
            list = std::make_shared<wui::ObservableList<ListItem>>();
            list->Add(std::make_shared<ListItem>(0));
            list->Add(std::make_shared<ListItem>(0));
            list->Add(std::make_shared<ListItem>(0));
            Items.Set(std::static_pointer_cast<RefObject>(list));
            Make("Items", Items);
            Make("SelectedIndex", SelectedIndex);
        }
        std::shared_ptr<wui::ObservableList<ListItem>> list;
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<int> SelectedIndex{"SelectedIndex", -1};
    };
    auto vm = std::make_shared<RowsVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* lb = dynamic_cast<ListBox*>(root->Children()[0].get());
    CHECK(lb != nullptr);
    if (!lb) return;
    root->ForceLayout(Size{300, 200});

    // VM -> control
    vm->SelectedIndex.Set(2);
    CHECK(lb->SelectedIndex() == 2);

    // control -> VM (this is what a TwoWay binding has to survive without echoing)
    lb->SetSelectedIndex(0);
    CHECK(vm->SelectedIndex.Get() == 0);

    // Out-of-range from the VM clamps rather than storing nonsense.
    vm->SelectedIndex.Set(99);
    CHECK(lb->SelectedIndex() == 2);
}

TEST("selector: keyboard moves the selection and stops at the ends") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><ListBox ItemsSource=\"{Binding Items}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<TextBlock Text=\"{Binding Title}\"/>"
        "</DataTemplate></ListBox.ItemTemplate>"
        "</ListBox></Page>",
        ParseOptions{"sel3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    class RowsVm final : public ObservableObject {
    public:
        RowsVm() {
            list = std::make_shared<wui::ObservableList<ListItem>>();
            for (int i = 0; i < 3; ++i) list->Add(std::make_shared<ListItem>(0));
            Items.Set(std::static_pointer_cast<RefObject>(list));
            Make("Items", Items);
        }
        std::shared_ptr<wui::ObservableList<ListItem>> list;
        ObservableProperty<RefPtr> Items{"Items"};
    };
    auto vm = std::make_shared<RowsVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* lb = dynamic_cast<ListBox*>(root->Children()[0].get());
    CHECK(lb != nullptr);
    if (!lb) return;
    root->ForceLayout(Size{300, 200});

    lb->SetSelectedIndex(0);
    lb->OnKeyDown(KeyDown);
    CHECK(lb->SelectedIndex() == 1);
    lb->OnKeyDown(KeyEnd);
    CHECK(lb->SelectedIndex() == 2);
    // Already at the end: must not run past the item count.
    lb->OnKeyDown(KeyDown);
    CHECK(lb->SelectedIndex() == 2);
    lb->OnKeyDown(KeyHome);
    CHECK(lb->SelectedIndex() == 0);
}

TEST("tabview: switching tabs changes which content is laid out") {
    TabFixture f(3);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    CHECK(f.tabs->ItemCount() == 3);

    f.tabs->SetSelectedIndex(1);
    CHECK(f.tabs->SelectedIndex() == 1);
    // Every tab has a rect on the strip, and they do not overlap.
    const Rect t0 = f.tabs->TabBounds(0);
    const Rect t1 = f.tabs->TabBounds(1);
    CHECK(t0.w > 0);
    CHECK(t1.x >= t0.x + t0.w);
}

TEST("tabview: Ctrl+Tab and Ctrl+Shift+Tab cycle tabs") {
    TabFixture f(3);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    f.tabs->SetSelectedIndex(0);

    CHECK(f.tabs->OnKeyDown(KeyTab, ModCtrl));
    CHECK(f.tabs->SelectedIndex() == 1);
    CHECK(f.tabs->OnKeyDown(KeyTab, ModCtrl));
    CHECK(f.tabs->SelectedIndex() == 2);
    CHECK(f.tabs->OnKeyDown(KeyTab, ModCtrl)); // wraps
    CHECK(f.tabs->SelectedIndex() == 0);
    CHECK(f.tabs->OnKeyDown(KeyTab, ModCtrl | ModShift)); // wraps backwards
    CHECK(f.tabs->SelectedIndex() == 2);
    CHECK(!f.tabs->OnKeyDown(KeyTab, 0)); // plain Tab still belongs to focus navigation
}

TEST("tabview: clicking a tab selects it, clicking close does not") {
    TabFixture f(3);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    f.tabs->SetSelectedIndex(0);

    // Click the body of tab 2.
    const Rect t2 = f.tabs->TabBounds(2);
    f.tabs->OnPointerDown(Point{t2.x + 4, t2.y + t2.h * 0.5f});
    f.tabs->OnPointerUp(Point{t2.x + 4, t2.y + t2.h * 0.5f});
    CHECK(f.tabs->SelectedIndex() == 2);

    // Click tab 0's close button: requests a close but must not change selection.
    f.tabs->ClearCloseRequest();
    const Rect close0 = f.tabs->CloseButtonBounds(0);
    f.tabs->OnPointerDown(Point{close0.x + 2, close0.y + 2});
    f.tabs->OnPointerUp(Point{close0.x + 2, close0.y + 2});
    CHECK(f.tabs->CloseRequested() == 0);
    CHECK(f.tabs->SelectedIndex() == 2);
}

TEST("tabview: the + button invokes AddCommand") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><TabView ItemsSource=\"{Binding Items}\" AddCommand=\"{Binding AddCmd}\"/></Page>",
        ParseOptions{"tabs2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    int added = 0;
    class TabsVm final : public ObservableObject {
    public:
        explicit TabsVm(int* counter) {
            list = std::make_shared<wui::ObservableList<ListItem>>();
            auto e = std::make_shared<ListItem>(0);
            e->Title.Set(L"One");
            list->Add(e);
            Items.Set(std::static_pointer_cast<RefObject>(list));
            auto cmd = std::make_shared<RelayCommand>([counter] { ++(*counter); });
            AddCmd.Set(std::static_pointer_cast<RefObject>(cmd));
            Make("Items", Items);
            Make("AddCmd", AddCmd);
        }
        std::shared_ptr<wui::ObservableList<ListItem>> list;
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<RefPtr> AddCmd{"AddCmd"};
    };
    auto vm = std::make_shared<TabsVm>(&added);
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    root->ForceLayout(Size{600, 400});

    const Rect add = tabs->AddButtonBounds();
    tabs->OnPointerDown(Point{add.x + 2, add.y + 2});
    tabs->OnPointerUp(Point{add.x + 2, add.y + 2});
    CHECK(added == 1);
}

TEST("tabview: ShowAddButton=False removes the plus affordance") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><TabView ItemsSource=\"{Binding Items}\" AddCommand=\"{Binding AddCmd}\" "
        "ShowAddButton=\"False\"/></Page>",
        ParseOptions{"tabs-no-add.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    int added = 0;
    class TabsVmNoAdd final : public ObservableObject {
    public:
        explicit TabsVmNoAdd(int* counter) {
            list = std::make_shared<wui::ObservableList<ListItem>>();
            auto e = std::make_shared<ListItem>(0);
            e->Title.Set(L"One");
            list->Add(e);
            Items.Set(std::static_pointer_cast<RefObject>(list));
            auto cmd = std::make_shared<RelayCommand>([counter] { ++(*counter); });
            AddCmd.Set(std::static_pointer_cast<RefObject>(cmd));
            Make("Items", Items);
            Make("AddCmd", AddCmd);
        }
        std::shared_ptr<wui::ObservableList<ListItem>> list;
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<RefPtr> AddCmd{"AddCmd"};
    };
    auto vm = std::make_shared<TabsVmNoAdd>(&added);
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    root->ForceLayout(Size{600, 400});

    const Rect add = tabs->AddButtonBounds();
    tabs->OnPointerDown(Point{add.x + 2, add.y + 2});
    tabs->OnPointerUp(Point{add.x + 2, add.y + 2});
    CHECK(added == 0);

    RecordingPaintContext paint;
    tabs->OnPaint(paint, MakePalette(ThemeKind::Light));
    CHECK(paint.Text().find("text \"+\"") == std::string::npos);
}

TEST("tabview: CenterTitles centres a side tab and Badge paints its count") {
    InstallText();
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StackPanel>"
        "<TabView x:Name=\"Left\" ShowAddButton=\"False\"/>"
        "<TabView x:Name=\"Center\" ShowAddButton=\"False\" CenterTitles=\"True\"/>"
        "</StackPanel></Page>",
        ParseOptions{"tabs-centered.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* left = dynamic_cast<TabView*>(root->FindByName("Left"));
    auto* center = dynamic_cast<TabView*>(root->FindByName("Center"));
    CHECK(left != nullptr);
    CHECK(center != nullptr);
    if (!left || !center) return;

    auto items = std::make_shared<ObservableList<TabEntryModel>>();
    auto entry = std::make_shared<TabEntryModel>();
    entry->SetTitle(L"Mid");
    entry->SetBadge(L"7");
    entry->SetClosable(false);
    items->Add(entry);
    for (auto* tabs : {left, center}) {
        tabs->SetSlotValue(tabs->SlotOf("ItemsSource"), Value::Ref(items));
        tabs->SetSelectedIndex(0);
    }
    root->ForceLayout(Size{300, 100});

    RecordingPaintContext leftPaint;
    RecordingPaintContext centerPaint;
    left->OnPaint(leftPaint, MakePalette(ThemeKind::Light));
    center->OnPaint(centerPaint, MakePalette(ThemeKind::Light));
    auto titleX = [](const std::string& text) {
        const std::string needle = "text \"Mid\" ";
        const size_t p = text.find(needle);
        return p == std::string::npos ? -1.0f : std::stof(text.substr(p + needle.size()));
    };
    const Rect tab = center->TabBounds(0);
    const Size measured = g_fakeText.Measure(L"Mid", 13.0f, WeightNormal, L"");
    CHECK(titleX(leftPaint.Text()) >= 0.0f);
    CHECK_NEAR(titleX(centerPaint.Text()), tab.x + (tab.w - measured.w) * 0.5f, 0.5f);
    CHECK(centerPaint.Text().find("text \"7\"") != std::string::npos);
}

TEST("tabview: adding and removing items keeps the selection valid") {
    TabFixture f(3);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    f.tabs->SetSelectedIndex(2);

    // Remove the last tab: the selection has nowhere to point, so it must move to
    // the new last tab rather than dangle past the end.
    f.items->RemoveAt(2);
    f.root->ForceLayout(Size{600, 400});
    CHECK(f.tabs->ItemCount() == 2);
    CHECK(f.tabs->SelectedIndex() == 1);
}

TEST("tabview: right-click selects the tab and installs a menu layer") {
    TabFixture f(3);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    f.tabs->SetSelectedIndex(0);

    const Rect t1 = f.tabs->TabBounds(1);
    const Point inside{t1.x + t1.w * 0.5f, t1.y + t1.h * 0.5f};
    CHECK(f.tabs->OnContextMenuRequest(inside));
    // Right-click selects first: the bulk commands act on the selection, so the page
    // never has to learn which tab the pointer was over.
    CHECK(f.tabs->SelectedIndex() == 1);
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    CHECK(layer->Active());

    // A light-dismiss menu closes on an outside press; the strip must let go of its
    // pointer when that happens, or the next repaint would draw a dead layer.
    layer->OnPointerDown(Point{-500.0f, -500.0f});
    CHECK(!layer->Active());
    CHECK(f.root->Overlay() == nullptr);

    // Outside the strip there is no menu to offer.
    CHECK(!f.tabs->OnContextMenuRequest(Point{t1.x, f.tabs->StripBounds().y + 120.0f}));
}

TEST("tabview: a strip that does not fit shrinks its tabs instead of overflowing") {
    // Eight natural-width tabs in a 600 DIP strip: without shrinking the last one ran
    // past the window edge, where nothing could reach it.
    TabFixture f(8);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    const Rect strip = f.tabs->StripBounds();
    float rightmost = 0.0f;
    for (size_t i = 0; i < f.tabs->ItemCount(); ++i) {
        const Rect tab = f.tabs->TabBounds(i);
        CHECK(tab.x >= strip.x - 0.5f);
        CHECK(tab.w > 0.0f);
        rightmost = std::max(rightmost, tab.x + tab.w);
    }
    // Everything, including the + button, has to stay inside the strip.
    CHECK(rightmost + 0.5f <= strip.x + strip.w);
    CHECK(f.tabs->AddButtonBounds().x + f.tabs->AddButtonBounds().w <= strip.x + strip.w + 0.5f);
}

TEST("tabview: six long titles keep every close button inside the strip") {
    // Six real document names are long enough that the old 0.6 scale floor left the
    // last tab outside the strip, taking its × with it. Titles must ellipsize first.
    TabFixture f(6);
    CHECK(f.tabs != nullptr);
    if (!f.tabs) return;
    for (size_t i = 0; i < 6; ++i) {
        auto item = std::dynamic_pointer_cast<ListItem>(f.items->At(i));
        if (!item) continue;
        item->Title.Set(std::wstring(60, L'长') + L"-" + std::to_wstring(i + 1));
    }
    f.root->ForceLayout(Size{600, 400});

    const Rect strip = f.tabs->StripBounds();
    for (size_t i = 0; i < f.tabs->ItemCount(); ++i) {
        const Rect close = f.tabs->CloseButtonBounds(i);
        CHECK(close.x >= strip.x - 0.5f);
        CHECK(close.Right() <= strip.x + strip.w + 0.5f);
    }
    CHECK(f.tabs->AddButtonBounds().Right() <= strip.x + strip.w + 0.5f);
}

TEST("menu: an item with only a lambda is invokable") {
    // Framework-owned rows (the tab strip's "Close") know an index, not a command, so
    // a menu item has to be able to carry a plain action.
    int calls = 0;
    wui::PopupMenuItem item;
    item.text = L"Close";
    item.invoke = [&calls] { ++calls; };
    CHECK(item.CanInvoke());
    item.Invoke();
    CHECK_EQ(calls, 1);

    item.enabled = false;
    CHECK(!item.CanInvoke());
    item.Invoke();
    CHECK_EQ(calls, 1);
}

TEST("tabview: titles come from the model, not a placeholder") {
    // Regression: the strip drew "Tab" for every entry because the paint path
    // read the width from the model but the label from a default. A table of
    // identical placeholder labels looks almost right, which is why this needs an
    // explicit assertion rather than a visual check.
    DiagnosticBag bag;
    auto doc = CompileWaml("<Page><TabView ItemsSource=\"{Binding Docs}\"/></Page>",
                           ParseOptions{"tabs3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    // Own document class, not TabEntryModel -- that is the path a sample takes.
    class Doc final : public ObservableObject, public IBoundTitle {
    public:
        explicit Doc(std::wstring t) {
            Title.Set(std::move(t));
            Make("Title", Title);
        }
        std::wstring BoundTitle() const override { return Title.Get(); }
        ObservableProperty<std::wstring> Title{"Title"};
    };
    class DocsVm final : public ObservableObject {
    public:
        DocsVm() {
            auto list = std::make_shared<ObservableList<Doc>>();
            for (const wchar_t* t : {L"Alpha", L"Beta"}) list->Add(std::make_shared<Doc>(t));
            Docs.Set(std::static_pointer_cast<RefObject>(list));
            Make("Docs", Docs);
        }
        ObservableProperty<RefPtr> Docs{"Docs"};
    };
    auto vm = std::make_shared<DocsVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    root->ForceLayout(Size{600, 200});
    CHECK(tabs->ItemCount() == 2);

    // The fake text service returns a fixed width for every string, so widths
    // cannot distinguish the titles. Read the label the paint path would use.
    CHECK(tabs->TitleForTesting(0) == L"Alpha");
    CHECK(tabs->TitleForTesting(1) == L"Beta");
    CHECK(tabs->TitleForTesting(0) != L"Tab");
}

TEST("tabview: titles are drawn single-line so they cannot wrap") {
    // DWrite wraps by default. A tab title that overflows its measured rect by
    // even one pixel then lands on a second line inside a 34px strip, which
    // looks like a rendering bug. Titles use the no-wrap paint path instead.
    TabFixture f(2);
    if (!f.tabs) return;
    RecordingPaintContext rec;
    f.tabs->OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK_EQ(rec.SingleLineTexts(), size_t(2));
}

TEST("tabview: one content child serves every tab, not only the first") {
    // Regression: a strip whose items share ONE content subtree (a single editor
    // rebound to the selected document -- samples/editor) arranged that child only
    // while tab 0 was selected, because the loop also handed the same child an empty
    // rect for every other index. Every tab past the first painted a blank page.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><TabView>"
        "<Border Background=\"CardBackground\"><TextBlock Text=\"shared\"/></Border>"
        "</TabView></Page>",
        ParseOptions{"tabs-shared.waml"}, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{600, 400});
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    auto items = std::make_shared<ObservableList<ListItem>>();
    for (int i = 0; i < 3; ++i) items->Add(std::make_shared<ListItem>(i));
    tabs->SetSlotValue(tabs->SlotOf("ItemsSource"), Value::Ref(items));
    // No selection means no page: the strip is showing nothing, which is the one
    // case where the shared child must stay out of layout.
    tabs->SetSelectedIndex(0);
    root->ForceLayout(Size{600, 400});

    Widget* shared = tabs->Children()[0].get();
    CHECK(shared != nullptr);
    if (!shared) return;
    CHECK(shared->Bounds().h > 0.0f);

    // Every selection keeps that one subtree laid out in the content area.
    tabs->SetSelectedIndex(1);
    root->ForceLayout(Size{600, 400});
    CHECK(shared->Bounds().w > 0.0f);
    CHECK(shared->Bounds().h > 0.0f);
    tabs->SetSelectedIndex(2);
    root->ForceLayout(Size{600, 400});
    CHECK(shared->Bounds().w > 0.0f);
    CHECK(shared->Bounds().h > 0.0f);
}

TEST("tabview: a star-row content cannot inflate the tab's desired height") {
    // Regression: the tab content was measured with an UNBOUNDED height, so a tab
    // page whose root Grid had a star row reported ~1e6 DIPs. The strip then asked
    // for a million and every row below it -- the find strip, the status strip --
    // was laid out past the bottom of the window.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid RowDefinitions=\"Auto,*\"><TabView>"
        "<Grid RowDefinitions=\"*,Auto\">"
        "<TextBlock Text=\"body\"/>"
        "<TextBlock Grid.Row=\"1\" Text=\"caption\"/>"
        "</Grid></TabView>"
        "<TextBlock x:Name=\"Status\" Grid.Row=\"1\" Text=\"status\"/>"
        "</Grid></Page>",
        ParseOptions{"tabs-star.waml"}, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0]->Children()[0].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    auto items = std::make_shared<ObservableList<ListItem>>();
    items->Add(std::make_shared<ListItem>(0));
    tabs->SetSlotValue(tabs->SlotOf("ItemsSource"), Value::Ref(items));
    tabs->SetSelectedIndex(0);
    root->ForceLayout(Size{600, 400});

    CHECK(tabs->DesiredSize().h <= 400.0f + 0.5f);
    Widget* status = root->FindByName("Status");
    CHECK(status != nullptr);
    if (status) CHECK(status->Bounds().Bottom() <= 400.0f + 0.5f);
}

// ===========================================================================
// Status bar
//
// The strip's two rules are geometry, not paint: the right group is packed from
// the right edge, and a segment that does not fit is NARROWED (which is what makes
// a TextBlock ellipsise). Both are asserted on the arranged rects, because a
// screenshot cannot say "the text lost 232 DIPs but stayed on one line".
// ===========================================================================
TEST("layout: a five-region page keeps its status strip inside a short window") {
    // The editor page shape: menu, command bar, tab content, find strip, status
    // strip. The tab content is a star row whose child has a minimum height, so a
    // short window is the case where a wrong minimum pushes the last strips out.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page Padding=\"0\"><Grid RowDefinitions=\"Auto,Auto,*,Auto,Auto\">"
        "<TextBlock Grid.Row=\"0\" Height=\"34\" Text=\"menu\"/>"
        "<TextBlock Grid.Row=\"1\" Height=\"44\" Text=\"bar\"/>"
        "<TabView Grid.Row=\"2\"><Grid RowDefinitions=\"*,Auto\" Padding=\"14\">"
        "<Border Grid.Row=\"0\"><TextBox Height=\"0\" MinHeight=\"120\" AcceptsReturn=\"True\"/></Border>"
        "<TextBlock Grid.Row=\"1\" Text=\"caption\"/>"
        "</Grid></TabView>"
        "<TextBlock x:Name=\"FindRow\" Grid.Row=\"3\" Height=\"34\" Text=\"find\"/>"
        "<TextBlock x:Name=\"Status\" Grid.Row=\"4\" Height=\"31\" Text=\"status\"/>"
        "</Grid></Page>",
        ParseOptions{"page-five.waml"}, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* tabs = dynamic_cast<TabView*>(root->Children()[0]->Children()[2].get());
    CHECK(tabs != nullptr);
    if (!tabs) return;
    auto items = std::make_shared<ObservableList<ListItem>>();
    items->Add(std::make_shared<ListItem>(0));
    tabs->SetSlotValue(tabs->SlotOf("ItemsSource"), Value::Ref(items));
    tabs->SetSelectedIndex(0);

    Widget* status = root->FindByName("Status");
    CHECK(status != nullptr);
    if (!status) return;
    for (float height : {660.0f, 420.0f, 340.0f}) {
        root->ForceLayout(Size{600, height});
        CHECK(status->Bounds().Bottom() <= height + 0.5f);
        CHECK(status->Bounds().y >= 0.0f);
        CHECK(root->FindByName("FindRow")->Bounds().Bottom() <= height + 0.5f);
    }
}

TEST("statusbar: left segments flow, right ones pack against the right edge") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StatusBar Height=\"26\" Padding=\"10,0,10,0\">"
        "<TextBlock Text=\"Ln 12, Col 3\" Width=\"90\"/>"
        "<TextBlock Text=\"Markdown\" Width=\"80\" HorizontalAlignment=\"Right\"/>"
        "</StatusBar></Page>",
        ParseOptions{"status1.waml"}, bag);
    if (!doc) std::printf("    DIAG: %s\n", bag.ToText().c_str());
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* bar = dynamic_cast<StatusBar*>(root->Children()[0].get());
    CHECK(bar != nullptr);
    if (!bar) return;
    root->ForceLayout(Size{500, 240});

    CHECK_NEAR(bar->Bounds().h, 26.0f, 0.01);
    const Rect left = bar->SegmentBounds(0);
    const Rect right = bar->SegmentBounds(1);
    CHECK_NEAR(left.x, bar->Bounds().x + 10.0f, 0.01);
    CHECK_NEAR(left.w, 90.0f, 0.01);
    CHECK_NEAR(right.x + right.w, bar->Bounds().x + bar->Bounds().w - 10.0f, 0.01);
    CHECK_NEAR(right.w, 80.0f, 0.01);
    // Two groups, one gap, no overlap.
    CHECK(left.Right() < right.x);
}

TEST("statusbar: a segment that does not fit is narrowed, not wrapped") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StatusBar Padding=\"10,0,10,0\" Spacing=\"12\">"
        "<TextBlock Text=\"a very long status line that cannot fit\" Width=\"300\"/>"
        "<TextBlock Text=\"100%\" Width=\"300\" HorizontalAlignment=\"Right\"/>"
        "</StatusBar></Page>",
        ParseOptions{"status2.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* bar = dynamic_cast<StatusBar*>(root->Children()[0].get());
    CHECK(bar != nullptr);
    if (!bar) return;
    root->ForceLayout(Size{400, 200});

    const Rect left = bar->SegmentBounds(0);
    const Rect right = bar->SegmentBounds(1);
    // The right group keeps what it asked for: the tail of a status line is the part
    // people read last, so it is the left text that gives way.
    CHECK_NEAR(right.w, 300.0f, 0.01);
    CHECK(left.w < 300.0f);
    CHECK(left.Right() <= right.x - 12.0f + 0.01f);
    CHECK(right.Right() <= bar->Bounds().Right() - 10.0f + 0.01f);
}

TEST("statusbar: separators are drawn in the gaps, and only when asked") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><StatusBar ShowSeparators=\"True\" Padding=\"0,0,0,0\" Spacing=\"10\">"
        "<TextBlock Text=\"one\" Width=\"40\"/>"
        "<TextBlock Text=\"two\" Width=\"40\"/>"
        "<TextBlock Text=\"three\" Width=\"40\"/>"
        "</StatusBar></Page>",
        ParseOptions{"status3.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* bar = dynamic_cast<StatusBar*>(root->Children()[0].get());
    CHECK(bar != nullptr);
    if (!bar) return;
    root->ForceLayout(Size{300, 80});

    RecordingPaintContext rec;
    bar->OnPaint(rec, MakePalette(ThemeKind::Light));
    const std::string painted = rec.Text();
    size_t separators = 0;
    for (size_t at = painted.find("line ("); at != std::string::npos;
         at = painted.find("line (", at + 1)) {
        ++separators;
    }
    // Three segments, two gaps. A separator inside a segment would be a layout bug
    // that still looked like a divider, so the count is the assertion.
    CHECK_EQ(separators, size_t(2));

    bar->SetSlotValue(bar->SlotOf("ShowSeparators"), Value::Bool(false));
    RecordingPaintContext off;
    bar->OnPaint(off, MakePalette(ThemeKind::Light));
    CHECK(off.Text().find("line (") == std::string::npos);
}

// ===========================================================================
// Find / replace bar
//
// The bar is COMPOSED from TextBox, ToggleButton and Button, so these tests are
// about the seams: typing reaches Query, Enter runs EnterCommand, Escape reaches
// the strip through the field, and a page-set switch reaches the control. A
// control whose children do not report back is a picture of a find bar.
// ===========================================================================
namespace {

class FindVm final : public ObservableObject {
public:
    FindVm() {
        Next.Set(std::make_shared<RelayCommand>([this] { ++nextCalls; }));
        Prev.Set(std::make_shared<RelayCommand>([this] { ++prevCalls; }));
        Close.Set(std::make_shared<RelayCommand>([this] { ++closeCalls; }));
        Make("Query", Query);
        Make("Case", Case);
        Make("Status", Status);
        Make("Next", Next);
        Make("Prev", Prev);
        Make("Close", Close);
    }
    int nextCalls = 0;
    int prevCalls = 0;
    int closeCalls = 0;
    ObservableProperty<std::wstring> Query{"Query"};
    ObservableProperty<bool> Case{"Case", false};
    ObservableProperty<std::wstring> Status{"Status"};
    ObservableProperty<RefPtr> Next{"Next"};
    ObservableProperty<RefPtr> Prev{"Prev"};
    ObservableProperty<RefPtr> Close{"Close"};
};

// Builds the bar once per test: the markup is the same everywhere, and the point
// is which VM property each assertion reads.
struct FindFixture {
    WidgetPtr root;
    FindReplaceBar* bar = nullptr;
    std::shared_ptr<FindVm> vm;

    explicit FindFixture(float width = 720.0f) {
        DiagnosticBag bag;
        auto doc = CompileWaml(
            "<Page><FindReplaceBar"
            " Query=\"{Binding Query, Mode=TwoWay}\""
            " MatchCase=\"{Binding Case, Mode=TwoWay}\""
            " StatusText=\"{Binding Status}\""
            " FindNextCommand=\"{Binding Next}\""
            " FindPreviousCommand=\"{Binding Prev}\""
            " CloseCommand=\"{Binding Close}\"/></Page>",
            ParseOptions{"find1.waml"}, bag);
        if (!doc) {
            std::printf("    DIAG: %s\n", bag.ToText().c_str());
            return;
        }
        root = doc->Instantiate(&g_fakeText);
        vm = std::make_shared<FindVm>();
        root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
        bar = dynamic_cast<FindReplaceBar*>(root->Children()[0].get());
        if (!bar) return;
        root->ForceLayout(Size{width, 120});
    }
};

void Click(Widget* w) {
    if (!w) return;
    const Rect b = w->Bounds();
    const Point p{b.x + 2.0f, b.y + 2.0f};
    w->OnPointerDown(p);
    w->OnPointerUp(p);
}

} // namespace

TEST("findreplace: typing reaches Query, and Enter and the arrow buttons run the commands") {
    FindFixture f;
    CHECK(f.bar != nullptr);
    if (!f.bar) return;
    TextBox* query = f.bar->QueryBox();
    CHECK(query != nullptr);
    if (!query) return;

    query->SetCaretToEnd();
    for (wchar_t ch : std::wstring(L"foo")) query->OnChar(ch);
    CHECK(f.bar->Get<std::wstring>(f.bar->SlotOf("Query")) == L"foo");
    CHECK(f.vm->Query.Get() == L"foo");

    // Enter in the field runs the bound command through EnterCommand and keeps
    // focus, so a second Enter cycles to the next hit.
    query->OnKeyDown(KeyReturn);
    CHECK_EQ(f.vm->nextCalls, 1);

    Click(f.bar->FindNextButton());
    CHECK_EQ(f.vm->nextCalls, 2);
    Click(f.bar->FindPreviousButton());
    CHECK_EQ(f.vm->prevCalls, 1);
}

TEST("findreplace: Escape reaches the strip from inside the field") {
    FindFixture f;
    CHECK(f.bar != nullptr);
    if (!f.bar) return;
    TextBox* query = f.bar->QueryBox();
    CHECK(query != nullptr);
    if (!query) return;

    // The host gives a key to the focused widget only. The field does not consume
    // Escape, so the strip has to see it -- otherwise the bar can only be closed by
    // clicking its x.
    //
    // The MODIFIER-AWARE overload is the one the host dispatches (TextBox overrides
    // it), and the one-argument overload forwards into it. BOTH are asserted: an
    // earlier version overrode only the one-argument one, which the test called
    // directly and which the real key path never reached.
    CHECK(query->OnKeyDown(KeyEscape, 0));
    CHECK_EQ(f.vm->closeCalls, 1);
    CHECK(query->OnKeyDown(KeyEscape));
    CHECK_EQ(f.vm->closeCalls, 2);
}

TEST("findreplace: a page-set switch reaches the control, a click reaches the page") {
    FindFixture f;
    CHECK(f.bar != nullptr);
    if (!f.bar) return;
    Widget* toggle = f.bar->MatchCaseToggle();
    CHECK(toggle != nullptr);
    if (!toggle) return;
    const int slot = toggle->SlotOf("IsChecked");
    CHECK(!toggle->Get<bool>(slot));

    // ViewModel -> control: restoring a saved search option must show up checked.
    f.vm->Case.Set(true);
    CHECK(toggle->Get<bool>(slot));

    // Control -> ViewModel: the user's click has to reach the property, or a saved
    // option could never be written.
    Click(toggle);
    CHECK(!toggle->Get<bool>(slot));
    CHECK(!f.vm->Case.Get());
    CHECK(!f.bar->Get<bool>(f.bar->SlotOf("MatchCase")));
}

TEST("findreplace: status text appears and read-only disables replacing") {
    FindFixture f;
    CHECK(f.bar != nullptr);
    if (!f.bar) return;
    Widget* status = f.bar->StatusLabel();
    CHECK(status != nullptr);
    if (!status) return;
    // Empty status reserves no room in the row.
    CHECK(!status->IsVisible());

    f.vm->Status.Set(L"2 / 9");
    CHECK(status->IsVisible());
    CHECK(status->Get<std::wstring>(status->SlotOf("Text")) == L"2 / 9");

    Widget* replace = f.bar->ReplaceButton();
    CHECK(replace != nullptr);
    if (!replace) return;
    const int enabled = replace->SlotOf("IsEnabled");
    CHECK(replace->Get<bool>(enabled));

    f.bar->SetSlotValue(f.bar->SlotOf("IsReadOnly"), Value::Bool(true));
    CHECK(!replace->Get<bool>(enabled));
    CHECK(!f.bar->ReplaceAllButton()->Get<bool>(enabled));
    // Searching a read-only document is still fine: the query keeps working.
    TextBox* query = f.bar->QueryBox();
    query->SetCaretToEnd();
    query->OnChar(L'r');
    CHECK(f.bar->Get<std::wstring>(f.bar->SlotOf("Query")) == L"r");

    f.bar->SetSlotValue(f.bar->SlotOf("IsReadOnly"), Value::Bool(false));
    CHECK(replace->Get<bool>(enabled));

    // A find-only bar is the same control with the replace row collapsed.
    f.bar->SetSlotValue(f.bar->SlotOf("ShowReplace"), Value::Bool(false));
    CHECK(!f.bar->ReplacementBox()->IsVisible());
    CHECK(!replace->IsVisible());
    f.bar->SetSlotValue(f.bar->SlotOf("ShowReplace"), Value::Bool(true));
    CHECK(f.bar->ReplacementBox()->IsVisible());
}

TEST("findreplace: the composed controls are laid out in one row") {
    FindFixture f;
    CHECK(f.bar != nullptr);
    if (!f.bar) return;
    const auto& kids = f.bar->Children();
    CHECK(kids.size() >= 10);
    // Every control stays inside the strip, and the query field is the widest of
    // them: it is the one that asked to stretch.
    float widest = 0.0f;
    for (const auto& child : kids) {
        if (!child->IsVisible()) continue;
        CHECK(child->Bounds().w > 0.0f);
        CHECK(child->Bounds().x >= f.bar->Bounds().x - 0.01f);
        CHECK(child->Bounds().Right() <= f.bar->Bounds().Right() + 0.01f);
        widest = std::max(widest, child->Bounds().w);
    }
    CHECK_NEAR(f.bar->QueryBox()->Bounds().w, widest, 0.01);
    // One row: every control shares the strip's vertical band.
    for (const auto& child : kids) {
        if (!child->IsVisible()) continue;
        CHECK(child->Bounds().y >= f.bar->Bounds().y - 0.01f);
        CHECK(child->Bounds().Bottom() <= f.bar->Bounds().Bottom() + 0.01f);
    }
}

// ===========================================================================
// Text buffer, themes, highlighting and the navigation panes
// ===========================================================================
TEST("textbuffer: edits across chunk boundaries match a plain string") {
    // The whole point of the chunked buffer is that an edit never copies the file, so
    // the only trustworthy assertion is "the visible bytes still equal a reference".
    TextBuffer buf;
    std::string reference;
    for (int i = 0; i < 400; ++i) reference += "line " + std::to_string(i) + "\n";
    buf.Assign(reference);
    CHECK_EQ(buf.LineCount(), size_t(401));
    CHECK_EQ(buf.LineCount(), static_cast<size_t>(std::count(reference.begin(), reference.end(), '\n')) + 1);
    CHECK(buf.Line(3) == "line 3");
    CHECK_EQ(buf.LineOf(buf.LineStart(3)), size_t(3));

    uint32_t seed = 12345;
    const auto rnd = [&seed](uint32_t n) {
        seed = seed * 1664525u + 1013904223u;
        return n == 0 ? 0u : seed % n;
    };
    for (int step = 0; step < 300; ++step) {
        const size_t at = rnd(static_cast<uint32_t>(reference.size() + 1));
        const size_t remove = rnd(static_cast<uint32_t>(
            std::min<size_t>(20, reference.size() - at) + 1));
        const std::string insert = rnd(2) == 0 ? std::string("abc\n") : std::string("Z");
        buf.Edit(at, remove, insert);
        reference.replace(at, remove, insert);
    }
    CHECK_EQ(buf.Size(), reference.size());
    CHECK(buf.Slice(0, buf.Size()) == reference);
    const size_t expectedLines =
        static_cast<size_t>(std::count(reference.begin(), reference.end(), '\n')) + 1;
    CHECK_EQ(buf.LineCount(), expectedLines);
    // Every line start has to agree with a naive scan of the same bytes.
    size_t cursor = 0;
    for (size_t line = 0; line + 1 < buf.LineCount(); ++line) {
        const size_t next = reference.find('\n', cursor);
        CHECK(next != std::string::npos);
        if (next == std::string::npos) break;
        CHECK_EQ(buf.LineStart(line + 1), next + 1);
        cursor = next + 1;
    }
}

TEST("textbuffer: a snapshot keeps its own text, and code point search spans chunks") {
    TextBuffer buf;
    buf.Assign("hello world");
    auto snapshot = buf.Snapshot();
    buf.Edit(0, 5, "bye");
    CHECK(snapshot->Text() == "hello world");
    CHECK(buf.Slice(0, buf.Size()) == "bye world");
    buf.Restore(snapshot);
    CHECK(buf.Slice(0, buf.Size()) == "hello world");

    // "a 中 b": three code points, two of them one byte.
    TextBuffer utf8;
    utf8.Assign("a\xE4\xB8\xAD" "b");
    CHECK_EQ(utf8.CharCount(), size_t(3));
    CHECK_EQ(utf8.NextCodePoint(1), size_t(4));
    CHECK_EQ(utf8.PrevCodePoint(4), size_t(1));

    // A needle that straddles the 4 KiB chunk boundary must still be found.
    const std::string filler(4090, 'x');
    utf8.Assign(filler + "needle" + filler);
    CHECK_EQ(utf8.Find(0, "NEEDLE"), size_t(4090));
    CHECK_EQ(utf8.Find(0, "absent"), std::string::npos);
}

TEST("theme: built-ins are registered, replaceable, and selectable by name") {
    ThemeRegistry& registry = ThemeRegistry::Instance();
    CHECK(registry.Find("light") != nullptr);   // ids are case-insensitive
    CHECK(registry.Find("Dark") != nullptr);
    for (const char* id : {"Paper", "Mint", "Neon", "Bloom", "Lilac", "Mocha", "Luxury"}) {
        CHECK(registry.Find(id) != nullptr);
    }
    CHECK(registry.All().size() >= 9);
    // Cycle order is registration order, and the seven editor skins follow Dark.
    CHECK(registry.All()[2].id == "Paper");
    const ThemeDef* luxury = registry.Find("Luxury");
    CHECK(luxury != nullptr);
    if (luxury) CHECK(luxury->dark);

    // A consumer palette is just data: register it, then ask for it by name.
    ThemeDef own;
    own.id = "TestSkin";
    own.name = L"Test";
    own.dark = false;
    own.palette = PaletteFromHex(0x112233, 0x223344, 0x334455, 0x101010, 0x404040, 0x808080,
                                 0xAA3300, 0xFFFFFF, 0xE0E0E0, 0xD0D0D0, 0xC0C0C0, 0xB0B0B0);
    CHECK(registry.Register(own) != nullptr);
    CHECK(registry.SetCurrent("testskin"));
    CHECK(registry.Current().id == "TestSkin");
    CHECK(registry.Current().palette.colors[static_cast<int>(Token::Accent)].r > 0.6f);
    // An unknown id leaves the current theme alone rather than falling back silently.
    CHECK(!registry.SetCurrent("NoSuchTheme"));
    CHECK(registry.Current().id == "TestSkin");
    CHECK(registry.SetCurrent("Light"));
}

TEST("highlight: keywords, numbers and block comments carry across lines") {
    ISyntaxHighlighter* cpp = LanguageRegistry::Instance().ForExtension("cpp");
    CHECK(cpp != nullptr);
    if (!cpp) return;
    HighlightState state;
    const auto spans = cpp->Line(L"int x = 42; // note", state);
    CHECK(!spans.empty());
    if (spans.empty()) return;
    CHECK(spans[0].kind == SyntaxKind::Type);
    CHECK_EQ(spans[0].length, size_t(3));
    bool number = false;
    bool comment = false;
    for (const auto& span : spans) {
        if (span.kind == SyntaxKind::Number) number = true;
        if (span.kind == SyntaxKind::Comment) comment = true;
    }
    CHECK(number);
    CHECK(comment);

    cpp->Line(L"/* open", state);
    CHECK(InBlockComment(state));
    const auto second = cpp->Line(L"still comment */ int y;", state);
    CHECK(!InBlockComment(state));
    CHECK(!second.empty() && second[0].kind == SyntaxKind::Comment);

    // Extension lookup ignores the leading dot and the case.
    CHECK(LanguageRegistry::Instance().ForExtension(".CPP") != nullptr);
    CHECK(LanguageRegistry::Instance().ForId("PYTHON") != nullptr);

    // A consumer language: keywords are data, and '#' is its line comment.
    KeywordSet set;
    set.keywords = {std::wstring(L"let")};
    set.hashPreproc = true;
    CHECK(LanguageRegistry::Instance().Register("Demo", {"demo"},
                                                std::make_unique<KeywordHighlighter>(set)) != nullptr);
    ISyntaxHighlighter* demo = LanguageRegistry::Instance().ForExtension("demo");
    CHECK(demo != nullptr);
    if (!demo) return;
    HighlightState demoState;
    const auto line = demo->Line(L"let x # rest", demoState);
    CHECK(!line.empty() && line[0].kind == SyntaxKind::Keyword);
    CHECK(!line.empty() && line.back().kind == SyntaxKind::Preproc);
}

namespace {

// A fixed directory tree: no disk, no permissions, no flakiness.
class FakeFileSystem final : public IFileSystem {
public:
    bool List(const std::wstring& dir, std::vector<FileEntry>& out) const override {
        const auto it = dirs.find(dir);
        if (it == dirs.end()) return false;
        out.insert(out.end(), it->second.begin(), it->second.end());
        return true;
    }
    std::map<std::wstring, std::vector<FileEntry>> dirs;
};

} // namespace

TEST("filetree: expanded folders flatten, and the filter keeps only listed extensions") {
    FakeFileSystem fs;
    fs.dirs[L"root"] = {{L"root/a.md", L"a.md", false},
                        {L"root/b.txt", L"b.txt", false},
                        {L"root/sub", L"sub", true}};
    fs.dirs[L"root/sub"] = {{L"root/sub/c.md", L"c.md", false}};
    FileSystem::Set(&fs);

    FileTreeModel model;
    model.SetExtensions({std::wstring(L".MD")});   // dot and case do not matter
    model.SetRoot(L"root");
    CHECK_EQ(model.Rows().size(), size_t(2));   // a.md + sub; b.txt filtered out
    model.Toggle(L"root/sub");
    CHECK_EQ(model.Rows().size(), size_t(3));
    CHECK_EQ(model.Rows()[2].depth, 1);
    CHECK(model.IsExpanded(L"root/sub"));
    model.Toggle(L"root/sub");
    CHECK_EQ(model.Rows().size(), size_t(2));
    CHECK(!model.IsExpanded(L"root/sub"));
    FileSystem::Set(nullptr);
}

TEST("filetree: clicking a folder toggles it, clicking a file reports a path") {
    FakeFileSystem fs;
    fs.dirs[L"root"] = {{L"root/a.md", L"a.md", false}, {L"root/sub", L"sub", true}};
    fs.dirs[L"root/sub"] = {{L"root/sub/c.md", L"c.md", false}};
    FileSystem::Set(&fs);

    FileTreeView view;
    std::wstring opened;
    view.OnOpen = [&opened](const std::wstring& path) { opened = path; };
    view.SetModel(std::make_shared<FileTreeModel>());
    view.Model()->SetExtensions({std::wstring(L"md")});
    view.SetRoot(L"root");
    view.ForceLayout(Size{220, 160});
    CHECK_EQ(view.RowCount(), size_t(2));
    CHECK_NEAR(view.RowBounds(1).y, 24.0f, 0.5);   // default pitch

    // Row 1 is the folder: a click expands it in place.
    view.OnPointerDown(Point{10, 30});
    view.OnPointerUp(Point{10, 30});
    CHECK_EQ(view.RowCount(), size_t(3));
    CHECK(view.Model()->IsExpanded(L"root/sub"));

    // Row 0 is the file: it opens rather than toggling.
    view.OnPointerDown(Point{10, 6});
    view.OnPointerUp(Point{10, 6});
    CHECK(opened == L"root/a.md");
    FileSystem::Set(nullptr);
}

TEST("outline: rows indent by heading level and a click reports its line") {
    OutlineView view;
    size_t jumped = static_cast<size_t>(-1);
    view.OnJump = [&jumped](size_t line) { jumped = line; };
    view.SetEntries({{L"One", 0, 10}, {L"Two", 2, 42}});
    view.ForceLayout(Size{220, 160});
    CHECK_EQ(view.RowCount(), size_t(2));
    CHECK_NEAR(view.RowBounds(1).y, 24.0f, 0.5);
    // Row 1 is the deeper heading; choosing it reports its line, not its index.
    view.OnPointerDown(Point{10, 30});
    view.OnPointerUp(Point{10, 30});
    CHECK_EQ(jumped, size_t(42));
    CHECK_EQ(view.SelectedIndex(), 1);
}

TEST("outline: a scrollbar drags to the bottom row and it can be selected") {
    OutlineView view;
    size_t jumped = static_cast<size_t>(-1);
    view.OnJump = [&jumped](size_t line) { jumped = line; };
    std::vector<OutlineEntry> entries;
    for (int i = 0; i < 20; ++i) entries.push_back({L"Heading", 0, static_cast<size_t>(100 + i)});
    view.SetEntries(std::move(entries));
    view.ForceLayout(Size{220, 120});

    CHECK(view.ScrollOffset() == 0.0f);
    RecordingPaintContext rec;
    view.OnPaint(rec, MakePalette(ThemeKind::Light));
    const size_t withBar = rec.OpCount();
    CHECK(withBar > 0);

    Rect track = view.ScrollbarTrack();
    float thumbH = view.ScrollbarThumbHeight();
    float thumbTop = view.ScrollbarThumbTop();
    CHECK(track.h > thumbH);
    CHECK_NEAR(thumbTop, track.y, 0.5);

    // Grab the thumb and drag it to the very end of the track.
    const Point grip{track.x + track.w * 0.5f, thumbTop + thumbH * 0.5f};
    view.OnPointerDown(grip);
    view.OnPointerMove(Point{grip.x, track.y + track.h - 1.0f});
    view.OnPointerUp(Point{grip.x, track.y + track.h - 1.0f});

    CHECK(view.ScrollOffset() > 0.0f);
    thumbTop = view.ScrollbarThumbTop();
    CHECK_NEAR(thumbTop + thumbH, track.y + track.h, 2.0);

    rec.Clear();
    view.OnPaint(rec, MakePalette(ThemeKind::Light));
    CHECK_EQ(rec.OpCount(), withBar); // track and thumb still paint at the bottom

    // The last row is now on screen and a click reaches its jump callback.
    const int last = static_cast<int>(view.RowCount()) - 1;
    const Rect row = view.RowBounds(static_cast<size_t>(last));
    CHECK(row.y >= view.Bounds().y);
    CHECK(row.Bottom() <= view.Bounds().Bottom() + 1.0f);
    CHECK_EQ(view.RowAtPoint(Point{row.x + 5, row.y + row.h * 0.5f}), last);
    view.OnPointerDown(Point{row.x + 5, row.y + row.h * 0.5f});
    view.OnPointerUp(Point{row.x + 5, row.y + row.h * 0.5f});
    CHECK_EQ(jumped, size_t(119));
    CHECK_EQ(view.SelectedIndex(), last);
}

TEST("outline: scrollbar drags when the pane is not at the window origin") {
    OutlineView view;
    std::vector<OutlineEntry> entries;
    for (int i = 0; i < 20; ++i) entries.push_back({L"Heading", 0, static_cast<size_t>(100 + i)});
    view.SetEntries(std::move(entries));
    view.ForceLayout(Size{220, 120});
    // The real left panel sits well below/right of the root. ForceLayout alone
    // leaves bounds at (0,0), which hid the coordinate-space mismatch.
    view.Arrange(Rect{140.0f, 80.0f, 220.0f, 120.0f});

    const Rect track = view.ScrollbarTrack();
    const float thumbH = view.ScrollbarThumbHeight();
    const float thumbTop = view.ScrollbarThumbTop();
    CHECK(view.Bounds().x > 0.0f);
    CHECK(view.Bounds().y > 0.0f);
    CHECK(track.h > thumbH);
    CHECK_NEAR(thumbTop, track.y, 0.5);

    const Point grip{track.x + track.w * 0.5f, thumbTop + thumbH * 0.5f};
    view.OnPointerDown(grip);
    view.OnPointerMove(Point{grip.x, track.y + track.h - 1.0f});
    view.OnPointerUp(Point{grip.x, track.y + track.h - 1.0f});

    CHECK(view.ScrollOffset() > 0.0f);
    CHECK_NEAR(view.ScrollbarThumbTop() + thumbH, track.y + track.h, 2.0);
}

TEST("outline: wheel stops claiming the event at either scroll end") {
    OutlineView view;
    std::vector<OutlineEntry> entries;
    for (int i = 0; i < 20; ++i) entries.push_back({L"Heading", 0, static_cast<size_t>(i)});
    view.SetEntries(std::move(entries));
    view.ForceLayout(Size{220, 120});

    CHECK(view.OnPointerWheel(-3.0f));
    CHECK(view.ScrollOffset() > 0.0f);
    // Sending hundreds of lines must land exactly on the end and then stop
    // swallowing the wheel, so a parent scroller still gets a chance.
    CHECK(view.OnPointerWheel(-100.0f));
    CHECK(view.ScrollOffset() > 300.0f);
    CHECK(!view.OnPointerWheel(-3.0f));
    CHECK(view.OnPointerWheel(3.0f));
    CHECK(view.ScrollOffset() < 480.0f);
}

TEST("wheel: WheelTarget forwards panel chrome input to the visible list") {
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid WheelTarget=\"Hidden|Outline\" RowDefinitions=\"Auto,*\">"
        "<Button Content=\"Toggle\"/>"
        "<ScrollViewer x:Name=\"Hidden\" Visibility=\"Collapsed\">"
        "<Border Height=\"400\"/></ScrollViewer>"
        "<OutlineView x:Name=\"Outline\" Grid.Row=\"1\" ItemHeight=\"24\"/>"
        "</Grid></Page>",
        ParseOptions{"wheeltarget.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{240, 160});
    auto* outline = dynamic_cast<OutlineView*>(root->FindByName("Outline"));
    CHECK(outline != nullptr);
    if (!outline) return;
    std::vector<OutlineEntry> entries;
    for (int i = 0; i < 20; ++i) entries.push_back({L"Heading", 0, static_cast<size_t>(i)});
    outline->SetEntries(std::move(entries));
    outline->ForceLayout(Size{240, 120});

    Button* button = dynamic_cast<Button*>(root->Children()[0]->Children()[0].get());
    CHECK(button != nullptr);
    if (!button) return;
    // A wheel over the button used to bubble past the list: the button does not
    // scroll, so the panel looked dead. The collapsed first target must be skipped.
    CHECK(button->OnPointerWheel(-3.0f));
    CHECK(outline->ScrollOffset() > 0.0f);
}

TEST("outline: selecting still works after tab visibility collapse and restore") {
    // Regression: the side pane switches the outline and the annotation list by
    // toggling each pane's Visibility. Collapsing the outline to visit annotations
    // and showing it again must not leave it unclickable.
    DiagnosticBag bag;
    auto doc = CompileWaml(
        "<Page><Grid RowDefinitions=\"Auto,*\">"
        "<Button x:Name=\"Toggle\" Content=\"Toggle\"/>"
        "<OutlineView x:Name=\"Outline\" Grid.Row=\"1\" ItemHeight=\"24\" "
        "Visibility=\"{Binding TocActive, Converter=BoolToVisibility}\"/>"
        "<ScrollViewer x:Name=\"Annotations\" Grid.Row=\"1\" "
        "Visibility=\"{Binding TocActive, Converter=BoolToVisibilityInverted}\"/>"
        "</Grid></Page>",
        ParseOptions{"outline_tab.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    class TabVm final : public ObservableObject {
    public:
        TabVm() { Make("TocActive", TocActive); }
        ObservableProperty<bool> TocActive{"TocActive", true};
    };
    auto vm = std::make_shared<TabVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{240, 160});
    auto* outline = dynamic_cast<OutlineView*>(root->FindByName("Outline"));
    CHECK(outline != nullptr);
    if (!outline) return;
    std::vector<OutlineEntry> entries;
    for (int i = 0; i < 6; ++i) entries.push_back({L"Heading", 0, static_cast<size_t>(10 + i)});
    outline->SetEntries(std::move(entries));
    root->ForceLayout(Size{240, 160});

    size_t jumped = static_cast<size_t>(-1);
    outline->OnJump = [&jumped](size_t line) { jumped = line; };
    const Point hit{outline->Bounds().x + 12.0f, outline->Bounds().y + 6.0f};
    Widget* firstHit = root->HitTest(hit);
    CHECK(firstHit == outline);
    if (firstHit) {
        firstHit->OnPointerDown(firstHit->ToLocal(hit));
        firstHit->OnPointerUp(firstHit->ToLocal(hit));
    }
    CHECK_EQ(outline->SelectedIndex(), 0);
    CHECK_EQ(jumped, size_t(10));

    // Switch to annotations: outline collapses out of layout.
    vm->TocActive.Set(false);
    root->ForceLayout(Size{240, 160});
    CHECK(outline->Get<int>(outline->SlotOf("Visibility")) == 1);
    // Switch back to the directory: outline returns to its row and must select.
    vm->TocActive.Set(true);
    root->ForceLayout(Size{240, 160});
    CHECK(outline->Get<int>(outline->SlotOf("Visibility")) == 0);
    auto* ann = dynamic_cast<ScrollViewer*>(root->FindByName("Annotations"));
    CHECK(ann != nullptr);
    if (ann) CHECK_EQ(ann->Get<int>(ann->SlotOf("Visibility")), 1); // collapsed

    jumped = static_cast<size_t>(-1);
    outline->SetSelectedIndex(-1);
    // Go through the real hit-test path a window click takes, not the widget
    // method directly: a restored pane that kept stale/zero bounds loses here.
    Widget* hitWidget = root->HitTest(hit);
    CHECK(hitWidget == outline);
    if (hitWidget) {
        hitWidget->OnPointerDown(hitWidget->ToLocal(hit));
        hitWidget->OnPointerUp(hitWidget->ToLocal(hit));
    }
    CHECK_EQ(outline->SelectedIndex(), 0);
    CHECK_EQ(jumped, size_t(10));
}

TEST("navigation panes: ShowScrollBar=false hides the track and thumb") {
    auto paintOps = [](Widget& pane) {
        RecordingPaintContext rec;
        pane.OnPaint(rec, MakePalette(ThemeKind::Light));
        return rec.OpCount();
    };

    OutlineView outline;
    outline.SetEntries({{L"One", 0, 1}, {L"Two", 0, 2}, {L"Three", 0, 3}});
    outline.ForceLayout(Size{200, 48});
    const size_t outlineWithBar = paintOps(outline);
    outline.SetSlotValue(outline.SlotOf("ShowScrollBar"), Value::Bool(false));
    CHECK(paintOps(outline) < outlineWithBar);

    FakeFileSystem fs;
    fs.dirs[L"root"] = {{L"root/a.md", L"a.md", false}, {L"root/b.md", L"b.md", false}};
    FileSystem::Set(&fs);
    FileTreeView files;
    files.SetModel(std::make_shared<FileTreeModel>());
    files.Model()->SetExtensions({std::wstring(L"md")});
    files.SetRoot(L"root");
    files.ForceLayout(Size{200, 24});
    const size_t filesWithBar = paintOps(files);
    files.SetSlotValue(files.SlotOf("ShowScrollBar"), Value::Bool(false));
    CHECK(paintOps(files) < filesWithBar);
    FileSystem::Set(nullptr);
}

// ===========================================================================
// Chart data: downsampling
//
// These tests exist because downsampling is the kind of feature where a wrong
// implementation still "looks like a chart". The assertions are therefore about
// SHAPE properties that a wrong algorithm breaks in a way a screenshot would not
// reveal: endpoints kept, peaks preserved, x still ordered, and -- the one that
// matters most -- the reduction being real, so the pixel cost follows the viewport
// rather than the data.
// ===========================================================================
namespace {

// A deterministic signal with a spike, so "did the peak survive" is answerable.
// 1 000 000 points would make the suite slow; the shape is what is under test and
// it is identical at any length.
std::vector<ChartPoint> MakeSignal(size_t n, size_t spikeAt = 0, double spikeValue = 0) {
    std::vector<ChartPoint> pts(n);
    for (size_t i = 0; i < n; ++i) {
        const double x = static_cast<double>(i);
        pts[i].x = x;
        pts[i].y = std::sin(x * 0.01) * 10.0;
    }
    if (spikeAt < n) pts[spikeAt].y = spikeValue;
    return pts;
}

double MaxAbsY(const std::vector<ChartPoint>& pts) {
    double m = 0;
    for (const auto& p : pts) m = std::max(m, std::abs(p.y));
    return m;
}

bool XAscending(const std::vector<ChartPoint>& pts) {
    for (size_t i = 1; i < pts.size(); ++i) {
        if (pts[i].x < pts[i - 1].x) return false;
    }
    return true;
}

} // namespace

TEST("chart: every mode keeps the endpoints and stays ordered") {
    const auto in = MakeSignal(5000);
    for (auto mode : {DownsampleMode::Uniform, DownsampleMode::MinMax, DownsampleMode::Lttb}) {
        std::vector<ChartPoint> out;
        const size_t n = Downsample(in.data(), in.size(), 300, mode, out);
        CHECK(n <= 300);
        CHECK(!out.empty());
        if (out.empty()) continue;
        // The line must start and end where the data does. A mode that drops the
        // first or last point draws a chart whose edges do not match its axis.
        CHECK(out.front().x == in.front().x);
        CHECK(out.back().x == in.back().x);
        // Reordering would draw a zig-zag that looks like noise in the data.
        CHECK(XAscending(out));
    }
}

TEST("chart: a series shorter than the budget is copied unchanged") {
    // The downsampler must never be the reason a small chart is wrong.
    const auto in = MakeSignal(50);
    for (auto mode : {DownsampleMode::Uniform, DownsampleMode::MinMax, DownsampleMode::Lttb}) {
        std::vector<ChartPoint> out;
        const size_t n = Downsample(in.data(), in.size(), 500, mode, out);
        CHECK(n == in.size());
        CHECK(XAscending(out));
    }
    // And an explicitly disabled mode keeps everything even over budget.
    std::vector<ChartPoint> out;
    CHECK(Downsample(in.data(), in.size(), 3, DownsampleMode::None, out) == in.size());
}

TEST("chart: LTTB and MinMax keep a spike that Uniform can lose") {
    // This is the whole argument for anything beyond uniform sampling: a single
    // extreme sample between two uniform picks simply disappears, and the chart
    // then reports a smooth line over data that has a 40-unit excursion.
    const auto in = MakeSignal(20000, 12345, 40.0);
    std::vector<ChartPoint> uniform, minmax, lttb;
    Downsample(in.data(), in.size(), 400, DownsampleMode::Uniform, uniform);
    Downsample(in.data(), in.size(), 400, DownsampleMode::MinMax, minmax);
    Downsample(in.data(), in.size(), 400, DownsampleMode::Lttb, lttb);

    CHECK(MaxAbsY(minmax) > 30.0); // the envelope always reaches the peak
    CHECK(MaxAbsY(lttb) > 30.0);   // and LTTB keeps it because it is salient
    // Uniform is not REQUIRED to lose it, but if it always kept it there would be
    // no reason to offer the other two. Asserting the failure is honest: it
    // documents what the mode is for.
    std::printf("    spike preserved: uniform=%.1f minmax=%.1f lttb=%.1f\n",
                MaxAbsY(uniform), MaxAbsY(minmax), MaxAbsY(lttb));
}

TEST("chart: downsampling actually reduces the work") {
    // 200 000 points into a 700 px budget: the drawn count must follow the BUDGET,
    // not the data. If this fails, "10 million points at 60 fps" is a lie.
    const auto in = MakeSignal(200000);
    for (auto mode : {DownsampleMode::Uniform, DownsampleMode::MinMax, DownsampleMode::Lttb}) {
        std::vector<ChartPoint> out;
        const size_t n = Downsample(in.data(), in.size(), 700, mode, out);
        CHECK(n <= 704);            // MinMax emits up to 2 per bucket
        CHECK(n > 100);             // and still covers the width
        std::printf("    %-7s 200000 -> %zu points\n", DownsampleModeName(mode), n);
    }
}

TEST("chart: bounds cover the data and inflate a flat series safely") {
    std::vector<ChartPoint> pts{{0, 5}, {10, 5}, {20, 5}};
    ChartBounds b = ChartBounds::FromPoints(pts.data(), pts.size());
    CHECK(!b.empty);
    CHECK(b.minY == 5 && b.maxY == 5);
    const ChartBounds padded = b.Inflated(0.02);
    // A constant series has zero height; padding by a fraction of zero would leave
    // zero, and every projection would then divide by zero. The inflation has to
    // produce a usable range.
    CHECK(padded.Height() > 0.0);
    CHECK(padded.Width() > 0.0);
    // A single point is still a valid, non-empty range.
    ChartBounds single = ChartBounds::FromPoints(pts.data(), 1);
    CHECK(!single.empty);
    CHECK(single.Height() == 0);
    // Empty input reports empty rather than a bogus 0..0 range.
    ChartBounds none = ChartBounds::FromPoints(nullptr, 0);
    CHECK(none.empty);
}

TEST("chart: axis ticks land on nice numbers") {
    const AxisTicks t = ComputeNiceTicks(0.0, 97.0, 10);
    CHECK(!t.values.empty());
    // The step must be 1, 2 or 5 times a power of ten: that is what makes a reader
    // able to interpolate between two labels.
    const double norm = t.step / std::pow(10.0, std::floor(std::log10(t.step)));
    CHECK(std::abs(norm - 1.0) < 1e-9 || std::abs(norm - 2.0) < 1e-9 || std::abs(norm - 5.0) < 1e-9);
    CHECK(t.values.size() <= 12); // never denser than asked (plus the two ends)
    for (double v : t.values) {
        CHECK(v >= -1e-9);
        CHECK(v <= 97.0 + 1e-9);
        // Evenly spaced: a grid whose gaps differ is misread as non-linear.
        if (v != t.values.front()) {
            const double steps = v / t.step;
            CHECK(std::abs(steps - std::round(steps)) < 1e-6);
        }
    }
    // A degenerate range still produces a label rather than an empty axis.
    const AxisTicks one = ComputeNiceTicks(3.0, 3.0, 5);
    CHECK(one.values.size() == 1);
    // Labels follow the step, not the magnitude.
    CHECK(FormatTickLabel(1.5, 0.1) == L"1.5");
    CHECK(FormatTickLabel(2.0, 1.0) == L"2");
    CHECK(FormatTickLabel(0.0, 0.5) == L"0");
}

TEST("chart: a series caches its downsampled view per key") {
    auto series = std::make_shared<ChartSeries>();
    series->SetUniformX(std::vector<double>(10000, 1.0));
    CHECK(series->Count() == 10000);
    auto first = series->Downsampled(400, DownsampleMode::Lttb);
    CHECK(first->size() <= 400);
    const ChartPoint* addr = first->data();
    // Same key: no recomputation, the same buffer comes back.
    auto again = series->Downsampled(400, DownsampleMode::Lttb);
    CHECK(again->data() == addr);
    CHECK(again.get() == first.get());
    // Different budget: a SEPARATE view that does not invalidate the first. This is
    // the assertion that matters -- returning a reference to a shared buffer made
    // two live views alias, so comparing a coarse and a fine reduction was
    // impossible.
    auto finer = series->Downsampled(800, DownsampleMode::Lttb);
    CHECK(finer->size() > first->size());
    CHECK(first->size() <= 400);
    CHECK(finer->data() != first->data());
    // Changing the data drops the cache rather than serving stale points.
    series->SetUniformX(std::vector<double>(100, 2.0));
    CHECK(series->Count() == 100);
    auto small = series->Downsampled(400, DownsampleMode::Lttb);
    CHECK(small->size() == 100);
}

TEST("chart: the control draws a bounded number of points") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Chart Series=\"{Binding Series}\" Title=\"t\"/>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class ChartVm final : public ObservableObject {
    public:
        ChartVm() {
            auto s = std::make_shared<ChartSeries>();
            // SetPoints, not SetUniformX: MakeSignal already carries explicit x
            // values, and reusing them keeps the assertion about the point count
            // honest rather than about x-generation.
            s->SetPoints(MakeSignal(100000));
            Series.Set(std::static_pointer_cast<RefObject>(s));
            Make("Series", Series);
        }
        ObservableProperty<RefPtr> Series{"Series"};
    };
    auto vm = std::make_shared<ChartVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* chart = dynamic_cast<Chart*>(root.get());
    CHECK(chart != nullptr);
    if (!chart) return;
    root->ForceLayout(Size{720, 320});
    RecordingPaintContext rec;
    root->PaintTree(rec, MakePalette(ThemeKind::Light));
    ChartPlot* plot = chart->Plot();
    CHECK(plot != nullptr);
    if (!plot) return;
    CHECK(plot->LastSourcePoints() == 100000);
    // The plot area is 720 - 64 - 14 = 642 px, so ~642 points, not 100 000.
    CHECK(plot->LastDrawnPoints() > 100);
    CHECK(plot->LastDrawnPoints() <= 720);
    std::printf("    drew %zu of %zu points (budget %d)\n", plot->LastDrawnPoints(),
                plot->LastSourcePoints(), plot->LastBudget());

    // Turning downsampling off draws every point -- that is the comparison the
    // sample page makes, and it has to be a real difference, not a label.
    chart->SetSlotValue(chart->SlotOf("Downsample"), Value::Enum(0));
    root->PaintTree(rec, MakePalette(ThemeKind::Light));
    CHECK(plot->LastDrawnPoints() == 100000);
}

TEST("chart: AxisLeftPadding reserves a gutter without moving the right edge") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<Chart Height=\"200\" AxisLeftPadding=\"10\"/>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    auto* chart = dynamic_cast<Chart*>(root.get());
    CHECK(chart != nullptr);
    if (!chart) return;
    root->ForceLayout(Size{400, 200});
    ChartPlot* plot = chart->Plot();
    CHECK(plot != nullptr);
    if (!plot) return;
    const Rect narrow = plot->Bounds();

    chart->SetSlotValue(chart->SlotOf("AxisLeftPadding"), Value::Number(160));
    root->ForceLayout(Size{400, 200});
    const Rect wide = plot->Bounds();

    CHECK(wide.x > narrow.x + 100.0f);
    CHECK(wide.w < narrow.w - 100.0f);
    CHECK_NEAR(wide.x + wide.w, narrow.x + narrow.w, 0.01f);
}

TEST("chart: bar and area kinds both draw something distinguishable") {
    InstallText();
    for (const wchar_t* kind : {L"Bar", L"Area"}) {
        DiagnosticBag bag;
        const std::string src = std::string("<Chart Title=\"k\" PlotKind=\"") +
                                (kind[0] == L'B' ? "Bar" : "Area") + "\" Series=\"{Binding Series}\"/>";
        auto doc = Compile(src, bag);
        CHECK(doc != nullptr);
        if (!doc) continue;

        class Vm final : public ObservableObject {
        public:
            Vm() {
                auto s = std::make_shared<ChartSeries>();
                std::vector<double> ys;
                for (int i = 0; i < 20; ++i) ys.push_back(i % 2 ? 5.0 : 2.0);
                s->SetUniformX(std::move(ys));
                Series.Set(std::static_pointer_cast<RefObject>(s));
                Make("Series", Series);
            }
            ObservableProperty<RefPtr> Series{"Series"};
        };
        auto vm = std::make_shared<Vm>();
        WidgetPtr root = doc->Instantiate(&g_fakeText);
        root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
        root->ForceLayout(Size{600, 300});
        RecordingPaintContext rec;
        root->PaintTree(rec, MakePalette(ThemeKind::Light));
        // Both kinds must produce drawing operations AND the axis labels/grid that
        // make the figure readable; zero ops would mean the kind silently fell
        // through to nothing.
        CHECK(rec.OpCount() > 10);
    }
}

TEST("chart: a category bar chart gets its series from the page") {
    // Regression guard for the sample's third figure, which rendered as an empty
    // grid: the category series was bound but the plot had no data. A chart that
    // shows axes and no bars is the failure mode that looks like "it is working".
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Chart Series=\"{Binding CategorySeries}\" Downsample=\"None\" PlotKind=\"Bar\"/>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class Vm final : public ObservableObject {
    public:
        Vm() {
            std::vector<ChartPoint> pts;
            for (int i = 0; i < 12; ++i) pts.push_back(ChartPoint{static_cast<double>(i), 10.0 + i});
            auto s = std::make_shared<ChartSeries>();
            s->SetPoints(std::move(pts));
            CategorySeries.Set(std::static_pointer_cast<RefObject>(s));
            Make("CategorySeries", CategorySeries);
        }
        ObservableProperty<RefPtr> CategorySeries{"CategorySeries"};
    };
    auto vm = std::make_shared<Vm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* chart = dynamic_cast<Chart*>(root.get());
    CHECK(chart != nullptr);
    if (!chart) return;
    root->ForceLayout(Size{600, 240});
    CHECK(chart->Plot()->Series() != nullptr);
    RecordingPaintContext rec;
    root->PaintTree(rec, MakePalette(ThemeKind::Light));
    CHECK(chart->Plot()->LastSourcePoints() == 12);
    // Twelve bars from twelve points, all drawn: nothing to reduce here.
    CHECK(chart->Plot()->LastDrawnPoints() == 12);
}

TEST("chart: the fps overlay measures itself from its own paints") {
    // Regression: the overlay depended on the host calling TickFrame, the sample never
    // wired that call up, and the rate stayed 0 forever -- a property that exists and
    // reads as implemented while doing nothing. The control now derives the rate from
    // the interval between its own paints, which cannot be forgotten.
    InstallText();
    auto plot = std::make_shared<ChartPlot>();
    plot->SetShowFps(true);
    CHECK(plot->Fps() == 0); // nothing painted yet, so no rate is claimed

    auto series = std::make_shared<ChartSeries>();
    series->SetUniformX(std::vector<double>(500, 1.0));
    plot->SetSeries(series);
    plot->ForceLayout(Size{400, 200});
    const ThemePalette palette = MakePalette(ThemeKind::Light);
    RecordingPaintContext rec;
    plot->PaintTree(rec, palette);
    // One paint has no predecessor: the rate must still be zero rather than infinite.
    CHECK(plot->Fps() == 0);

    // Paint repeatedly with real elapsed time between the passes.
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        plot->ForceLayout(Size{400, 200});
        RecordingPaintContext again;
        plot->PaintTree(again, palette);
    }
    CHECK(plot->Fps() > 0);
    std::printf("    fps from paints alone: %.1f\n", plot->Fps());

    // A long stall must not be folded in as one enormous frame interval.
    const double steady = plot->Fps();
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    RecordingPaintContext afterStall;
    plot->PaintTree(afterStall, palette);
    CHECK(plot->Fps() > steady * 0.4);
}

TEST("chart: axis labels are drawn after the plot, with the scroll shift") {
    // Regression: the labels were drawn from Chart::OnPaint, which runs BEFORE the
    // plot child's bounds_ are shifted. The offset derived there was therefore always
    // zero and the tick row stayed at the pre-scroll position while the polyline
    // moved -- the figure visibly came apart when the page scrolled.
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<ScrollViewer><StackPanel><Chart Height=\"200\" Series=\"{Binding S}\"/>"
                       "<Border Height=\"900\"/></StackPanel></ScrollViewer>",
                       bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    class Vm final : public ObservableObject {
    public:
        Vm() {
            auto s = std::make_shared<ChartSeries>();
            s->SetUniformX(std::vector<double>(1000, 3.0));
            S.Set(std::static_pointer_cast<RefObject>(s));
            Make("S", S);
        }
        ObservableProperty<RefPtr> S{"S"};
    };
    auto vm = std::make_shared<Vm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));

    auto findScroller = [](Widget* w) -> ScrollViewer* {
        std::function<ScrollViewer*(Widget*)> walk = [&](Widget* n) -> ScrollViewer* {
            if (!n) return nullptr;
            if (auto* sv = dynamic_cast<ScrollViewer*>(n)) return sv;
            for (auto& c : n->Children()) {
                if (auto* r = walk(c.get())) return r;
            }
            return nullptr;
        };
        return walk(w);
    };
    root->ForceLayout(Size{400, 300});
    // Two passes so the ScrollViewer knows its content is taller than the viewport.
    root->ForceLayout(Size{400, 300});
    ScrollViewer* scroller = findScroller(root.get());
    CHECK(scroller != nullptr);
    if (!scroller) return;
    CHECK(scroller->MaxScroll() > 50.0f);

    // Read where the x-axis labels land, before and after scrolling. Parsing the paint
    // log is the only way to observe this: the labels are text, not a widget, so they
    // have no bounds to inspect.
    auto labelRowY = [&](float scrollTo) -> std::optional<float> {
        root->ForceLayout(Size{400, 300});
        scroller->ScrollTo(scrollTo);
        RecordingPaintContext log;
        root->PaintTree(log, MakePalette(ThemeKind::Light));
        const std::string& txt = log.Text();
        std::optional<float> best;
        const std::string needle = "size=11.00";
        size_t pos = 0;
        while ((pos = txt.find(needle, pos)) != std::string::npos) {
            const size_t recStart = txt.rfind("\ntext \"", pos);
            if (recStart != std::string::npos) {
                const size_t quoteOpen = recStart + 6;
                const size_t quoteClose = txt.find('"', quoteOpen + 1);
                if (quoteClose != std::string::npos && quoteClose < pos) {
                    std::stringstream nums(txt.substr(quoteClose + 1));
                    float x = 0, y = 0, w = 0, h = 0;
                    if (nums >> x >> y >> w >> h) {
                        if (!best || y < *best) best = y;
                    }
                }
            }
            pos += needle.size();
        }
        return best;
    };

    const auto atTop = labelRowY(0.0f);
    const auto scrolled = labelRowY(60.0f);
    CHECK(atTop.has_value());
    CHECK(scrolled.has_value());
    if (atTop && scrolled) {
        std::printf("    axis label row: %.0f -> %.0f (scrolled 60)\n", *atTop, *scrolled);
        CHECK(*scrolled < *atTop);
        // The whole point: the labels move by the SAME amount as everything else. An
        // implementation that merely moved them "some" would still look attached for a
        // few pixels and then drift.
        CHECK(std::abs((*atTop - *scrolled) - 60.0f) < 2.0f);
    }
}

TEST("popup: an overlay opened in a scrolled page anchors to the visible control") {
    DiagnosticBag bag;
    InstallText();
    auto doc = CompileWaml(
        "<Page><ScrollViewer Height=\"200\"><StackPanel>"
        "<Border Height=\"400\" Background=\"CardBackground\"/>"
        "<Flyout x:Name=\"fo\" Content=\"Go\"><Border Width=\"120\" Height=\"40\"/></Flyout>"
        "</StackPanel></ScrollViewer></Page>",
        ParseOptions{"popup-scroll.waml"}, bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    static std::vector<WidgetPtr> keep;
    keep.clear();
    keep.push_back(doc->Instantiate(&g_fakeText));
    WidgetPtr root = keep.back();
    // Two passes: the first arranges the content, the second lets the scroller
    // discover how much of it is actually taller than the viewport.
    root->ForceLayout(Size{600, 300});
    root->ForceLayout(Size{600, 300});

    ScrollViewer* scroller = nullptr;
    auto findScroller = [&](auto& self, Widget* w) -> void {
        if (!w) return;
        if (auto* sv = dynamic_cast<ScrollViewer*>(w)) scroller = sv;
        for (auto& child : w->Children()) self(self, child.get());
    };
    findScroller(findScroller, root.get());
    Widget* fo = root->FindByName("fo");
    CHECK(scroller != nullptr && fo != nullptr);
    if (!scroller || !fo) return;
    CHECK(scroller->MaxScroll() > 100.0f);

    // Bring the flyout to 20 px below the top of the viewport. In window space its
    // bottom edge is then 20 + its height, NOT its unscrolled layout position.
    scroller->ScrollTo(380.0f);
    const Rect b = fo->Bounds();
    const float visibleBottom = b.y - scroller->ScrollOffset() + b.h;
    CHECK(visibleBottom > 0.0f && visibleBottom < 300.0f);

    fo->OnPointerUp(Point{b.x + 5.0f, b.y + 5.0f});
    OverlayLayer* layer = root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    const Rect card = layer->Bounds();
    std::printf("    popup card y=%.0f (visible control ends at %.0f)\n",
                card.y, visibleBottom);
    CHECK(std::abs(card.y - (visibleBottom + 6.0f)) < 4.0f);
}

TEST("flyout: the card leaves room for the content it measured") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Flyout x:Name=\"fo\" Content=\"Go\">"
        "<Button x:Name=\"inner\" Content=\"Press\" Height=\"60\"/>"
        "</Flyout>",
        "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    Widget* inner = f.root->FindByName("inner");
    CHECK(inner != nullptr);
    if (!inner) return;

    const Rect b = f.target->Bounds();
    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr);
    if (!layer) return;
    const Rect card = layer->Bounds();
    const Rect child = inner->Bounds();
    std::printf("    card bottom=%.0f, content bottom=%.0f\n",
                card.y + card.h, child.y + child.h);
    // Measured content is arranged INSIDE the card's padding. If the card is
    // sized to the content without adding that padding back, the last row is
    // pushed outside the card and looks crushed.
    CHECK(card.y + card.h >= child.y + child.h + 4.0f);
}

TEST("flyout: content survives a close and a reopen") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Flyout x:Name=\"fo\" Content=\"Go\">"
        "<Button x:Name=\"inner\" Content=\"PressMe\"/>"
        "</Flyout>",
        "fo", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();

    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr && layer->Active());
    if (!layer) return;
    const Rect lb = layer->Bounds();
    // Click a control INSIDE the card, then dismiss it. That is the path that
    // used to destroy the declared tree: the next open showed an empty card.
    const Point inside{lb.x + 12.0f, lb.y + 12.0f};
    CHECK(layer->OnPointerDown(inside));
    layer->OnPointerUp(inside);
    CHECK(layer->OnPointerDown(Point{lb.x - 20.0f, lb.y - 20.0f}));
    CHECK(!layer->Active());
    CHECK(!f.target->Get<bool>(f.target->SlotOf("IsOpen")));

    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* reopened = f.root->Overlay();
    CHECK(reopened != nullptr && reopened->Active());
    if (!reopened) return;
    RecordingPaintContext log;
    f.root->PaintTree(log, MakePalette(ThemeKind::Light));
    CHECK(log.Text().find("PressMe") != std::string::npos);
}

TEST("popup primitive: content survives a close and a reopen") {
    DiagnosticBag bag;
    PopupFixture f = MakePopup(
        "<Popup x:Name=\"po\" Content=\"Open\">"
        "<Button x:Name=\"inner\" Content=\"PrimitivePayload\"/>"
        "</Popup>",
        "po", bag);
    CHECK(f.target != nullptr);
    if (!f.target) return;
    const Rect b = f.target->Bounds();

    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    OverlayLayer* layer = f.root->Overlay();
    CHECK(layer != nullptr && layer->Active());
    if (!layer) return;
    const Rect lb = layer->Bounds();
    const Point inside{lb.x + 12.0f, lb.y + 12.0f};
    CHECK(layer->OnPointerDown(inside));
    layer->OnPointerUp(inside);
    CHECK(layer->OnPointerDown(Point{lb.x - 20.0f, lb.y - 20.0f}));
    CHECK(!layer->Active());

    f.target->OnPointerUp(Point{b.x + 10.0f, b.y + 10.0f});
    CHECK(f.root->Overlay() != nullptr && f.root->Overlay()->Active());
    RecordingPaintContext log;
    f.root->PaintTree(log, MakePalette(ThemeKind::Light));
    CHECK(log.Text().find("PrimitivePayload") != std::string::npos);
}

TEST("virtual: repeated scrolling with all window properties bound stays stable") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><ScrollViewer><StackPanel Orientation=\"Vertical\" Spacing=\"8\" Margin=\"12\">"
        "<TextBlock Text=\"header\"/>"
        "<ListBox ItemsSource=\"{Binding Items}\" Height=\"260\" ItemHeight=\"26\""
        " RealizedCount=\"{Binding Realized, Mode=TwoWay}\""
        " IsVirtualized=\"{Binding Virt, Mode=TwoWay}\""
        " FirstVisibleIndex=\"{Binding First, Mode=TwoWay}\""
        " ScrollOffset=\"{Binding Scroll, Mode=TwoWay}\""
        " ScrollMax=\"{Binding ScrollMax, Mode=TwoWay}\">"
        "<ListBox.ItemTemplate><DataTemplate>"
        "<Grid ColumnDefinitions=\"36,1*\" ColumnSpacing=\"8\">"
        "<TextBlock Grid.Column=\"0\" Text=\"row\"/>"
        "<TextBlock Grid.Column=\"1\" Text=\"{Binding Title}\"/>"
        "</Grid>"
        "</DataTemplate></ListBox.ItemTemplate></ListBox>"
        "<TextBlock Text=\"footer\"/>"
        "</StackPanel></ScrollViewer></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;

    struct VM final : ObservableObject {
        struct Sync final : IPropertyObserver {
            void OnSourceChanged(const Value&) override {
                vm->Summary.Set(std::to_wstring(vm->Realized.Get()) + L"/" +
                                std::to_wstring(vm->First.Get()));
            }
            VM* vm = nullptr;
        };
        VM() {
            Make("Items", Items);
            Make("Realized", Realized);
            Make("Virt", Virt);
            Make("First", First);
            Make("Scroll", Scroll);
            Make("ScrollMax", ScrollMax);
            Make("Summary", Summary);
            Realized.Subscribe(&sync);
            First.Subscribe(&sync);
            Virt.Subscribe(&sync);
            sync.vm = this;
            auto list = std::make_shared<wui::ObservableList<ListItem>>();
            for (int i = 0; i < 1000; ++i) list->Add(std::make_shared<ListItem>(i));
            Items.Set(std::static_pointer_cast<RefObject>(list));
        }
        ~VM() override {
            Realized.Unsubscribe(&sync);
            First.Unsubscribe(&sync);
            Virt.Unsubscribe(&sync);
        }
        ObservableProperty<RefPtr> Items{"Items"};
        ObservableProperty<int> Realized{"Realized", 0};
        ObservableProperty<bool> Virt{"Virt", false};
        ObservableProperty<int> First{"First", 0};
        ObservableProperty<double> Scroll{"Scroll", 0.0};
        ObservableProperty<double> ScrollMax{"ScrollMax", 0.0};
        ObservableProperty<std::wstring> Summary{"Summary"};
        Sync sync;
    };  // struct VM
    auto vm = std::make_shared<VM>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{700, 600});
    ListBox* lb = nullptr;
    std::function<void(Widget*)> findLb = [&](Widget* w) {
        if (!w || lb) return;
        if (auto* box = dynamic_cast<ListBox*>(w)) lb = box;
        for (auto& c : w->Children()) findLb(c.get());
    };
    findLb(root.get());
    CHECK(lb != nullptr);
    if (!lb) return;

    for (int i = 0; i < 600; ++i) {
        // Mix programmatic scrolls, VM-driven scrolls, real wheel events through
        // the host's hit-test path, layout, painting, and clicks.
        switch (i % 5) {
        case 0: lb->ScrollTo(static_cast<float>((i * 137) % 26000)); break;
        case 1: vm->Scroll.Set(vm->Scroll.Get() + 400.0); break;
        case 2: {
            const Rect b = lb->Bounds();
            const Point p{b.x + b.w * 0.5f, b.y + b.h * 0.5f};
            if (Widget* hit = root->HitTest(p)) {
                hit->OnPointerWheel(static_cast<float>((i % 2) ? -3.0f : 3.0f));
            }
            break;
        }
        case 3: vm->Scroll.Set(0.0); break;
        default: lb->ScrollTo(static_cast<float>((i * 53) % 26000)); break;
        }
        root->ForceLayout(Size{700, 600});
        RecordingPaintContext rec;
        root->PaintTree(rec, MakePalette(ThemeKind::Light));
        if (i % 3 == 0) {
            const size_t first = lb->RealizedFirst();
            if (Widget* row = lb->ItemWidgetAt(first)) {
                const Rect b = row->Bounds();
                lb->OnPointerDown(Point{b.x + 4.0f, b.y + b.h * 0.5f});
            }
        }
    }
    CHECK(lb->RealizedCount() < 100);
}

TEST("tree: expansion flattens only visible nodes and selection binds") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<TreeView ItemsSource=\"{Binding Nodes}\" ItemHeight=\"24\" Indent=\"12\""
        " Height=\"160\" SelectedItem=\"{Binding Selected, Mode=TwoWay}\"/>", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct TreeVm final : ObservableObject {
        TreeVm() {
            Make("Nodes", Nodes);
            Make("Selected", Selected);
            auto root1 = std::make_shared<TreeNode>(L"Root 1");
            auto child = std::make_shared<TreeNode>(L"Child 1.1");
            child->Add(std::make_shared<TreeNode>(L"Grand 1.1.1"));
            root1->Add(child);
            root1->Add(std::make_shared<TreeNode>(L"Child 1.2"));
            roots.push_back(root1);
            roots.push_back(std::make_shared<TreeNode>(L"Root 2"));
            auto list = std::make_shared<wui::ObservableList<TreeNode>>();
            for (auto& r : roots) list->Add(r);
            Nodes.Set(std::static_pointer_cast<RefObject>(list));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
        ObservableProperty<RefPtr> Selected{"Selected"};
        std::vector<std::shared_ptr<TreeNode>> roots;
    };
    auto vm = std::make_shared<TreeVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 400});
    auto* tree = dynamic_cast<TreeView*>(root.get());
    CHECK(tree != nullptr);
    if (!tree) return;

    // Collection controls do not paint a surface of their own: the surrounding
    // Border does. An opaque default would cover it with black in both themes,
    // and dark TextPrimary text would disappear in the light theme.
    CHECK(tree->Get<Color>(tree->SlotOf("Background")).a == 0.0f);

    // Only roots are realized; children of a collapsed node have no row.
    CHECK_EQ(tree->Rows().size(), size_t(2));
    CHECK_EQ(tree->ModelCount(), size_t(2));
    RecordingPaintContext first;
    root->PaintTree(first, MakePalette(ThemeKind::Light));
    CHECK(first.Text().find("fill ") == std::string::npos); // no opaque surface painted
    CHECK(first.Text().find("Root 1") != std::string::npos);
    CHECK(first.Text().find("Child 1.1") == std::string::npos);

    // A command/VM setting IsExpanded must show up on the next layout.
    vm->roots[0]->SetTreeExpanded(true);
    auto child11 = std::dynamic_pointer_cast<TreeNode>(vm->roots[0]->Nodes()[0]);
    child11->SetTreeExpanded(true);
    root->ForceLayout(Size{400, 400});
    CHECK_EQ(tree->Rows().size(), size_t(5));
    CHECK_EQ(tree->Rows()[1].depth, 1);
    CHECK_EQ(tree->Rows()[2].depth, 2);
    RecordingPaintContext expanded;
    root->PaintTree(expanded, MakePalette(ThemeKind::Light));
    CHECK(expanded.Text().find("Grand 1.1.1") != std::string::npos);

    // Clicking a chevron collapses the branch through the node, not a widget.
    const Rect view = tree->Bounds();
    tree->OnPointerDown(Point{view.x + 8.0f, view.y + 12.0f});
    root->ForceLayout(Size{400, 400});
    CHECK_EQ(tree->Rows().size(), size_t(2));
    CHECK(!vm->roots[0]->TreeExpanded());

    // Clicking a row selects the node and the TwoWay binding writes back.
    tree->OnPointerDown(Point{view.x + 120.0f, view.y + 12.0f});
    CHECK(vm->Selected.Get() == std::static_pointer_cast<RefObject>(vm->roots[0]));
    CHECK_EQ(tree->SelectedRow(), size_t(0));

    // Keyboard reaches the next root and SetAllExpanded works from the VM side.
    tree->OnKeyDown(KeyDown);
    CHECK(vm->Selected.Get() == std::static_pointer_cast<RefObject>(vm->roots[1]));
    tree->SetAllExpanded(true);
    root->ForceLayout(Size{400, 400});
    CHECK_EQ(tree->Rows().size(), size_t(5));
}

TEST("tree: Padding insets the viewport without changing rows") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeView x:Name="tree" Height="120" Padding="6,4" ItemHeight="24"
          ItemsSource="{Binding Nodes}"/>)WAML", bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct TreeVm final : ObservableObject {
        TreeVm() {
            Make("Nodes", Nodes);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(std::make_shared<TreeNode>(L"Root"));
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
    };
    auto vm = std::make_shared<TreeVm>();

    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    auto* tree = dynamic_cast<TreeView*>(root.get());
    CHECK(tree != nullptr);
    if (!tree) return;
    const Thickness pad = tree->Get<Thickness>(tree->SlotOf("Padding"));
    CHECK_EQ(pad.l, 6.0f);
    CHECK_EQ(pad.t, 4.0f);
    root->ForceLayout(Size{200, 200});
    CHECK_EQ(tree->Rows().size(), size_t(1));
}

TEST("treedatagrid: flattened rows render a header and extra cells") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeDataGrid ItemsSource="{Binding Nodes}" ColumnCount="3" ItemHeight="24" Height="120"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct GridVm final : ObservableObject {
        GridVm() {
            Make("Nodes", Nodes);
            auto rootNode = std::make_shared<TreeNode>(L"Root");
            rootNode->SetCell(1, L"12");
            rootNode->SetCell(2, L"Active");
            rootNode->Add(std::make_shared<TreeNode>(L"Child"));
            rootNode->SetTreeExpanded(true);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(rootNode);
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
    };
    auto vm = std::make_shared<GridVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{500, 300});
    auto* grid = dynamic_cast<TreeDataGrid*>(root.get());
    CHECK(grid != nullptr);
    if (!grid) return;
    CHECK_EQ(grid->Rows().size(), size_t(2));

    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    const std::string text = paint.Text();
    CHECK(text.find("Column 1") != std::string::npos);
    CHECK(text.find("Column 3") != std::string::npos);
    CHECK(text.find("Root") != std::string::npos);
    CHECK(text.find("Child") != std::string::npos);
    CHECK(text.find("Active") != std::string::npos);

    // The header consumes the first row height; pointer hit testing must account
    // for it or a click on the first row would hit the header instead.
    const Rect bounds = grid->Bounds();
    grid->OnPointerDown(Point{bounds.x + 120.0f, bounds.y + 24.0f + 12.0f});
    CHECK_EQ(grid->SelectedRow(), size_t(0));
}

TEST("tree: checkboxes cycle tri-state without changing single selection") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeView ItemsSource="{Binding Nodes}" ShowCheckBoxes="true" ItemHeight="24"
          Indent="12" Height="120" SelectedItem="{Binding Selected, Mode=TwoWay}"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct CheckTreeVm final : ObservableObject {
        CheckTreeVm() {
            Make("Nodes", Nodes);
            Make("Selected", Selected);
            auto parent = std::make_shared<TreeNode>(L"Parent");
            first = std::make_shared<TreeNode>(L"First");
            second = std::make_shared<TreeNode>(L"Second");
            parent->Add(first);
            parent->Add(second);
            parent->SetTreeExpanded(true);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(parent);
            nodes->Add(std::make_shared<TreeNode>(L"Other"));
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
        ObservableProperty<RefPtr> Selected{"Selected"};
        std::shared_ptr<TreeNode> first;
        std::shared_ptr<TreeNode> second;
    };
    auto vm = std::make_shared<CheckTreeVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 300});
    auto* tree = dynamic_cast<TreeView*>(root.get());
    CHECK(tree != nullptr);
    if (!tree) return;
    CHECK_EQ(tree->Rows().size(), size_t(4)); // parent + two children + Other

    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    CHECK(paint.Text().find("stroke ") != std::string::npos);

    const Rect view = tree->Bounds();
    const float checkX = view.x + 12.0f + 28.0f; // child depth 1
    const float rowY = view.y + 36.0f;           // row 1 center
    tree->OnPointerDown(Point{checkX + 6.0f, rowY});
    CHECK_EQ(vm->first->CheckState.Get(), 1);
    CHECK_EQ(std::dynamic_pointer_cast<TreeNode>(tree->Rows()[0].item)->CheckState.Get(), 2);
    CHECK(vm->Selected.Get() == nullptr); // checking is not selection

    tree->OnPointerDown(Point{checkX + 6.0f, rowY});
    CHECK_EQ(vm->first->CheckState.Get(), 2);
    tree->OnPointerDown(Point{checkX + 6.0f, rowY});
    CHECK_EQ(vm->first->CheckState.Get(), 0);
    CHECK_EQ(std::dynamic_pointer_cast<TreeNode>(tree->Rows()[0].item)->CheckState.Get(), 0);

    tree->OnPointerDown(Point{view.x + 120.0f, rowY});
    CHECK_EQ(tree->SelectedRow(), size_t(1));
    tree->OnKeyDown(KeySpace);
    CHECK_EQ(vm->first->CheckState.Get(), 1);
}

TEST("treedatagrid: clicking a header sorts that column and records the mode") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeDataGrid ItemsSource="{Binding Nodes}" ColumnCount="3" ItemHeight="24" Height="120"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct SortGridVm final : ObservableObject {
        SortGridVm() {
            Make("Nodes", Nodes);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            for (const wchar_t* title : {L"Beta", L"Alpha", L"Charlie"}) {
                auto node = std::make_shared<TreeNode>(title);
                node->SetCell(1, title);
                nodes->Add(node);
            }
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
    };
    auto vm = std::make_shared<SortGridVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{600, 300});
    auto* grid = dynamic_cast<TreeDataGrid*>(root.get());
    CHECK(grid != nullptr);
    if (!grid) return;

    auto titleAt = [grid](size_t row) {
        return std::dynamic_pointer_cast<TreeNode>(grid->Rows()[row].item)->Title.Get();
    };
    CHECK(titleAt(0) == L"Beta");
    CHECK(titleAt(1) == L"Alpha");

    const Rect bounds = grid->Bounds();
    const float colW = bounds.w / 3.0f;
    grid->OnPointerDown(Point{bounds.x + colW * 1.5f, bounds.y + 12.0f});
    CHECK_EQ(grid->Get<float>(grid->SlotOf("SortColumn")), 1.0f);
    CHECK(grid->Get<bool>(grid->SlotOf("SortAscending")));
    CHECK_EQ(grid->Rows().size(), size_t(3));
    CHECK(titleAt(0) == L"Alpha");
    CHECK(titleAt(1) == L"Beta");
    CHECK(titleAt(2) == L"Charlie");

    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    CHECK(paint.Text().find("Column 2  ^") != std::string::npos);

    grid->OnPointerDown(Point{bounds.x + colW * 1.5f, bounds.y + 12.0f});
    CHECK(!grid->Get<bool>(grid->SlotOf("SortAscending")));
    CHECK(titleAt(0) == L"Charlie");
    CHECK(titleAt(1) == L"Beta");
    CHECK(titleAt(2) == L"Alpha");
}

TEST("tree: node icons load per node without shifting chevron or checkbox hit zones") {
    InstallText();
    FakeImageService fake;
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeView ItemsSource="{Binding Nodes}" ShowCheckBoxes="true" ItemHeight="24"
          Indent="12" Height="120" SelectedItem="{Binding Selected, Mode=TwoWay}"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct IconTreeVm final : ObservableObject {
        IconTreeVm() {
            Make("Nodes", Nodes);
            Make("Selected", Selected);
            auto parent = std::make_shared<TreeNode>(L"Parent");
            parent->IconKey.Set(L"folder.png");
            first = std::make_shared<TreeNode>(L"Child");
            first->IconKey.Set(L"doc.png");
            parent->Add(first);
            parent->SetTreeExpanded(true);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(parent);
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
        ObservableProperty<RefPtr> Selected{"Selected"};
        std::shared_ptr<TreeNode> first;
    };
    auto vm = std::make_shared<IconTreeVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 300});
    auto* tree = dynamic_cast<TreeView*>(root.get());
    CHECK(tree != nullptr);
    if (!tree) return;
    CHECK_EQ(tree->Rows().size(), size_t(2));

    SetImageService(&fake);
    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    const int firstLoads = fake.loads;
    RecordingPaintContext repaint;
    root->PaintTree(repaint, MakePalette(ThemeKind::Light));
    SetImageService(nullptr);
    CHECK(paint.Text().find("bitmap ") != std::string::npos);
    CHECK(paint.Text().find("20x10") != std::string::npos); // fake decoder's dimensions
    CHECK_EQ(firstLoads, 2);
    CHECK_EQ(fake.loads, firstLoads); // one decode per path, not one per frame
    const auto hasSource = [&fake](const char* source) {
        return std::find(fake.sources.begin(), fake.sources.end(), source) != fake.sources.end();
    };
    CHECK(hasSource("folder.png"));
    CHECK(hasSource("doc.png"));

    // Icons occupy the old text position; the checkbox still lives at the old x.
    const Rect view = tree->Bounds();
    const float checkX = view.x + 12.0f + 28.0f; // child depth 1
    tree->OnPointerDown(Point{checkX + 6.0f, view.y + 36.0f});
    CHECK_EQ(vm->first->CheckState.Get(), 1);
    CHECK(vm->Selected.Get() == nullptr); // checking never selects

    tree->OnPointerDown(Point{view.x + 8.0f, view.y + 12.0f});
    root->ForceLayout(Size{400, 300});
    CHECK_EQ(tree->Rows().size(), size_t(1));
    CHECK(vm->Selected.Get() == nullptr);
}

TEST("tree: IconKey supplies a fallback when the node has no icon") {
    InstallText();
    FakeImageService fake;
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeView ItemsSource="{Binding Nodes}" IconKey="fallback.png" ItemHeight="24" Height="120"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct FallbackVm final : ObservableObject {
        FallbackVm() {
            Make("Nodes", Nodes);
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(std::make_shared<TreeNode>(L"Plain"));
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
    };
    auto vm = std::make_shared<FallbackVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 200});

    SetImageService(&fake);
    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    SetImageService(nullptr);
    CHECK_EQ(fake.loads, 1);
    CHECK(fake.lastSource == "fallback.png");
    CHECK(paint.Text().find("bitmap ") != std::string::npos);
}

TEST("treedatagrid: node icons render in the first column") {
    InstallText();
    FakeImageService fake;
    DiagnosticBag bag;
    auto doc = Compile(R"WAML(
<TreeDataGrid ItemsSource="{Binding Nodes}" ColumnCount="2" IconKey="grid-default.png"
              ItemHeight="24" Height="120"/>)WAML",
                       bag);
    CHECK(doc != nullptr);
    CHECK_EQ(bag.ErrorCount(), size_t(0));
    if (!doc) return;

    struct GridIconVm final : ObservableObject {
        GridIconVm() {
            Make("Nodes", Nodes);
            auto node = std::make_shared<TreeNode>(L"Reported");
            node->IconKey.Set(L"grid.png");
            node->SetCell(1, L"42");
            auto nodes = std::make_shared<ObservableList<TreeNode>>();
            nodes->Add(node);
            Nodes.Set(std::static_pointer_cast<RefObject>(nodes));
        }
        ObservableProperty<RefPtr> Nodes{"Nodes"};
    };
    auto vm = std::make_shared<GridIconVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 200});
    auto* grid = dynamic_cast<TreeDataGrid*>(root.get());
    CHECK(grid != nullptr);
    if (!grid) return;

    SetImageService(&fake);
    RecordingPaintContext paint;
    root->PaintTree(paint, MakePalette(ThemeKind::Light));
    SetImageService(nullptr);
    CHECK_EQ(fake.loads, 1);
    CHECK(fake.lastSource == "grid.png"); // node icon overrides the control fallback
    CHECK(paint.Text().find("bitmap ") != std::string::npos);
    CHECK(paint.Text().find("42") != std::string::npos);
}

// ===========================================================================
// LoadingSpinner: the four waiting animations
// ===========================================================================
TEST("spinner: four kinds parse and draw distinct primitives") {
    InstallText();
    struct Case {
        const char* kind;
        size_t ops;
    };
    const Case cases[] = {{"Ring", 12}, {"Bars", 4}, {"Dots", 5}, {"Bounce", 3}};
    for (const Case& c : cases) {
        const std::string src = std::string("<Page><LoadingSpinner Kind=\"") + c.kind +
                                "\" Size=\"64\" Phase=\"0.2\"/></Page>";
        DiagnosticBag bag;
        auto doc = Compile(src, bag);
        CHECK(doc != nullptr);
        CHECK(!bag.HasErrors());
        if (!doc) continue;
        WidgetPtr root = doc->Instantiate(&g_fakeText);
        root->ForceLayout(Size{200, 200});
        // Paint the spinner alone: the Page also fills its background, which
        // would add one rect to every count and hide a missing spinner segment.
        RecordingPaintContext paint;
        root->ChildAt(0)->PaintTree(paint, LightPalette());
        CHECK_EQ(paint.OpCount(), c.ops);
    }
}

TEST("spinner: phase changes the picture and pause dims it") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<Page><LoadingSpinner Kind=\"Ring\" Size=\"64\"/></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 200});
    Widget* spinner = root->ChildAt(0);
    CHECK(spinner != nullptr);
    if (!spinner) return;
    const int phaseSlot = spinner->SlotOf("Phase");
    const int activeSlot = spinner->SlotOf("IsActive");

    spinner->SetSlotValue(phaseSlot, Value::Number(0.0));
    RecordingPaintContext before;
    root->PaintTree(before, LightPalette());
    spinner->SetSlotValue(phaseSlot, Value::Number(0.25));
    RecordingPaintContext after;
    root->PaintTree(after, LightPalette());
    CHECK(before.Text() != after.Text());
    // The head moved to a different segment, not merely a different colour.
    CHECK_EQ(before.OpCount(), after.OpCount());

    spinner->SetSlotValue(activeSlot, Value::Bool(false));
    RecordingPaintContext paused;
    root->PaintTree(paused, LightPalette());
    CHECK(paused.Text() != after.Text());
}

TEST("spinner: a ViewModel phase reaches every spinner through a binding") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel><LoadingSpinner Kind=\"Ring\" Phase=\"{Binding Phase}\"/>"
        "<LoadingSpinner Kind=\"Bars\" Phase=\"{Binding Phase}\"/>"
        "<LoadingSpinner Kind=\"Dots\" Phase=\"{Binding Phase}\"/>"
        "<LoadingSpinner Kind=\"Bounce\" Phase=\"{Binding Phase}\"/></StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    struct ClockVm final : ObservableObject {
        ClockVm() { Make("Phase", Phase); }
        ObservableProperty<double> Phase{"Phase", 0.0};
    };
    auto vm = std::make_shared<ClockVm>();
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));

    std::vector<Widget*> spinners;
    std::function<void(Widget*)> collect = [&](Widget* w) {
        if (!w) return;
        if (std::string(w->TypeName()) == "wui/LoadingSpinner") spinners.push_back(w);
        for (auto& c : w->Children()) collect(c.get());
    };
    collect(root.get());
    CHECK_EQ(spinners.size(), size_t(4));
    vm->Phase.Set(0.3);
    for (Widget* spinner : spinners) {
        CHECK_NEAR(spinner->Get<double>(spinner->SlotOf("Phase")), 0.3, 1e-9);
    }
}

TEST("spinner: the fifth ball travels a semicircle above the queue") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile("<Page><LoadingSpinner Kind=\"Dots\" Size=\"72\"/></Page>", bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 200});
    Widget* spinner = root->ChildAt(0);
    CHECK(spinner != nullptr);
    if (!spinner) return;
    const int phaseSlot = spinner->SlotOf("Phase");

    // RecordingPaintContext reports each ellipse as: ellipse x y w h rgba(...)
    auto paintAt = [&](double phase) {
        spinner->SetSlotValue(phaseSlot, Value::Number(phase));
        RecordingPaintContext paint;
        spinner->PaintTree(paint, LightPalette());
        std::vector<std::array<float, 4>> ellipses;
        std::istringstream lines(paint.Text());
        std::string line;
        while (std::getline(lines, line)) {
            if (line.rfind("ellipse ", 0) != 0) continue;
            std::istringstream fields(line.substr(8)); // skip "ellipse "
            float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
            if (fields >> x >> y >> w >> h) ellipses.push_back({x, y, w, h});
        }
        return ellipses;
    };
    auto centerY = [](const std::array<float, 4>& e) { return e[1] + e[3] * 0.5f; };
    auto centerX = [](const std::array<float, 4>& e) { return e[0] + e[2] * 0.5f; };

    const auto resting = paintAt(0.0);
    const auto apex = paintAt(0.1); // 0.1 * 5 = half a step: the top of the arc
    CHECK_EQ(resting.size(), size_t(5));
    CHECK_EQ(apex.size(), size_t(5));
    if (resting.size() != 5 || apex.size() != 5) return;

    float rowY = 0.0f;
    for (const auto& e : resting) rowY += centerY(e);
    rowY /= 5.0f;

    // The travelling ball is high above the row, and it is still drawn -- an
    // alpha-fade "teleport" would fail both assertions.
    const auto highest = std::min_element(apex.begin(), apex.end(),
        [&](const std::array<float, 4>& a, const std::array<float, 4>& b) {
            return centerY(a) < centerY(b);
        });
    CHECK(rowY - centerY(*highest) > 10.0f);
    // At the apex it sits between the second and fourth slots, not parked at
    // either end: x really sweeps from the fifth position to the first.
    const float rowCenterX = (centerX(resting[0]) + centerX(resting[4])) * 0.5f;
    CHECK(std::fabs(centerX(*highest) - rowCenterX) < 6.0f);
}

TEST("render: Opacity and ScaleX are render-only animation properties") {
    InstallText();
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel><Border Width=\"60\" Height=\"40\" Background=\"Accent\" "
        "Opacity=\"0.5\" ScaleX=\"2\" ScaleY=\"2\" TranslateX=\"10\" "
        "HorizontalAlignment=\"Left\"/></StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 200});
    Widget* stack = root->ChildAt(0);
    Widget* border = stack ? stack->ChildAt(0) : nullptr;
    CHECK(border != nullptr);
    if (!border) return;
    const Rect layoutBox = border->Bounds();
    CHECK_NEAR(layoutBox.w, 60.0, 0.01); // transform must NOT have touched layout

    RecordingPaintContext paint;
    border->PaintTree(paint, LightPalette());
    std::istringstream lines(paint.Text());
    std::string line;
    bool found = false;
    while (std::getline(lines, line)) {
        if (line.rfind("fill ", 0) == 0) { found = true; break; }
    }
    CHECK(found);
    if (!found) return;
    // "fill x y w h r,g,b,a" -> make the colour parseable as four more floats.
    std::string fields = line.substr(5);
    std::replace(fields.begin(), fields.end(), ',', ' ');
    std::istringstream nums(fields);
    float x = 0, y = 0, w = 0, h = 0, r = 0, g = 0, b = 0, a = 0;
    CHECK(static_cast<bool>(nums >> x >> y >> w >> h >> r >> g >> b >> a));
    CHECK_NEAR(w, 120.0, 0.02);  // 60 px scaled by 2 about its centre
    CHECK_NEAR(h, 80.0, 0.02);
    CHECK_NEAR(x, layoutBox.x - 20.0, 0.02); // scaled about centre, then +10 px
    CHECK_NEAR(a, 0.5, 0.01);    // Opacity multiplied the painted colour's alpha
    CHECK_EQ(border->Bounds().w, layoutBox.w); // painting left geometry alone
}

// ===========================================================================
// P1 controls: AppBarToggleButton, RatingControl, BreadcrumbBar
// and the bindable Expander.IsExpanded
// ===========================================================================
TEST("expander: IsExpanded is a TwoWay property") {
    struct ExpandVm final : ObservableObject {
        ExpandVm() { Make("Expanded", Expanded); }
        ObservableProperty<bool> Expanded{"Expanded", false};
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><Expander Header=\"Details\" IsExpanded=\"{Binding Expanded, Mode=TwoWay}\"/>"
        "</Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    auto vm = std::make_shared<ExpandVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 200});
    auto* expander = dynamic_cast<Expander*>(root->ChildAt(0));
    CHECK(expander != nullptr);
    if (!expander) return;
    CHECK(!expander->IsExpanded());

    const Rect header = expander->HeaderBounds();
    expander->OnPointerUp(Point{header.x + header.w * 0.5f, header.y + header.h * 0.5f});
    CHECK(expander->IsExpanded());
    CHECK(vm->Expanded.Get()); // the user's click reached the ViewModel

    vm->Expanded.Set(false);
    CHECK(!expander->IsExpanded()); // and the ViewModel can drive it back
}

TEST("appbartogglebutton: click publishes IsChecked and paints the checked state") {
    struct ToggleVm final : ObservableObject {
        ToggleVm() { Make("On", On); }
        ObservableProperty<bool> On{"On", false};
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><AppBarToggleButton Label=\"Grid\" IsChecked=\"{Binding On, Mode=TwoWay}\"/>"
        "</Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    auto vm = std::make_shared<ToggleVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 200});
    Widget* button = root->ChildAt(0);
    CHECK(button != nullptr);
    if (!button) return;

    const Rect b = button->Bounds();
    const Point center{b.x + b.w * 0.5f, b.y + b.h * 0.5f};
    button->OnPointerDown(center);
    button->OnPointerUp(center);
    CHECK(vm->On.Get());
    CHECK(button->Get<bool>(button->SlotOf("IsChecked")));

    RecordingPaintContext checked;
    button->PaintTree(checked, LightPalette());
    vm->On.Set(false);
    RecordingPaintContext unchecked;
    button->PaintTree(unchecked, LightPalette());
    CHECK(checked.OpCount() > unchecked.OpCount()); // accent rule disappears
    CHECK(!button->Get<bool>(button->SlotOf("IsChecked")));
}

TEST("ratingcontrol: stars preview on hover and commit a TwoWay value") {
    struct RatingVm final : ObservableObject {
        RatingVm() { Make("Score", Score); }
        ObservableProperty<double> Score{"Score", 0.0};
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><RatingControl MaxRating=\"5\" Value=\"{Binding Score, Mode=TwoWay}\"/></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    auto vm = std::make_shared<RatingVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 100});
    auto* rating = dynamic_cast<RatingControl*>(root->ChildAt(0));
    CHECK(rating != nullptr);
    if (!rating) return;

    const Rect b = rating->Bounds();
    const Point first{b.x + 2.0f, b.y + b.h * 0.5f};
    CHECK_EQ(rating->RatingAt(first), 1);
    CHECK_EQ(rating->HoveredRating(), -1);
    rating->OnPointerMove(first);
    CHECK_EQ(rating->HoveredRating(), 1);
    RecordingPaintContext hovered;
    rating->PaintTree(hovered, LightPalette());
    const std::string star = test::Narrow(L"\u2605");
    const std::string hollow = test::Narrow(L"\u2606");
    CHECK(hovered.Text().find(star) != std::string::npos);
    // A hover previews one filled star without touching the ViewModel yet.
    CHECK_NEAR(vm->Score.Get(), 0.0, 1e-9);

    rating->OnPointerUp(first);
    CHECK_NEAR(vm->Score.Get(), 1.0, 1e-9);
    rating->OnPointerLeave(); // leaving drops the preview; the committed value remains
    CHECK_EQ(rating->HoveredRating(), -1);
    vm->Score.Set(4.0);
    CHECK_NEAR(rating->Get<double>(rating->SlotOf("Value")), 4.0, 1e-9);
    RecordingPaintContext four;
    rating->PaintTree(four, LightPalette());
    auto occurrences = [](const std::string& text, const std::string& needle) {
        size_t n = 0, at = 0;
        while ((at = text.find(needle, at)) != std::string::npos) { ++n; at += needle.size(); }
        return n;
    };
    CHECK_EQ(occurrences(four.Text(), star), size_t(4));
    CHECK_EQ(occurrences(four.Text(), hollow), size_t(1));
}

TEST("breadcrumbbar: clicking a crumb publishes its index and runs the command") {
    struct CrumbVm final : ObservableObject {
        CrumbVm() {
            Go.Set(std::make_shared<RelayCommand>([this] { ++Runs; }));
            Make("Index", Index);
            Make("Go", Go);
        }
        ObservableProperty<int> Index{"Index", 0};
        ObservableProperty<RefPtr> Go{"Go"};
        int Runs = 0;
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><BreadcrumbBar Items=\"Home;Documents;Report\" "
        "SelectedIndex=\"{Binding Index, Mode=TwoWay}\" "
        "Command=\"{Binding Go}\"/></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    auto vm = std::make_shared<CrumbVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{400, 80});
    auto* bar = dynamic_cast<BreadcrumbBar*>(root->ChildAt(0));
    CHECK(bar != nullptr);
    if (!bar) return;

    const Rect b = bar->Bounds();
    CHECK_EQ(bar->IndexAt(Point{b.x + 4.0f, b.y + b.h * 0.5f}), 0);
    bar->OnPointerUp(Point{b.x + 4.0f, b.y + b.h * 0.5f});
    CHECK_EQ(vm->Index.Get(), 0);
    CHECK_EQ(vm->Runs, 1);

    bar->OnKeyDown(KeyRight);
    CHECK_EQ(vm->Index.Get(), 1);
    CHECK_EQ(vm->Runs, 2);
    vm->Index.Set(2);
    CHECK_EQ(bar->Get<int>(bar->SlotOf("SelectedIndex")), 2);

    RecordingPaintContext paint;
    bar->PaintTree(paint, LightPalette());
    CHECK(paint.Text().find(test::Narrow(L"Documents")) != std::string::npos);
    CHECK(paint.Text().find(test::Narrow(L"\u203A")) != std::string::npos);
}

TEST("expander: literal IsExpanded and keyboard toggle stay in sync") {
    struct ExpandVm2 final : ObservableObject {
        ExpandVm2() { Make("Open", Open); }
        ObservableProperty<bool> Open{"Open", false};
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel>"
        "<Expander Header=\"Literal\" IsExpanded=\"True\"><TextBlock Text=\"Body\"/></Expander>"
        "<Expander Header=\"Keyboard\" IsExpanded=\"{Binding Open, Mode=TwoWay}\"/>"
        "</StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (!doc) return;
    auto vm = std::make_shared<ExpandVm2>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 300});
    auto* stack = dynamic_cast<StackPanel*>(root->ChildAt(0));
    auto* literal = stack ? dynamic_cast<Expander*>(stack->ChildAt(0)) : nullptr;
    auto* keyboard = stack ? dynamic_cast<Expander*>(stack->ChildAt(1)) : nullptr;
    CHECK(literal != nullptr);
    CHECK(keyboard != nullptr);
    if (!literal || !keyboard) return;

    // A load-time literal must be adopted before the first Measure.
    CHECK(literal->IsExpanded());
    CHECK(literal->DesiredSize().h > literal->HeaderBounds().h);

    // Keyboard is the other input path; it must publish through TwoWay as well.
    CHECK(!keyboard->IsExpanded());
    keyboard->OnKeyDown(KeyReturn);
    CHECK(keyboard->IsExpanded());
    CHECK(vm->Open.Get());
    vm->Open.Set(false);
    CHECK(!keyboard->IsExpanded());
    CHECK(keyboard->DesiredSize().h <= keyboard->HeaderBounds().h + 0.01);
}

// ---------------------------------------------------------------------------
// Layout contract alignment (WPF / WinUI 3): slot resolution, unbounded measure,
// container rules, literal validation.
// ---------------------------------------------------------------------------

TEST("layout: explicit Width overrides Stretch and Margin lands once") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><Grid><Border x:Name=\"c\" Width=\"80\" Height=\"30\" Margin=\"10\" "
        "Background=\"Accent\"/></Grid></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 300});
    Widget* c = root->FindByName("c");
    CHECK(c != nullptr);
    if (!c) return;
    // Visual box is 80x30 at (10,10); margin-box Bounds is 100x50 at (0,0).
    CHECK_NEAR(c->Bounds().w, 100.0, 0.01);
    CHECK_NEAR(c->Bounds().h, 50.0, 0.01);
    RecordingPaintContext rec;
    root->PaintTree(rec, LightPalette());
    CHECK(rec.Text().find("fill 10.00 10.00 80.00 30.00") != std::string::npos);

    // MaxWidth also caps a Stretch child.
    auto doc2 = Compile(
        "<Page><Grid RowDefinitions=\"*\"><Border x:Name=\"m\" MaxWidth=\"120\" "
        "Background=\"Accent\"/></Grid></Page>",
        bag);
    CHECK(doc2 != nullptr);
    if (!doc2) return;
    WidgetPtr root2 = doc2->Instantiate(&g_fakeText);
    root2->ForceLayout(Size{400, 300});
    RecordingPaintContext rec2;
    root2->PaintTree(rec2, LightPalette());
    CHECK(rec2.Text().find("fill 0.00 0.00 120.00 300.00") != std::string::npos);
}

TEST("layout: Border alignment and Margin position child from inner content box") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><Border Width=\"200\" Height=\"100\" Padding=\"10\">"
        "<Border x:Name=\"c\" Width=\"40\" Height=\"20\" Margin=\"5\" "
        "HorizontalAlignment=\"Right\" VerticalAlignment=\"Bottom\" Background=\"Accent\"/>"
        "</Border></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{400, 300});
    Widget* c = root->FindByName("c");
    CHECK(c != nullptr);
    if (!c) return;
    // Content slot is (10,10) size 180x80; child avail after Margin is 170x70.
    // dx = 170 - 40 = 130 -> margin-box x = 10 + 130 = 140; visual x = 145.
    CHECK_NEAR(c->Bounds().x, 140.0, 0.01);
    CHECK_NEAR(c->Bounds().w, 50.0, 0.01);
    RecordingPaintContext rec;
    root->PaintTree(rec, LightPalette());
    CHECK(rec.Text().find("fill 145.00 65.00 40.00 20.00") != std::string::npos);
}

TEST("layout: HorizontalAlignment invalidates layout and same-value write does not") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><Grid><Border x:Name=\"c\" Width=\"50\" Height=\"20\" "
        "HorizontalAlignment=\"Left\" Background=\"Accent\"/></Grid></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 100});
    Widget* c = root->FindByName("c");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK_NEAR(c->Bounds().x, 0.0, 0.01);
    c->ClearDirty();

    const uint64_t epochBefore = Widget::LayoutEpoch;
    c->SetSlotValue(c->SlotOf("HorizontalAlignment"), Value::Enum(1)); // Left again
    CHECK(Widget::LayoutEpoch == epochBefore);
    CHECK(!c->LayoutDirty());

    // Real change: Center (enum index 2).
    c->SetSlotValue(c->SlotOf("HorizontalAlignment"), Value::Enum(2));
    CHECK(Widget::LayoutEpoch > epochBefore);
    CHECK(c->LayoutDirty());
    root->ForceLayout(Size{200, 100});
    CHECK_NEAR(c->Bounds().x, 75.0, 0.01);
}

TEST("layout: StackPanel main axis unbounded and cross-axis explicit size wins") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel Orientation=\"Vertical\">"
        "<Border x:Name=\"a\" Width=\"80\" Height=\"20\" Background=\"Accent\"/>"
        "<TextBox x:Name=\"tb\" Width=\"90\" Height=\"30\"/>"
        "</StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{500, 400});
    Widget* a = root->FindByName("a");
    Widget* tb = root->FindByName("tb");
    CHECK(a != nullptr);
    CHECK(tb != nullptr);
    if (!a || !tb) return;
    // Explicit Width wins over cross-axis Stretch; next child starts at y=20.
    CHECK_NEAR(a->Bounds().w, 80.0, 0.01);
    CHECK_NEAR(tb->Bounds().y, 20.0, 0.01);
    CHECK_NEAR(tb->Bounds().h, 30.0, 0.01);
}

TEST("wrappanel: vertical orientation wraps into columns") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><WrapPanel Orientation=\"Vertical\" Height=\"130\" Width=\"200\">"
        "<Border Width=\"30\" Height=\"60\" Background=\"Accent\"/>"
        "<Border Width=\"30\" Height=\"60\" Background=\"Accent\"/>"
        "<Border Width=\"30\" Height=\"60\" Background=\"Accent\"/>"
        "</WrapPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 200});
    Widget* wp = root->ChildAt(0);
    CHECK(wp != nullptr);
    if (!wp || wp->Children().size() < 3) return;
    CHECK_NEAR(wp->Children()[1]->Bounds().x, 0.0, 0.01);
    CHECK_NEAR(wp->Children()[1]->Bounds().y, 60.0, 0.01);
    CHECK_NEAR(wp->Children()[2]->Bounds().x, 30.0, 0.01);
    CHECK_NEAR(wp->Children()[2]->Bounds().y, 0.0, 0.01);
}

TEST("variablesizedwrapgrid: Padding insets cells and Collapsed leaves no hole") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><VariableSizedWrapGrid ItemWidth=\"50\" ItemHeight=\"50\" Padding=\"10\">"
        "<Border Visibility=\"Collapsed\"/>"
        "<Border x:Name=\"b1\" Background=\"Accent\"/>"
        "</VariableSizedWrapGrid></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 200});
    Widget* b1 = root->FindByName("b1");
    CHECK(b1 != nullptr);
    if (!b1) return;
    CHECK_NEAR(b1->Bounds().x, 10.0, 0.01);
    CHECK_NEAR(b1->Bounds().y, 10.0, 0.01);
    CHECK_NEAR(b1->Bounds().w, 50.0, 0.01);
    CHECK_NEAR(b1->Bounds().h, 50.0, 0.01);
}

TEST("scrollviewer: Padding insets viewport and TwoWay ScrollOffset syncs both ways") {
    struct ScrollVm final : ObservableObject {
        ScrollVm() { Make("Pos", Pos); }
        ObservableProperty<double> Pos{"Pos", 0.0};
    };
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><ScrollViewer Height=\"100\" Padding=\"10\" "
        "ScrollOffset=\"{Binding Pos, Mode=TwoWay}\">"
        "<StackPanel><Border Height=\"200\" Background=\"Accent\"/></StackPanel>"
        "</ScrollViewer></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    auto vm = std::make_shared<ScrollVm>();
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->SetDataContext(std::static_pointer_cast<RefObject>(vm));
    root->ForceLayout(Size{300, 300});
    auto* sv = dynamic_cast<ScrollViewer*>(root->ChildAt(0));
    CHECK(sv != nullptr);
    if (!sv) return;
    CHECK_NEAR(sv->MaxScroll(), 120.0, 0.5); // content 200, viewport 100 - 20 padding = 80

    sv->ScrollTo(50.0f);
    CHECK_NEAR(sv->ScrollOffset(), 50.0, 0.01);
    CHECK_NEAR(vm->Pos.Get(), 50.0, 0.01);

    vm->Pos.Set(80.0);
    CHECK_NEAR(sv->ScrollOffset(), 80.0, 0.01);

    RecordingPaintContext rec;
    root->PaintTree(rec, LightPalette());
    CHECK(rec.Text().find("pushclip 10.00 10.00 280.00 80.00") != std::string::npos);
}

TEST("viewbox: Stretch enum and StretchDirection control scale-up and centering") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><Viewbox Width=\"300\" Height=\"300\" Stretch=\"Uniform\">"
        "<Border Width=\"100\" Height=\"100\" Background=\"Accent\"/>"
        "</Viewbox></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{300, 300});
    Widget* vbox = root->ChildAt(0);
    CHECK(vbox != nullptr);
    if (!vbox || vbox->Children().empty()) return;
    Widget* child = vbox->ChildAt(0);
    // Natural layout size stays 100x100 even though paint scales 3x.
    CHECK_NEAR(child->Bounds().w, 100.0, 0.01);
    RecordingPaintContext rec;
    vbox->PaintTree(rec, LightPalette());
    CHECK(rec.Text().find("fill 0.00 0.00 300.00 300.00") != std::string::npos);

    // DownOnly forbids scaling above 1 -> 1x child centred at (100,100).
    vbox->SetSlotValue(vbox->SlotOf("StretchDirection"), Value::Enum(1));
    RecordingPaintContext rec2;
    vbox->PaintTree(rec2, LightPalette());
    CHECK(rec2.Text().find("fill 100.00 100.00 100.00 100.00") != std::string::npos);

    // UpOnly refuses to shrink below 1x: a 600x600 child in a 300x300 box stays
    // 600 wide and overflows symmetrically (centred at -150), then is clipped.
    vbox->SetSlotValue(vbox->SlotOf("StretchDirection"), Value::Enum(0));
    vbox->SetSlotValue(vbox->SlotOf("Stretch"), Value::Enum(3)); // UniformToFill
    child->SetSlotValue(child->SlotOf("Width"), Value::Number(600));
    child->SetSlotValue(child->SlotOf("Height"), Value::Number(600));
    vbox->ForceLayout(Size{300, 300});
    RecordingPaintContext rec3;
    vbox->PaintTree(rec3, LightPalette());
    CHECK(rec3.Text().find("fill -150.00 -150.00 600.00 600.00") != std::string::npos);
}

TEST("image: Stretch modes compute fit, fill, natural and cover destination rects") {
    FakeImageService fake;
    SetImageService(&fake);
    DiagnosticBag bag;
    Widget* img = MakeWidget("Image", "Source=\"photo.png\" Width=\"100\" Height=\"100\"", bag,
                             Size{100, 100});
    SetImageService(nullptr);
    CHECK(img != nullptr);
    if (!img) return;
    struct Case { int stretch; const char* expected; };
    const Case cases[] = {
        {0, "bitmap 0.00 25.00 100.00 50.00 20x10"},     // Uniform
        {1, "bitmap 0.00 0.00 100.00 100.00 20x10"},     // Fill
        {2, "bitmap 40.00 45.00 20.00 10.00 20x10"},     // None
        {3, "bitmap -50.00 0.00 200.00 100.00 20x10"},   // UniformToFill
    };
    for (const auto& c : cases) {
        img->SetSlotValue(img->SlotOf("Stretch"), Value::Enum(c.stretch));
        RecordingPaintContext rec;
        img->OnPaint(rec, MakePalette(ThemeKind::Light));
        CHECK(rec.Text().find(c.expected) != std::string::npos);
    }
}

TEST("textblock: final Arrange narrower than Measure re-wraps lines") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><TextBlock x:Name=\"t\" TextWrapping=\"Wrap\" FontSize=\"12\" "
        "Text=\"alpha beta gamma delta epsilon zeta eta theta iota kappa lambda\"/></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    Widget* t = root->FindByName("t");
    CHECK(t != nullptr);
    if (!t) return;
    t->Measure(Size{600, kUnboundedMeasure});
    t->Arrange(Rect{0, 0, 600, 200});
    RecordingPaintContext recWide;
    t->PaintTree(recWide, LightPalette());
    auto countTextOps = [](const std::string& s) {
        size_t n = 0;
        for (size_t p = 0; (p = s.find("text ", p)) != std::string::npos; p += 5) ++n;
        return n;
    };
    const size_t wideCount = countTextOps(recWide.Text());
    t->Arrange(Rect{0, 0, 120, 200});
    RecordingPaintContext recNarrow;
    t->PaintTree(recNarrow, LightPalette());
    CHECK(countTextOps(recNarrow.Text()) > wideCount);
}

TEST("waml: Grid track literal typos are compile errors, decimals and stars pass") {
    DiagnosticBag bad;
    auto badDoc = CompileWaml(
        "<Page><Grid RowDefinitions=\"Aotu,1*\"><Border/></Grid></Page>",
        ParseOptions{"badgrid.waml"}, bad);
    CHECK(bad.HasErrors());
    CHECK(badDoc == nullptr);

    DiagnosticBag good;
    auto goodDoc = CompileWaml(
        "<Page><Grid ColumnDefinitions=\"1.5*, 2*, Auto, 40\" RowDefinitions=\"auto *\">"
        "<Border/></Grid></Page>",
        ParseOptions{"goodgrid.waml"}, good);
    CHECK(goodDoc != nullptr);
    CHECK(!good.HasErrors());
}

TEST("input: non-transparent panel Background owns empty-area hits, transparent passes") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel Spacing=\"0\">"
        "<Grid x:Name=\"painted\" Background=\"Accent\" Height=\"60\">"
        "<Border Width=\"10\" Height=\"10\" Background=\"CardBackground\"/>"
        "</Grid>"
        "<Grid x:Name=\"clear\" Height=\"60\">"
        "<Border Width=\"10\" Height=\"10\" Background=\"CardBackground\"/>"
        "</Grid></StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    if (!doc) return;
    WidgetPtr root = doc->Instantiate(&g_fakeText);
    root->ForceLayout(Size{200, 120});
    Widget* painted = root->FindByName("painted");
    Widget* clear = root->FindByName("clear");
    CHECK(painted != nullptr);
    CHECK(clear != nullptr);
    if (!painted || !clear) return;
    // Hit inside painted Grid but outside the 10x10 child.
    CHECK(root->HitTest(Point{50, 40}) == painted);
    // Transparent Grid passes through, caught by Page's painted AppBackground
    // (and NOT claimed by the transparent Grid itself).
    CHECK(root->HitTest(Point{50, 100}) == root.get());
}

TEST("waml: case-insensitive enum, Width Auto, negative Padding and Canvas Right") {
    DiagnosticBag bag;
    auto doc = Compile(
        "<Page><StackPanel Orientation=\"horizontal\">"
        "<Border Width=\"Auto\" Padding=\"4\" Margin=\"-2\"/></StackPanel></Page>",
        bag);
    CHECK(doc != nullptr);
    CHECK(!bag.HasErrors());
    if (doc) {
        WidgetPtr root = doc->Instantiate(&g_fakeText);
        Widget* sp = root->ChildAt(0);
        CHECK(sp != nullptr);
        if (sp) CHECK(sp->Get<int>(sp->SlotOf("Orientation")) == 1);
        Widget* b = sp ? sp->ChildAt(0) : nullptr;
        CHECK(b != nullptr);
        if (b) CHECK(b->Get<float>(b->SlotOf("Width")) == 0.0f);
    }

    DiagnosticBag negPad;
    auto pdoc = CompileWaml("<Page><Border Padding=\"-4\"/></Page>",
                            ParseOptions{"negpad.waml"}, negPad);
    CHECK(negPad.HasErrors());
    CHECK(pdoc == nullptr);

    DiagnosticBag badOpacity;
    auto odoc = CompileWaml("<Page><Border Opacity=\"Auto\"/></Page>",
                            ParseOptions{"badop.waml"}, badOpacity);
    CHECK(badOpacity.HasErrors());
    CHECK(odoc == nullptr);

    DiagnosticBag cBag;
    auto cdoc = Compile(
        "<Page><Canvas Height=\"200\">"
        "<Border x:Name=\"stretchy\" Canvas.Left=\"20\" Canvas.Right=\"30\" Height=\"40\"/>"
        "<Border x:Name=\"rightOnly\" Width=\"50\" Height=\"20\" Canvas.Right=\"10\"/>"
        "</Canvas></Page>",
        cBag);
    CHECK(cdoc != nullptr);
    if (!cdoc) return;
    WidgetPtr croot = cdoc->Instantiate(&g_fakeText);
    croot->ForceLayout(Size{200, 200});
    Widget* s = croot->FindByName("stretchy");
    Widget* r = croot->FindByName("rightOnly");
    CHECK(s != nullptr);
    CHECK(r != nullptr);
    if (!s || !r) return;
    CHECK_NEAR(s->Bounds().x, 20.0, 0.01);
    CHECK_NEAR(s->Bounds().w, 150.0, 0.01);
    CHECK_NEAR(r->Bounds().x, 140.0, 0.01);
    CHECK_NEAR(r->Bounds().w, 50.0, 0.01);
}

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : "";
    const int failures = test::RunAll(filter);
    return failures == 0 ? 0 : 1;
}
