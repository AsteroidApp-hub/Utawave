// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ProjectManager.h"

class AppPreferences;
class AraHost;
class AudioEngine;
class FilePicker;
class PluginRestorer;
class ProjectFolders;
class SongAudioFiles;

/** 開いている曲のファイル: 新規作成 / 開く / 保存 / 自動保存と復旧 / 閉じる時の確認。
    ファイルの読み書きは ProjectManager、場所は ProjectFolders、曲の中身を画面と再生へ渡すのは使う側が行う。 */
class ProjectSession : private juce::Timer
{
public:
    struct Parts
    {
        ProjectFolders& folders;
        TrackManager&   tracks;
        AudioEngine&    engine;
        AppSettings&    settings;
        AppPreferences& prefs;
        PluginRestorer& plugins;
        SongAudioFiles& audioFiles;
        AraHost&        ara;
        FilePicker&     picker;
    };
    explicit ProjectSession(const Parts& p) : with(p) {}

    // 曲のファイルに残す、タイムラインの見え方
    struct View { std::vector<Marker> markers; double pixelsPerBeat { 80.0 }; };

    // ── 使う側が用意するもの ──
    std::function<void(ProjectManager::State&)> fillIn;      // テンポ・位置・ループ・プラグインの置き場所
    std::function<View()>  getView;
    std::function<bool()>  isRecording, isBusy;              // isBusy = 進み具合の窓を出している
    std::function<void()>  stopPlayback;                     // 録音中なら、録音も終える

    // ── 知らせる先 ──
    std::function<void()>            onClosing;              // 前の曲のトラックやクリップを指すものを、全て手放す
    std::function<void(const View&)> onLoaded;               // 中身を画面と再生へ渡す
    std::function<void()>            onFormatDecided;        // 曲のレートとビット深度が決まった
    std::function<void()>            onReady;                // 開き終えた (案内より前)
    std::function<void()>            onOpened;               // 案内も出し終えた
    std::function<void()>            onSaved;
    std::function<void(const juce::String& text, int ms)> onStatus;

    // ── 未保存の変更 ──
    void markDirty()       { dirty = true; }
    bool isDirty() const   { return dirty; }
    // 未保存の変更があれば聞く。保存した / 保存しない → onProceed。やめたら何もしない
    void confirmClose(std::function<void()> onProceed);

    // ── ファイル ──
    bool create(const juce::File&, double sampleRate, int bitDepth);
    bool load(const juce::File&);
    bool saveTo(const juce::File&, bool announce = true);
    void save();                                             // まだファイルが無ければ、名前を付けて保存
    void saveAs(std::function<void(bool saved)> onDone = {});
    void openWithPicker();

    // ── 自動保存 ──
    void restartAutoSave();                                  // 間隔を変えた時
    int  getAutoSaveInterval() const { return getTimerInterval(); }
    void autoSave();
    void stopAutoSave() { stopTimer(); }

private:
    void timerCallback() override { autoSave(); }
    ProjectManager::State stateWith(View&);
    bool write(const juce::File&);                           // 曲のファイルだけを書く
    void close();
    bool loadFrom(const juce::File&, bool isRecovery);
    void offerRecovery(const juce::File& song);

    Parts with;
    bool  dirty { false };
    JUCE_DECLARE_WEAK_REFERENCEABLE(ProjectSession)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ProjectSession)
};
