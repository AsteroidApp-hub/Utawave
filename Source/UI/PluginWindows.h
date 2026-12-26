// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "FloatingWindows.h"

/** 開いているプラグインの画面。プラグイン 1 つにつき 1 枚。 */
class PluginWindows
{
public:
    // k = どの画面を押した後でも効かせるキー
    PluginWindows(juce::KeyListener& k, juce::Component& main) : keys(k), mainScreen(main) {}

    // すでに開いていれば手前に出す。開けなければ案内を出して nullptr
    PluginEditorWindow* open(juce::AudioPluginInstance&);
    void closeFor(const juce::AudioPluginInstance*);
    void closeAll() { windows.clear(); }
    bool isActive() const;        // いちばん手前の窓が、プラグインの画面か

private:
    static void warnAboutError(const juce::AudioPluginInstance&);

    juce::KeyListener& keys;
    juce::Component&   mainScreen;
    juce::OwnedArray<PluginEditorWindow> windows;
};
