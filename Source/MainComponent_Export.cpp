// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 音声の書き出し: 画面に渡す情報を集める → 作るファイルの一覧にする (Export/ExportJobs.h) → 進み具合を出しながら
// 1 件ずつ書き出す → 結果の案内。流れ全体のテストは Tests/Flow/ExportFlowTests.cpp

#include "MainComponent.h"
#include "UI/Notice.h"
#include "UI/ProgressJob.h"
#include "Localisation.h"
#include "Export/ExportDialog.h"
#include "Export/ExportJobs.h"
#include "UI/OpenDialog.h"
#include "MIDI/MidiExporter.h"

namespace
{
using ExportJobs::Job;

// 実時間の書き出し (Options::realtime。画面の項目は今は出していない) は、鳴っている音をそのまま写す。
// 1 件ごとに対象のトラックだけを鳴らすため、ミュート / 音量 / パンを変えて、終わったら元に戻す
class RealtimeTrackStates
{
public:
    explicit RealtimeTrackStates(TrackManager& t) : tm(t)
    {
        for (int i = 0; i < tm.getTrackCount(); ++i)
            saved.push_back({ tm.getTrack(i)->getVolume(), tm.getTrack(i)->getPan(), tm.getTrack(i)->isMuted() });
    }
    ~RealtimeTrackStates() { restore(); }

    void solo(const Job& job)
    {
        restore();
        const auto& inc = job.opts.selectedTrackIndices;
        for (int i = 0; i < tm.getTrackCount(); ++i)
        {
            auto* t = tm.getTrack(i);
            if (t->isClickTrack())      { t->setMuted(true);  continue; }
            if (t->isFolderTrack())     { t->setMuted(false); continue; }   // ミュートすると、書き出す子まで黙る
            if (t->isAppCaptureTrack()) continue;   // 書き出しに乗らない。触ると今聞いている音が変わる
            const bool include = inc.empty() || std::find(inc.begin(), inc.end(), i) != inc.end();
            t->setMuted(! include);
            if (include && job.opts.preFader) { t->setVolume(0.0f); t->setPan(0.0f); }
        }
        juce::Thread::sleep(60);   // 変更がオーディオスレッドに届くのを待つ
    }

private:
    void restore()
    {
        for (int i = 0; i < (int) saved.size() && i < tm.getTrackCount(); ++i)
        {
            tm.getTrack(i)->setVolume(saved[(size_t) i].volume);
            tm.getTrack(i)->setPan   (saved[(size_t) i].pan);
            tm.getTrack(i)->setMuted (saved[(size_t) i].muted);
        }
    }

    struct State { float volume, pan; bool muted; };
    TrackManager&      tm;
    std::vector<State> saved;
};

// 1 件ずつ書き出す (進み具合の窓の中で動く)
struct ExportOutcome
{
    int          completed { 0 };   // 書き終えた件数
    juce::String error;             // 全部終わっていないのに空なら、利用者がやめた
};

ExportOutcome writeAll(AudioEngine& engine, TrackManager& tracks, const std::vector<Job>& jobs)
{
    ExportOutcome out;
    ProgressJob::run(tr(u8"書き出し中..."), [&](ProgressJob& progress)
    {
        std::unique_ptr<RealtimeTrackStates> realtime;
        if (std::any_of(jobs.begin(), jobs.end(), [](const Job& j) { return j.opts.realtime; }))
            realtime = std::make_unique<RealtimeTrackStates>(tracks);

        const auto total = (int) jobs.size();
        for (const auto& job : jobs)
        {
            if (progress.cancelled()) return false;
            progress.status(tr(u8"書き出し中: ") + job.label
                            + " (" + juce::String(out.completed + 1) + "/" + juce::String(total) + ")");
            if (job.opts.realtime) realtime->solo(job);
            if (! ExportEngine::render(engine, job.opts,
                                       [&](double p) { progress.progress((out.completed + p) / total); },
                                       [&] { return progress.cancelled(); }, &out.error))
                return false;
            ++out.completed;
        }
        return true;
    });
    return out;
}

// 完了の案内。「次回から表示しない」付き
class ExportDoneContent : public juce::Component
{
public:
    std::function<void()> onDontShowAgain;

    explicit ExportDoneContent(const juce::String& message)
    {
        msgBox.setMultiLine(true, true);
        msgBox.setReadOnly(true);
        msgBox.setScrollbarsShown(false);
        msgBox.setCaretVisible(false);
        msgBox.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff2a2a2a));
        msgBox.setColour(juce::TextEditor::outlineColourId,    juce::Colours::transparentBlack);
        msgBox.setColour(juce::TextEditor::textColourId,       juce::Colours::white);
        msgBox.setText(message, false);
        addAndMakeVisible(msgBox);

        dontShowBtn.setButtonText(tr(u8"次回から表示しない"));
        dontShowBtn.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
        addAndMakeVisible(dontShowBtn);

        okBtn.setButtonText("OK");
        addAndMakeVisible(okBtn);
        okBtn.onClick = [this]
        {
            if (dontShowBtn.getToggleState() && onDontShowAgain) onDontShowAgain();
            closeDialog(*this);
        };
        setSize(480, 170);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2a2a)); }
    void resized() override
    {
        auto r = getLocalBounds().reduced(16);
        okBtn.setBounds(r.removeFromBottom(30).removeFromRight(90));
        r.removeFromBottom(10);
        dontShowBtn.setBounds(r.removeFromBottom(26));
        r.removeFromBottom(10);
        msgBox.setBounds(r);
    }

private:
    juce::TextEditor   msgBox;
    juce::ToggleButton dontShowBtn;
    juce::TextButton   okBtn;
};
} // namespace

// 書き出しの画面に出す情報: 範囲の候補・既定の名前と場所・トラックの一覧
ExportDialog::Context MainComponent::makeExportContext()
{
    ExportDialog::Context ctx;

    // プロジェクト末尾 = 鳴るクリップの最後 (鳴らしていないテイクを含めると終わりに無音が付く)
    double projectEnd = trackManager.getAudibleEndSeconds();
    if (projectEnd <= 0.0) projectEnd = 60.0;
    ctx.projectEndSec = projectEnd;

    // ルーラー範囲書き出し: ルーラー横ドラッグで指定した範囲（ループ範囲を兼用）を使う
    if (loopEndSecs > loopStartSecs + 0.001)
    {
        ctx.rulerAvailable = true;
        ctx.rulerStartSec  = loopStartSecs;
        ctx.rulerEndSec    = loopEndSecs;
        const int sb = timelineView.getRuler().barAtTime(loopStartSecs);
        // 終わりは範囲に含まれない時刻なので、小節の頭ちょうどなら前の小節が最後の小節
        const int eb = juce::jmax(sb, timelineView.getRuler().barAtTime(loopEndSecs - 1.0e-6));
        ctx.rulerRangeDesc = tr(u8"小節") + " " + juce::String(sb)
                             + juce::String::fromUTF8(u8" 〜 ") + juce::String(eb);
    }

    // 小節範囲書き出し: 1-based 小節番号 → 開始秒 の変換と、末尾小節（デフォルト終了値）
    ctx.barToSec      = [this](int bar1) { return timelineView.getRuler().barStartSecs(bar1); };
    ctx.projectEndBar = timelineView.getRuler().barAtTime(juce::jmax(0.0, projectEnd - 1.0e-6));

    ctx.projectSr   = (appSettings.projectSampleRate > 0.0)
                          ? appSettings.projectSampleRate
                          : audioEngine.getSampleRate();
    ctx.projectBits = appSettings.projectBitDepth;

    // 既定の出力先 = <Project>/Export/
    ctx.defaultBaseName = currentProjectFile.existsAsFile()
                              ? currentProjectFile.getFileNameWithoutExtension()
                              : juce::String("Export");
    ctx.defaultFolder   = getProjectExportFolder();

    // トラック一覧（クリックトラックとフォルダトラックを除く。フォルダはクリップを持たない
    // グループバスで、子トラックを選べばそのフォルダの INS/Vol は自動で乗る）
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        if (!track || track->isClickTrack() || track->isFolderTrack()
            || track->isAppCaptureTrack()) continue;   // アプリトラックは書き出しに乗らない
        ExportDialog::TrackInfo ti2;
        ti2.index             = ti;
        ti2.name              = track->getName();
        ti2.colour            = track->getColour();
        ti2.isStereoByDefault = track->isStereo();
        ctx.tracks.push_back(ti2);
    }
    return ctx;
}

void MainComponent::showExportDialog()
{
    // 録音中は開かない (今録っているテイクが範囲に入らず、書き出したファイルの終わりが切れるため)
    if (isRecording) return;

    // プラグインの遅延復元が残っていたら先に確定する (チェーンの欠けたバウンスを防ぐ)
    flushPendingPluginRestores();

    // ARA (Melodyne 等) の状態を揃え、解析が終わっていなければ書き出さない
    // (解析途中だと修正前の音や無音が書き出される)
    if (araHost.sync(appSettings, audioEngine.getSampleRate(), audioEngine.getBufferSize()))
        onAraRenderersChanged();
    if (araHost.isAnalysisPending())
    {
        Notice::info(tr(u8"書き出し"),
                     tr(u8"ARA プラグインの解析が終わっていません。少し待ってからもう一度お試しください。"));
        return;
    }

    auto* dialog = new ExportDialog(makeExportContext());
    dialog->setSize(560, 680);

    auto* w = openDialog(dialog, tr(u8"書き出し"), juce::Colour(0xff1a1a1a));

    dialog->onCancel = [w]
    {
        if (w) w->exitModalState(0);
    };
    dialog->onExport = [this, w](const ExportEngine::Options& optionsIn)
    {
        // 書き出し本体はメンバ関数 runExport へ委譲する。この onExport クロージャは ExportDialog が
        // 所有しており、下の exitModalState でダイアログ破棄が (非同期に) 予約される → 書き出し中の
        // runThread (入れ子モーダル) でメッセージが回るとこのクロージャが解放される。ラムダ本体で
        // captured this を触り続けると解放後に freed メモリを読む (v1.0.0 で書き出し完了時に UAF
        // クラッシュ)。メンバ関数なら this は呼び出し時の明示レシーバ (スタック) で安定し、クロージャ
        // 解放後の captured this 参照を避けられる。exitModalState は非同期削除なので、この直後の
        // runExport 呼び出し (this の読み出し) はまだクロージャ生存下 = 安全。
        if (w) w->exitModalState(0);
        runExport(optionsIn);
    };
}

// 画面で選んだ内容 (chosen.file は出力フォルダ) を書き出す。終わるまで戻らない
void MainComponent::runExport(const ExportEngine::Options& chosenIn)
{
    // 途中でメッセージが回り、渡し元 (書き出しの画面) は片付くため、写しを使う
    auto chosen = chosenIn;
    chosen.peakGuard = appSettings.exportPeakGuard;

    if (isPlaying) stopTransport();
    audioEngine.preparePlayback(trackManager);   // 直前の編集・録音まで含める
    chosen.file.createDirectory();

    ExportFileNames names(chosen.autoRename);
    ExportJobs::protectSongAudio(names, trackManager);
    const auto projectName = currentProjectFile.existsAsFile() ? currentProjectFile.getFileNameWithoutExtension()
                                                               : juce::String("Export");
    const auto jobs = chosen.stems ? ExportJobs::forTracks(trackManager, chosen, names)
                                   : ExportJobs::forMix(trackManager, chosen, names, projectName);
    if (jobs.empty())
    {
        Notice::warn(tr(u8"書き出し対象なし"),
                     chosen.stems ? tr(u8"書き出せるトラックがありません")
                                       : tr(u8"選択されたトラックがすべてミュートされています。\nミュートを解除するか、他のトラックを選択してください。"));
        return;
    }

    ExportOutcome outcome;
    {
        // 書き出し中はキー / メニュー操作 (再生・Undo・別の曲を開く) を無視する。進み具合の窓が出ていても
        // GlobalKeyMonitor とメニューのショートカットは素通りするため (MainComponent.h の exportInProgress 参照)
        const juce::ScopedValueSetter<bool> exportGuard(exportInProgress, true);
        outcome = writeAll(audioEngine, trackManager, jobs);
    }
    if (outcome.completed == (int) jobs.size()) showExportDone(chosen, jobs.back().opts.file, outcome.completed);
    else if (outcome.error.isNotEmpty())        Notice::warn(tr(u8"書き出し失敗"), outcome.error);
}

void MainComponent::showExportDone(const ExportEngine::Options& chosen, const juce::File& lastWritten, int count)
{
    // 出力フォルダ自体を開く (revealToUser はファイルを選ぶだけで、環境によってはフォルダが前面に来ない)
    if (chosen.revealAfter && chosen.file.isDirectory()) chosen.file.startAsProcess();
    if (! appPrefs.showExportCompleteDialog) return;

    auto* content = new ExportDoneContent(chosen.stems
        ? tr(u8"トラック書き出しが完了しました（") + juce::String(count) + tr(u8" ファイル）：\n") + chosen.file.getFullPathName()
        : tr(u8"書き出しが完了しました:\n") + lastWritten.getFullPathName());
    juce::Component::SafePointer<MainComponent> safeThis(this);
    content->onDontShowAgain = [safeThis]
    {
        if (safeThis == nullptr) return;
        safeThis->appPrefs.showExportCompleteDialog = false;
        safeThis->appPrefs.save();
    };

    openDialog(content, tr(u8"書き出し完了"));
}

// ── MIDI (SMF) ──────────────────────────────────────────────────────

// 環境設定で「MIDI を書き出すメニューを表示」をオンにした時だけ使う。保存先を選ぶだけ
void MainComponent::showMidiExportDialog()
{
    const auto tracks = trackManager.getTracks();
    if (std::none_of(tracks.begin(), tracks.end(), [](Track* t) { return t->isMidiTrack() && MidiExporter::hasNotes(*t); }))
    {
        Notice::info(tr(u8"MIDI を書き出す"), tr(u8"書き出せる MIDI ノートがありません"));
        return;
    }
    const auto name = currentProjectFile.existsAsFile() ? currentProjectFile.getFileNameWithoutExtension() : juce::String("Export");
    fileChooser = std::make_unique<juce::FileChooser>(tr(u8"MIDI を書き出す"), getProjectExportFolder().getChildFile(name + ".mid"), "*.mid");
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting,
        [this](const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File()) return;
            if (file.getFileExtension().isEmpty()) file = file.withFileExtension("mid");
            const auto result = MidiExporter::save(file, trackManager, appSettings);
            if (result.ok) Notice::info(tr(u8"書き出し完了"), tr(u8"書き出しが完了しました:\n") + file.getFullPathName());
            else           Notice::warn(tr(u8"書き出し失敗"), result.error.isNotEmpty() ? result.error : tr(u8"書き出しに失敗しました"));
        });
}
