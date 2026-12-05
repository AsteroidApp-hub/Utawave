// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

class StatusBar : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    StatusBar();
    ~StatusBar() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;

    // 旧表示項目 (bit / Tracks / Duration) は廃止。呼び出し側互換のため no-op で残す。
    // SR は setSampleRates (機器のレート + 音声ファイルとのずれ) で表示する
    void setSampleRate(int)    {}
    // プロジェクトのビット深度 (録音で書くファイルの形式。32 = 32bit 浮動小数)
    void setBitDepth(int bits) { if (bits != bitDepth) { bitDepth = bits; repaint(); } }
    // deviceSr: 機器が動いているレート / mismatched: 機器と違うレートの音声ファイル (空なら一致)
    void setSampleRates(double deviceSr, std::vector<double> mismatched);
    juce::String getTooltip() override;
    // レート表示が「ずれ」の時のクリック (直し方の案内を出し直す)
    std::function<void()> onSampleRateClicked;
    void setTrackCount(int)    {}
    void setDuration(double)   {}
    void setMessage(const juce::String& text, int durationMs);
    // 波形ロードの進捗 (remaining>0 で「読み込み中 …/…」を常時表示、0 で消える)
    void setWaveformProgress(int remaining, int total)
    {
        wfRemaining = remaining; wfTotal = total; repaint();
    }

    // CPU 使用率 (%) を返すコールバック (オーディオスレッド負荷)
    std::function<double()> getCpuPercent;

    // 右端ヒント (ショートカット一覧) クリック時のコールバック
    std::function<void()> onHelpClicked;
    // ショートカットの左「歌詞パッド」クリック時のコールバック
    std::function<void()> onLyricsClicked;

private:
    void timerCallback() override;

    // 右端の「ショートカット一覧」ヒント領域 (paint で更新、当たり判定に使用)
    juce::Rectangle<int> helpHintBounds;
    bool helpHover { false };
    // その左の「歌詞パッド」ヒント領域
    juce::Rectangle<int> lyricsHintBounds;
    bool lyricsHover { false };
    // サンプリングレート表示の領域 (ずれている時だけクリック可)
    juce::Rectangle<int> srBounds;
    bool srHover { false };
    double deviceRate { 0.0 };
    int bitDepth { 0 };
    std::vector<double> mismatchedRates;
    bool srMismatch() const { return ! mismatchedRates.empty(); }

    double cpuUsage   { 0.0 };
    double memoryMB   { 0.0 };
    juce::String   message;
    juce::uint32   messageExpiresAtMs { 0 };
    int            wfRemaining { 0 };
    int            wfTotal     { 0 };

    // 直近に表示した値をキャッシュし、変化が無いときの repaint を抑制する
    double         lastShownCpu       { -1.0 };
    double         lastShownMemory    { -1.0 };
    juce::String   lastShownMessage;
    bool           lastMessageVisible { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StatusBar)
};
