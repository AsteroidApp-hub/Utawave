// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

/** 開いている曲のファイルと、その隣に置くフォルダ (Audio / Cache / Export / Backup / ARA) の場所。
    まだ保存していない曲は、書類フォルダの Utawave/Untitled-日時/ に置く。このフォルダは毎回作るので、
    録音も自動保存も入らなければ片付ける (残すと、開くたびに空のフォルダが増える)。 */
class ProjectFolders
{
public:
    ProjectFolders();
    ~ProjectFolders();

    const juce::File& file() const          { return song; }          // 保存していなければ空
    void setFile(const juce::File& f)       { song = f; }
    bool isSaved() const                    { return song.existsAsFile(); }
    juce::String name() const;                                        // 拡張子なし。保存していなければ空
    juce::String nameForExport() const      { return isSaved() ? name() : juce::String("Export"); }

    juce::File folder() const               { return isSaved() ? song.getParentDirectory() : untitled; }
    juce::File audio()   const              { return made("Audio"); }
    juce::File cache()   const              { return made("Cache"); }
    juce::File exports() const              { return made("Export"); }
    juce::File backup()  const;                                       // 置けない時は空
    juce::File waveforms() const            { return cache().getChildFile("thumbnails.bin"); }
    const juce::File& untitledFolder() const { return untitled; }
    // ファイルを選ぶ画面を最初に開く所
    juce::File whereToBrowse() const;

    // ARA の編集データ (Melodyne の修正など)。同じフォルダに曲を 2 つ置いても混ざらないように、曲ごとに分ける
    static juce::File araData(const juce::File& song);
    // 読む時は、曲ごとのフォルダが無ければ、以前の版の置き場所 (ARA の直下) を使う
    static juce::File araDataToLoad(const juce::File& song);

private:
    juce::File made(const char* name) const;

    juce::File song, untitled;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ProjectFolders)
};
