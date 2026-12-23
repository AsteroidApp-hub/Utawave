// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "ExportEngine.h"

// 「トラック書き出し」の一覧: 書き出すかどうかのチェックと、トラックごとの Pre/Post・モノ/ステレオ
class ExportTrackList : public juce::Component
{
public:
    struct TrackInfo
    {
        int          index { 0 };
        juce::String name;
        juce::Colour colour;
        bool         isStereoByDefault { false };  // トラック自体がステレオか
    };

    struct Row : public juce::Component
    {
        Row(const TrackInfo& info);
        void resized() override;

        const int          index;   // トラックの番号
        juce::ToggleButton tick;
        juce::TextButton   pre, post, mono, stereo;
    };

    explicit ExportTrackList(const std::vector<TrackInfo>& tracks);

    std::function<void()> onTicksChanged;
    bool isAllTicked() const;
    void tickAll(bool on);
    int  getNumRows() const { return rows.size(); }
    Row& getRow(int i)      { return *rows[i]; }

    // チェックしたトラックと、それぞれの設定を書き込む
    void writeTo(ExportEngine::Options&) const;

    void resized() override;
    void paint(juce::Graphics&) override;
    void paintOverChildren(juce::Graphics&) override;
    // チェックボックスの上をなぞると、通った行をまとめて同じ状態にする
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp  (const juce::MouseEvent&) override { lastRow = -1; }

private:
    static constexpr int rowHeight = 30;

    // 止まる位置を行の高さにそろえて、行の途中で切れないようにする
    struct RowViewport : public juce::Viewport
    {
        void visibleAreaChanged(const juce::Rectangle<int>&) override;
    };
    struct Content : public juce::Component
    {
        void paint(juce::Graphics&) override;   // 行の間の線
    };

    juce::Rectangle<int> frame() const { return getLocalBounds().reduced(1); }   // 外側の 1px は枠線の太さの分
    void tickRows(int from, int to, bool on);

    juce::OwnedArray<Row> rows;
    Content               content;
    RowViewport           viewport;
    int  lastRow   { -1 };      // なぞっている間、最後に通った行
    bool dragTicks { false };   // なぞった行をチェックするか外すか

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ExportTrackList)
};
