// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MainComponent のプロジェクトファイル管理 (保存/読込/自動保存/フォルダ管理) 実装。
// MainComponent.cpp が肥大化したため分割。

#include "MainComponent.h"
#include "CallLater.h"
#include "Project/UnusedAudioFiles.h"
#include "Localisation.h"
#include "Project/RecentProjects.h"
#include "Project/BackupManager.h"
#include "Project/ProjectPlugins.h"
#include "VST/PluginChain.h"
#include "Audio/SampleRateCheck.h"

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

void MainComponent::performAutoSave()
{
    if (!projectDirty) return;
    if (isRecording)  return;   // 録音中の I/O は避ける
    if (appSettings.autoSaveIntervalMinutes <= 0) return;
    // 書き出し等の進捗ウィンドウ中は保存しない (書き出しスレッドが処理中のプラグイン / ARA の
    // 状態を同時に読み出すことになる)。終わるまで少し待って取り直す
    if (isModalTaskBusy())
    {
        juce::Component::SafePointer<MainComponent> sp(this);
        callLater(5000, [sp] { if (sp != nullptr) sp->performAutoSave(); });
        return;
    }

    // 遅延復元が残っていたら先に確定する (欠けたチェーンの保存 = プラグイン消失を防ぐ)
    flushPendingPluginRestores();

    // 保存用 State を一度だけ構築し、バックアップ保存と本体保存で共用する
    ProjectManager::State s;
    s.trackManager   = &trackManager;
    s.appSettings    = &appSettings;
    auto markers     = timelineView.getMarkers();
    s.markers        = const_cast<std::vector<Marker>*>(&markers);
    s.bpm            = &bpm;
    s.loopStartSecs  = &loopStartSecs;
    s.loopEndSecs    = &loopEndSecs;
    s.loopActive     = &loopActive;
    s.playheadSecs   = &playPosition;
    s.pluginManager  = &pluginManager;
    s.masterChain    = &audioEngine.getMasterChain();
    double autoPpb   = timelineView.getHorizontalZoom();
    s.pixelsPerBeat  = &autoPpb;

    // 1) 日時付きの世代バックアップを Backup/ に保存（本体保存より先に書く）。
    //    本体保存の途中でクラッシュした時だけ最新バックアップが本体より新しくなり、
    //    次回起動の復旧条件（最新バックアップ > 本体）を正しく満たすための順序。
    //    保存後に古い世代を maxBackups 個まで間引く。失敗は黙って次回再挑戦。
    bool savedAny = false;
    if (auto dir = getBackupDir(); dir != juce::File())
    {
        auto bak = BackupManager::datedFile(dir, backupBaseName(), juce::Time::getCurrentTime());
        if (ProjectManager::save(bak, s))
        {
            BackupManager::prune(dir, backupBaseName(), appSettings.maxBackups);
            savedAny = true;
        }
    }

    // 2) 保存済みプロジェクトなら本体ファイルも自動保存する。
    //    = 時間が来たら勝手に Cmd+S を押すのと同じ。保存し忘れによるデータ損失を防ぐ。
    //    バックアップ自体は消さず残す（クラッシュ時の保険）。未保存(Untitled)は
    //    実ファイルが無いのでバックアップのみ（Save As ダイアログは勝手に出さない）。
    bool failed = getBackupDir() != juce::File() && ! savedAny;
    if (currentProjectFile.existsAsFile())
    {
        // ARA の編集データ (Melodyne の修正等) も手動保存と同じく ARA/ へ書く。これを書かずに
        // 「保存済み」扱いにすると、閉じる時の確認が出ないまま編集が消える
        const bool savedProject = ProjectManager::save(currentProjectFile, s);
        const bool savedAra = savedProject
            && araHost.saveArchives(araArchiveDir(currentProjectFile));
        if (savedProject && savedAra)
            clearProjectDirty();
        savedAny = savedAny || savedProject;
        failed = ! (savedProject && savedAra);
    }

    // 自動保存の結果をステータスバーに通知 (手動保存の「保存しました」と同じ場所)
    if (failed)
        statusBar.setMessage(tr(u8"自動保存に失敗しました (ディスクの空き容量を確認してください)"), 8000);
    else if (savedAny)
        statusBar.setMessage(tr(u8"自動保存しました"), 3000);
}

void MainComponent::offerAutoSaveRecoveryIfNeeded(const juce::File& projectFile)
{
    // 最新の世代バックアップが本体ファイルより新しければ復旧を提案する。
    auto dir = getBackupDir();
    if (! BackupManager::shouldOfferRecovery(dir, backupBaseName(), projectFile))
        return;   // 本体が新しい / バックアップ無し = 提案しない。世代は履歴として残す（消さない）
    auto newest = BackupManager::newest(dir, backupBaseName());

    juce::AlertWindow::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::QuestionIcon)
            .withTitle(tr(u8"自動保存から復旧"))
            .withMessage(tr(u8"前回終了時に未保存の変更が見つかりました。\n自動保存ファイルから復旧しますか?"))
            .withButton(tr(u8"復旧"), 1)
            .withButton(tr(u8"破棄"), 0),
        [this, projectFile, newest](int result)
        {
            if (result == 1)
            {
                // 最新バックアップを読み込み、本体ファイルへ保存して確定する。
                // 本体が最新になるので再プロンプトは出ない。世代バックアップは履歴として残す。
                if (loadProjectFrom(newest, /*isRecovery=*/true))
                {
                    currentProjectFile = projectFile;
                    // ARA の編集データはバックアップ (Backup/ 内) の横には無いので、本来の
                    // プロジェクトの分を読み直す。読まずに保存すると、保存が「使っていない分」と
                    // みなして Melodyne 等の編集データを消してしまう
                    araHost.loadArchives(araArchiveDirForLoad(projectFile));
                    saveProjectTo(projectFile, /*announce=*/false);  // 復旧の内部保存は通知しない
                    restartAutoSaveTimer();
                }
            }
            else
            {
                // 破棄: 本体ファイルの内容を維持。再プロンプト防止に更新時刻だけ現在へ進める
                // （世代バックアップは消さず履歴として残す）。
                projectFile.setLastModificationTime(juce::Time::getCurrentTime());
            }
        });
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

void MainComponent::migrateAudioToProjectFolder(const juce::File& newProjectFile)
{
    auto newProjectDir = newProjectFile.getParentDirectory();
    auto newAudio = newProjectDir.getChildFile("Audio");
    newAudio.createDirectory();
    newProjectDir.getChildFile("Cache").createDirectory();

    // 録音/再生を停止して読み込みハンドルを解放
    bool wasPlaying = isPlaying;
    if (wasPlaying) stopTransport();
    audioEngine.clearPlayback();

    // 元ファイル → コピー先。同じ音声を使うクリップが多くても、コピーと中身の比較は 1 回だけ
    std::map<juce::String, juce::File> copied;
    juce::StringArray failed;
    auto migrateFile = [&](const juce::File& src) -> juce::File
    {
        // 既に新プロジェクトの Audio フォルダ内、または見つからないファイルはそのまま。
        // (「プロジェクトフォルダ配下」で見ると、1 つ上のフォルダへ別名で保存した時に元のプロジェクトの
        //  フォルダの中を指し続け、元のフォルダを消すと音声が無くなる)
        if (src == juce::File() || ! src.existsAsFile() || src.isAChildOf(newAudio)) return src;
        if (auto it = copied.find(src.getFullPathName()); it != copied.end()) return it->second;

        auto dest = newAudio.getChildFile(src.getFileName());
        // 同名ファイルが既にあれば連番をふる
        for (int i = 1; dest.existsAsFile()
                        && (dest.getSize() != src.getSize() || ! dest.hasIdenticalContentTo(src)); ++i)
            dest = newAudio.getChildFile(src.getFileNameWithoutExtension()
                                         + "_" + juce::String(i) + src.getFileExtension());

        if (! dest.existsAsFile()
            && (! src.copyFileTo(dest) || dest.getSize() != src.getSize()))
        {
            // コピーできなければ元の場所のファイルを使い続ける (無いファイルを指して無音になるのを防ぐ)
            dest.deleteFile();
            failed.add(src.getFileName());
            dest = src;
        }
        copied[src.getFullPathName()] = dest;
        return dest;
    };

    auto migrate = [&](AudioClip* clip)
    {
        const auto src = clip->getFile();
        // キー変更の元ファイルも一緒に運ぶ (新しいフォルダでも「元の音程」に戻せるように)
        double semitones = 0.0;
        migrateFile(TimelineView::findPitchOriginal(src, semitones));

        auto st = clip->getStretch();
        if (const auto dest = migrateFile(src); dest != src) clip->setFile(dest);
        if (st.isActive())
        {
            st.source = migrateFile(st.source);   // タイムストレッチの元ファイル
            clip->setStretch(st);
        }
    };

    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        for (int li = 0; li < track->getLaneCount(); ++li)
        {
            auto* lane = track->getLane(li);
            if (!lane) continue;
            for (auto& cp : lane->clips)
                if (cp) migrate(cp.get());
        }
    }

    if (! failed.isEmpty())
    {
        const int more = failed.size() - 10;
        if (more > 0) failed.removeRange(10, more);
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"コピーできなかった音声ファイルがあります"))
            .withMessage(tr(u8"以下の音声ファイルを新しいフォルダへコピーできませんでした。\n元の場所のファイルを使い続けるので、元のファイルを消さないでください。\n\n")
                         + failed.joinIntoString("\n")
                         + (more > 0 ? "\n... +" + juce::String(more) : juce::String()))
            .withButton("OK", 0), nullptr);
    }
}

// ── 保存 ────────────────────────────────────────────────────────────
bool MainComponent::saveProjectTo(const juce::File& f, bool announce)
{
    // 遅延復元が残っていたら先に確定する (欠けたチェーンを保存するとプラグインが消えるため)
    flushPendingPluginRestores();
    // 保存先が現在のプロジェクトと異なる場合は、Audio/Cache を新フォルダへ移行。
    // 同じ保存先でも、プロジェクトの Audio フォルダの外を指すクリップがあれば同じく取り込む
    // (別名で保存して別フォルダへ移った後に Undo すると、クリップが前のフォルダのファイルに戻る。
    //  そのまま保存すると前のフォルダを消した時に音声が無くなるため)
    auto pointsOutside = [dir = f.getParentDirectory().getChildFile("Audio")](const juce::File& af)
    { return af != juce::File() && af.existsAsFile() && ! af.isAChildOf(dir); };
    bool outside = false;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        outside = pointsOutside(c.getFile())
                  || (c.getStretch().isActive() && pointsOutside(c.getStretch().source));
        return ! outside;
    });
    const bool migrated = (currentProjectFile != f) || outside;
    if (outside) araHost.prepareForFileMove();   // Melodyne 等の編集を、移した先のファイルへ引き継ぐ
    if (migrated)
        migrateAudioToProjectFolder(f);

    ProjectManager::State s;
    s.trackManager   = &trackManager;
    s.appSettings    = &appSettings;
    auto markers     = timelineView.getMarkers();
    s.markers        = const_cast<std::vector<Marker>*>(&markers);
    s.bpm            = &bpm;
    s.loopStartSecs  = &loopStartSecs;
    s.loopEndSecs    = &loopEndSecs;
    s.loopActive     = &loopActive;
    s.playheadSecs   = &playPosition;
    s.pluginManager  = &pluginManager;
    s.masterChain    = &audioEngine.getMasterChain();
    double currentPpb = timelineView.getHorizontalZoom();
    s.pixelsPerBeat  = &currentPpb;
    if (!ProjectManager::save(f, s))
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"保存失敗"))
            .withMessage(tr(u8"プロジェクトの保存に失敗しました: ") + f.getFullPathName())
            .withButton("OK", 0), nullptr);
        return false;
    }
    currentProjectFile = f;
    clearProjectDirty();
    // ARA の編集データ (Melodyne の修正等) を ARA/ フォルダへ保存
    if (! araHost.saveArchives(araArchiveDir(f)))
        statusBar.setMessage(tr(u8"ARA の編集データの保存に失敗しました"), 5000);
    // 世代バックアップは履歴として残す（手動保存で本体の更新時刻が最新になるため、
    // 次回起動の復旧プロンプトは出ない）。
    // 波形ディスクキャッシュを保存 → 次回読み込み時に WAV デコードをスキップできる。
    trackManager.saveThumbnailCache(getProjectCacheFolder().getChildFile("thumbnails.bin"),
                                    getProjectAudioFolder());
    // 通常の Save では preparePlayback を呼ばない（重い再準備で音が一瞬途切れる）。
    // migrate で clearPlayback された場合のみ再準備する。
    if (migrated)
        audioEngine.preparePlayback(trackManager);
    timelineView.refresh();
    RecentProjects::add(f);
    // 保存できたことが分かるようステータスバーに通知 (波形読み込み完了と同じ場所)。
    // 明示保存 (Cmd+S / 別名で保存 / 閉じる確認の「保存」) のときだけ出す。
    if (announce)
        statusBar.setMessage(tr(u8"保存しました"), 3000);
    return true;
}

// ── 読み込み ────────────────────────────────────────────────────────
bool MainComponent::loadProjectFrom(const juce::File& f, bool isRecovery)
{
    // 今のプロジェクトを片付ける前に、読めるファイルか確かめる (読めない時に今の内容を失わないように)
    if (! ProjectManager::isReadable(f))
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"読み込み失敗"))
            .withMessage(tr(u8"プロジェクトを読み込めませんでした: ") + f.getFullPathName())
            .withButton("OK", 0), nullptr);
        return false;
    }
    if (isPlaying) stopTransport();
    // 前プロジェクトの遅延復元が残っていたら破棄する (旧 Track* / 旧マスターチェーン向けの
    // ジョブを新プロジェクトへ適用しないため。ここで破棄すればスケジュール済みの
    // processNextPendingPluginRestore は空振りして安全に止まる)
    pendingPluginRestores.clear();
    ++projectGeneration;
    audioEngine.clearPlayback();
    // 別プロジェクトの読み込みは既存クリップ/トラックを全破棄するため、それらを指す Undo 履歴を
    // 破棄する (旧クリップへのダングリング = use-after-free を防ぐ。オーディオ/MIDI 両方に有効)。
    undoManager.clearUndoHistory();
    // クリップボードも旧プロジェクトのトラック/音声 (別フォルダ)/ARA 状態を指すので捨てる
    timelineView.clearClipboard();
    // クリップ/範囲の選択も旧プロジェクトのもの (範囲選択が残ると Delete で新しい曲を削る)
    timelineView.clearSelectionsAfterExternalEdit();
    timelineView.setSelectionRange(0.0, 0.0, false);
    // ピアノロールは旧プロジェクトの MidiClip を参照で持つ (読み込みで破棄される) ので閉じる
    pianoRollWindows.clear();
    pluginEditorWindows.clear();   // 既存プラグインエディタを閉じる（古い Plugin が破棄される前に）
    araHost.clear();               // 旧プロジェクトの ARA (編集データ/インスタンス) を破棄
    // 既存マスターチェーンをクリア（新規読み込み前に古いプラグインを破棄）
    audioEngine.getMasterChain().removeAll();

    ProjectManager::State s;
    s.trackManager   = &trackManager;
    s.appSettings    = &appSettings;
    std::vector<Marker> markers;
    s.markers        = &markers;
    s.bpm            = &bpm;
    s.loopStartSecs  = &loopStartSecs;
    s.loopEndSecs    = &loopEndSecs;
    s.loopActive     = &loopActive;
    s.playheadSecs   = &playPosition;
    s.pluginManager  = &pluginManager;
    s.pluginSampleRate = audioEngine.getSampleRate() > 0 ? audioEngine.getSampleRate() : 48000.0;
    s.pluginBlockSize  = 512;
    s.masterChain    = &audioEngine.getMasterChain();
    double loadedPpb = timelineView.getHorizontalZoom();
    s.pixelsPerBeat  = &loadedPpb;
    std::vector<juce::String> missingFiles;
    s.missingFiles   = &missingFiles;
    missingPluginsAtLoad.clear();
    s.missingPlugins = &missingPluginsAtLoad;
    // VST3 は load 内で生成せず遅延復元へ (UI 表示後に startPendingPluginRestores で生成)
    s.deferredPlugins = &pendingPluginRestores;
    // クリップ生成前に波形ディスクキャッシュを読み込む。各クリップの setSource が
    // キャッシュヒットすれば WAV デコードを省略でき、波形表示が爆速になる。
    trackManager.loadThumbnailCache(
        f.getParentDirectory().getChildFile("Cache").getChildFile("thumbnails.bin"),
        f.getParentDirectory().getChildFile("Audio"));
    if (!ProjectManager::load(f, s))
    {
        pendingPluginRestores.clear();   // 途中まで積まれた遅延復元は破棄
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"読み込み失敗"))
            .withMessage(tr(u8"プロジェクトを読み込めませんでした: ") + f.getFullPathName())
            .withButton("OK", 0), nullptr);
        return false;
    }
    currentProjectFile = f;
    clearProjectDirty();
    // ARA の編集データ (Melodyne の修正等) は次の sync でドキュメントを作る時に流し込む
    araHost.loadArchives(araArchiveDirForLoad(f));

    // UI と AudioEngine に反映
    toolbar.setBpm(bpm);
    timelineView.setBpm(bpm);
    timelineView.setMarkers(markers);
    timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);  // 保存されるのはルーラー(ループ)範囲
    timelineView.setAppSettings(appSettings);
    timelineView.setPlayheadPosition(playPosition);
    timelineView.setHorizontalZoom(loadedPpb);  // 保存されていたタイムライン横ズームを復元
    audioEngine.setPosition(playPosition);
    playStartPos = playPosition;   // 停止で戻る位置 (RTZ の基準) も保存位置に合わせる
    {
        int bar1 = 1, beat1 = 1;
        appSettings.barAndBeatAtTime(playPosition, bar1, beat1);
        toolbar.setTimePosition(playPosition, bar1, beat1);   // 時刻表示も保存位置に
    }
    propagatePlayheadToPianoRolls(playPosition);
    audioEngine.setMetronomeBpm(bpm);
    audioEngine.setMetronomeBeatsPerBar(appSettings.meterNumerator);
    audioEngine.setLoopRange(loopStartSecs, loopEndSecs, loopActive);
    loopRefStart = loopStartSecs; loopRefEnd = loopEndSecs; loopRefActive = loopActive;
    audioEngine.setAppSettings(appSettings);
    toolbar.setLoopActive(loopActive);
    toolbar.setCountInBars(appSettings.countInBars);
    toolbar.setPreRollSecs(appSettings.preRollSecs);
    // GRID 表示も復元した snapMode に同期 (スナップは効くのに表示が Off のままになるのを防ぐ)
    syncSnapLabelToSettings();
    // forceRebuild (通常の refresh ではない): 読み込み中は addTrack ごとに onChanged→refresh が
    // 走るが、種別フラグ (isMidiTrack 等) は addTrack の後に設定されるため、最後に追加された
    // トラックだけフラグ未設定のビュー (音声レイアウト) になる (MIDI トラックに I/In:/TList が
    // 出る不具合)。全フラグ確定後にここで作り直す。fast-path はトラック集合不変で素通りするため通らない
    trackHeaderPanel.forceRebuild();
    timelineView.refresh();
    audioEngine.preparePlayback(trackManager);
    // 開いている歌詞パッドを読み込んだプロジェクトの歌詞へ差し替える (旧プロジェクトの歌詞を
    // 表示したままだと、そこで入力した時に新しいプロジェクトの歌詞が上書きされる)
    if (lyricsWindow)
        if (auto* v = lyricsWindow->getView())
            v->setTextSilently(juce::String::fromUTF8(appSettings.lyrics.c_str()));
    // 読み込んだ CLICK トラックの状態をメトロノームへ反映 (無ければ停止)
    syncClickTrackToEngine();
    statusBar.setTrackCount(trackManager.getTrackCount());
    // 読み込んだ insertSlotsVisible 状態に合わせてヘッダ幅を再計算
    resized();
    // マスターINSスロット表示状態 / 折りたたみ状態 / 時刻行・小節行表示も復元
    masterPanel.setInsertSlotsVisible(appSettings.masterInsertSlotsVisible);
    masterPanel.setCollapsed(appSettings.masterPanelCollapsed);
    masterPanel.setGainDb(appSettings.masterGainDb);
    audioEngine.setMasterGain(juce::Decibels::decibelsToGain(appSettings.masterGainDb, -100.0f));
    masterPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setLoudnessTargetLufs(appSettings.loudnessTargetLufs);
    timelineView.getRuler().setTimeRowVisible(appSettings.rulerTimeRowVisible);
    timelineView.getRuler().setBarsRowVisible(appSettings.rulerBarsRowVisible);
    trackHeaderPanel.setRulerHeight(timelineView.getRuler().getDesiredHeight());
    timelineView.resized();
    resized();
    if (!isRecovery)
    {
        RecentProjects::add(f);
        // 自動保存の間隔がプロジェクトごとに違う場合があるので再起動
        restartAutoSaveTimer();
        // 復旧候補があれば確認ダイアログ
        offerAutoSaveRecoveryIfNeeded(f);
    }
    // オーディオデバイスをプロジェクトのサンプリングレートに追従させる
    applyProjectSampleRateToDevice();
    // 録音 WAV のビット深度もプロジェクトに合わせる
    recordingMgr.setBitDepth(appSettings.projectBitDepth);
    // ステータスバー表示もプロジェクト設定に追従
    statusBar.setSampleRate((int) appSettings.projectSampleRate);
    statusBar.setBitDepth(appSettings.projectBitDepth);
    // 保存されていた I (入力モニター) / R (録音待機) をエンジンへ。前の曲の状態もここで消える
    syncInputMonitorStateToEngine();
    // AudioThumbnail の非同期ロード完了を待って波形を再描画。
    // デコードが走った場合は updateWaveformLoadingStatus() の完了時にディスクキャッシュへ保存する。
    scheduleWaveformRefresh();

    // VST3 プラグインの遅延復元を開始 (UI が出た後にメッセージスレッドで 1 件ずつ生成)。
    // applyProjectSampleRateToDevice() の後なので、生成 SR は確定した実デバイス SR に一致する
    startPendingPluginRestores();
    if (pendingPluginRestores.empty()) showMissingPluginsIfAny();   // 遅延復元があれば終わってから

    // 欠損ファイルがあれば警告ダイアログ (最大 10 件まで列挙)
    if (!missingFiles.empty())
    {
        juce::String list;
        const int maxShow = juce::jmin((int) missingFiles.size(), 10);
        for (int i = 0; i < maxShow; ++i)
            list << "  • " << missingFiles[(size_t) i] << "\n";
        if ((int) missingFiles.size() > maxShow)
            list << tr(u8"  ... ほか ") << juce::String((int) missingFiles.size() - maxShow) << tr(u8" 件\n");
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"欠損ファイル"))
            .withMessage(tr(u8"以下の音声ファイルが見つかりませんでした。\n"
                            u8"クリップは表示されますが音は出ません。\n"
                            u8"ファイルを <プロジェクト>/Audio/ に戻すと自動的に復活します。\n\n")
                         + list)
            .withButton("OK", 0), nullptr);
    }

    // 音声ファイルと機器のサンプリングレートが合わなければ警告 (変換はユーザーが選んだ時のみ)
    fileRateCache.clear();   // 別プロジェクトの同名パスや差し替えられたファイルを持ち越さない
    srMismatchDismissedFor = 0.0;
    checkAudioSampleRateMismatch();
    updateSampleRateStatus();
    return true;
}

// ── 音声ファイルと機器のサンプリングレートの照合 ─────────────────────────
// 再生/書き出しは音声ファイルを機器のレートでそのまま読むため、レートが違うと音程が変わり
// ブロックごとの不連続 (バリバリ音) が出る。機器を音声に合わせられなかった時 (機器の設定が
// 変わった・別の機器に替えた等) に警告し、変換はユーザーが選んだ時だけ行う。

std::vector<double> MainComponent::scanProjectAudioRates(std::map<juce::String, double>* fileRatesOut)
{
    // ステータスバー表示のため毎秒呼ばれるので、存在するファイルのレートは fileRateCache に覚える
    // (存在しないファイルは覚えない = 後から Audio/ に戻されたら次の照合で拾う)
    std::map<juce::String, double> cache;
    std::vector<double> rates;
    auto& fmt = trackManager.getFormatManager();
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        const auto path = c.getFile().getFullPathName();
        auto it = cache.find(path);
        if (it == cache.end())
        {
            double sr = 0.0;
            if (auto known = fileRateCache.find(path); known != fileRateCache.end())
                sr = known->second;
            else if (c.getFile().existsAsFile())
            {
                if (std::unique_ptr<juce::AudioFormatReader> r { fmt.createReaderFor(c.getFile()) })
                    sr = juce::jmax(0.0, r->sampleRate);
                fileRateCache[path] = sr;   // 読めない形式も 0 で覚えて毎秒開き直さない
            }
            it = cache.emplace(path, sr).first;
        }
        rates.push_back(it->second);
        return true;
    });
    if (fileRatesOut) *fileRatesOut = std::move(cache);
    return rates;
}

void MainComponent::checkAudioSampleRateMismatch()
{
    if (srMismatchPromptOpen) return;
    const double deviceSr = appSettings.projectSampleRate;   // applyProjectSampleRateToDevice で実機器レートに確定済み
    if (deviceSr <= 0.0) return;
    if (srMismatchDismissedFor > 0.0 && ! SampleRateCheck::differs(srMismatchDismissedFor, deviceSr)) return;

    const auto rates = scanProjectAudioRates();
    const auto bad = SampleRateCheck::mismatchedRates(rates, deviceSr);
    if (bad.empty()) return;
    const double fileSr = SampleRateCheck::dominantRate(rates);   // 機器を合わせる先 (手順に出す値)

    auto hz = [](double r) { return juce::String((int) std::llround(r)) + " Hz"; };
    juce::StringArray badList;
    for (double r : bad) badList.add(hz(r));

    // 直し方は OS と接続方式で操作場所が違うので出し分け、設定画面を開くボタンを付ける
    enum class Fix { WindowsSound, AsioPanel, MacAudioMidi, Manual };
    Fix fix = Fix::Manual;
   #if JUCE_WINDOWS
    {
        auto* dev = audioEngine.getDeviceManager().getCurrentAudioDevice();
        if (audioEngine.getDeviceManager().getCurrentAudioDeviceType() == "ASIO")
            fix = (dev != nullptr && dev->hasControlPanel()) ? Fix::AsioPanel : Fix::Manual;
        else
            fix = Fix::WindowsSound;
    }
   #elif JUCE_MAC
    fix = Fix::MacAudioMidi;
   #endif

    juce::String steps, openLabel;
    switch (fix)
    {
        case Fix::WindowsSound:
            steps = tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                       u8"1. 「サウンド設定を開く」を押す\n"
                       u8"2. 「再生」タブでお使いの機器を選び、「プロパティ」→「詳細」→「既定の形式」を {TARGET} にする\n"
                       u8"3. 「録音」タブのマイク (オーディオインターフェース) も同じように {TARGET} にする\n"
                       u8"4. Utawave を再起動して、このプロジェクトを開き直す\n\n");
            openLabel = tr(u8"サウンド設定を開く");
            break;
        case Fix::AsioPanel:
            steps = tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                       u8"1. 「機器の設定を開く」を押す (機器付属の設定画面が開きます)\n"
                       u8"2. サンプリングレートを {TARGET} にして、設定画面を閉じる\n"
                       u8"3. まだこの案内が出る場合は、Utawave を再起動して、このプロジェクトを開き直す\n\n");
            openLabel = tr(u8"機器の設定を開く");
            break;
        case Fix::MacAudioMidi:
            steps = tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                       u8"1. 「Audio MIDI 設定を開く」を押す\n"
                       u8"2. 左の一覧でお使いの機器を選び、「フォーマット」を {TARGET} にする (マイクとスピーカー/ヘッドホンの両方)\n"
                       u8"3. Utawave を再起動して、このプロジェクトを開き直す\n\n");
            openLabel = tr(u8"Audio MIDI 設定を開く");
            break;
        case Fix::Manual:
            steps = tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                       u8"1. 機器付属の設定画面で、サンプリングレートを {TARGET} にする\n"
                       u8"2. Utawave を再起動して、このプロジェクトを開き直す\n\n");
            break;
    }

    const juce::String msg = (tr(u8"このプロジェクトの音声ファイル ({FILE}) と、オーディオ機器の設定 ({DEV}) のサンプリングレートが一致していません。"
                                 u8"このまま再生・書き出しすると、音程が変わり「バリバリ」というノイズが出ます。\n\n")
                              + steps
                              + tr(u8"「{DEV} に変換」を選ぶと、音声ファイルを {DEV} に変換したコピーを作り、プロジェクトをそちらに切り替えます。"
                                   u8"元のファイルは削除されず、取り消し (Undo) もできます。"))
                                 .replace("{FILE}", badList.joinIntoString(", "))
                                 .replace("{TARGET}", hz(fileSr))
                                 .replace("{DEV}", hz(deviceSr));

    auto opts = juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle(tr(u8"サンプリングレートが一致していません"))
        .withMessage(msg);
    if (openLabel.isNotEmpty()) opts = opts.withButton(openLabel, 2);
    opts = opts.withButton(tr(u8"{DEV} に変換").replace("{DEV}", hz(deviceSr)), 1)
               .withButton(tr(u8"変換しない"), 0);

    srMismatchPromptOpen = true;
    juce::AlertWindow::showAsync(opts,
        [safe = juce::Component::SafePointer<MainComponent>(this), deviceSr, fix](int result)
        {
            auto* self = safe.getComponent();
            if (self == nullptr) return;
            self->srMismatchPromptOpen = false;
            if (result == 2)
            {
                if (fix == Fix::AsioPanel)
                {
                    // ASIO は設定画面を閉じた時点でレートが変わっていることが多いので、その場で照合し直す
                    if (auto* dev = self->audioEngine.getDeviceManager().getCurrentAudioDevice())
                        dev->showControlPanel();
                    if (auto* again = safe.getComponent())
                    {
                        again->applyProjectSampleRateToDevice();
                        again->checkAudioSampleRateMismatch();
                    }
                }
                else
                {
                    self->openOsSoundSettings();
                }
                return;
            }
            // 機器のレートが待っている間に変わっていたら変換しない (次の照合でまた聞く)
            if (result == 1 && ! SampleRateCheck::differs(deviceSr, self->appSettings.projectSampleRate))
                self->convertProjectAudioToSampleRate(deviceSr);
            else
                self->srMismatchDismissedFor = deviceSr;
        });
}

void MainComponent::updateSampleRateStatus()
{
    double deviceSr = 0.0;
    if (auto* dev = audioEngine.getDeviceManager().getCurrentAudioDevice())
        deviceSr = dev->getCurrentSampleRate();
    if (deviceSr <= 0.0) deviceSr = appSettings.projectSampleRate;
    statusBar.setSampleRates(deviceSr, SampleRateCheck::mismatchedRates(scanProjectAudioRates(), deviceSr));
}

void MainComponent::openOsSoundSettings()
{
   #if JUCE_WINDOWS
    // 「再生」「録音」タブから既定の形式 (サンプリングレート) を変えられる従来のサウンド画面
    juce::File::getSpecialLocation(juce::File::windowsSystemDirectory)
        .getChildFile("control.exe").startAsProcess("mmsys.cpl");
   #elif JUCE_MAC
    for (auto path : { "/System/Applications/Utilities/Audio MIDI Setup.app",
                       "/Applications/Utilities/Audio MIDI Setup.app" })
    {
        juce::File app(path);
        if (app.exists()) { app.startAsProcess(); return; }
    }
   #endif
}

void MainComponent::convertProjectAudioToSampleRate(double targetSr)
{
    if (targetSr <= 0.0) return;
    if (isRecording) return;
    if (isPlaying) stopTransport();

    std::map<juce::String, double> fileRates;
    scanProjectAudioRates(&fileRates);
    // 変換するファイル。キー変更したファイルは元の音のファイルも一緒に変換し、名前の対応 (<元>_pitch±N) を保つ。
    // 対応が切れると、後からキーを変え直した時に「変更済みの音」をさらに変えることになり、元の音にも戻せない
    struct Source
    {
        juce::File file;
        juce::File original;          // キー変更したファイルなら、元の音のファイル (無ければ空)
        bool usedByClip = true;       // false = 元の音を残すためだけに変換する (できなくても知らせない)
    };
    std::vector<Source> sources;
    std::set<juce::String> planned;
    auto& formats = trackManager.getFormatManager();
    const auto needsConversion = [&](const juce::File& f)
    {
        if (! f.existsAsFile()) return false;
        std::unique_ptr<juce::AudioFormatReader> r { formats.createReaderFor(f) };
        return r != nullptr && r->sampleRate > 0.0 && SampleRateCheck::differs(r->sampleRate, targetSr);
    };
    const auto plan = [&](const juce::File& f, bool usedByClip)
    {
        double semitones = 0.0;
        auto original = TimelineView::findPitchOriginal(f, semitones);
        if (original == f || ! needsConversion(original)) original = juce::File();
        if (original != juce::File() && planned.insert(original.getFullPathName()).second)
            sources.push_back({ original, {}, fileRates.count(original.getFullPathName()) != 0 });
        if (planned.insert(f.getFullPathName()).second)
            sources.push_back({ f, original, usedByClip });
    };
    for (auto& [path, sr] : fileRates)
        if (sr > 0.0 && SampleRateCheck::differs(sr, targetSr)) plan(juce::File(path), true);
    if (sources.empty()) return;
    // 伸縮したクリップの元の音も変換する (倍率を変え直した時に、また元のレートの音が作られないように)
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        if (const auto& st = c.getStretch(); st.isActive() && planned.count(st.source.getFullPathName()) == 0
                                             && needsConversion(st.source))
            plan(st.source, false);
        return true;
    });

    // 変換 (I/O のみ) はバックグラウンド。クリップの差し替えはメッセージスレッドで 1 Undo にまとめる
    struct ConvertTask : juce::ThreadWithProgressWindow
    {
        MainComponent& mc;
        std::vector<Source> srcs;
        double target;
        std::map<juce::String, juce::File> done;   // 元パス → 変換後
        juce::StringArray failed;
        ConvertTask(MainComponent& m, std::vector<Source> s, double t)
            : juce::ThreadWithProgressWindow(tr(u8"サンプリングレートを変換中..."), true, true, -1)   /* 途中で強制終了しない (書き出しと同じ) */,
              mc(m), srcs(std::move(s)), target(t) {}
        void run() override
        {
            const auto audioDir = mc.getProjectAudioFolder();
            const int n = (int) srcs.size();
            for (int i = 0; i < n && ! threadShouldExit(); ++i)
            {
                const auto& src = srcs[(size_t) i].file;
                const auto& original = srcs[(size_t) i].original;
                const bool report = srcs[(size_t) i].usedByClip;
                setStatusMessage(tr(u8"変換中: ") + src.getFileName()
                                 + " (" + juce::String(i + 1) + "/" + juce::String(n) + ")");
                auto r = mc.fileImporter.importFile(src, target, mc.appSettings.resampleOutputBits,
                    [this, i, n](double p)
                    {
                        setProgress((i + juce::jlimit(0.0, 1.0, p)) / (double) n);
                        return ! threadShouldExit();
                    });
                if (! r.success || ! r.wasResampled || ! r.file.existsAsFile())
                {
                    if (! r.cancelled && report) failed.add(src.getFileName());
                    continue;
                }
                const auto stem = src.getFileNameWithoutExtension();
                auto name = stem + "_" + juce::String((int) std::llround(target)) + "Hz.wav";
                // キー変更したファイルは、変換後の元の音の名前に「_pitch±N」を付ける
                if (auto o = done.find(original.getFullPathName()); original != juce::File() && o != done.end())
                    name = o->second.getFileNameWithoutExtension()
                           + stem.substring(stem.lastIndexOf("_pitch")) + ".wav";
                auto dest = audioDir.getChildFile(juce::File::createLegalFileName(name));
                if (dest.existsAsFile()) dest = dest.getNonexistentSibling();
                if (r.file.moveFileTo(dest) || (r.file.copyFileTo(dest) && r.file.deleteFile()))
                    done[src.getFullPathName()] = dest;
                else if (report)
                    failed.add(src.getFileName());
            }
        }
    };

    ConvertTask task(*this, sources, targetSr);
    const ModalTaskGuard busy;
    const bool completed = task.runThread();
    if (! completed)
    {
        // キャンセル: 途中まで作ったファイルは使わずに片付け、プロジェクトは変えない
        for (auto& [path, f] : task.done) f.deleteFile();
        return;
    }

    const int changed = timelineView.replaceClipFilesUndoable(task.done, tr(u8"サンプリングレートを変換"));
    audioEngine.invalidatePlayback();
    scheduleWaveformRefresh();
    if (changed > 0)
        statusBar.setMessage(tr(u8"音声を {DEV} に変換しました (元のファイルは残っています)")
                                 .replace("{DEV}", juce::String((int) std::llround(targetSr)) + " Hz"), 6000);

    if (! task.failed.isEmpty())
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"変換できなかったファイル"))
            .withMessage(tr(u8"以下のファイルは変換できませんでした。\n\n") + task.failed.joinIntoString("\n"))
            .withButton("OK", 0), nullptr);
}

// ── プラグインの遅延復元 ─────────────────────────────────────────────
// VST3 の実生成 (createPluginInstance) はプラグインごとに数百 ms〜数秒かかるため、
// loadProjectFrom は生成せずに pendingPluginRestores へ積み、UI 表示後にメッセージスレッドで
// 1 件ずつ生成する (プロジェクトを開く体感を最速にする)。生成中はステータスバーに進捗を出す。
// 保存/書き出しの前には flushPendingPluginRestores() で残りを同期確定する (欠けたチェーンを
// 保存/バウンスしてしまうデータ損失の防止)。内蔵エフェクトは load 内で即時復元済み。

void MainComponent::applyPendingPluginRestore(const ProjectManager::DeferredPlugin& d)
{
    // 挿入先チェーンを解決。トラックが復元前に削除されていたら安全にスキップする
    // (d.track は生ポインタだが、参照せずポインタ一致だけを見るので dangling でも安全)
    PluginChain* chain = nullptr;
    if (d.track == nullptr)                 chain = &audioEngine.getMasterChain();
    else if (trackStillExists(d.track))     chain = &d.track->getPluginChain();
    if (chain == nullptr || d.xml == nullptr) return;

    // 保存データを先にスロットへ預け、作れたら置き換える。作れなければそのまま残る (保存時に書き戻す)。
    // プラグインは作成中に自分の案内画面 (認証など) を出すことがあり、その間も自動保存や曲の切り替えが動く。
    // 先に預けておけば、その途中で保存しても抜けない
    ++chainRestoreQuiet;   // 開いた直後の状態なので未保存の変更扱いにしない (対の減算は、枠の作り直しの後に届く)
    juce::Component::SafePointer<MainComponent> safe(this);
    const auto endQuiet = [safe] { juce::MessageManager::callAsync([safe] { if (safe != nullptr) --safe->chainRestoreQuiet; }); };
    // 復元を待つ間にそのスロットへ別のプラグインが来ていたら、置き換えずに次の空きへ入れる
    const int  slot       = chain->firstFreeSlotFrom(d.slotIndex);
    const auto generation = projectGeneration;
    chain->setMissingPlugin(slot, *d.xml);

    const double sr = audioEngine.getSampleRate() > 0 ? audioEngine.getSampleRate() : 48000.0;
    ++pluginsBeingMade;
    auto instance = ProjectPlugins::create(pluginManager, d.id, d.name, d.stateB64, sr, 512);
    if (safe == nullptr) return;
    --pluginsBeingMade;
    // 作っている間に、別の曲へ移った / トラックが消えた / その枠を使われた → 入れない
    const bool stillWanted = generation == projectGeneration && (d.track == nullptr || trackStillExists(d.track))
                             && chain->getMissingPlugin(slot) != nullptr;
    if (stillWanted && instance != nullptr)
    {
        chain->put(slot, { std::move(instance), d.bypassed, d.stateB64 });
    }
    else if (stillWanted)
        missingPluginsAtLoad.push_back({ d.track != nullptr ? d.track->getName() : juce::String(), d.name });
    endQuiet();
}

void MainComponent::startPendingPluginRestores()
{
    pendingPluginRestoreTotal = (int) pendingPluginRestores.size();
    if (pendingPluginRestoreTotal == 0) return;
    // 進捗メッセージは次の更新で上書きされる。重いプラグイン 1 つの生成中も
    // 消えないよう余裕を持った表示時間にする (0 は即時消滅)
    statusBar.setMessage(tr(u8"プラグインを読み込み中… ")
                         + "0/" + juce::String(pendingPluginRestoreTotal), 10000);
    // callAsync だと初回ペイント前に重い生成が始まりうるため、少し遅らせて
    // 「タイムラインが即表示 → プラグインが後から入る」体感を確実にする
    juce::Component::SafePointer<MainComponent> safe(this);
    callLater(100, [safe]
    {
        if (safe.getComponent() != nullptr) safe->processNextPendingPluginRestore();
    });
}

void MainComponent::processNextPendingPluginRestore()
{
    if (pendingPluginRestores.empty()) return;   // flush 済み / プロジェクト遷移済み
    auto d = std::move(pendingPluginRestores.front());
    pendingPluginRestores.erase(pendingPluginRestores.begin());
    const auto generation = projectGeneration;
    juce::Component::SafePointer<MainComponent> safe(this);
    applyPendingPluginRestore(d);
    if (safe == nullptr || generation != projectGeneration) return;   // 作っている間に別の曲へ移った

    if (pendingPluginRestores.empty())
    {
        statusBar.setMessage(tr(u8"プラグインの読み込みが完了しました"), 3000);
        audioEngine.invalidatePlayback();   // PDC (トラック遅延) を新チェーンで再構築
        showMissingPluginsIfAny();
        return;
    }
    const int done = pendingPluginRestoreTotal - (int) pendingPluginRestores.size();
    statusBar.setMessage(tr(u8"プラグインを読み込み中… ")
                         + juce::String(done) + "/" + juce::String(pendingPluginRestoreTotal), 10000);
    // callAsync 連打でなく小さな遅延を挟み、描画/入力イベントに息継ぎさせる
    callLater(15, [safe]
    {
        if (safe.getComponent() != nullptr) safe->processNextPendingPluginRestore();
    });
}

void MainComponent::flushPendingPluginRestores()
{
    if (pendingPluginRestores.empty()) return;
    const auto generation = projectGeneration;
    juce::Component::SafePointer<MainComponent> safe(this);
    while (! pendingPluginRestores.empty())   // 1 件ずつ取り出す (作っている間にもう一度ここへ来ても二重に作らない)
    {
        const auto d = std::move(pendingPluginRestores.front());
        pendingPluginRestores.erase(pendingPluginRestores.begin());
        applyPendingPluginRestore(d);
        if (safe == nullptr || generation != projectGeneration) return;
    }
    statusBar.setMessage(tr(u8"プラグインの読み込みが完了しました"), 3000);
    audioEngine.invalidatePlayback();
    showMissingPluginsIfAny();
}

void MainComponent::showMissingPluginsIfAny()
{
    if (missingPluginsAtLoad.empty() || pluginsBeingMade > 0) return;   // 作っている途中なら、それが終わった時にまとめて 1 回
    juce::String list;
    const int n = (int) missingPluginsAtLoad.size();
    const int maxShow = juce::jmin(n, 10);
    for (int i = 0; i < maxShow; ++i)
    {
        const auto& [owner, name] = missingPluginsAtLoad[(size_t) i];
        list << "  • " << (owner.isEmpty() ? tr(u8"マスター") : owner) << ": " << name << "\n";
    }
    if (n > maxShow)
        list << tr(u8"  ... ほか ") << juce::String(n - maxShow) << tr(u8" 件\n");
    missingPluginsAtLoad.clear();
    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle(tr(u8"読み込めなかったプラグイン"))
        .withMessage(tr(u8"以下のプラグインを読み込めませんでした (インストールされていない・認証が切れている等)。\n"
                        u8"この間は音に掛かりませんが、設定はプロジェクトに残しています。"
                        u8"プラグインを使える状態にしてから開き直すと元に戻ります。\n\n")
                     + list)
        .withButton("OK", 0), [](int) {});   // 待たずに戻る (保存の途中からも呼ばれる)
}

// エラーを起こしたプラグインを利用者に知らせる (timerCallback から。どのスレッドで起きても、ここで拾う)
void MainComponent::reportPluginTroubles()
{
    const int changes = PluginGuard::changes.load(std::memory_order_acquire);
    // 書き出し中 (書き出しスレッドがプラグインを使っている) と曲を開いている途中は、終わってからまとめて
    if (changes == seenPluginTroubles || isModalTaskBusy() || isRecording || pluginsBeingMade > 0 || ! pendingPluginRestores.empty()) return;
    seenPluginTroubles = changes;

    juce::StringArray audio, state;
    bool changed = false;
    const auto look = [&](PluginChain& chain, const juce::String& owner)
    {
        const auto f = chain.takeFailures();
        for (auto& n : f.audio) audio.add(owner + ": " + n);
        for (auto& n : f.state) state.add(owner + ": " + n);
        if (! f.changed) return;
        changed = true;
        // 枠の表示を直す。プラグイン側の都合なので、未保存の変更には数えない
        ++chainRestoreQuiet;
        if (chain.onChainChanged) chain.onChainChanged();
        juce::Component::SafePointer<MainComponent> safe(this);
        juce::MessageManager::callAsync([safe] { if (safe != nullptr) --safe->chainRestoreQuiet; });
    };
    look(audioEngine.getMasterChain(), tr(u8"マスター"));
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
        if (auto* t = trackManager.getTrack(i)) look(t->getPluginChain(), t->getName());
    const auto ara = araHost.takeFailedPlugins();
    if (changed) audioEngine.invalidatePlayback();   // 止めた分の遅れを除いて、遅れの補正を作り直す

    juce::StringArray parts;
    const auto add = [&](const juce::String& text, const juce::StringArray& names)
    {
        if (names.isEmpty()) return;
        juce::String list;
        for (int i = 0; i < juce::jmin(10, names.size()); ++i) list << "\n  " << juce::String::fromUTF8(u8"•") << " " << names[i];
        if (names.size() > 10) list << "\n" << tr(u8"  ... ほか ") << juce::String(names.size() - 10) << tr(u8" 件\n").trimEnd();
        parts.add(text + list);
    };
    add(tr(u8"音の処理中にエラーを起こしたため、次のプラグインを止めました。止めている間は音に掛かりませんが、設定は残しています。"
           u8"バイパスを入れて切るか、曲を開き直すと、もう一度試します。書き出し中だった場合は、書き出し直してください。"), audio);
    add(tr(u8"次のプラグインは、今の設定を受け取れませんでした。曲のファイルには、最後に受け取れた設定を入れています。"), state);
    add(tr(u8"次の ARA プラグインは、音の処理中にエラーを起こしたため止めました。このプラグインで編集した波形は鳴りません。"
           u8"曲を保存してから開き直してください。"), ara);
    if (parts.isEmpty()) return;
    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle(tr(u8"プラグインでエラーが起きました"))
        .withMessage(parts.joinIntoString("\n\n"))
        .withButton("OK", 0), [](int) {});
}

void MainComponent::saveProject()
{
    if (currentProjectFile.existsAsFile()) saveProjectTo(currentProjectFile);
    else                                     saveProjectAs();
}

// ── 新規作成 / 開く / 別名で保存 / 閉じる確認 ──────────────────────
bool MainComponent::createNewProject(const juce::File& projectFile,
                                     double sampleRate, int bitDepth)
{
    // フォルダが無ければ作成
    auto projectDir = projectFile.getParentDirectory();
    projectDir.createDirectory();
    projectDir.getChildFile("Audio").createDirectory();
    projectDir.getChildFile("Cache").createDirectory();

    // 既存セッションを停止・全トラック削除（新規スタート）
    if (isPlaying) stopTransport();
    pendingPluginRestores.clear();   // 前プロジェクトの遅延復元を破棄 (旧 Track* 向けジョブの適用防止)
    ++projectGeneration;
    audioEngine.clearPlayback();
    pluginEditorWindows.clear();   // 既存プラグインエディタを閉じる
    araHost.clear();
    while (trackManager.getTrackCount() > 0)
        trackManager.removeTrack(0);
    // マスターチェーンもクリア
    audioEngine.getMasterChain().removeAll();
    // 全トラックを破棄したので、旧クリップを指す Undo 履歴も破棄する (ダングリング防止)
    undoManager.clearUndoHistory();

    // プロジェクト設定を反映
    appSettings.projectSampleRate = sampleRate;
    appSettings.projectBitDepth   = bitDepth;
    audioEngine.setAppSettings(appSettings);
    recordingMgr.setBitDepth(bitDepth);
    statusBar.setBitDepth(bitDepth);
    // オーディオデバイスをプロジェクトのサンプリングレートに追従させる
    // (デバイスが要求 SR を出せない場合は appSettings.projectSampleRate が実デバイス SR に確定する)
    applyProjectSampleRateToDevice();
    syncInputMonitorStateToEngine();   // 前の曲で返していた声を止める

    // 次回の新規作成ダイアログへ引き継ぐため、確定した SR / ビット深度を記憶する (アプリ全体設定)。
    // SR は applyProjectSampleRateToDevice で実際に確定した値 (要求値とは限らない) を保存する。
    appPrefs.lastProjectSampleRate = appSettings.projectSampleRate;
    appPrefs.lastProjectBitDepth   = appSettings.projectBitDepth;
    appPrefs.save();

    currentProjectFile = projectFile;

    // 初回保存（空プロジェクト）— 以降の録音/インポートはこのフォルダ配下に保存される
    // 新規作成の内部保存なので「保存しました」通知は出さない (announce=false)
    if (!saveProjectTo(projectFile, /*announce=*/false)) return false;

    statusBar.setTrackCount(trackManager.getTrackCount());
    statusBar.setSampleRate((int) appSettings.projectSampleRate);   // 実際に確定した SR を表示
    statusBar.setBitDepth(bitDepth);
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

    juce::AlertWindow::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::QuestionIcon)
            .withTitle(tr(u8"変更を保存しますか?"))
            .withMessage(tr(u8"このプロジェクトには未保存の変更があります。\n保存しますか?"))
            .withButton(tr(u8"保存"), 1)
            .withButton(tr(u8"保存しない"), 2)
            .withButton(tr(u8"キャンセル"), 0),
        [this, onProceed](int result)
        {
            // result: 1=Save, 2=Don't Save, 3=Cancel
            if (result == 1)
            {
                if (currentProjectFile.existsAsFile())
                {
                    if (saveProjectTo(currentProjectFile))
                        if (onProceed) onProceed();
                }
                else
                {
                    // 未保存の新規プロジェクト → Save As ダイアログを経由
                    saveProjectAs([onProceed](bool savedOk)
                    {
                        if (savedOk && onProceed) onProceed();
                    });
                }
            }
            else if (result == 2)
            {
                // 保存しない: 在メモリの変更だけ破棄。世代バックアップは履歴として残す
                // （本体ファイルは変更していないので次回起動で復旧プロンプトは出ない）。
                if (onProceed) onProceed();
            }
            // result == 3 (Cancel) → 何もしない
        });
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

void MainComponent::cleanUpUnusedAudio()
{
    if (isRecording || isModalTaskBusy()) return;
    const auto audioDir = getProjectAudioFolder();
    if (! audioDir.isDirectory()) return;

    // 残すファイル: クリップが使うファイル (全トラック・全レーン = テイクも) とタイムストレッチの元ファイル
    juce::Array<juce::File> referenced;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        referenced.add(c.getFile());
        if (c.getStretch().source != juce::File()) referenced.add(c.getStretch().source);
        return true;
    });
    // コピーしたままのクリップ (元のクリップを消した後でも貼り付けられる) の音声も使用中とみなす
    referenced.addArray(timelineView.getClipboardFiles());
    // 同じフォルダに保存された別のプロジェクトが使う音声も残す (別名で保存で同じフォルダに
    // 複数のプロジェクトを置くと Audio/ を共有する。消すと他のプロジェクトの録音が消える)
    // 開いているプロジェクトの保存済みファイルも含める (クリップを消して保存せずに整理すると、
    // 保存せずに閉じた時に保存済みのプロジェクトが使う音声が無くなるため。消したクリップの音声は
    // 保存してから整理すると対象になる)
    for (const auto& other : getProjectFolder().findChildFiles(juce::File::findFiles, false,
                                                               ProjectManager::openWildcard()))
        referenced.addArray(ProjectManager::referencedAudioFiles(other));
    const auto unused = UnusedAudioFiles::find(audioDir.findChildFiles(juce::File::findFiles, false), referenced);

    if (unused.isEmpty())
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::InfoIcon)
            .withTitle(tr(u8"使われていない音声ファイルを整理"))
            .withMessage(tr(u8"使われていない音声ファイルはありません。"))
            .withButton("OK", 0), nullptr);
        return;
    }

    juce::int64 bytes = 0;
    juce::String list;
    for (int i = 0; i < unused.size(); ++i)
    {
        bytes += unused[i].getSize();
        if (i < 12) list << "  " << unused[i].getFileName() << "\n";
    }
    if (unused.size() > 12)
        list << "  " << tr(u8"ほか {N} 件").replace("{N}", juce::String(unused.size() - 12)) << "\n";
    const auto sizeText = juce::String((double) bytes / (1024.0 * 1024.0), 1) + " MB";

    const auto msg = tr(u8"どのクリップも使っていない音声ファイルが {N} 件 ({SIZE}) あります。")
                         .replace("{N}", juce::String(unused.size())).replace("{SIZE}", sizeText)
                   + "\n\n" + list + "\n"
                   + tr(u8"ゴミ箱へ移します (必要ならゴミ箱から戻せます)。\n元に戻す (Undo) の履歴は消えます。");

    juce::Component::SafePointer<MainComponent> sp(this);
    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::QuestionIcon)
        .withTitle(tr(u8"使われていない音声ファイルを整理"))
        .withMessage(msg)
        .withButton(tr(u8"ゴミ箱へ移す"), 1)
        .withButton(tr(u8"キャンセル"), 0),
        [sp, unused](int result)
        {
            if (result != 1 || sp == nullptr) return;
            auto& mc = *sp;
            if (mc.isRecording || mc.isModalTaskBusy()) return;
            if (mc.isPlaying) mc.stopTransport();

            // 消したクリップ (Undo の履歴が持つ) を先に手放し、再生が開いているファイルも閉じる。
            // 再生の作り直しで、もう使わないファイルの読み込みも捨てる
            mc.audioEngine.clearPlayback();
            mc.undoManager.clearUndoHistory();
            mc.audioEngine.preparePlayback(mc.trackManager);

            int moved = 0, failed = 0;
            juce::int64 movedBytes = 0;
            for (const auto& f : unused)
            {
                if (! f.existsAsFile()) continue;
                const auto sz = f.getSize();
                if (UnusedAudioFiles::trashMover()(f)) { ++moved; movedBytes += sz; }
                else ++failed;
            }
            auto done = tr(u8"{N} 件 ({SIZE}) をゴミ箱へ移しました。")
                            .replace("{N}", juce::String(moved))
                            .replace("{SIZE}", juce::String((double) movedBytes / (1024.0 * 1024.0), 1) + " MB");
            if (failed > 0)
                done << "\n" << tr(u8"使用中などで移せなかったファイル: {N} 件").replace("{N}", juce::String(failed));
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(failed > 0 ? juce::MessageBoxIconType::WarningIcon : juce::MessageBoxIconType::InfoIcon)
                .withTitle(tr(u8"使われていない音声ファイルを整理"))
                .withMessage(done)
                .withButton("OK", 0), nullptr);
        });
}
