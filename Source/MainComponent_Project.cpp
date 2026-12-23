// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲のファイルの管理: 保存 / 開く / 新規作成 / 自動保存と復旧 / 閉じる時の確認

#include "MainComponent.h"
#include "UI/Notice.h"
#include "CallLater.h"
#include "Localisation.h"
#include "Project/RecentProjects.h"
#include "Project/BackupManager.h"
#include "VST/PluginChain.h"

namespace
{
// ARA の編集データ (Melodyne の修正等) の保存先: <プロジェクトフォルダ>/ARA/<プロジェクト名>/。
// 以前は ARA/ 直下だったが、別名で保存で同じフォルダに置いた別のプロジェクトを保存すると、
// 「書かなかった保存データ = 使っていない分」として相手の編集データを消していた
juce::File araArchiveDir(const juce::File& projectFile)
{
    return projectFile.getParentDirectory().getChildFile("ARA")
               .getChildFile(juce::File::createLegalFileName(projectFile.getFileNameWithoutExtension()));
}
// 読み込みはプロジェクト別のフォルダが無ければ旧配置 (ARA/ 直下) から読む (既存プロジェクト用)
juce::File araArchiveDirForLoad(const juce::File& projectFile)
{
    const auto d = araArchiveDir(projectFile);
    return d.isDirectory() ? d : projectFile.getParentDirectory().getChildFile("ARA");
}
}

// ── 自動保存 / 世代バックアップ ──────────────────────────────────────
juce::File MainComponent::getBackupDir() const
{
    juce::File dir;
    if (currentProjectFile.existsAsFile())
        dir = currentProjectFile.getParentDirectory().getChildFile("Backup");
    else if (untitledProjectDir != juce::File() && untitledProjectDir.isDirectory())
        dir = untitledProjectDir.getChildFile("Backup");
    else
        return {};
    dir.createDirectory();
    return dir;
}

juce::String MainComponent::backupBaseName() const
{
    // 保存済み = プロジェクト名(拡張子なし) / 未保存(Untitled) = 空文字。
    // 命名・列挙・間引き・復旧判定のロジックは BackupManager に集約している。
    return currentProjectFile.existsAsFile()
             ? currentProjectFile.getFileNameWithoutExtension()
             : juce::String();
}

void MainComponent::restartAutoSaveTimer()
{
    if (!autoSaveTimer) return;
    autoSaveTimer->stopTimer();
    const int mins = appSettings.autoSaveIntervalMinutes;
    if (mins > 0)
        autoSaveTimer->startTimer(mins * 60 * 1000);
}

// 曲の内容のうち、保存と読み込みで受け渡すもの。マーカーと横の拡大率は画面が持っているので、呼ぶ側の変数を使う
ProjectManager::State MainComponent::projectState(std::vector<Marker>& markers, double& pixelsPerBeat)
{
    ProjectManager::State s;
    s.trackManager  = &trackManager;
    s.appSettings   = &appSettings;
    s.markers       = &markers;
    s.bpm           = &bpm;
    s.loopStartSecs = &loopStartSecs;
    s.loopEndSecs   = &loopEndSecs;
    s.loopActive    = &loopActive;
    s.playheadSecs  = &playPosition;
    s.pluginManager = &pluginManager;
    s.masterChain   = &audioEngine.getMasterChain();
    s.pixelsPerBeat = &pixelsPerBeat;
    return s;
}

bool MainComponent::writeProject(const juce::File& f)
{
    auto markers = timelineView.getMarkers();
    auto zoom    = timelineView.getHorizontalZoom();
    return ProjectManager::save(f, projectState(markers, zoom));
}

void MainComponent::performAutoSave()
{
    if (! projectDirty || appSettings.autoSaveIntervalMinutes <= 0) return;
    if (isRecording) return;   // 録音中の I/O は避ける
    // 書き出し等の進捗ウィンドウ中は保存しない (書き出しスレッドが処理中のプラグイン / ARA の
    // 状態を同時に読み出すことになる)。終わるまで少し待って取り直す
    if (isModalTaskBusy())
    {
        juce::Component::SafePointer<MainComponent> sp(this);
        callLater(5000, [sp] { if (sp != nullptr) sp->performAutoSave(); });
        return;
    }
    flushPendingPluginRestores();   // 欠けたまま保存すると、そのプラグインが曲から消える

    // 1) 日時付きの控えを Backup/ に保存する。本体より先に書く: 本体の保存の途中で落ちた時だけ
    //    控えの方が新しくなり、次に開いた時に復旧を聞ける (BackupManager::shouldOfferRecovery)
    bool saved = false, failed = false;
    if (const auto dir = getBackupDir(); dir != juce::File())
    {
        saved  = writeProject(BackupManager::datedFile(dir, backupBaseName(), juce::Time::getCurrentTime()));
        failed = ! saved;
        if (saved) BackupManager::prune(dir, backupBaseName(), appSettings.maxBackups);
    }

    // 2) 保存済みの曲なら本体も保存する (Cmd+S と同じ)。まだファイルが無い曲は控えだけ (保存先を勝手に聞かない)
    if (currentProjectFile.existsAsFile())
    {
        const bool song = writeProject(currentProjectFile);
        // ARA の編集データ (Melodyne の修正等) も書けて初めて保存済みにする。書かずに保存済みにすると、
        // 閉じる時の確認が出ないまま編集が消える
        const bool all = song && araHost.saveArchives(araArchiveDir(currentProjectFile));
        if (all) clearProjectDirty();
        saved  = saved || song;
        failed = ! all;
    }

    if (failed)     statusBar.setMessage(tr(u8"自動保存に失敗しました (ディスクの空き容量を確認してください)"), 8000);
    else if (saved) statusBar.setMessage(tr(u8"自動保存しました"), 3000);
}

void MainComponent::offerAutoSaveRecoveryIfNeeded(const juce::File& projectFile)
{
    // 最新の世代バックアップが本体ファイルより新しければ復旧を提案する。
    auto dir = getBackupDir();
    if (! BackupManager::shouldOfferRecovery(dir, backupBaseName(), projectFile))
        return;   // 本体が新しい / バックアップ無し = 提案しない。世代は履歴として残す（消さない）
    auto newest = BackupManager::newest(dir, backupBaseName());

    const juce::Component::SafePointer<MainComponent> safe(this);
    const auto recover = [safe, projectFile, newest]
    {
        // 最新のバックアップを読み込み、本体ファイルへ保存して確定する (本体が最新になるので、次からは聞かない)
        if (safe == nullptr || ! safe->loadProjectFrom(newest, /*isRecovery=*/true)) return;
        safe->currentProjectFile = projectFile;
        // ARA の編集データはバックアップ (Backup/ 内) の横には無いので、本来のプロジェクトの分を読み直す。
        // 読まずに保存すると「使っていない分」とみなされて、Melodyne 等の編集データが消える
        safe->araHost.loadArchives(araArchiveDirForLoad(projectFile));
        safe->saveProjectTo(projectFile, /*announce=*/false);
        safe->restartAutoSaveTimer();
    };
    // 本体ファイルのまま使う。次から聞かないように、更新時刻だけを今にする (バックアップは履歴として残す)
    const auto discard = [projectFile] { projectFile.setLastModificationTime(juce::Time::getCurrentTime()); };

    // 選ばずに閉じた時は何もしない (次に開いた時にまた聞く)
    Notice::choose(Notice::Icon::QuestionIcon, tr(u8"自動保存から復旧"),
                   tr(u8"前回終了時に未保存の変更が見つかりました。\n自動保存ファイルから復旧しますか?"),
                   { { tr(u8"復旧"), recover }, { tr(u8"破棄"), discard } }, /*escape=*/ -1);
}

// ── プロジェクトフォルダ ────────────────────────────────────────────
juce::File MainComponent::getProjectFolder() const
{
    if (currentProjectFile.existsAsFile())
        return currentProjectFile.getParentDirectory();
    return untitledProjectDir;
}

juce::File MainComponent::getProjectAudioFolder() const
{
    auto f = getProjectFolder().getChildFile("Audio");
    f.createDirectory();
    return f;
}

juce::File MainComponent::getProjectCacheFolder() const
{
    auto f = getProjectFolder().getChildFile("Cache");
    f.createDirectory();
    return f;
}

juce::File MainComponent::getProjectExportFolder() const
{
    auto f = getProjectFolder().getChildFile("Export");
    f.createDirectory();
    return f;
}

// ── 保存 ────────────────────────────────────────────────────────────
bool MainComponent::saveProjectTo(const juce::File& f, bool announce)
{
    flushPendingPluginRestores();   // 欠けたまま保存すると、そのプラグインが曲から消える
    // 保存先が今の曲と違えば、音声を新しいフォルダへ集める。同じ保存先でも、Audio フォルダの外を指すクリップが
    // あれば同じく集める (別のフォルダへ別名で保存した後に Undo すると、クリップが前のフォルダのファイルに戻る。
    // そのまま保存すると、前のフォルダを消した時に音声が無くなる)
    const bool outside  = usesAudioOutside(f.getSiblingFile("Audio"));
    const bool migrated = currentProjectFile != f || outside;
    if (outside) araHost.prepareForFileMove();   // Melodyne 等の編集を、移した先のファイルへ引き継ぐ
    juce::StringArray notCopied;
    if (migrated) notCopied = migrateAudioToProjectFolder(f);

    if (! writeProject(f))
    {
        Notice::warn(tr(u8"保存失敗"), tr(u8"プロジェクトの保存に失敗しました: ") + f.getFullPathName());
        return false;
    }
    currentProjectFile = f;
    clearProjectDirty();
    if (! araHost.saveArchives(araArchiveDir(f)))   // ARA の編集データ (Melodyne の修正等)
        statusBar.setMessage(tr(u8"ARA の編集データの保存に失敗しました"), 5000);
    // 波形も保存しておくと、次に開いた時に音声を読み直さずに済む
    trackManager.saveThumbnailCache(getProjectCacheFolder().getChildFile("thumbnails.bin"), getProjectAudioFolder());
    // 音声を集めた時は再生を止めているので準備し直す (普段の保存ではしない = 音が途切れない)
    if (migrated) audioEngine.preparePlayback(trackManager);
    timelineView.refresh();
    RecentProjects::add(f);
    if (announce) statusBar.setMessage(tr(u8"保存しました"), 3000);
    if (! notCopied.isEmpty())   // この後アプリを終了することがあるので、読み終わるまで待つ
        Notice::warnAndWait(tr(u8"コピーできなかった音声ファイルがあります"),
            tr(u8"以下の音声ファイルを新しいフォルダへコピーできませんでした。\n元の場所のファイルを使い続けるので、元のファイルを消さないでください。\n\n")
            + Notice::list(notCopied));
    return true;
}

// ── 読み込み ────────────────────────────────────────────────────────

// 今の曲を片付ける (次の曲を開く / 作る前)。前の曲のトラックやクリップを指すものを、全て先に手放す
void MainComponent::closeProject()
{
    if (isPlaying) stopTransport();
    ++projectGeneration;             // 前の曲のために動いている処理は、これを見て止まる
    pendingPluginRestores.clear();
    audioEngine.clearPlayback();
    undoManager.clearUndoHistory();
    timelineView.clearClipboard();
    timelineView.clearSelectionsAfterExternalEdit();
    timelineView.setSelectionRange(0.0, 0.0, false);   // 範囲選択が残ると、Delete で新しい曲を削る
    pianoRollWindows.clear();
    pluginEditorWindows.clear();     // プラグイン本体より先に閉じる
    araHost.clear();
    audioEngine.getMasterChain().removeAll();
    fileRateCache.clear();           // 別の曲の同名のファイルや、差し替えられたファイルを持ち越さない
    srMismatchDismissedFor = 0.0;
}

bool MainComponent::loadProjectFrom(const juce::File& f, bool isRecovery)
{
    const auto failed = [&f]
    {
        Notice::warn(tr(u8"読み込み失敗"), tr(u8"プロジェクトを読み込めませんでした: ") + f.getFullPathName());
        return false;
    };
    // 今の曲を片付ける前に、読めるファイルか確かめる (読めない時に今の内容を失わないように)
    if (! ProjectManager::isReadable(f)) return failed();
    closeProject();

    std::vector<Marker> markers;
    std::vector<juce::String> missingFiles;
    double zoom = timelineView.getHorizontalZoom();
    missingPluginsAtLoad.clear();
    auto s = projectState(markers, zoom);
    s.missingFiles    = &missingFiles;
    s.missingPlugins  = &missingPluginsAtLoad;
    s.deferredPlugins = &pendingPluginRestores;   // VST3 は画面が出た後に作る (startPendingPluginRestores)
    if (audioEngine.getSampleRate() > 0) s.pluginSampleRate = audioEngine.getSampleRate();
    // 波形はクリップを作る前に読んでおく (合うものがあれば、音声を読み直さずに表示できる)
    trackManager.loadThumbnailCache(f.getSiblingFile("Cache").getChildFile("thumbnails.bin"), f.getSiblingFile("Audio"));
    if (! ProjectManager::load(f, s))
    {
        pendingPluginRestores.clear();
        return failed();
    }
    currentProjectFile = f;
    clearProjectDirty();
    araHost.loadArchives(araArchiveDirForLoad(f));   // ARA の編集データは、次の sync でプラグインへ渡る

    showLoadedProject(markers, zoom);
    if (! isRecovery)
    {
        RecentProjects::add(f);
        restartAutoSaveTimer();
        offerAutoSaveRecoveryIfNeeded(f);
    }
    applyProjectSampleRateToDevice();
    applyRecordingFormat();
    syncInputMonitorStateToEngine();   // 保存されていた I / R。前の曲の状態もここで消える
    scheduleWaveformRefresh();
    startPendingPluginRestores();      // 作る時のサンプリングレートが決まってから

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
    checkAudioSampleRateMismatch();
    updateSampleRateStatus();
    return true;
}

// 録音するファイルのビット深度と、ステータスバーの表示を曲に合わせる
void MainComponent::applyRecordingFormat()
{
    recordingMgr.setBitDepth(appSettings.projectBitDepth);
    statusBar.setSampleRate((int) appSettings.projectSampleRate);
    statusBar.setBitDepth(appSettings.projectBitDepth);
}

// 開いた曲の内容を、画面と再生へ渡す
void MainComponent::showLoadedProject(const std::vector<Marker>& markers, double pixelsPerBeat)
{
    // 再生
    audioEngine.setPosition(playPosition);
    playStartPos = playPosition;   // 停止で戻る位置 (RTZ の基準) も保存位置に合わせる
    audioEngine.setMetronomeBpm(bpm);
    audioEngine.setMetronomeBeatsPerBar(appSettings.meterNumerator);
    audioEngine.setLoopRange(loopStartSecs, loopEndSecs, loopActive);
    loopRefStart = loopStartSecs; loopRefEnd = loopEndSecs; loopRefActive = loopActive;
    audioEngine.setAppSettings(appSettings);
    audioEngine.setMasterGain(juce::Decibels::decibelsToGain(appSettings.masterGainDb, -100.0f));

    // ツールバー
    toolbar.setBpm(bpm);
    toolbar.setLoopActive(loopActive);
    toolbar.setCountInBars(appSettings.countInBars);
    toolbar.setPreRollSecs(appSettings.preRollSecs);
    syncSnapLabelToSettings();

    // タイムライン
    auto& ruler = timelineView.getRuler();
    timelineView.setBpm(bpm);
    timelineView.setMarkers(markers);
    timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
    timelineView.setAppSettings(appSettings);
    timelineView.setHorizontalZoom(pixelsPerBeat);
    ruler.setTimeRowVisible(appSettings.rulerTimeRowVisible);
    ruler.setBarsRowVisible(appSettings.rulerBarsRowVisible);
    showPlayhead(playPosition);

    // トラック欄。refresh() では作り直されないことがある: 読み込み中にトラックを足すたびに作られるが、
    // MIDI などの種類はその後に決まるので、最後のトラックだけ音声トラックの見た目のまま残る
    trackHeaderPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setLoudnessTargetLufs(appSettings.loudnessTargetLufs);
    trackHeaderPanel.setRulerHeight(ruler.getDesiredHeight());
    trackHeaderPanel.forceRebuild();

    // マスター
    masterPanel.setInsertSlotsVisible(appSettings.masterInsertSlotsVisible);
    masterPanel.setCollapsed(appSettings.masterPanelCollapsed);
    masterPanel.setGainDb(appSettings.masterGainDb);
    masterPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);

    // 開いている歌詞パッドの中身も替える (前の曲の歌詞のままだと、そこで入力した時に新しい曲の歌詞を上書きする)
    if (lyricsWindow)
        if (auto* v = lyricsWindow->getView())
            v->setTextSilently(juce::String::fromUTF8(appSettings.lyrics.c_str()));
    statusBar.setTrackCount(trackManager.getTrackCount());

    timelineView.refresh();
    audioEngine.preparePlayback(trackManager);
    syncClickTrackToEngine();   // CLICK トラックが無ければメトロノームは止まる
    timelineView.resized();
    resized();                  // トラック欄とマスターの幅は、INS の表示で変わる
}

void MainComponent::saveProject()
{
    if (currentProjectFile.existsAsFile()) saveProjectTo(currentProjectFile);
    else                                     saveProjectAs();
}

// ── 新規作成 / 開く / 別名で保存 / 閉じる確認 ──────────────────────
bool MainComponent::createNewProject(const juce::File& projectFile, double sampleRate, int bitDepth)
{
    for (auto* folder : { "Audio", "Cache" }) projectFile.getSiblingFile(folder).createDirectory();
    closeProject();
    while (trackManager.getTrackCount() > 0) trackManager.removeTrack(0);

    appSettings.projectSampleRate = sampleRate;
    appSettings.projectBitDepth   = bitDepth;
    audioEngine.setAppSettings(appSettings);
    applyProjectSampleRateToDevice();   // 機器が出せないレートなら、projectSampleRate は実際に動いているレートになる
    applyRecordingFormat();
    syncInputMonitorStateToEngine();    // 前の曲で返していた声を止める

    // 次に新規作成する時の初期値にする
    appPrefs.lastProjectSampleRate = appSettings.projectSampleRate;
    appPrefs.lastProjectBitDepth   = appSettings.projectBitDepth;
    appPrefs.save();

    // 空の曲を保存しておく (録音/取り込みは、このフォルダの下に入る)
    currentProjectFile = projectFile;
    if (! saveProjectTo(projectFile, /*announce=*/false)) return false;
    statusBar.setTrackCount(trackManager.getTrackCount());
    restartAutoSaveTimer();
    return true;
}

bool MainComponent::openExistingProject(const juce::File& projectFile)
{
    return loadProjectFrom(projectFile);
}

void MainComponent::saveProjectAs(std::function<void(bool)> onDone)
{
    fileChooser = std::make_unique<juce::FileChooser>(
        tr(u8"プロジェクトを保存"),
        currentProjectFile.existsAsFile()
            ? currentProjectFile.getParentDirectory()
            : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*" + ProjectManager::fileExtension());
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                              | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
        [this, onDone](const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f == juce::File()) { if (onDone) onDone(false); return; }
            if (!f.hasFileExtension(ProjectManager::fileExtension()))
                f = f.withFileExtension(ProjectManager::fileExtension());
            const bool ok = saveProjectTo(f);
            if (onDone) onDone(ok);
        });
}

void MainComponent::confirmCloseIfDirty(std::function<void()> onProceed)
{
    if (isRecording) stopTransport();   // 録音中のテイクを確定してから確認する (未保存扱いになる)
    if (!projectDirty) { if (onProceed) onProceed(); return; }

    const auto save = [safe = juce::Component::SafePointer<MainComponent>(this), onProceed]
    {
        if (safe == nullptr) return;
        const auto proceedIf = [onProceed](bool saved) { if (saved && onProceed) onProceed(); };
        if (safe->currentProjectFile.existsAsFile()) proceedIf(safe->saveProjectTo(safe->currentProjectFile));
        else                                         safe->saveProjectAs(proceedIf);   // まだファイルが無い曲
    };
    // 保存しない = メモリ上の変更だけを捨てる。バックアップは履歴として残す (本体は変えていないので、次に開いても復旧は聞かない)
    Notice::choose(Notice::Icon::QuestionIcon, tr(u8"変更を保存しますか?"),
                   tr(u8"このプロジェクトには未保存の変更があります。\n保存しますか?"),
                   { { tr(u8"保存"), save }, { tr(u8"保存しない"), onProceed }, { tr(u8"キャンセル"), {} } }, /*escape=*/ 2);
}

void MainComponent::openProject()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        tr(u8"プロジェクトを開く"),
        currentProjectFile.existsAsFile()
            ? currentProjectFile.getParentDirectory()
            : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        ProjectManager::openWildcard());
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f.existsAsFile()) loadProjectFrom(f);
        });
}
