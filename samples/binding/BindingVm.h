// SPDX-License-Identifier: MIT
// Sample: the binding-modes page's ViewModel.
//
// SAMPLE code. One property (`Name`) is bound four ways; that is the whole
// point of the page, so the ViewModel stays as small as it can be. Nothing here
// knows which mode a control chose -- the mode lives in the markup.
#pragma once

#include "Mvvm.h"

#include <algorithm>
#include <cwctype>
#include <functional>
#include <iterator>
#include <memory>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace sample {

// ---------------------------------------------------------------------------
// Composable validation (header-only).
//
// A rule is only "value -> error message": empty means valid. Rules never see
// a widget and know nothing about bindings. FieldState is the single place that
// turns a list of rule results into the strings/colours the view binds to, so
// the markup contains no validation logic at all.
// ---------------------------------------------------------------------------
namespace validation {

inline std::wstring Trim(const std::wstring& s) {
    size_t first = 0;
    while (first < s.size() && std::iswspace(static_cast<std::wint_t>(s[first]))) ++first;
    size_t last = s.size();
    while (last > first && std::iswspace(static_cast<std::wint_t>(s[last - 1]))) --last;
    return s.substr(first, last - first);
}

struct FieldRule {
    virtual ~FieldRule() = default;
    virtual std::wstring Validate(const std::wstring& value) const = 0;
};

// Rejects blank input. Written first in a rule list so emptiness is reported
// once, with a useful message, instead of by whichever format rule comes next.
struct Required final : FieldRule {
    explicit Required(std::wstring message = L"This field is required.")
        : message_(std::move(message)) {}

    std::wstring Validate(const std::wstring& value) const override {
        return Trim(value).empty() ? message_ : std::wstring();
    }

private:
    std::wstring message_;
};

// A format rule deliberately ignores blank input: Required (if present) owns
// that case, and an optional field stays valid when left empty.
struct RegexMatch final : FieldRule {
    RegexMatch(std::wstring pattern, std::wstring message)
        : pattern_(std::move(pattern)), message_(std::move(message)),
          regex_(pattern_, std::regex::ECMAScript | std::regex::icase) {}

    std::wstring Validate(const std::wstring& value) const override {
        const std::wstring text = Trim(value);
        if (text.empty()) return {};
        return std::regex_match(text, regex_) ? std::wstring() : message_;
    }

private:
    std::wstring pattern_;
    std::wstring message_;
    std::wregex regex_;
};

// Inclusive integer range; non-integers get their own, clearer message.
struct Range final : FieldRule {
    Range(int min, int max, std::wstring message)
        : min_(min), max_(max), message_(std::move(message)) {}

    std::wstring Validate(const std::wstring& value) const override {
        const std::wstring text = Trim(value);
        if (text.empty()) return {}; // Required owns the empty case.
        try {
            size_t used = 0;
            const long long parsed = std::stoll(text, &used);
            if (used != text.size()) return L"Enter a whole number.";
            if (parsed < min_ || parsed > max_) return message_;
        } catch (...) {
            return L"Enter a whole number.";
        }
        return {};
    }

private:
    int min_ = 0;
    int max_ = 0;
    std::wstring message_;
};

// The "escape hatch" rule: any bespoke check without growing the rule library.
struct LambdaRule final : FieldRule {
    explicit LambdaRule(std::function<std::wstring(const std::wstring&)> validate)
        : validate_(std::move(validate)) {}

    std::wstring Validate(const std::wstring& value) const override {
        return validate_ ? validate_(value) : std::wstring();
    }

private:
    std::function<std::wstring(const std::wstring&)> validate_;
};

// One editable field plus everything the view needs to render its state.
class FieldState final : public wui::IPropertyObserver {
public:
    FieldState(std::string name, std::vector<std::shared_ptr<const FieldRule>> rules)
        : Value(std::move(name), L""),
          Error(Value.Name() + "Error", L""),
          Touched(Value.Name() + "Touched", false),
          BorderColor(Value.Name() + "BorderColor", NeutralBorderColor()),
          Marker(Value.Name() + "Marker", L""),
          rules_(std::move(rules)) {
        Value.Subscribe(this);
    }

    ~FieldState() override { Value.Unsubscribe(this); }

    // IPropertyObserver: a view edit is a touch. From that moment on the field
    // shows its errors live; before that it stays quiet.
    void OnSourceChanged(const wui::Value&) override {
        Touched.Set(true);
        Revalidate();
    }

    // Recompute Error and the UI-ready values from the current rule list.
    void Revalidate() {
        const std::wstring text = Value.Get();
        std::wstring error;
        for (const auto& rule : rules_) {
            if (!rule) continue;
            error = rule->Validate(text);
            if (!error.empty()) break;
        }
        Error.Set(error);
        const bool show = Touched.Get() && !error.empty();
        BorderColor.Set(show ? ErrorBorderColor() : NeutralBorderColor());
        Marker.Set(show ? L"!" : L"");
        if (ValidityChanged) ValidityChanged();
    }

    // Submit (and "show all errors") touches every field even if it was never
    // edited, so a blank required box is not silently skipped.
    void Touch() {
        Touched.Set(true);
        Revalidate();
    }

    bool IsValid() const { return Error.Get().empty(); }

    static wui::Color ErrorBorderColor() {
        return wui::Color{0.85f, 0.20f, 0.20f, 1, wui::Token::None};
    }
    static wui::Color NeutralBorderColor() {
        return wui::Color{0.35f, 0.38f, 0.42f, 1, wui::Token::None};
    }
    static wui::Color ErrorTextColor() {
        return wui::Color{0.90f, 0.30f, 0.30f, 1, wui::Token::None};
    }

    wui::ObservableProperty<std::wstring> Value;
    wui::ObservableProperty<std::wstring> Error;
    wui::ObservableProperty<bool> Touched;
    wui::ObservableProperty<wui::Color> BorderColor;
    wui::ObservableProperty<std::wstring> Marker;

    // Set by the owning ViewModel; lets a single field change refresh the form's
    // CanExecute state without the rules knowing the command exists.
    std::function<void()> ValidityChanged;

private:
    std::vector<std::shared_ptr<const FieldRule>> rules_;
};

} // namespace validation

// Binds every named element in Binding.waml:
//   Heading, Blurb, Name, Count, RenameCommand, ResetCommand
//
// `Count` exists so StringFormat has something to decorate and so the page can
// show that a command ran even when the text happened to stay the same.
//
// The form section below uses flattened, UI-ready property names
// (Email/EmailError/EmailBorderColor/...) rather than nested paths: every slot
// is an ObservableProperty<T> the binding can resolve directly, with no
// converters and no composition in the markup.
class BindingVm final : public wui::ObservableObject {
public:
    BindingVm() {
        rename_.Set(std::make_shared<wui::RelayCommand>([this] { OnRename(); }));
        reset_.Set(std::make_shared<wui::RelayCommand>([this] { OnReset(); }));

        // The submit command is disabled while any rule reports an error. The
        // second command is always enabled so the user can ask for all errors.
        submit_.Set(std::make_shared<wui::RelayCommand>(
            [this] { return AllValid(); }, [this] { OnSubmit(); }));
        showErrors_.Set(std::make_shared<wui::RelayCommand>([this] { OnShowErrors(); }));

        Make("Heading", Heading);
        Make("Blurb", Blurb);
        Make("Name", Name);
        Make("Count", Count);
        Make("RenameCommand", rename_);
        Make("ResetCommand", reset_);
        Make("SubmitCommand", submit_);
        Make("ShowErrorsCommand", showErrors_);

        Register(email_);
        Register(age_);
        Register(website_);
        Register(username_);

        Make("CanSubmit", CanSubmit);
        Make("FormStatus", FormStatus);
        Make("ErrorForeground", ErrorForeground);

        auto onValidityChanged = [this] { RefreshSubmitState(); };
        email_.ValidityChanged = onValidityChanged;
        age_.ValidityChanged = onValidityChanged;
        website_.ValidityChanged = onValidityChanged;
        username_.ValidityChanged = onValidityChanged;

        // Populate errors up front so CanSubmit starts false, but leave Touched
        // false so no red border or marker is shown before the user interacts.
        email_.Revalidate();
        age_.Revalidate();
        website_.Revalidate();
        username_.Revalidate();
    }

    // Read-only handles for harnesses. The view binds the flattened slots below;
    // tests need the owning FieldState to drive values and inspect rule results.
    validation::FieldState& Email() { return email_; }
    validation::FieldState& Age() { return age_; }
    validation::FieldState& Website() { return website_; }
    validation::FieldState& Username() { return username_; }

    void OnRename() {
        nameIndex_ = (nameIndex_ + 1) % static_cast<int>(std::size(kNames));
        Name.Set(kNames[nameIndex_]);
        Count.Set(Count.Get() + 1);
    }

    void OnReset() {
        nameIndex_ = 0;
        Name.Set(kNames[0]);
        Count.Set(0);
    }

    wui::ObservableProperty<std::wstring> Heading{"Heading", L"Binding modes"};
    wui::ObservableProperty<std::wstring> Blurb{
        "Blurb",
        L"One ViewModel property, four binding modes, four different behaviours. "
        L"Change the source and see which columns move; type into a box and see "
        L"which ones write back."};
    wui::ObservableProperty<std::wstring> Name{"Name", L"Ada Lovelace"};
    wui::ObservableProperty<int> Count{"Count", 0};

    // --- Form state -------------------------------------------------------
    // Each field's rules are declared once, together with the field itself.
    validation::FieldState email_{
        "Email",
        {std::make_shared<validation::Required>(L"Email is required."),
         std::make_shared<validation::RegexMatch>(
             L"^[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}$",
             L"Enter a valid email address.")}};

    validation::FieldState age_{
        "Age",
        {std::make_shared<validation::Required>(L"Age is required."),
         std::make_shared<validation::Range>(18, 120, L"Age must be between 18 and 120.")}};

    validation::FieldState website_{
        "Website",
        {std::make_shared<validation::RegexMatch>(
            L"^https?://[A-Za-z0-9.-]+(:[0-9]+)?(/.*)?$",
            L"Use a full URL, e.g. https://example.com")}}; // optional: no Required rule

    validation::FieldState username_{
        "Username",
        {std::make_shared<validation::Required>(L"Username is required."),
         std::make_shared<validation::LambdaRule>([](const std::wstring& value) {
             const std::wstring text = validation::Trim(value);
             if (text.size() < 3) return std::wstring(L"Username must be at least 3 characters.");
             std::wstring lower = text;
             std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) {
                 return static_cast<wchar_t>(std::towlower(static_cast<std::wint_t>(c)));
             });
             if (lower.find(L"admin") != std::wstring::npos)
                 return std::wstring(L"\"admin\" is reserved - pick another name.");
             return std::wstring();
         })}};

    wui::ObservableProperty<bool> CanSubmit{"CanSubmit", false};
    wui::ObservableProperty<std::wstring> FormStatus{
        "FormStatus", L"Fill in the form. Errors appear as soon as a field is edited."};
    wui::ObservableProperty<wui::Color> ErrorForeground{
        "ErrorForeground", validation::FieldState::ErrorTextColor()};

private:
    // Register just the slots the view binds; Touched stays internal.
    void Register(validation::FieldState& field) {
        Make(field.Value.Name(), field.Value);
        Make(field.Error.Name(), field.Error);
        Make(field.BorderColor.Name(), field.BorderColor);
        Make(field.Marker.Name(), field.Marker);
    }

    bool AllValid() const {
        return email_.IsValid() && age_.IsValid() && website_.IsValid() && username_.IsValid();
    }

    void RefreshSubmitState() {
        CanSubmit.Set(AllValid());
        if (auto* command = dynamic_cast<wui::ICommand*>(submit_.Get().get()))
            command->RaiseCanExecuteChanged();
    }

    void TouchAll() {
        email_.Touch();
        age_.Touch();
        website_.Touch();
        username_.Touch();
    }

    void OnSubmit() {
        TouchAll();
        if (!AllValid()) {
            FormStatus.Set(L"Not submitted - fix the highlighted fields first.");
            return;
        }
        FormStatus.Set(L"Submitted  |  Email: " + email_.Value.Get() +
                       L"  |  Age: " + age_.Value.Get() +
                       L"  |  Website: " + website_.Value.Get() +
                       L"  |  Username: " + username_.Value.Get());
    }

    void OnShowErrors() {
        TouchAll();
        FormStatus.Set(AllValid() ? L"All fields look valid - press Submit."
                                  : L"These highlighted fields need attention.");
    }

    static constexpr const wchar_t* kNames[] = {L"Ada Lovelace", L"Grace Hopper", L"Alan Turing"};

    wui::ObservableProperty<wui::RefPtr> rename_{"RenameCommand"};
    wui::ObservableProperty<wui::RefPtr> reset_{"ResetCommand"};
    wui::ObservableProperty<wui::RefPtr> submit_{"SubmitCommand"};
    wui::ObservableProperty<wui::RefPtr> showErrors_{"ShowErrorsCommand"};
    int nameIndex_ = 0;
};

} // namespace sample
