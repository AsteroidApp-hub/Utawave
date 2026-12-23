// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>

// 項目ごとに「選ばれた時にすること」を持つメニュー。
// 開いている間に owner の画面が消えたら何もしない (トラックの削除・曲の切り替えなど)。
// クリップやトラックのように owner より先に消えることがあるものは、処理の中で残っているかを確かめること。
class ActionMenu
{
public:
    using Action = std::function<void()>;

    void add(const juce::String& text, Action action, bool enabled = true, bool ticked = false)
    {
        juce::PopupMenu::Item item(text);
        item.isEnabled = enabled;
        item.isTicked  = ticked;
        add(std::move(item), std::move(action));
    }

    void add(juce::PopupMenu::Item item, Action action)
    {
        actions->push_back(std::move(action));
        item.itemID = (int) actions->size();
        menu.addItem(std::move(item));
    }

    void separator()                            { menu.addSeparator(); }
    void heading(const juce::String& text)      { menu.addSectionHeader(text); }

    // 下の階層。build の中で項目を足す
    void sub(const juce::String& text, const std::function<void(ActionMenu&)>& build, bool enabled = true)
    {
        ActionMenu child;
        child.actions = actions;   // 番号が重ならないように、処理の一覧は全階層で 1 つ
        build(child);
        menu.addSubMenu(text, std::move(child.menu), enabled);
    }

    void show(juce::Component& owner, const juce::PopupMenu::Options& options)
    {
        menu.showMenuAsync(options,
            [safe = juce::Component::SafePointer<juce::Component>(&owner), list = actions](int chosen)
            {
                if (safe == nullptr || chosen <= 0 || chosen > (int) list->size()) return;
                if (const auto run = (*list)[(size_t) chosen - 1]) run();
            });
    }
    void showAt(juce::Component& owner, juce::Point<int> screen)
    {
        show(owner, juce::PopupMenu::Options().withTargetScreenArea({ screen.x, screen.y, 1, 1 }));
    }
    void showUnder(juce::Component& owner, juce::Component& target)
    {
        show(owner, juce::PopupMenu::Options().withTargetComponent(&target));
    }

private:
    juce::PopupMenu menu;
    std::shared_ptr<std::vector<Action>> actions { std::make_shared<std::vector<Action>>() };
};

// 画面のコールバックを呼ぶ。中で画面ごと作り直されても、実行中の処理が消えないように写してから呼ぶ
template <typename Fn, typename... Args>
void callCopied(Fn fn, Args&&... args)
{
    if (fn) fn(std::forward<Args>(args)...);
}
