// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>

// 画面の下の帯。左に CPU・メモリ・サンプリングレート・ビット深度、右に歌詞パッドとショートカット一覧を開く所、
// 残った真ん中に、短い知らせか波形の読み込みの進み具合を出す
class StatusBar : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    StatusBar();
    ~StatusBar() override;

    void setBitDepth(int bits);   // 録音するファイルの形式 (32 = 32bit 浮動小数)
    // deviceSr = 機器が動いているレート / mismatched = 機器と違うレートの音声ファイル (空なら一致)
    void setSampleRates(double deviceSr, std::vector<double> mismatched);
    void setMessage(const juce::String& text, int durationMs);
    void setWaveformProgress(int remaining, int total);   // remaining が 0 で消える

    std::function<double()> getCpuPercent;         // 音の処理の負荷 (%)
    std::function<void()>   onSampleRateClicked;   // 音声ファイルとレートが違う時だけ押せる
    std::function<void()>   onHelpClicked;         // ショートカット一覧
    std::function<void()>   onLyricsClicked;       // 歌詞パッド

    void paint(juce::Graphics&) override;
    void resized() override { update(); }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent& e) override { setHovered(clickableAt(e.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override   { setHovered(Id::none); }
    juce::String getTooltip() override;

private:
    enum class Id { none, cpu, memory, sampleRate, bitDepth, lyrics, shortcuts };
    struct Item
    {
        Id id;
        juce::String text;
        juce::Rectangle<int> area;
        bool operator==(const Item& o) const { return id == o.id && text == o.text && area == o.area; }
    };

    void timerCallback() override;
    void update();
    Id   clickableAt(juce::Point<int>) const;
    void setHovered(Id);

    std::vector<Item>    items;
    juce::Rectangle<int> messageArea;
    Id                   hovered { Id::none };

    double              cpuPercent { 0.0 }, memoryMB { 0.0 }, deviceRate { 0.0 };
    std::vector<double> mismatchedRates;
    int                 bitDepth { 0 };
    juce::String        message;
    juce::uint32        messageExpiresAtMs { 0 };
    int                 wfRemaining { 0 }, wfTotal { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StatusBar)
};
