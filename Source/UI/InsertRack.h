// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "PluginBypassSwitch.h"

class PluginChain;

// INS (プラグイン) の枠。トラックヘッダーとマスターパネルが継承して使う。
// ボタンの見た目・右クリックメニュー・ドラッグでの入れ替え / 移動 / コピーをここだけで扱う
class InsertRack : public juce::DragAndDropTarget
{
public:
    static constexpr int kMaster { -1 };   // ドラッグの元がマスターの時の番号

    std::function<void(int)>      onPluginAddRequest;      // 枠の番号
    std::function<void(int)>      onPluginEditRequest;     // 画面を開く
    std::function<void(int)>      onPluginRemoveRequest;
    std::function<void(int, int)> onPluginSwapRequest;     // 入れ替える 2 つの枠
    std::function<void(int)>      onPluginBypassRequest;   // オン / オフを切り替える
    // ドラッグで移す (copy = false) / コピーする: 元のトラック (kMaster = マスター)・元の枠・先の枠・copy
    std::function<void(int, int, int, bool)> onPluginDropFromOtherTrack;

    bool isInterestedInDragSource(const SourceDetails&) override;
    void itemDragEnter(const SourceDetails& d) override { itemDragMove(d); }
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override   { highlight(-1); }
    void itemDropped  (const SourceDetails&) override;

protected:
    InsertRack(juce::Component& view, int slotCount, int slotHeight);
    ~InsertRack() override = default;

    void setRackSource(int trackIndex)  { source = trackIndex; }
    void setRackChain(PluginChain* c)   { chain = c; }

    void rebuildChips();                // プラグインの今の状態からボタンを作り直す
    // frame = 枠全体。visibleHeight に収まらない枠のボタンは隠す
    void placeChips(juce::Rectangle<int> frame, int visibleHeight);
    void hideChips();
    void paintRack(juce::Graphics&) const;

    bool chipMenu (const juce::MouseEvent&);   // 右クリック。メニューを出したら true
    bool pressChip(const juce::MouseEvent&);   // 左を押した。ドラッグできるボタンなら true
    void dragChip (const juce::MouseEvent&);
    void releaseChip()                         { pressedSlot = -1; dragging = false; }

private:
    static constexpr int kTitleH { 13 }, kPad { 6 }, kSwitchW { 16 };

    juce::Rectangle<int> chipArea(int slot) const;
    int  slotAt(juce::Point<int>) const;       // 見えている枠の番号 (外なら -1)
    void highlight(int slot);
    void styleLoaded (juce::TextButton&, int slot);
    void styleMissing(juce::TextButton&, int slot);
    void styleEmpty  (juce::TextButton&, int slot);
    void addSwitch(int slot, juce::Colour background);

    juce::Component& view;
    const int slotCount, slotH;
    PluginChain* chain { nullptr };
    int source { kMaster };

    juce::OwnedArray<juce::TextButton>   fxChips;        // 枠の数だけ
    juce::OwnedArray<PluginBypassSwitch> fxBypassBtns;   // fxChips と同じ並び (プラグインの無い枠は nullptr)

    juce::Rectangle<int> rackFrame;
    int  rackVisibleH { 0 };
    int  pressedSlot { -1 };       // 押しているボタン
    bool dragging    { false };
    int  dropSlot    { -1 };       // ここに落ちる、と光らせている枠
};
