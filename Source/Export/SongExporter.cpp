// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "SongExporter.h"
#include "ExportJobs.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/Transport.h"
#include "../Localisation.h"
#include "../MIDI/MidiExporter.h"
#include "../Project/AppPreferences.h"
#include "../Project/ProjectFolders.h"
#include "../UI/FilePicker.h"
#include "../UI/Notice.h"
#include "../UI/OpenDialog.h"
#include "../UI/ProgressJob.h"

namespace
{
using ExportJobs::Job;

// 今していることの名前。MP3 の変換は長いので、止まっていないと分かるように出す
juce::String nameOf(ExportEngine::Step step, ExportEngine::Format format)
{
    switch (step)
    {
        case ExportEngine::Step::render: return tr(u8"音を作っています");
        case ExportEngine::Step::finish: return tr(u8"音を仕上げています");
        case ExportEngine::Step::write:  break;
    }
    return format == ExportEngine::Format::MP3 ? tr(u8"MP3 に変換しています") : tr(u8"ファイルに書き込んでいます");
}

// 1 件ずつ書き出す (進み具合の窓の中で動く)
struct ExportOutcome
{
    int          completed { 0 };   // 書き終えた件数
    juce::String error;             // 全部終わっていないのに空なら、利用者がやめた
};

ExportOutcome writeAll(AudioEngine& engine, const std::vector<Job>& jobs)
{
    ExportOutcome out;
    ProgressJob::run(tr(u8"書き出し中..."), [&](ProgressJob& progress)
    {
        const auto total = (int) jobs.size();
        for (const auto& job : jobs)
        {
            if (progress.cancelled()) return false;
            const auto file = tr(u8"書き出し中: ") + job.label + " (" + juce::String(out.completed + 1) + "/" + juce::String(total) + ")\n";
            if (! ExportEngine::render(engine, job.opts,
                                       [&](double p, ExportEngine::Step step)
                                       {
                                           progress.status(file + nameOf(step, job.opts.format));
                                           progress.progress((out.completed + p) / total);
                                       },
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
ExportDialog::Context SongExporter::describeSong() const
{
    ExportDialog::Context c;
    // 曲の終わり = 鳴るクリップの最後 (鳴らしていないテイクを含めると終わりに無音が付く)
    c.projectEndSec = with.tracks.getAudibleEndSeconds();
    if (c.projectEndSec <= 0.0) c.projectEndSec = 60.0;
    c.projectEndBar = barAt(juce::jmax(0.0, c.projectEndSec - 1.0e-6));
    c.barToSec      = startOfBar;

    if (const auto& loop = with.transport.getLoop(); loop.hasRange())   // ルーラーの範囲
    {
        c.rulerAvailable = true;
        c.rulerStartSec  = loop.start;
        c.rulerEndSec    = loop.end;
        const int first = barAt(loop.start);
        // 終わりは範囲に含まれない時刻なので、小節の頭ちょうどなら前の小節が最後の小節
        const int last  = juce::jmax(first, barAt(loop.end - 1.0e-6));
        c.rulerRangeDesc = tr(u8"小節") + " " + juce::String(first) + juce::String::fromUTF8(u8" 〜 ") + juce::String(last);
    }

    c.projectSr       = with.settings.projectSampleRate > 0.0 ? with.settings.projectSampleRate : with.engine.getSampleRate();
    c.projectBits     = with.settings.projectBitDepth;
    c.defaultBaseName = with.folders.nameForExport();
    c.defaultFolder   = with.folders.exports();

    // CLICK・フォルダ・アプリケーショントラックは単独では書き出せない (フォルダの INS と音量は、中のトラックを選べば乗る)
    for (int i = 0; i < with.tracks.getTrackCount(); ++i)
    {
        const auto* t = with.tracks.getTrack(i);
        if (t->isClickTrack() || t->isFolderTrack() || t->isAppCaptureTrack()) continue;
        ExportDialog::TrackInfo info;
        info.index             = i;
        info.name              = t->getName();
        info.colour            = t->getColour();
        info.isStereoByDefault = t->isStereo();
        c.tracks.push_back(info);
    }
    return c;
}

void SongExporter::openDialog()
{
    // 録音中は開かない (今録っているテイクが範囲に入らず、書き出したファイルの終わりが切れるため)
    if (with.transport.isRecording()) return;
    if (! prepare())   // 解析の途中だと、修正前の音や無音が書き出される
    {
        Notice::info(tr(u8"書き出し"), tr(u8"ARA プラグインの解析が終わっていません。少し待ってからもう一度お試しください。"));
        return;
    }

    auto* dialog = new ExportDialog(describeSong());
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(juce::Desktop::getMousePosition().toFloat()))
    {
        const auto usable = display->userBounds.toNearestInt().reduced(16, 32);
        dialog->setSize(juce::jlimit(720, dialog->getWidth(), usable.getWidth()),
                        juce::jlimit(530, dialog->getHeight(), usable.getHeight()));
    }
    auto* window = ::openDialog(dialog, tr(u8"書き出し"), juce::Colour(0xff1a1a1a));
    dialog->onCancel = [window] { if (window != nullptr) window->exitModalState(0); };
    dialog->onExport = [this, window](const ExportEngine::Options& chosen)
    {
        // 窓を閉じると、書き出している間にこの処理 (窓の持ち物) が片付くので、続きは run に任せて何も触らない
        if (window != nullptr) window->exitModalState(0);
        run(chosen);
    };
}

void SongExporter::run(ExportEngine::Options chosen)
{
    chosen.peakGuard = with.settings.exportPeakGuard;
    if (with.transport.isPlaying()) with.transport.stop();
    with.engine.preparePlayback(with.tracks);   // 直前の編集・録音まで含める
    chosen.file.createDirectory();

    ExportFileNames names(chosen.autoRename);
    ExportJobs::protectSongAudio(names, with.tracks);
    const auto jobs = chosen.stems ? ExportJobs::forTracks(with.tracks, chosen, names)
                                   : ExportJobs::forMix(with.tracks, chosen, names, with.folders.nameForExport());
    if (jobs.empty())
    {
        Notice::warn(tr(u8"書き出し対象なし"),
                     chosen.stems ? tr(u8"書き出せるトラックがありません")
                                  : tr(u8"選択されたトラックがすべてミュートされています。\nミュートを解除するか、他のトラックを選択してください。"));
        return;
    }

    const auto outcome = writeAll(with.engine, jobs);
    if (outcome.completed == (int) jobs.size()) showDone(chosen, jobs.back().opts.file, outcome.completed);
    else if (outcome.error.isNotEmpty())        Notice::warn(tr(u8"書き出し失敗"), outcome.error);
}

void SongExporter::showDone(const ExportEngine::Options& chosen, const juce::File& lastWritten, int count)
{
    // 出力フォルダ自体を開く (revealToUser はファイルを選ぶだけで、環境によってはフォルダが前面に来ない)
    if (chosen.revealAfter && chosen.file.isDirectory()) chosen.file.startAsProcess();
    if (! with.prefs.showExportCompleteDialog) return;

    auto* page = new ExportDoneContent(chosen.stems
        ? tr(u8"トラック書き出しが完了しました（") + juce::String(count) + tr(u8" ファイル）：\n") + chosen.file.getFullPathName()
        : tr(u8"書き出しが完了しました:\n") + lastWritten.getFullPathName());
    page->onDontShowAgain = [&prefs = with.prefs]
    {
        prefs.showExportCompleteDialog = false;
        prefs.save();
    };
    ::openDialog(page, tr(u8"書き出し完了"));
}

// ── MIDI (SMF) ──────────────────────────────────────────────────────

void SongExporter::chooseMidiFile()
{
    const auto all = with.tracks.getTracks();
    if (std::none_of(all.begin(), all.end(), [](Track* t) { return t->isMidiTrack() && MidiExporter::hasNotes(*t); }))
    {
        Notice::info(tr(u8"MIDI を書き出す"), tr(u8"書き出せる MIDI ノートがありません"));
        return;
    }
    with.picker.save(tr(u8"MIDI を書き出す"), with.folders.exports().getChildFile(with.folders.nameForExport() + ".mid"), "*.mid", [this](const juce::File& chosen)
    {
        if (chosen == juce::File()) return;
        const auto file   = chosen.getFileExtension().isEmpty() ? chosen.withFileExtension("mid") : chosen;
        const auto result = MidiExporter::save(file, with.tracks, with.settings);
        if (result.ok) Notice::info(tr(u8"書き出し完了"), tr(u8"書き出しが完了しました:\n") + file.getFullPathName());
        else           Notice::warn(tr(u8"書き出し失敗"), result.error.isNotEmpty() ? result.error : tr(u8"書き出しに失敗しました"));
    });
}
