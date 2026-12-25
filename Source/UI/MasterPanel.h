// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "UtawaveLookAndFeel.h"
#include "InsertRack.h"

// 右のマスターパネル: 音量・メーター・INS
class MasterPanel : public juce::Component,
                    public InsertRack
{
public:
    // マスターのインサートスロット数
    static constexpr int insertSlotCount { 6 };

    MasterPanel();
    ~MasterPanel() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

    void setLevels(float peakLdb, float peakRdb,
                   float vuLdb,   float vuRdb,
                   float peakHoldLdb, float peakHoldRdb);

    // メーターの下に出す数字 (左右の大きい方)
    juce::String getPeakText() const { return numberText(peakNumber); }
    juce::String getVuText() const   { return numberText(vuNumber); }

    void resetPeakHold();
    // 読み込んだプロジェクトの音量を表示に反映する (onMasterGainChanged は呼ばない)
    void setGainDb(double db);
    // RESET 押下時に AudioEngine 側のピークホールドも 0 に戻すための通知
    // (これが無いと次の setLevels で engine の保持値が戻り CLIP! が再点灯する)
    std::function<void()> onResetPeakHold;

    // VU メータの 0 VU 基準レベル (dBFS)。色閾値 / 基準線描画に使用
    void setVuReferenceLevel(float dB) { vuReferenceLevel = dB; repaint(); }

    // マスターチェーンを差し込む（AudioEngine から）
    void setPluginChain(PluginChain* chain);

    // INS スロットの表示切替（右クリックメニュー / AppSettings からの復元用）
    void setInsertSlotsVisible(bool v);
    bool isInsertSlotsVisible() const { return insertSlotsVisible; }
    std::function<void(bool)> onInsertSlotsVisibilityChanged;

    // マスターパネル自体の折りたたみ
    void setCollapsed(bool v);
    bool isCollapsed() const { return collapsed; }
    // パネル折りたたみ時に親（MainComponent）に通知してレイアウト変更
    std::function<void(bool)> onCollapseToggled;
    static constexpr int kCollapsedWidth { 22 };

    std::function<void(double)>      onMasterGainChanged;

private:
    static constexpr int kTop { 31 };          // 「MASTER」の下
    static constexpr int kInsertsHeight { 130 };
    static constexpr int kFooterHeight { 35 };
    static constexpr int kMeterWidth { 11 }, kMeterGap { 3 }, kFaderWidth { 44 };
    static constexpr float minDb = -60.0f;
    static constexpr float maxDb =  6.0f;

    // メーターとフェーダーの縦の範囲。開閉しても高さが変わらないように、ここだけで計算する
    struct Column { int labels, top, height; };
    Column column() const;
    juce::Rectangle<int> insertsArea() const { return { 2, kTop + 7, getWidth() - 4, kInsertsHeight }; }
    bool chipsShown() const { return insertSlotsVisible && !collapsed; }

    void showState();                          // 折りたたみと INS の表示を部品に反映する
    void showGain();
    void showNumbers(float peak, float vu);
    static juce::String numberText(float db);
    juce::Rectangle<int> numbersArea() const;
    void showSlotsMenu(juce::Point<int> screen);
    void drawMeter(juce::Graphics&, juce::Rectangle<int>, float db, float holdDb);
    void drawPair(juce::Graphics&, const char* title, int x, float left, float right, float holdLeft, float holdRight, float number);
    void drawCollapsed(juce::Graphics&);
    void drawClip(juce::Graphics&);

    class MasterLookAndFeel;
    std::unique_ptr<MasterLookAndFeel> laf;
    juce::Slider        masterFader;
    juce::Label         masterLabel;
    juce::Label         gainLabel;
    juce::TextButton    peakResetBtn;
    juce::TextButton    collapseBtn;

    PluginChain* pluginChain { nullptr };
    bool insertSlotsVisible { true };
    bool collapsed { false };

    float peakLdb { -96.0f }, peakRdb { -96.0f };
    float vuLdb   { -96.0f }, vuRdb   { -96.0f };
    float holdLdb { -96.0f }, holdRdb { -96.0f };
    float vuReferenceLevel { -18.0f };

    // 数字は、読めるように setLevels の数回に 1 回だけ変える (20 回/秒 → 5 回/秒)
    static constexpr int kNumberTicks { 4 };
    float peakNumber { -96.0f }, vuNumber { -96.0f };
    float highestPeak { -96.0f };              // 前に数字を変えてから、いちばん大きかったピーク
    int   numberTicks { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MasterPanel)
};
