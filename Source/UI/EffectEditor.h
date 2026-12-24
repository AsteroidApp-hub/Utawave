// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>
#include "EffectGraph.h"
#include "UtawaveLookAndFeel.h"
#include "../Audio/builtin/BuiltInEffect.h"

class EmberLookAndFeel final : public UtawaveLookAndFeel
{
public:
    EmberLookAndFeel();
    void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool, bool) override;
};

/**
    内蔵エフェクトの画面の土台。上にプリセットの選択、中央にグラフ、下につまみの列を置く。
    エフェクトごとの画面は、paintGraph() でグラフを描き、グラフの上で掴める所を handles() か dragArea() で伝える。
    つまみは 30Hz で音の値に追いつく (動かしている間と、数字を打っている間は除く)。
*/
class EffectEditor : public juce::AudioProcessorEditor,
                     private juce::Timer
{
public:
    EffectEditor(BuiltInEffect& fx, std::vector<int> knobParams, const juce::String& title, int extraControlsWidth = 0);
    ~EffectEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

    // プリセットの一覧を入れる (項目の番号 = kFirstPresetId + 並び順)
    static constexpr int kFirstPresetId = 100;
    static void fillPresetBox(juce::ComboBox&, const BuiltInEffect&, const juce::String& placeholder);
    static void styleToggle(juce::TextButton&, const juce::String& text, juce::Colour on = AppColours::accent,
                            juce::Colour offText = AppColours::text, juce::Colour onText = juce::Colours::white);

protected:
    using Area = EffectGraph::Area;

    void setKnobs(const std::vector<int>&);
    void applyPreset(int index);
    void clearPreset() { presetBox.setSelectedId(0, juce::dontSendNotification); }
    virtual int bandSelectorWidth() const { return 0; }
    virtual void paintGraph(juce::Graphics&, Area graphArea) = 0;
    virtual void onTick() {}                                // 30Hz。メーターや履歴を進める
    virtual void refreshControls() {}                       // ボタンなどを今の値に合わせる
    virtual void layoutOverlay(juce::Rectangle<int>) {}     // グラフの上に置く部品の場所

    // ── グラフの上を掴んで動かす ──
    virtual std::vector<juce::Point<float>> handles() const { return {}; }   // 掴める丸 (掴んだ所とのずれは保つ)
    virtual Area dragArea() const { return {}; }                             // どこを押しても、そこへ移る範囲 (0 番を動かす)
    virtual void handleGrabbed(int) {}
    virtual void moveHandle(int, juce::Point<float>) {}
    bool isDragging() const { return held >= 0; }

    void setValue(int param, float value);                  // 画面の操作で値を変える (範囲に収め、プリセットの選択を外す)
    void addToggle(juce::TextButton&, const juce::String& text, int param);
    Area graphArea() const { return graph.toFloat(); }
    float reductionDb() const { return reduction.value; }
    juce::Slider* knobForParam(int param) const;            // 無ければ nullptr

private:
    void timerCallback() override;
    void addKnob(int param);

    BuiltInEffect& fx;
    juce::Rectangle<int> graph;
    int held { -1 };                 // 掴んでいる丸
    juce::Point<float> grabOffset;   // 掴んだ所と丸の中心の差 (クリックしただけで値を動かさない)
    bool dragMoved { false };        // 押してから 3px 以上動いたか (手ぶれでは動かさない)

    EmberLookAndFeel laf;
    juce::ComboBox presetBox;
    const juce::String title;
    const int extraControlsWidth;
    struct Knob { int param; juce::Slider slider; juce::Label label; };
    std::vector<std::unique_ptr<Knob>> knobs;

    EffectGraph::Needle reduction { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EffectEditor)
};
