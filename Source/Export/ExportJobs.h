// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <cstring>
#include <vector>
#include "ExportEngine.h"
#include "ExportFileNames.h"
#include "../Tracks/TrackManager.h"

// 書き出しの画面で選んだ内容を、「作るファイル 1 つ = 1 件」の一覧にする (2 ミックス = 1 件 / トラック書き出し = 選んだ数)
namespace ExportJobs
{
struct Job
{
    ExportEngine::Options opts;    // file は作るファイル (画面から来る Options の file はフォルダ)
    juce::String          label;   // 進み具合に出す名前
};

inline const char* extensionOf(ExportEngine::Format f)
{
    switch (f)
    {
        case ExportEngine::Format::AIFF: return ".aiff";
        case ExportEngine::Format::MP3:  return ".mp3";
        case ExportEngine::Format::WAV:  break;
    }
    return ".wav";
}

// クリップが使っている音声ファイルは、「同名なら連番」が OFF でも上書きしない (出力フォルダに Audio フォルダを選び、
// 取り込んだファイルと同じ名前のトラックを書き出すと、元の録音 / オケが書き出し結果に置き換わるため)
inline void protectSongAudio(ExportFileNames& names, TrackManager& tm)
{
    tm.forEachAudioClip([&names](AudioClip& c)
    {
        names.protect(c.getFile());
        if (c.getStretch().isActive()) names.protect(c.getStretch().source);
        return true;
    });
}

// 名前の欄に入力された文字 → ファイル名 (拡張子なし)。使えない文字 (/ : 等) を除き、空になったら fallback
inline juce::String mixFileName(const juce::String& typed, const juce::String& fallback)
{
    auto base = juce::File::createLegalFileName(typed.trim());
    // 名前に拡張子まで入力された時 ("song.mp3") に "song.mp3.mp3" にしない
    for (const char* ext : { ".wav", ".wave", ".aif", ".aiff", ".mp3" })
        if (base.endsWithIgnoreCase(ext))
        {
            base = base.dropLastCharacters((int) std::strlen(ext)).trimEnd();
            break;
        }
    return base.isEmpty() ? fallback : base;
}

template <typename Map, typename T> T valueOr(const Map& m, int key, T fallback)
{
    const auto it = m.find(key);
    return it != m.end() ? (T) it->second : fallback;
}

// トラック書き出し: 選んだトラック 1 本ずつ (ミュート中でも書き出す)
inline std::vector<Job> forTracks(TrackManager& tm, const ExportEngine::Options& chosen, ExportFileNames& names)
{
    std::vector<Job> jobs;
    for (const int ti : chosen.selectedTrackIndices)
    {
        auto* track = tm.getTrack(ti);
        if (track == nullptr || track->isClickTrack()) continue;
        auto name = juce::File::createLegalFileName(track->getName());
        if (name.isEmpty()) name = "Track" + juce::String(ti + 1);

        Job job { chosen, track->getName() };
        job.opts.stems                = false;
        job.opts.selectedTrackIndices = { ti };
        job.opts.numChannels          = juce::jlimit(1, 2, valueOr(chosen.trackChannelsMap, ti, 2));
        job.opts.preFader             = valueOr(chosen.trackPreFaderMap, ti, false);
        job.opts.file                 = names.pick(chosen.file, name, extensionOf(chosen.format));
        jobs.push_back(std::move(job));
    }
    return jobs;
}

// ミュートで聞こえないトラックか (フォルダのミュートは子にも効く)
inline bool isSilenced(const Track& t)
{
    return t.isMuted() || (t.getFolderParent() != nullptr && t.getFolderParent()->isMuted());
}

// CLICK が再生で鳴っている状態か (存在・非ミュート・ソロの規則)
inline bool isClickHeard(TrackManager& tm)
{
    auto* click = tm.getClickTrack();
    if (click == nullptr || click->isMuted()) return false;
    if (click->isSoloed()) return true;
    for (int ti = 0; ti < tm.getTrackCount(); ++ti)
        if (auto* t = tm.getTrack(ti); t != nullptr && t->isSoloed()) return false;
    return true;
}

// 2 ミックス: 1 件。全部のトラックがミュートなら空を返す
// (エンジンはトラックを指定するとミュートを無視するので、ここで除く。空のまま渡すと「全トラック」の意味になる)
inline std::vector<Job> forMix(TrackManager& tm, const ExportEngine::Options& chosen, ExportFileNames& names, const juce::String& projectName)
{
    const auto name = mixFileName(chosen.baseName, projectName);
    Job job { chosen, name };
    job.opts.stems = false;
    auto& included = job.opts.selectedTrackIndices;
    included.erase(std::remove_if(included.begin(), included.end(), [&tm](int ti)
                   { auto* t = tm.getTrack(ti); return t != nullptr && isSilenced(*t); }), included.end());
    if (included.empty()) return {};
    job.opts.includeClick = isClickHeard(tm);   // 画面のトラック一覧に CLICK は出ないため、専用の指示で渡す
    job.opts.file         = names.pick(chosen.file, name, extensionOf(chosen.format));
    return { std::move(job) };
}
} // namespace ExportJobs
