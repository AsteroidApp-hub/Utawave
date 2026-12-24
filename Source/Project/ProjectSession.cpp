// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ProjectSession.h"
#include "AppPreferences.h"
#include "BackupManager.h"
#include "PluginRestorer.h"
#include "ProjectFolders.h"
#include "RecentProjects.h"
#include "SongAudioFiles.h"
#include "../ARA/AraHost.h"
#include "../Audio/AudioEngine.h"
#include "../CallLater.h"
#include "../Localisation.h"
#include "../UI/FilePicker.h"
#include "../UI/Notice.h"
#include "../VST/PluginChain.h"

// ── 読み書き ────────────────────────────────────────────────────────

ProjectManager::State ProjectSession::stateWith(View& view)
{
    ProjectManager::State s;
    s.trackManager  = &with.tracks;
    s.appSettings   = &with.settings;
    s.masterChain   = &with.engine.getMasterChain();
    s.markers       = &view.markers;
    s.pixelsPerBeat = &view.pixelsPerBeat;
    fillIn(s);
    return s;
}

bool ProjectSession::write(const juce::File& f)
{
    auto view = getView();
    return ProjectManager::save(f, stateWith(view));
}

// ── 保存 ────────────────────────────────────────────────────────────

bool ProjectSession::saveTo(const juce::File& f, bool announce)
{
    with.plugins.finishNow();   // 欠けたまま保存すると、そのプラグインが曲から消える
    // 保存先が今の曲と違えば、音声を新しいフォルダへ集める。同じ保存先でも、Audio フォルダの外を指すクリップが
    // あれば同じく集める (別のフォルダへ別名で保存した後に Undo すると、クリップが前のフォルダのファイルに戻る。
    // そのまま保存すると、前のフォルダを消した時に音声が無くなる)
    const bool outside = with.audioFiles.anyOutside(f.getSiblingFile("Audio"));
    const bool moving  = with.folders.file() != f || outside;
    if (outside) with.ara.prepareForFileMove();   // Melodyne 等の編集を、移した先のファイルへ引き継ぐ
    juce::StringArray notCopied;
    if (moving)
    {
        stopPlayback();
        notCopied = with.audioFiles.bringNextTo(f);
    }

    if (! write(f))
    {
        Notice::warn(tr(u8"保存失敗"), tr(u8"プロジェクトの保存に失敗しました: ") + f.getFullPathName());
        return false;
    }
    with.folders.setFile(f);
    dirty = false;
    if (! with.ara.saveArchives(ProjectFolders::araData(f)))
        onStatus(tr(u8"ARA の編集データの保存に失敗しました"), 5000);
    // 波形も保存しておくと、次に開いた時に音声を読み直さずに済む
    with.tracks.saveThumbnailCache(with.folders.waveforms(), with.folders.audio());
    // 音声を集めた時は再生を止めているので準備し直す (普段の保存ではしない = 音が途切れない)
    if (moving) with.engine.preparePlayback(with.tracks);
    onSaved();
    RecentProjects::add(f);
    if (announce) onStatus(tr(u8"保存しました"), 3000);
    if (! notCopied.isEmpty())   // この後アプリを終了することがあるので、読み終わるまで待つ
        Notice::warnAndWait(tr(u8"コピーできなかった音声ファイルがあります"),
            tr(u8"以下の音声ファイルを新しいフォルダへコピーできませんでした。\n元の場所のファイルを使い続けるので、元のファイルを消さないでください。\n\n")
            + Notice::list(notCopied));
    return true;
}

void ProjectSession::save()
{
    if (with.folders.isSaved()) saveTo(with.folders.file());
    else                        saveAs();
}

void ProjectSession::saveAs(std::function<void(bool)> onDone)
{
    with.picker.save(tr(u8"プロジェクトを保存"), with.folders.whereToBrowse(), "*" + ProjectManager::fileExtension(), [this, onDone](const juce::File& f)
    {
        const auto ext = ProjectManager::fileExtension();
        const bool saved = f != juce::File() && saveTo(f.hasFileExtension(ext) ? f : f.withFileExtension(ext));
        if (onDone) onDone(saved);
    });
}

// ── 開く / 新規作成 ─────────────────────────────────────────────────

// 今の曲を片付ける (次の曲を開く / 作る前)
void ProjectSession::close()
{
    stopPlayback();
    with.plugins.forgetAll();   // 前の曲のために動いている処理は、ここで止まる
    with.engine.clearPlayback();
    onClosing();
    with.ara.clear();
    with.engine.getMasterChain().removeAll();
}

bool ProjectSession::load(const juce::File& f) { return loadFrom(f, /*isRecovery*/ false); }

bool ProjectSession::loadFrom(const juce::File& f, bool isRecovery)
{
    const auto failed = [&f]
    {
        Notice::warn(tr(u8"読み込み失敗"), tr(u8"プロジェクトを読み込めませんでした: ") + f.getFullPathName());
        return false;
    };
    // 今の曲を片付ける前に、読めるファイルか確かめる (読めない時に今の内容を失わないように)
    if (! ProjectManager::isReadable(f)) return failed();
    close();

    auto view = getView();
    view.markers.clear();
    std::vector<juce::String> missingFiles;
    auto s = stateWith(view);
    s.missingFiles = &missingFiles;
    with.plugins.fillIn(s);   // VST3 は画面が出た後に作る
    // 波形はクリップを作る前に読んでおく (合うものがあれば、音声を読み直さずに表示できる)
    with.tracks.loadThumbnailCache(f.getSiblingFile("Cache").getChildFile("thumbnails.bin"), f.getSiblingFile("Audio"));
    if (! ProjectManager::load(f, s))
    {
        with.plugins.discardWaiting();
        return failed();
    }
    with.folders.setFile(f);
    dirty = false;
    with.ara.loadArchives(ProjectFolders::araDataToLoad(f));   // 次の sync でプラグインへ渡る

    onLoaded(view);
    if (! isRecovery)
    {
        RecentProjects::add(f);
        restartAutoSave();
        offerRecovery(f);
    }
    onFormatDecided();
    onReady();
    with.plugins.start();   // 作る時のサンプリングレートが決まってから

    if (! missingFiles.empty())
    {
        juce::StringArray names;
        for (auto& name : missingFiles) names.add(name);
        Notice::warn(tr(u8"欠損ファイル"),
            tr(u8"以下の音声ファイルが見つかりませんでした。\n"
            u8"クリップは表示されますが音は出ません。\n"
            u8"ファイルを <プロジェクト>/Audio/ に戻すと自動的に復活します。\n\n")
            + Notice::list(names));
    }
    onOpened();
    return true;
}

bool ProjectSession::create(const juce::File& f, double sampleRate, int bitDepth)
{
    for (auto* folder : { "Audio", "Cache" }) f.getSiblingFile(folder).createDirectory();
    close();
    while (with.tracks.getTrackCount() > 0) with.tracks.removeTrack(0);

    with.settings.projectSampleRate = sampleRate;
    with.settings.projectBitDepth   = bitDepth;
    with.engine.setAppSettings(with.settings);
    onFormatDecided();   // 機器が出せないレートなら、projectSampleRate は実際に動いているレートになる

    // 次に新規作成する時の初期値にする
    with.prefs.lastProjectSampleRate = with.settings.projectSampleRate;
    with.prefs.lastProjectBitDepth   = with.settings.projectBitDepth;
    with.prefs.save();

    // 空の曲を保存しておく (録音/取り込みは、このフォルダの下に入る)
    with.folders.setFile(f);
    if (! saveTo(f, /*announce*/ false)) return false;
    restartAutoSave();
    return true;
}

void ProjectSession::openWithPicker()
{
    with.picker.open(tr(u8"プロジェクトを開く"), with.folders.whereToBrowse(), ProjectManager::openWildcard(), /*several*/ false,
                     [this](const juce::Array<juce::File>& files) { if (! files.isEmpty() && files[0].existsAsFile()) load(files[0]); });
}

// ── 閉じる時の確認 ──────────────────────────────────────────────────

void ProjectSession::confirmClose(std::function<void()> onProceed)
{
    if (isRecording()) stopPlayback();   // 録音中のテイクを確定してから確認する (未保存扱いになる)
    if (! dirty) { if (onProceed) onProceed(); return; }

    const auto saveFirst = [safe = juce::WeakReference<ProjectSession>(this), onProceed]
    {
        if (safe == nullptr) return;
        const auto proceedIf = [onProceed](bool saved) { if (saved && onProceed) onProceed(); };
        if (safe->with.folders.isSaved()) proceedIf(safe->saveTo(safe->with.folders.file()));
        else                              safe->saveAs(proceedIf);   // まだファイルが無い曲
    };
    // 保存しない = メモリ上の変更だけを捨てる。バックアップは履歴として残す (本体は変えていないので、次に開いても復旧は聞かない)
    Notice::choose(Notice::Icon::QuestionIcon, tr(u8"変更を保存しますか?"),
                   tr(u8"このプロジェクトには未保存の変更があります。\n保存しますか?"),
                   { { tr(u8"保存"), saveFirst }, { tr(u8"保存しない"), onProceed }, { tr(u8"キャンセル"), {} } }, /*escape=*/ 2);
}

// ── 自動保存と復旧 ──────────────────────────────────────────────────

void ProjectSession::restartAutoSave()
{
    stopTimer();
    if (const int minutes = with.settings.autoSaveIntervalMinutes; minutes > 0) startTimer(minutes * 60 * 1000);
}

void ProjectSession::autoSave()
{
    if (! dirty || with.settings.autoSaveIntervalMinutes <= 0) return;
    if (isRecording()) return;   // 録音中の I/O は避ける
    // 書き出し等の進み具合の窓を出している間は保存しない (書き出しのスレッドが使っているプラグイン / ARA の
    // 状態を同時に読み出すことになる)。終わるまで少し待って取り直す
    if (isBusy())
    {
        callLater(5000, [safe = juce::WeakReference<ProjectSession>(this)] { if (safe != nullptr) safe->autoSave(); });
        return;
    }
    with.plugins.finishNow();   // 欠けたまま保存すると、そのプラグインが曲から消える

    // 1) 日時付きの控えを Backup/ に保存する。本体より先に書く: 本体の保存の途中で落ちた時だけ
    //    控えの方が新しくなり、次に開いた時に復旧を聞ける (BackupManager::shouldOfferRecovery)
    auto& folders = with.folders;
    bool saved = false, failed = false;
    if (const auto dir = folders.backup(); dir != juce::File())
    {
        saved  = write(BackupManager::datedFile(dir, folders.name(), juce::Time::getCurrentTime()));
        failed = ! saved;
        if (saved) BackupManager::prune(dir, folders.name(), with.settings.maxBackups);
    }

    // 2) 保存済みの曲なら本体も保存する (Cmd+S と同じ)。まだファイルが無い曲は控えだけ (保存先を勝手に聞かない)
    if (folders.isSaved())
    {
        const bool song = write(folders.file());
        // ARA の編集データ (Melodyne の修正等) も書けて初めて保存済みにする。書かずに保存済みにすると、
        // 閉じる時の確認が出ないまま編集が消える
        const bool all = song && with.ara.saveArchives(ProjectFolders::araData(folders.file()));
        if (all) dirty = false;
        saved  = saved || song;
        failed = ! all;
    }

    if (failed)     onStatus(tr(u8"自動保存に失敗しました (ディスクの空き容量を確認してください)"), 8000);
    else if (saved) onStatus(tr(u8"自動保存しました"), 3000);
}

// いちばん新しい控えが曲のファイルより新しければ (保存の途中で落ちた時)、復旧するか聞く。控えは履歴として残す
void ProjectSession::offerRecovery(const juce::File& song)
{
    const auto dir = with.folders.backup();
    if (! BackupManager::shouldOfferRecovery(dir, with.folders.name(), song)) return;
    const auto newest = BackupManager::newest(dir, with.folders.name());

    const auto recover = [safe = juce::WeakReference<ProjectSession>(this), song, newest]
    {
        // 控えを読み込み、曲のファイルへ保存して確定する (曲のファイルが最新になるので、次からは聞かない)
        if (safe == nullptr || ! safe->loadFrom(newest, /*isRecovery*/ true)) return;
        safe->with.folders.setFile(song);
        // ARA の編集データは控えの横には無いので、本来の曲の分を読み直す。
        // 読まずに保存すると「使っていない分」とみなされて、Melodyne 等の編集データが消える
        safe->with.ara.loadArchives(ProjectFolders::araDataToLoad(song));
        safe->saveTo(song, /*announce*/ false);
        safe->restartAutoSave();
    };
    // 曲のファイルのまま使う。次から聞かないように、更新時刻だけを今にする
    const auto discard = [song] { song.setLastModificationTime(juce::Time::getCurrentTime()); };

    // 選ばずに閉じた時は何もしない (次に開いた時にまた聞く)
    Notice::choose(Notice::Icon::QuestionIcon, tr(u8"自動保存から復旧"),
                   tr(u8"前回終了時に未保存の変更が見つかりました。\n自動保存ファイルから復旧しますか?"),
                   { { tr(u8"復旧"), recover }, { tr(u8"破棄"), discard } }, /*escape=*/ -1);
}
