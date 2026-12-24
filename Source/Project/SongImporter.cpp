// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "SongImporter.h"
#include "ProjectFolders.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/AudioFileImporter.h"
#include "../Audio/ImportFormats.h"
#include "../Edit/EditActions.h"
#include "../Edit/MusicEditor.h"
#include "../Edit/TrackEditor.h"
#include "../Localisation.h"
#include "../UI/FilePicker.h"
#include "../UI/Notice.h"
#include "../UI/OpenDialog.h"
#include "../UI/ProgressJob.h"

// ── ファイルを選ぶ ──────────────────────────────────────────────────

void SongImporter::choose(Kind kind)
{
    const auto audio = ImportFormats::audioWildcard(), midi = ImportFormats::midiWildcard();
    const auto title = kind == Kind::Audio ? tr(u8"オーディオファイルを選択")
                     : kind == Kind::Midi  ? tr(u8"MIDI ファイルを選択")
                                           : tr(u8"読み込むファイルを選択 (オーディオ / MIDI)");
    with.picker.open(title, juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                     kind == Kind::Audio ? audio : kind == Kind::Midi ? midi : audio + ";" + midi, /*several*/ kind != Kind::Midi,
                     [this](const juce::Array<juce::File>& files) { importFiles(files); });
}

void SongImporter::importFiles(const juce::Array<juce::File>& files)
{
    juce::Array<juce::File> audio, midi;
    for (auto& f : files) (ImportFormats::isMidiFile(f.getFileName()) ? midi : audio).add(f);
    importAudio(audio);
    for (auto& f : midi) openMidi(f);
}

// ── 音声 ────────────────────────────────────────────────────────────

std::vector<AudioImport::Item> SongImporter::convert(const juce::Array<juce::File>& sources)
{
    if (sources.isEmpty()) return {};
    AudioImport::Settings settings;
    if (with.settings.projectSampleRate >= 1.0)  settings.sampleRate = with.settings.projectSampleRate;
    else if (with.engine.getSampleRate() >= 1.0) settings.sampleRate = with.engine.getSampleRate();
    settings.outputBits    = with.settings.resampleOutputBits;
    settings.stripMetadata = with.settings.stripImportedMetadata;
    settings.folder        = with.folders.audio();
    if (with.settings.autoNormalizeOnImport) settings.loudnessTarget = with.settings.loudnessTargetLufs;
    AudioImport import(with.converter, with.tracks.getFormatManager(), settings);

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

// 1 ファイルを音声トラックへ落とした時だけ、そのトラックの落とした位置へ。
// それ以外 (複数のファイル / 音声を置けないトラック / トラックの外) は、1 ファイルずつ新しいトラックの先頭へ
void SongImporter::dropAudio(const juce::Array<juce::File>& sources, double seconds, int trackIndex)
{
    const auto items = convert(sources);
    auto* target = items.size() == 1 ? with.tracks.getTrack(trackIndex) : nullptr;
    if (target != nullptr && ! target->isAudioTrack()) target = nullptr;
    placeAudio(items, target, juce::jmax(0.0, seconds));
}

// ファイルを選んで取り込んだ時は、いつも曲の先頭に置く (オケを頭から並べることが多いため)。
// 選択中のトラックへ置くのは、1 ファイルで、そのトラックの先頭が空いている時だけ
// (重ねて置くと、前からある音が聞こえなくなる)
void SongImporter::importAudio(const juce::Array<juce::File>& sources)
{
    const auto items = convert(sources);
    auto* target = items.size() == 1 ? getSelectedTrack() : nullptr;
    if (target != nullptr && (! target->isAudioTrack() || target->ensureLane(0)->overlaps(0.0, items.front().duration)))
        target = nullptr;
    placeAudio(items, target, 0.0);
}

// target が無ければ、1 ファイルずつ新しいトラックの先頭へ
void SongImporter::placeAudio(const std::vector<AudioImport::Item>& items, Track* target, double at)
{
    if (items.empty()) return;
    with.undo.beginNewTransaction();
    for (auto& item : items)
    {
        if (target != nullptr)   // 前からあるトラックの音量は変えない (音量の自動調整は新しいトラックだけ)
        {
            ClipState clip;
            clip.file     = item.file;
            clip.startPos = at;
            clip.duration = item.duration;
            with.undo.perform(new EditActions::ClipAddAction(target->ensureLane(0), clip, target->getFormatManager(),
                                                             target->getThumbnailCache(), onClipsEdited));
        }
        else if (auto* track = with.tracks.addTrack(item.name, item.stereo))
        {
            track->addClip(item.file, 0.0, item.duration);
            if (item.volumeDb) track->setVolume(*item.volumeDb);
            with.trackEditor.recordAdded(track);
        }
    }
    onPlaced();
}

// ── MIDI ────────────────────────────────────────────────────────────

void SongImporter::openMidi(const juce::File& file, double droppedAt)
{
    auto song = std::make_shared<MidiImporter::ImportResult>(MidiImporter::load(file));
    if (! song->ok) { Notice::warn(tr(u8"読み込み失敗"), song->error); return; }

    auto* dialog = new MidiImportDialog(*song);
    dialog->setSize(520, 400);
    dialog->onClose = [safe = juce::WeakReference<SongImporter>(this), dialog, song, droppedAt](MidiImportDialog::Result choice)
    {
        closeDialog(*dialog);
        if (safe == nullptr || ! choice.accepted || choice.selectedTrackIndices.empty()) return;
        double at = 0.0;
        if (choice.placement == MidiImportDialog::Placement::AtPlayhead)
            at = droppedAt >= 0.0 ? droppedAt : safe->with.engine.getCurrentPositionSeconds();
        safe->placeMidi(*song, choice, at);
        safe->onDialogDone();
    };
    openDialog(dialog, tr(u8"MIDI を読み込む"), juce::Colour(0xff181a1e));
}

// 選んだトラックと、テンポ・拍子・マーカーを置く
void SongImporter::placeMidi(const MidiImporter::ImportResult& song, const MidiImportDialog::Result& choice, double at)
{
    const auto before = with.music.now();
    with.undo.beginNewTransaction();
    for (const int i : choice.selectedTrackIndices)
    {
        if (i < 0 || i >= (int) song.tracks.size()) continue;
        const auto& source = song.tracks[(size_t) i];
        auto* track = with.tracks.addTrack(source.name.isNotEmpty() ? source.name : "MIDI " + juce::String(i + 1),
                                           /*stereo*/ true, /*insertAfter*/ -1, /*midi*/ true);
        if (track == nullptr) continue;
        track->setVolume(Track::newMidiTrackVolume);
        if (auto* clip = track->addMidiClip(at, source.sequence.getEndTime() + 0.5))
        {
            clip->setName(source.name);
            clip->setChannel(source.primaryChannel);
            clip->getSequence() = source.sequence;
        }
        with.trackEditor.recordAdded(track);
    }

    // テンポ・拍子の変化とマーカーも、ノートと同じだけ後ろへずらす (曲の頭に合わせたままだとノートと合わない)
    auto after = before;
    if (choice.importTempoMeter && ! with.music.refuseWhileRecording())   // 録音中は、ノートだけ取り込む
    {
        auto withTempo = with.settings;
        MidiImporter::applyTempoMeterToSettingsAt(song, withTempo, at);
        after = MusicState::of(withTempo, before.markers);
    }
    if (choice.importMarkers)
    {
        auto markers = song.markers;
        for (auto& m : markers) m.first += at;
        addMarkers(markers);
        after.markers = with.music.getMarkers();
    }
    with.music.record(before, after, MusicEditor::Step::Same);
    onPlaced();
}
