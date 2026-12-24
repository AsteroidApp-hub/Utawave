// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "SongAudioFiles.h"
#include "CopyIntoFolder.h"
#include "ProjectFolders.h"
#include "ProjectManager.h"
#include "UnusedAudioFiles.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/KeyChange.h"
#include "../Localisation.h"
#include "../UI/Notice.h"

// ── 集める ──────────────────────────────────────────────────────────

bool SongAudioFiles::anyOutside(const juce::File& audioFolder)
{
    const auto isOutside = [&](const juce::File& f) { return f.existsAsFile() && ! f.isAChildOf(audioFolder); };
    bool found = false;
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        const auto& stretch = c.getStretch();
        found = isOutside(c.getFile()) || (stretch.isActive() && isOutside(stretch.source));
        return ! found;
    });
    return found;
}

juce::StringArray SongAudioFiles::bringNextTo(const juce::File& song)
{
    song.getSiblingFile("Cache").createDirectory();
    engine.clearPlayback();   // 再生が開いているファイルを閉じる

    CopyIntoFolder audio(song.getSiblingFile("Audio"));
    tracks.forEachAudioClip([&](AudioClip& clip)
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

// ── 片付ける ────────────────────────────────────────────────────────

// 残すファイル = どこかで使われているもの
juce::Array<juce::File> SongAudioFiles::inUse()
{
    // クリップが使うファイル (全トラック・全レーン = テイクも) とタイムストレッチの元ファイル
    juce::Array<juce::File> files;
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        files.add(c.getFile());
        if (c.getStretch().source != juce::File()) files.add(c.getStretch().source);
        return true;
    });
    files.addArray(filesOnClipboard());   // 元のクリップを消した後でも貼り付けられる
    // 同じフォルダに保存された曲 (別名で保存で同じフォルダに複数の曲を置くと Audio/ を共有する)。
    // 開いている曲の保存済みファイルも含める (クリップを消して保存せずに整理すると、保存せずに閉じた時に
    // 保存済みの曲が使う音声が無くなるため。消したクリップの音声は、保存してから整理すると対象になる)
    for (const auto& song : folders.folder().findChildFiles(juce::File::findFiles, false, ProjectManager::openWildcard()))
        files.addArray(ProjectManager::referencedAudioFiles(song));
    return files;
}

static juce::String megabytes(juce::int64 bytes) { return juce::String((double) bytes / (1024.0 * 1024.0), 1) + " MB"; }

void SongAudioFiles::offerToCleanUp()
{
    const auto title  = tr(u8"使われていない音声ファイルを整理");
    const auto unused = UnusedAudioFiles::find(folders.audio().findChildFiles(juce::File::findFiles, false), inUse());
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
                [safe = juce::WeakReference<SongAudioFiles>(this), unused] { if (safe != nullptr) safe->moveToTrash(unused); });
}

void SongAudioFiles::moveToTrash(const juce::Array<juce::File>& files)
{
    if (! prepareToChange()) return;
    // 消したクリップ (Undo の履歴が持つ) を先に手放し、再生が開いているファイルも閉じる。
    // 再生の作り直しで、もう使わないファイルの読み込みも捨てる
    engine.clearPlayback();
    undo.clearUndoHistory();
    engine.preparePlayback(tracks);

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
