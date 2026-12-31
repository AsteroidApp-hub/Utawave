// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#import <AppKit/AppKit.h>   // JUCE より先に読む (Point などの名前がぶつかる)
#include "ToolWindowOrder.h"

// 手前の層 (NSFloatingWindowLevel) の窓は、ほかのアプリの窓よりも手前に出る。アプリを切り替えた時に層を上げ下げする。
// メイン画面の子の窓にすると、メイン画面を動かした時に一緒に動いてしまうので使わない
struct ToolWindowOrderAccess
{
    static std::vector<ToolWindowOrder*>& all() { static std::vector<ToolWindowOrder*> v; return v; }

    static NSWindow* nativeWindow(juce::Component* c)
    {
        auto* peer = c != nullptr ? c->getPeer() : nullptr;
        return peer != nullptr ? [(NSView*) peer->getNativeHandle() window] : nil;
    }

    static void raise(ToolWindowOrder& t)
    {
        NSWindow* w = nativeWindow(&t.window);
        if ([w isVisible] && [w level] == NSNormalWindowLevel) [w setLevel: NSFloatingWindowLevel];
    }

    // 層を下げただけだと、ほかのアプリの窓の手前に残る。メイン画面のすぐ上に置き直す
    static void lower(ToolWindowOrder& t)
    {
        NSWindow* w = nativeWindow(&t.window);
        if (! [w isVisible] || [w level] != NSFloatingWindowLevel) return;
        [w setLevel: NSNormalWindowLevel];
        NSWindow* main = nativeWindow(t.mainScreen.getComponent());
        if ([main isVisible]) [w orderWindow: NSWindowAbove relativeTo: [main windowNumber]];
        else                  [w orderBack: nil];
    }

    // 今の並び。手前から順
    static std::vector<ToolWindowOrder*> frontToBack()
    {
        std::vector<ToolWindowOrder*> v;
        for (NSNumber* number in [NSWindow windowNumbersWithOptions: NSWindowNumberListAllSpaces])
            for (auto* t : all())
                if (NSWindow* w = nativeWindow(&t->window); w != nil && [w windowNumber] == [number integerValue]) v.push_back(t);
        return v;
    }

    // 後から動かした窓ほど、raise では手前に、lower ではメイン画面の近く (奥) になる
    static void appChanged(bool active)
    {
        auto windows = frontToBack();
        if (active) std::reverse(windows.begin(), windows.end());
        for (auto* t : windows) if (active) raise(*t); else lower(*t);
    }

    static void watchApp()
    {
        static const bool once = []
        {
            const auto watch = [](NSNotificationName name, bool active)
            {
                [[NSNotificationCenter defaultCenter] addObserverForName: name object: nil queue: nil
                                                              usingBlock: ^(NSNotification*) { appChanged(active); }];
            };
            watch(NSApplicationDidBecomeActiveNotification, true);
            watch(NSApplicationDidResignActiveNotification, false);
            return true;
        }();
        juce::ignoreUnused(once);
    }
};

ToolWindowOrder::ToolWindowOrder(juce::TopLevelWindow& w, juce::Component& m) : window(w), mainScreen(&m)
{
    ToolWindowOrderAccess::watchApp();
    ToolWindowOrderAccess::all().push_back(this);
    window.setAlwaysOnTop(true);
}

ToolWindowOrder::~ToolWindowOrder()
{
    auto& all = ToolWindowOrderAccess::all();
    all.erase(std::remove(all.begin(), all.end(), this), all.end());
}

// プラグインの読み込みを待つ間にほかのアプリへ移っていたら、手前に割り込ませない
void ToolWindowOrder::update()
{
    if (! [NSApp isActive]) ToolWindowOrderAccess::lower(*this);
}

bool ToolWindowOrder::isActive(juce::TopLevelWindow& w) { return juce::TopLevelWindow::getActiveTopLevelWindow() == &w; }
