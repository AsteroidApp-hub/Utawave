// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ProjectManager.h"
#include "../VST/PluginGuard.h"

class AudioEngine;
class PluginChain;
class PluginManager;

/** 曲を開いた後のプラグインの読み込みと、使えなかったプラグインの案内。
    VST3 は 1 つ作るのに数百 ms〜数秒かかるので、曲を開く時は waiting へ積むだけにし、画面が出た後に
    1 つずつ作る。保存や書き出しの前には finishNow() で残りを作り終える (欠けたまま保存すると、その
    プラグインが曲から消える)。内蔵エフェクトは、曲を開いた時点で戻っている。 */
class PluginRestorer
{
public:
    PluginRestorer(PluginManager& p, AudioEngine& e, TrackManager& t) : plugins(p), engine(e), tracks(t) {}

    std::function<void(const juce::String& text, int ms)> onStatus;     // 下の帯に出す文
    std::function<void()>                                 onFinished;   // 全部作り終えた

    // ── 曲を開く時 ──
    void forgetAll();                                     // 前の曲の分をやめる
    void fillIn(ProjectManager::State&);                  // 読み込みが、作るものと使えなかったものをここへ積む
    void discardWaiting() { waiting.clear(); }            // 開けなかった時
    void start();                                         // 画面が出た後に、裏で少しずつ作り始める
    void finishNow();                                     // 残りを今すぐ作り終える
    size_t numWaiting() const { return waiting.size(); }

    // 枠の作り直しが、利用者の変更ではなく読み込みのためか (未保存の変更に数えない)
    bool isRestoring() const { return quiet > 0; }

    // 音の処理中などにエラーを起こしたプラグインを、まとめて知らせる (どのスレッドで起きても、定期処理が拾う)。
    // 新しく止めたものがあれば true。araFailures は、起きていた時だけ呼ぶ
    bool reportTroubles(const std::function<juce::StringArray()>& araFailures);

private:
    using Waiting = ProjectManager::DeferredPlugin;
    PluginChain* chainFor(const Waiting&) const;          // もう無ければ nullptr
    void make(const Waiting&);
    bool makeNext();                                      // 作っている間に別の曲へ移ったら false
    void makeNextLater(int delayMs);
    void finished();
    void showMissing();
    void keepQuietUntilRebuilt();

    PluginManager& plugins;
    AudioEngine&   engine;
    TrackManager&  tracks;

    std::vector<Waiting> waiting;
    std::vector<std::pair<juce::String, juce::String>> missing;   // {トラック名 (空 = マスター), プラグイン名}
    int total        { 0 };
    int generation   { 0 };   // 曲を切り替えるたびに進む (作っている間に切り替わったことを知る)
    int quiet        { 0 };
    int making       { 0 };   // 作っている最中 (その間も画面は動くことがある)
    int seenTroubles { PluginGuard::changes.load() };
    JUCE_DECLARE_WEAK_REFERENCEABLE(PluginRestorer)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginRestorer)
};
