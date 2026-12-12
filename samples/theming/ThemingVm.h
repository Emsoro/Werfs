// SPDX-License-Identifier: MIT
// Sample: the theming page's ViewModel.
//
// SAMPLE code. The interesting part is what is NOT here: no colour values and no
// paint code. The page uses semantic tokens, and the host listens to one bool
// (`IsDarkTheme`) to pick the palette. That is the entire contract.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// winuser.h maps DrawText onto DrawTextW; the framework declares a method with that
// name, so the macro has to go before any framework header is parsed.
#undef DrawText

#include "Mvvm.h"
#include "Theme.h"

#include <functional>
#include <memory>
#include <string>

namespace sample {

// Binds every named element in Theming.waml:
//   Heading, Blurb, IsDarkTheme, ThemeLabel, ToggleLabel, ToggleThemeCommand
class ThemingVm final : public wui::ObservableObject, private wui::IPropertyObserver {
public:
    ThemingVm() {
        toggle_.Set(std::make_shared<wui::RelayCommand>([this] { IsDarkTheme.Set(!IsDarkTheme.Get()); }));
        // A registered theme is picked by NAME. The ViewModel cycles the registry and
        // hands the id to whoever owns the window (App.cpp injects that), so the page
        // never needs a palette or a host handle of its own.
        next_.Set(std::make_shared<wui::RelayCommand>([this] { NextTheme(); }));

        // Window chrome commands: the page draws its own title bar, so it owns the
        // buttons. Same three lines as samples/showcase -- Windows owns snapping,
        // maximising and the shadow; the page owns the pixels.
        minimize_.Set(std::make_shared<wui::RelayCommand>([] {
            if (HWND hwnd = GetActiveWindow()) ShowWindow(hwnd, SW_MINIMIZE);
        }));
        maximize_.Set(std::make_shared<wui::RelayCommand>([] {
            if (HWND hwnd = GetActiveWindow())
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        }));
        close_.Set(std::make_shared<wui::RelayCommand>([] {
            if (HWND hwnd = GetActiveWindow()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }));

        Make("Heading", Heading);
        Make("Blurb", Blurb);
        Make("IsDarkTheme", IsDarkTheme);
        Make("ThemeLabel", ThemeLabel);
        Make("ToggleLabel", ToggleLabel);
        Make("ToggleThemeCommand", toggle_);
        Make("ThemeName", ThemeName);
        Make("NextThemeCommand", next_);
        Make("MinimizeCommand", minimize_);
        Make("MaximizeCommand", maximize_);
        Make("CloseCommand", close_);

        // The labels are derived, so they are updated from the one source of
        // truth rather than at each assignment site.
        IsDarkTheme.Subscribe(this);
        SyncLabels();
        ThemeName.Set(wui::ThemeRegistry::Instance().Current().name);
    }

    ~ThemingVm() override { IsDarkTheme.Unsubscribe(this); }

    // Injected by App.cpp: "select this registered theme" is a host operation
    // (AppWindow::SetThemeId), not something a ViewModel can do on its own.
    std::function<void(const std::wstring&)> OnSelectTheme;

private:
    void NextTheme() {
        const wui::ThemeDef& def = wui::ThemeRegistry::Instance().Cycle();
        ThemeName.Set(def.name);
        // Keep the page's own Light/Dark switch honest: the host colours its captions
        // from this flag, and a dark registry theme must flip it.
        IsDarkTheme.Set(def.dark);
        if (OnSelectTheme) OnSelectTheme(std::wstring(def.id.begin(), def.id.end()));
    }
    void OnSourceChanged(const wui::Value& value) override {
        bool dark = false;
        if (!wui::ValueCodec<bool>::From(value, dark)) return;
        SyncLabels();
    }

    void SyncLabels() {
        const bool dark = IsDarkTheme.Get();
        ThemeLabel.Set(dark ? L"Dark theme — token colours come from the dark palette."
                            : L"Light theme — token colours come from the light palette.");
        ToggleLabel.Set(dark ? L"Switch to light" : L"Switch to dark");
    }

public:
    wui::ObservableProperty<std::wstring> Heading{"Heading", L"Theming and tokens"};
    wui::ObservableProperty<std::wstring> Blurb{
        "Blurb",
        L"One page, two palettes. Colours written as tokens follow the theme; "
        L"colours written as literals do not. Switch and watch which swatches move."};
    // The host subscribes to this exact name (HostOptions::themeProperty), so a
    // checkbox or command can change the theme without knowing a host exists.
    wui::ObservableProperty<bool> IsDarkTheme{"IsDarkTheme", false};
    wui::ObservableProperty<std::wstring> ThemeLabel{"ThemeLabel"};
    wui::ObservableProperty<std::wstring> ToggleLabel{"ToggleLabel"};
    // Name of the theme the registry is on; the page only displays it.
    wui::ObservableProperty<std::wstring> ThemeName{"ThemeName"};

private:
    wui::ObservableProperty<wui::RefPtr> toggle_{"ToggleThemeCommand"};
    wui::ObservableProperty<wui::RefPtr> next_{"NextThemeCommand"};
    wui::ObservableProperty<wui::RefPtr> minimize_{"MinimizeCommand"};
    wui::ObservableProperty<wui::RefPtr> maximize_{"MaximizeCommand"};
    wui::ObservableProperty<wui::RefPtr> close_{"CloseCommand"};
};

} // namespace sample
