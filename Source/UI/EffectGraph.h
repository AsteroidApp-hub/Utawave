// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <utility>
#include "../AppColours.h"

/**
    内蔵エフェクトの画面で共通に使う、グラフとメーターの部品。
    エフェクトごとの画面は、これらを並べて、そのエフェクトだけの線や印を足す。
*/
namespace EffectGraph
{
    inline const juce::Colour ember { 0xffff994e };
    inline const juce::Colour mint  { 0xff6ae1ce };
    inline const juce::Colour muted { 0xffabb0bb };
    inline const juce::Colour screen { 0xff101115 };

    using Area = juce::Rectangle<float>;

    // ── 目盛り: 値 ⇔ 画面の位置。範囲の外は端に寄せる ──
    struct Axis
    {
        float min, max;

        float norm(float v) const               { return (juce::jlimit(min, max, v) - min) / (max - min); }
        float toX(Area r, float v) const        { return r.getX() + norm(v) * r.getWidth(); }
        float toY(Area r, float v) const        { return r.getBottom() - norm(v) * r.getHeight(); }
        float fromX(Area r, float x) const      { return juce::jlimit(min, max, min + (x - r.getX()) / juce::jmax(1.0f, r.getWidth()) * (max - min)); }
        float fromY(Area r, float y) const      { return juce::jlimit(min, max, min + (r.getBottom() - y) / juce::jmax(1.0f, r.getHeight()) * (max - min)); }
    };

    // 周波数の目盛り (対数)
    struct FrequencyAxis
    {
        static constexpr float kMin = 20.0f, kMax = 20000.0f;

        static float  toX(Area r, double hz);
        static double fromX(Area r, float x);
        static juce::String label(double hz);   // "500" / "2k"
    };

    // 横線 + 左の数字 (dB)。lines = 線を引く範囲、labels = 数字を置く範囲の左端と幅
    void drawLevelScale(juce::Graphics&, const Axis&, Area lines, float labelX, float labelW, int from, int to, int step, float alpha);
    // 縦線 + 数字 (周波数・時間)
    void drawVerticalMark(juce::Graphics&, float x, Area lines, int labelY, const juce::String& label, float alpha);

    // 左に音量の目盛り、下に周波数や時間の目盛り、右にバー 1 本が付くグラフの、線を描く範囲とバーの場所
    Area plotArea(Area graph);
    Area sideBar(Area graph, float width);

    // ── メーター ──
    // 針の動き: 上がる時はすぐ、下がる時はゆっくり
    struct Needle
    {
        float value { -100.0f };
        void follow(float target, float fall = 0.25f) { value = target > value ? target : value + (target - value) * fall; }
    };
    // 音量 (下から上へ)。label はバーの上に出す
    void drawLevelBar(juce::Graphics&, Area bar, float db, const Axis&, juce::Colour, const juce::String& label);
    // 押さえた量 (上から下へ・深いと赤)
    void drawReductionBar(juce::Graphics&, Area bar, float reductionDb, float fullScaleDb);

    // グラフの右の、目盛りとバーが並ぶ欄
    struct MeterColumn
    {
        MeterColumn(Area graph, float width, float scaleWidth, float barWidth, int numBars);
        Area bar(int index) const;
        void drawScale(juce::Graphics&, const Axis&, int step, float alpha) const;

        Area area;
        float scaleW, barW, gap;
    };

    // ── 線 ──
    // 折れ線と、その下を底まで塗る形を一緒に作る
    struct FilledLine
    {
        explicit FilledLine(Area area);
        void add(float x, float y);
        void fill(juce::Graphics&, juce::Colour, float topAlpha, float bottomAlpha);   // 上が濃く、下が薄い
        void stroke(juce::Graphics&, juce::Colour, float thickness) const;

        Area area;
        juce::Path line, below;
        bool started { false };
    };

    // 入力 → 出力の音量のグラフ (コンプ・ゲート)
    struct TransferCurve
    {
        Area area;
        Axis axis;

        juce::Point<float> at(float inDb, float outDb) const { return { axis.toX(area, inDb), axis.toY(area, outDb) }; }
        void drawGrid(juce::Graphics&, int from, int step) const;   // 目盛り線と、「入力 = 出力」の斜めの線

        template <typename OutputOf>
        void draw(juce::Graphics& g, OutputOf&& outputOf) const
        {
            FilledLine curve(area);
            for (int px = 0; px <= (int) area.getWidth(); ++px)
            {
                const float x = area.getX() + (float) px;
                curve.add(x, axis.toY(area, outputOf(axis.fromX(area, x))));
            }
            curve.fill(g, ember, 0.36f, 0.02f);
            curve.stroke(g, ember, 2.0f);
        }
    };

    // ── 掴んで動かす丸 ──
    void drawHandle(juce::Graphics&, juce::Point<float> centre, juce::Colour fill, juce::Colour ring, float ringThickness = 2.0f);
    // いちばん近い丸の番号 (reach より遠ければ -1)
    template <typename Points>
    int nearestHandle(juce::Point<float> p, const Points& handles, float reach)
    {
        int best = -1, i = 0;
        for (const auto& h : handles)
        {
            const float d = p.getDistanceFrom(h);
            if (best < 0 ? d <= reach : d < reach) { reach = d; best = i; }
            ++i;
        }
        return best;
    }
}
