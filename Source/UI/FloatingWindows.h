// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "LyricsView.h"
#include "PianoRollEditor.h"
#include "ToolWindowOrder.h"

// メイン画面とは別に開く窓 (プラグインの画面 / ピアノロール / 歌詞パッド)。どれもメイン画面より手前に出しておく。
// 閉じるボタンでは自分で消えず、持ち主へ知らせる (持ち主が破棄する)
class FloatingWindow : public juce::DocumentWindow
{
public:
    FloatingWindow(const juce::String& title, int buttons, juce::Component& mainScreen);
    void closeButtonPressed() override;
    std::function<void()> onClose;

    // getWindowStateAsString の位置と大きさに置く。保存が無い時や、画面を外したなどで半分以上が見えない時は
    // 動かさずに false。最大化は復元しない (macOS では別の画面へ移ってしまう)
    bool placeAt(const juce::String& savedState);

    void parentHierarchyChanged() override;
    void visibilityChanged() override;

private:
    ToolWindowOrder order;
};

class PluginEditorWindow : public FloatingWindow
{
public:
    // プラグインの画面を作る。プラグインが例外を投げることがあるので、作るのも表示するのも try の中で行う
    PluginEditorWindow(juce::AudioPluginInstance&, juce::Component& mainScreen);
    ~PluginEditorWindow() override;
    juce::AudioPluginInstance* getPlugin() const { return &plugin; }
    std::function<void(PluginEditorWindow&)> onWillDestroy;   // 閉じ方によらず、破棄される直前に呼ぶ (位置を覚えるため)

private:
    // 大きさの制限はプラグインの画面が決める。タイトルバーなどの枠の分を足して伝える
    struct Constrainer : juce::BorderedComponentBoundsConstrainer
    {
        explicit Constrainer(PluginEditorWindow& w) : window(w) {}
        juce::ComponentBoundsConstrainer* getWrappedConstrainer() const override;
        juce::BorderSize<int>             getAdditionalBorder()   const override;
        PluginEditorWindow& window;
    };

    juce::AudioPluginInstance&  plugin;
    juce::AudioProcessorEditor* editor { nullptr };
    Constrainer                 constrainer { *this };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditorWindow)
};

class PianoRollWindow : public FloatingWindow
{
public:
    PianoRollWindow(MidiClip&, const juce::String& name, double bpm, double firstShown, juce::Component& mainScreen);   // firstShown = 最初に見せる位置 (クリップの頭からの秒)
    ~PianoRollWindow() override;
    MidiClip*        getClip()   const { return &clip; }
    PianoRollEditor* getEditor() const { return editor.get(); }

private:
    MidiClip& clip;
    std::unique_ptr<PianoRollEditor> editor;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollWindow)
};

class LyricsWindow : public FloatingWindow
{
public:
    LyricsWindow(const juce::String& text, int fontSize, const juce::String& savedState, juce::Component& mainScreen);
    ~LyricsWindow() override;
    LyricsView* getView() const { return view.get(); }

private:
    std::unique_ptr<LyricsView> view;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LyricsWindow)
};
