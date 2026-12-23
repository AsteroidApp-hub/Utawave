// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲の Audio フォルダの管理: 別の場所にある音声を集める / 使われていないファイルを片付ける

#include "MainComponent.h"
#include "Audio/KeyChange.h"
#include "UI/Notice.h"
#include "Localisation.h"
#include "Project/CopyIntoFolder.h"
#include "Project/UnusedAudioFiles.h"

// クリップの音声が folder の外にあるか
bool MainComponent::usesAudioOutside(const juce::File& folder)
{
    const auto isOutside = [&](const juce::File& f) { return f.existsAsFile() && ! f.isAChildOf(folder); };
    bool found = false;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        const auto& stretch = c.getStretch();
        found = isOutside(c.getFile()) || (stretch.isActive() && isOutside(stretch.source));
        return ! found;
    });
    return found;
}

juce::StringArray MainComponent::migrateAudioToProjectFolder(const juce::File& newProjectFile)
{
    const auto folder = newProjectFile.getParentDirectory();
    folder.getChildFile("Cache").createDirectory();
    if (isPlaying) stopTransport();
    audioEngine.clearPlayback();   // 再生が開いているファイルを閉じる

    CopyIntoFolder audio(folder.getChildFile("Audio"));
    trackManager.forEachAudioClip([&](AudioClip& clip)
    {
        const auto src = clip.getFile();
        audio.bring(KeyChange::originOf(src).file);   // キー変更の元の音も運ぶ (新しいフォルダでも「元の音程」に戻せるように)
        auto stretch = clip.getStretch();
        if (const auto dest = audio.bring(src); dest != src) clip.setFile(dest);
        if (stretch.isActive())
        {
            stretch.source = audio.bring(stretch.source);
            clip.setStretch(stretch);
        }
        return true;
    });
    return audio.getFailed();
}

// 残すファイル = どこかで使われているもの
juce::Array<juce::File> MainComponent::audioFilesInUse()
{
    // クリップが使うファイル (全トラック・全レーン = テイクも) とタイムストレッチの元ファイル
    juce::Array<juce::File> files;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        files.add(c.getFile());
        if (c.getStretch().source != juce::File()) files.add(c.getStretch().source);
        return true;
    });
    // コピーしたままのクリップ (元のクリップを消した後でも貼り付けられる)
    files.addArray(timelineView.getClipboardFiles());
    // 同じフォルダに保存された曲 (別名で保存で同じフォルダに複数の曲を置くと Audio/ を共有する)。
    // 開いている曲の保存済みファイルも含める (クリップを消して保存せずに整理すると、保存せずに閉じた時に
    // 保存済みの曲が使う音声が無くなるため。消したクリップの音声は、保存してから整理すると対象になる)
    for (const auto& song : getProjectFolder().findChildFiles(juce::File::findFiles, false, ProjectManager::openWildcard()))
        files.addArray(ProjectManager::referencedAudioFiles(song));
    return files;
}

static juce::String megabytes(juce::int64 bytes) { return juce::String((double) bytes / (1024.0 * 1024.0), 1) + " MB"; }

void MainComponent::cleanUpUnusedAudio()
{
    if (isRecording || isModalTaskBusy()) return;
    const auto title  = tr(u8"使われていない音声ファイルを整理");
    const auto unused = UnusedAudioFiles::find(getProjectAudioFolder().findChildFiles(juce::File::findFiles, false), audioFilesInUse());
    if (unused.isEmpty())
    {
        Notice::info(title, tr(u8"使われていない音声ファイルはありません。"));
        return;
    }

    juce::int64 bytes = 0;
    juce::StringArray names;
    for (auto& f : unused) { bytes += f.getSize(); names.add(f.getFileName()); }
    Notice::ask(title,
                tr(u8"どのクリップも使っていない音声ファイルが {N} 件 ({SIZE}) あります。")
                        .replace("{N}", juce::String(unused.size())).replace("{SIZE}", megabytes(bytes))
                    + "\n\n" + Notice::list(names) + "\n\n"
                    + tr(u8"ゴミ箱へ移します (必要ならゴミ箱から戻せます)。\n元に戻す (Undo) の履歴は消えます。"),
                tr(u8"ゴミ箱へ移す"),
                [safe = juce::Component::SafePointer<MainComponent>(this), unused]
                { if (safe != nullptr) safe->moveToTrash(unused); });
}

void MainComponent::moveToTrash(const juce::Array<juce::File>& files)
{
    if (isRecording || isModalTaskBusy()) return;
    if (isPlaying) stopTransport();
    // 消したクリップ (Undo の履歴が持つ) を先に手放し、再生が開いているファイルも閉じる。
    // 再生の作り直しで、もう使わないファイルの読み込みも捨てる
    audioEngine.clearPlayback();
    undoManager.clearUndoHistory();
    audioEngine.preparePlayback(trackManager);

    int moved = 0, failed = 0;
    juce::int64 bytes = 0;
    for (const auto& f : files)
    {
        if (! f.existsAsFile()) continue;
        const auto size = f.getSize();
        if (UnusedAudioFiles::trashMover()(f)) { ++moved; bytes += size; }
        else                                   ++failed;
    }
    auto text = tr(u8"{N} 件 ({SIZE}) をゴミ箱へ移しました。").replace("{N}", juce::String(moved)).replace("{SIZE}", megabytes(bytes));
    if (failed > 0)
        text << "\n" << tr(u8"使用中などで移せなかったファイル: {N} 件").replace("{N}", juce::String(failed));
    Notice::show(failed > 0 ? Notice::Icon::WarningIcon : Notice::Icon::InfoIcon, tr(u8"使われていない音声ファイルを整理"), text);
}
