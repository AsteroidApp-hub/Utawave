// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>

class AudioEngine;
class ProjectFolders;
class TrackManager;

/** 曲が使う音声ファイル: 別の場所にあるものを曲の Audio フォルダへ集める / 使われていないものを片付ける。 */
class SongAudioFiles
{
public:
    SongAudioFiles(TrackManager& t, AudioEngine& e, const ProjectFolders& f, juce::UndoManager& u) : tracks(t), engine(e), folders(f), undo(u) {}

    std::function<bool()>                   prepareToChange;     // 再生を止める。今は触れないなら false (録音中など)
    std::function<juce::Array<juce::File>()> filesOnClipboard;   // コピーしたままのクリップのファイル

    bool anyOutside(const juce::File& audioFolder);              // その外を指しているクリップがあるか
    // song の隣の Audio フォルダへ写し、クリップをそちらへ向ける。写せなかったファイルの名前を返す (元の場所のまま使い続ける)
    juce::StringArray bringNextTo(const juce::File& song);

    // どのクリップも使わないファイルを、確認の上でゴミ箱へ移す
    void offerToCleanUp();

private:
    juce::Array<juce::File> inUse();
    void moveToTrash(const juce::Array<juce::File>&);

    TrackManager&         tracks;
    AudioEngine&          engine;
    const ProjectFolders& folders;
    juce::UndoManager&    undo;
    JUCE_DECLARE_WEAK_REFERENCEABLE(SongAudioFiles)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SongAudioFiles)
};
