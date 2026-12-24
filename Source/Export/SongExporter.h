// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ExportDialog.h"

class AppPreferences;
class FilePicker;
class ProjectFolders;
class TrackManager;
class Transport;
struct AppSettings;

/** 書き出し: 画面に渡す情報を集める → 作るファイルの一覧にする (ExportJobs) → 進み具合を出しながら 1 件ずつ書き出す
    → 結果の案内。流れ全体のテストは Tests/Flow/ExportFlowTests.cpp */
class SongExporter
{
public:
    struct Parts
    {
        AudioEngine&          engine;
        TrackManager&         tracks;
        Transport&            transport;
        const AppSettings&    settings;
        AppPreferences&       prefs;
        const ProjectFolders& folders;
        FilePicker&           picker;
    };
    explicit SongExporter(const Parts& p) : with(p) {}

    std::function<bool()>          prepare;        // プラグインと ARA の用意をそろえる。まだ書き出せない (解析中) なら false
    std::function<int(double)>     barAt;          // その時刻を含む小節 (1 から)
    std::function<double(int)>     startOfBar;

    void openDialog();
    void chooseMidiFile();                         // MIDI (SMF) の書き出し。保存先を選ぶだけ

private:
    ExportDialog::Context describeSong() const;
    void run(ExportEngine::Options chosen);        // chosen.file は出力フォルダ。終わるまで戻らない
    void showDone(const ExportEngine::Options& chosen, const juce::File& lastWritten, int count);

    Parts with;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SongExporter)
};
