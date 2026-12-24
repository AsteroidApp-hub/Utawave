// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <array>
#include <vector>
#include "EffectGraph.h"
#include "EffectEditor.h"
#include "SpectrumScope.h"
#include "../Audio/builtin/BuiltInEQ.h"

/**
    内蔵 EQ の専用エディタ (モダン UI)。
    背面にリアルタイムのスペクトラムアナライザー、その上に周波数特性カーブを描き、
    各バンドを**カーブ上のノードをドラッグ**して操作する (横=周波数 / 縦=ゲイン)。
    下段で帯域を選び、同じパラメータをノブでも調整する。
*/
class BuiltInEQEditor : public EffectEditor
{
public:
    explicit BuiltInEQEditor(BuiltInEQ& eq);
    ~BuiltInEQEditor() override;

    void paintGraph(juce::Graphics&, EffectGraph::Area) override;
    void layoutOverlay(juce::Rectangle<int>) override;
    int bandSelectorWidth() const override { return 244; }

    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void onTick() override;
    void selectBand(int);
    void refreshControls() override;

    float gainToY(double db) const;
    double yToGain(float y) const;

    // gainParam<0 = ゲイン無し(HPF) / qParam<0 = Q 無し(HPF/シェルフ)
    struct Node { int freqParam; int gainParam; int qParam; };
    juce::Point<float> nodePos(const Node&) const;
    int  hitTestNode(juce::Point<float> p) const;   // -1 = なし
    juce::String describe(const Node&) const;       // 動かしている間に出す数字
    void drawGrid(juce::Graphics&) const;
    void drawNodes(juce::Graphics&) const;
    void drawReadout(juce::Graphics&, const Node&) const;
    void valuesChanged();                           // 点を動かした後: プリセットの選択を外して描き直す

    BuiltInEQ& eq;
    std::array<juce::TextButton, 6> bands;
    std::array<float, BuiltInEQ::NumParams> lastValues {};
    int selectedBand { -1 };
    juce::TextButton resetBtn;       // 全バンドをフラットへ
    juce::TextButton spectrumBtn;    // アナライザー表示 ON/OFF (トグル)
    bool spectrumOn { true };
    juce::Rectangle<int> plot;     // アナライザー/カーブ描画域
    std::vector<Node> nodes;
    int dragNode { -1 };
    bool dragMoved { false };        // 押してから 3px 以上動いたか (クリックの手ぶれでは値を動かさない)
    juce::Point<float> dragOffset;   // 掴んだ所とノード中心の差 (クリックしただけで値を動かさない)
    int hoverNode { -1 };

    SpectrumScope scope;   // アナライザー (共通ヘルパ)

    // EQ 特性カーブのキャッシュ (パラメータ/サイズ変化時だけ再計算。アナライザーの 30Hz
    // アニメーションごとに 6 biquad × ピクセル数を再評価しないため)。
    juce::Path cachedCurve, cachedCurveFill;
    bool curveDirty { true };
    void rebuildCurveIfNeeded();

    static constexpr float kGMax { 18.0f };    // 縦軸 ±kGMax dB
    static constexpr EffectGraph::Axis kSpectrum { -90.0f, 6.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BuiltInEQEditor)
};
