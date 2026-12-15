// SPDX-License-Identifier: MIT
#pragma once

#include "Waml.h"

#include <memory>
#include <string>
#include <vector>

namespace wui {

// Process-wide style table. WAML styles are normally compiled with their
// document, but a shared style is useful when several documents (a page and a
// UserControl, for example) must agree on one look without duplicating markup.
//
// Styles are stored behind shared_ptr so NodeDesc::style stays a cheap raw
// pointer while styleOwner keeps the whole vector alive for trigger/state hosts.
class StyleRegistry final {
public:
    using List = std::vector<std::shared_ptr<StyleDesc>>;
    using Owner = std::shared_ptr<const List>;

    static StyleRegistry& Instance() {
        static StyleRegistry registry;
        return registry;
    }

    // Registers or replaces a style by Key. Replacing while widgets are alive is
    // allowed but callers should prefer registering before instantiation.
    bool Register(std::shared_ptr<StyleDesc> style) {
        if (!style || style->key.empty()) return false;
        List& list = *m_styles;
        for (auto& existing : list) {
            if (existing->key == style->key) {
                existing = std::move(style);
                return true;
            }
        }
        list.push_back(std::move(style));
        return true;
    }

    [[nodiscard]] const StyleDesc* Find(const std::string& key) const {
        for (const auto& style : *m_styles) {
            if (style->key == key) return style.get();
        }
        return nullptr;
    }

    [[nodiscard]] Owner OwnerHandle() const { return m_styles; }

    [[nodiscard]] std::vector<std::string> Keys() const {
        std::vector<std::string> keys;
        keys.reserve(m_styles->size());
        for (const auto& style : *m_styles) keys.push_back(style->key);
        return keys;
    }

    void Clear() { m_styles->clear(); }

private:
    StyleRegistry() = default;
    std::shared_ptr<List> m_styles = std::make_shared<List>();
};

// Instantiation-time override table. A scope supplies a style for a key used by
// Style="{StaticResource Key}"; inline properties still win because resolution
// happens at the same point as document styles, before local attributes.
class StyleScope final {
public:
    using Owner = StyleRegistry::Owner;

    explicit StyleScope(const StyleRegistry& registry = StyleRegistry::Instance())
        : m_registry(registry) {}

    bool Register(std::shared_ptr<StyleDesc> style) {
        if (!style || style->key.empty()) return false;
        for (auto& existing : *m_overrides) {
            if (existing->key == style->key) {
                existing = std::move(style);
                return true;
            }
        }
        m_overrides->push_back(std::move(style));
        return true;
    }

    [[nodiscard]] const StyleDesc* Find(const std::string& key, Owner* owner = nullptr) const {
        for (const auto& style : *m_overrides) {
            if (style->key == key) {
                if (owner) *owner = m_overrides;
                return style.get();
            }
        }
        if (const StyleDesc* style = m_registry.Find(key)) {
            if (owner) *owner = m_registry.OwnerHandle();
            return style;
        }
        return nullptr;
    }

    [[nodiscard]] Owner OwnerHandle() const { return m_overrides; }

private:
    const StyleRegistry& m_registry;
    std::shared_ptr<StyleRegistry::List> m_overrides = std::make_shared<StyleRegistry::List>();
};

} // namespace wui
