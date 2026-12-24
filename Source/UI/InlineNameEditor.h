// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

/** 画面の上にその場で開く、名前の入力欄 (クリップ名 / マーカー名)。Enter かほかの所を押すと決まり、Esc で取り消す。 */
class InlineNameEditor
{
public:
    struct Look { juce::Colour text, background, outline; };

    // 入力中の別の名前は、捨てずに決めてから開く
    void open(juce::Component& parent, juce::Rectangle<int> bounds, const juce::String& text, const Look&,
              std::function<void(const juce::String&)> onCommit);
    void close(bool commit);
    bool isOpen() const { return editor != nullptr; }
    bool contains(juce::Point<int> p) const { return isOpen() && editor->getBounds().contains(p); }

private:
    std::unique_ptr<juce::TextEditor>        editor;
    std::function<void(const juce::String&)> committed;
};
