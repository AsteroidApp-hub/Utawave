// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 音声 / MIDI の取り込み: ファイルを選ぶ → 変換する (AudioImport / MidiImporter) → トラックに置く

#include "MainComponent.h"
#include "Audio/AudioImport.h"
#include "Audio/ImportFormats.h"
#include "MIDI/MidiImporter.h"
#include "MIDI/MidiImportDialog.h"
#include "UI/Notice.h"
#include "UI/OpenDialog.h"
#include "UI/ProgressJob.h"
#include "Localisation.h"

// ── ファイルを選ぶ ──────────────────────────────────────────────────

void MainComponent::chooseFilesToImport(const juce::String& title, const juce::String& wildcard, bool several)
{
    using Browser = juce::FileBrowserComponent;
    fileChooser = std::make_unique<juce::FileChooser>(title, juce::File::getSpecialLocation(juce::File::userMusicDirectory), wildcard);
    fileChooser->launchAsync(Browser::openMode | Browser::canSelectFiles | (several ? Browser::canSelectMultipleItems : 0),
                             [this](const juce::FileChooser& fc) { importFiles(fc.getResults()); });
}

void MainComponent::showImportDialog()
{
    chooseFilesToImport(tr(u8"オーディオファイルを選択"), ImportFormats::audioWildcard(), true);
}

void MainComponent::showImportMidiDialog()
{
    chooseFilesToImport(tr(u8"MIDI ファイルを選択"), ImportFormats::midiWildcard(), false);
}

// ツールバーの IMPORT ボタン
void MainComponent::showImportAnyDialog()
{
    chooseFilesToImport(tr(u8"読み込むファイルを選択 (オーディオ / MIDI)"),
                        ImportFormats::audioWildcard() + ";" + ImportFormats::midiWildcard(), true);
}

void MainComponent::importFiles(const juce::Array<juce::File>& files)
{
    juce::Array<juce::File> audio, midi;
    for (auto& f : files) (ImportFormats::isMidiFile(f.getFileName()) ? midi : audio).add(f);
    placeImportedAudioFiles(audio);
    for (auto& f : midi) importMidiFromFile(f, -1.0);
}

// ── 音声 ────────────────────────────────────────────────────────────

std::vector<AudioImport::Item> MainComponent::convertForImport(const juce::Array<juce::File>& sources)
{
    if (sources.isEmpty()) return {};
    AudioImport::Settings settings;
    if (appSettings.projectSampleRate >= 1.0)    settings.sampleRate = appSettings.projectSampleRate;
    else if (audioEngine.getSampleRate() >= 1.0) settings.sampleRate = audioEngine.getSampleRate();
    settings.outputBits    = appSettings.resampleOutputBits;
    settings.stripMetadata = appSettings.stripImportedMetadata;
    settings.folder        = getProjectAudioFolder();
    if (appSettings.autoNormalizeOnImport) settings.loudnessTarget = appSettings.loudnessTargetLufs;
    AudioImport import(fileImporter, trackManager.getFormatManager(), settings);

    juce::int64 bytes = 0;
    for (auto& f : sources) bytes += f.getSize();
    AudioImport::Result result;
    if (bytes < 1500 * 1024)
        result = import.run(sources, {});   // 一瞬で終わるので、進み具合の窓は出さない (ちらつくため)
    else
        ProgressJob::run(tr(u8"インポート中..."), [&](ProgressJob& job)
        {
            result = import.run(sources, [&job](double progress, const juce::String& file)
            {
                job.status(tr(u8"インポート中: ") + file);
                return job.progress(progress);
            });
            return true;
        });

    if (! result.failures.isEmpty())
        Notice::warn(tr(u8"インポート失敗"), result.failures.joinIntoString("\n"));
    return result.items;   // キャンセルしても、終わったファイルまでは取り込む
}

// 落とした所へ置く。1 ファイルを音声トラックへ落とした時だけ、そのトラックの落とした位置へ。
// それ以外 (複数のファイル / 音声を置けないトラック / トラックの外) は、1 ファイルずつ新しいトラックの先頭へ
void MainComponent::importAudioFilesAtDrop(const juce::Array<juce::File>& sources, double dropTime, int targetTrackIdx)
{
    const auto items = convertForImport(sources);
    auto* target = items.size() == 1 ? trackManager.getTrack(targetTrackIdx) : nullptr;
    if (target != nullptr && ! target->isAudioTrack()) target = nullptr;
    placeImported(items, target, juce::jmax(0.0, dropTime));
}

// ファイルを選んで取り込んだ時は、いつも曲の先頭に置く (オケを頭から並べることが多いため)。
// 選択中のトラックへ置くのは、1 ファイルで、そのトラックの先頭が空いている時だけ
// (重ねて置くと、前からある音が聞こえなくなる)
void MainComponent::placeImportedAudioFiles(const juce::Array<juce::File>& sources)
{
    const auto items = convertForImport(sources);
    auto* target = items.size() == 1 ? selectedTrack() : nullptr;
    if (target != nullptr && (! target->isAudioTrack() || target->ensureLane(0)->overlaps(0.0, items.front().duration)))
        target = nullptr;
    placeImported(items, target, 0.0);
}

// 変換したファイルを置く (全体で 1 回の Undo)。target が無ければ 1 ファイルずつ新しいトラックの先頭へ。
// Undo の対象にしないと、取り込みの後の Undo が 1 つ前の編集を戻し、その編集が録音やテイク採用だと
// レーンごと戻すため、取り込んだクリップまで消えて Redo でも戻らない
void MainComponent::placeImported(const std::vector<AudioImport::Item>& items, Track* target, double targetStart)
{
    if (items.empty()) return;
    undoManager.beginNewTransaction();
    for (auto& item : items)
    {
        if (target != nullptr)   // 前からあるトラックの音量は変えない (音量の自動調整は新しいトラックだけ)
        {
            ClipState clip;
            clip.file     = item.file;
            clip.startPos = targetStart;
            clip.duration = item.duration;
            undoManager.perform(new EditActions::ClipAddAction(target->ensureLane(0), clip, target->getFormatManager(),
                                                               target->getThumbnailCache(), [this] { clipsEdited(); }));
        }
        else if (auto* track = trackManager.addTrack(item.name, item.stereo))
        {
            track->addClip(item.file, 0.0, item.duration);
            if (item.volumeDb) track->setVolume(*item.volumeDb);
            pushTrackAddUndo(track, /*newTransaction=*/false);
        }
    }
    finishPlacing();
}

// クリップを足したり消したりした後 (Undo / Redo の時も)
void MainComponent::clipsEdited()
{
    markProjectDirty();
    refreshViews();
    audioEngine.invalidatePlayback();
    scheduleWaveformRefresh();   // 波形は後から少しずつできるので、できるまで描き直す
}

void MainComponent::finishPlacing()
{
    refreshViews();
    audioEngine.preparePlayback(trackManager);
    scheduleWaveformRefresh();
    statusBar.setTrackCount(trackManager.getTrackCount());
    markProjectDirty();
}

// クリップをトラックの無い所へ落とした時。新しいトラックを作って移す (1 回の Undo で戻る)
void MainComponent::moveClipToNewTrack(const ClipState& clip, bool stereo, Lane* from, AudioClip* moved)
{
    if (from == nullptr || moved == nullptr) return;
    auto* track = trackManager.addTrack(clip.name.isNotEmpty() ? clip.name : clip.file.getFileNameWithoutExtension(), stereo);
    if (track == nullptr) return;

    const auto edited = [this] { clipsEdited(); };
    undoManager.beginNewTransaction("Move to New Track");
    pushTrackAddUndo(track, /*newTransaction=*/false);
    undoManager.perform(new EditActions::ClipDeleteAction(from, moved, edited));
    undoManager.perform(new EditActions::ClipAddAction(track->ensureLane(0), clip, track->getFormatManager(),
                                                       track->getThumbnailCache(), edited));
    finishPlacing();
}

// ── MIDI ────────────────────────────────────────────────────────────

// dropTime = 落とした位置 (秒)。負ならファイルを選んで取り込んだ
void MainComponent::importMidiFromFile(const juce::File& file, double dropTime)
{
    auto song = std::make_shared<MidiImporter::ImportResult>(MidiImporter::load(file));
    if (! song->ok) { Notice::warn(tr(u8"読み込み失敗"), song->error); return; }

    auto* dialog = new MidiImportDialog(*song);
    dialog->setSize(520, 400);
    dialog->onClose = [safe = juce::Component::SafePointer<MainComponent>(this), dialog, song, dropTime](MidiImportDialog::Result choice)
    {
        closeDialog(*dialog);
        if (safe == nullptr || ! choice.accepted || choice.selectedTrackIndices.empty()) return;
        double start = 0.0;
        if (choice.placement == MidiImportDialog::Placement::AtPlayhead)
            start = dropTime >= 0.0 ? dropTime : safe->audioEngine.getCurrentPositionSeconds();
        safe->placeImportedMidi(*song, choice, start);
        safe->grabKeyboardFocus();   // Space などのキーがすぐ効くように
    };
    openDialog(dialog, tr(u8"MIDI を読み込む"), juce::Colour(0xff181a1e));
}

// 選んだトラックと、テンポ・拍子・マーカーを置く (全体で 1 回の Undo)
void MainComponent::placeImportedMidi(const MidiImporter::ImportResult& song, const MidiImportDialog::Result& choice, double start)
{
    const auto before = captureMusicState();
    undoManager.beginNewTransaction();
    for (const int i : choice.selectedTrackIndices)
    {
        if (i < 0 || i >= (int) song.tracks.size()) continue;
        const auto& source = song.tracks[(size_t) i];
        auto* track = trackManager.addTrack(source.name.isNotEmpty() ? source.name : "MIDI " + juce::String(i + 1),
                                            /*stereo=*/true, /*insertAfter=*/-1, /*midi=*/true);
        if (track == nullptr) continue;
        track->setVolume(Track::newMidiTrackVolume);
        if (auto* clip = track->addMidiClip(start, source.sequence.getEndTime() + 0.5))
        {
            clip->setName(source.name);
            clip->setChannel(source.primaryChannel);
            clip->getSequence() = source.sequence;
        }
        pushTrackAddUndo(track, /*newTransaction=*/false);
    }

    // テンポ・拍子の変化とマーカーも、ノートと同じだけ後ろへずらす (曲の頭に合わせたままだとノートと合わない)
    auto after = before;
    if (choice.importTempoMeter && isRecording)
        showTempoLockedMessage();   // 録音中は変えない (ノートだけ取り込む)
    else if (choice.importTempoMeter)
    {
        auto withTempo = appSettings;
        MidiImporter::applyTempoMeterToSettingsAt(song, withTempo, start);
        after = MusicState::of(withTempo, before.markers);
    }
    if (choice.importMarkers)
    {
        auto markers = song.markers;
        for (auto& m : markers) m.first += start;
        timelineView.addMarkersNoEdit(markers);   // 位置はそのまま (GRID に寄せない)。名前の入力欄も開かない
        after.markers = timelineView.getMarkers();
    }
    pushMusicUndo(before, after, /*newTransaction=*/false);
    finishPlacing();
}
