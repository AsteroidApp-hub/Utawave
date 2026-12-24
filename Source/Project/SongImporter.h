// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include "../Audio/AudioImport.h"
#include "../MIDI/MidiImportDialog.h"
#include "../Tracks/TrackManager.h"

class AudioEngine;
class AudioFileImporter;
class FilePicker;
class MusicEditor;
class ProjectFolders;
class TrackEditor;
struct AppSettings;

/** 音声 / MIDI の取り込み: ファイルを選ぶ → 変換する (AudioImport / MidiImporter) → トラックに置く。
    1 回の取り込みは 1 回の Undo で戻る。積まないと、取り込みの後の Undo が 1 つ前の編集を戻し、それが録音や
    テイクの採用だとレーンごと戻すため、取り込んだクリップまで消えて、やり直しでも戻らない。 */
class SongImporter
{
public:
    struct Parts
    {
        TrackManager&         tracks;
        AudioEngine&          engine;
        const AppSettings&    settings;
        const ProjectFolders& folders;
        AudioFileImporter&    converter;
        TrackEditor&          trackEditor;
        MusicEditor&          music;
        juce::UndoManager&    undo;
        FilePicker&           picker;
    };
    explicit SongImporter(const Parts& p) : with(p) {}

    std::function<Track*()> getSelectedTrack;
    std::function<void()>   onClipsEdited;     // クリップが増えた / 消えた (元に戻す / やり直しでも)
    std::function<void()>   onPlaced;          // 全部置き終えた
    std::function<void(const std::vector<std::pair<double, juce::String>>&)> addMarkers;   // 位置はそのまま。名前の入力も始めない
    std::function<void()>   onDialogDone;

    enum class Kind { Audio, Midi, Any };
    void choose(Kind);                                                                 // ファイルを選ぶ画面を開く
    void dropAudio(const juce::Array<juce::File>&, double seconds, int trackIndex);    // 落とした所へ置く
    void openMidi(const juce::File&, double droppedAt = -1.0);                         // 負なら、落としたのではなく選んだ

private:
    void importFiles(const juce::Array<juce::File>&);
    void importAudio(const juce::Array<juce::File>&);
    std::vector<AudioImport::Item> convert(const juce::Array<juce::File>&);
    void placeAudio(const std::vector<AudioImport::Item>&, Track* target, double at);
    void placeMidi(const MidiImporter::ImportResult&, const MidiImportDialog::Result&, double at);

    Parts with;
    JUCE_DECLARE_WEAK_REFERENCEABLE(SongImporter)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SongImporter)
};
