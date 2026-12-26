// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PluginWindows.h"
#include "Notice.h"
#include "../Localisation.h"

PluginEditorWindow* PluginWindows::open(juce::AudioPluginInstance& plugin)
{
    for (auto* w : windows)
        if (w->getPlugin() == &plugin) { w->toFront(true); return w; }

    // 画面を作る時や表示した時に、例外を投げるプラグインがある。受け止めないとアプリごと終わる
    PluginEditorWindow* window = nullptr;
    try
    {
        window = windows.add(new PluginEditorWindow(plugin, mainScreen));
        window->onClose = [this, window] { windows.removeObject(window); };
        window->setVisible(true);
    }
    catch (...)
    {
        windows.removeObject(window);
        warnAboutError(plugin);
        return nullptr;
    }

    // プラグインの画面のどこを押した後でも、Space などが効くようにする
    window->addKeyListener(&keys);
    std::function<void(juce::Component&)> listen = [&](juce::Component& c)
    {
        c.addKeyListener(&keys);
        for (auto* child : c.getChildren()) listen(*child);
    };
    if (auto* content = window->getContentComponent())
    {
        content->setWantsKeyboardFocus(true);
        listen(*content);
    }
    return window;
}

void PluginWindows::warnAboutError(const juce::AudioPluginInstance& plugin)
{
    const auto description = plugin.getPluginDescription();
    auto name = description.name.isNotEmpty() ? description.name : plugin.getName();
    if (description.manufacturerName.isNotEmpty()) name << " (" << description.manufacturerName << ")";
    Notice::warn(tr(u8"プラグインの画面を開けませんでした"),
        tr(u8"「%1」の画面を開く途中で、プラグイン内部でエラーが発生しました。\n"
           u8"アプリが終了しないように画面を開く処理を中止しました。\n\n"
           u8"このプラグインの音の処理はそのまま有効です (Utawave の他の機能もそのまま使えます)。\n\n"
           u8"解決しない場合は次をお試しください:\n"
           u8"・プラグインをメーカーの最新版に更新する\n"
           u8"・同じ症状をプラグインのメーカーに問い合わせる").replace("%1", name));
}

void PluginWindows::closeFor(const juce::AudioPluginInstance* plugin)
{
    for (int i = windows.size(); --i >= 0;)
        if (windows[i]->getPlugin() == plugin) windows.remove(i);
}

bool PluginWindows::isActive() const
{
    auto* active = juce::TopLevelWindow::getActiveTopLevelWindow();
    return active != nullptr && std::any_of(windows.begin(), windows.end(), [=](auto* w) { return w == active; });
}
