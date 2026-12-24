// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "PluginActions.h"

class AudioEngine;
class PluginManager;
class Track;
class TrackManager;

/** INS のプラグインの追加 / 削除 / 入れ替え / 移動 / バイパス (すべて Undo できる)。
    どの INS かは「使う時に探すもの」(ChainResolver) で渡す。Undo の履歴の中では、トラックが消えていることがある。 */
class InsertEditor
{
public:
    using Chain    = EditActions::ChainResolver;
    using Instance = std::unique_ptr<juce::AudioPluginInstance>;

    InsertEditor(TrackManager& t, AudioEngine& e, PluginManager& p, juce::UndoManager& u) : tracks(t), engine(e), plugins(p), undo(u) {}

    std::function<void()>                           onEdited;
    std::function<void(juce::AudioPluginInstance*)> onLeaving;       // INS から外す直前 (開いている画面を閉じる)
    std::function<void()>                           finishLoading;   // まだ読み込んでいないプラグインがあれば、作り終える

    // ── どの INS か ──
    Chain chainOf(Track*);              // nullptr はマスター
    Chain chainAt(int trackIndex);      // -1 はマスター。その番号のトラックが無ければ、nullptr を返すもの

    // ── 編集 ──
    // 今の機器の設定で作る。作れなければ nullptr (理由は error)
    Instance create(const juce::PluginDescription&, juce::String& error, const juce::MemoryBlock* state = nullptr);
    void place(const Chain&, int slot, Instance, bool bypassed = false);   // すでに何かあれば置き換える。nullptr は取り除く
    void remove(const Chain&, int slot);
    void swap(const Chain&, int a, int b);
    void toggleBypass(const Chain&, int slot);
    void move(const Chain& from, int fromSlot, const Chain& to, int toSlot);
    // 同じものを作って設定を読ませる。作れなければ理由を返す
    juce::String copy(const Chain& from, int fromSlot, const Chain& to, int toSlot);
    // トラックの複製で使う (Undo には積まない)
    void copyAll(PluginChain& from, PluginChain& to);

private:
    void perform(juce::UndoableAction*);

    TrackManager&      tracks;
    AudioEngine&       engine;
    PluginManager&     plugins;
    juce::UndoManager& undo;
};
