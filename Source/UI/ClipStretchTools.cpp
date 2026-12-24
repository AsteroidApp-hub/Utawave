// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipStretchTools.h"
#include "Notice.h"
#include "ProgressJob.h"
#include "../Audio/KeyChange.h"
#include "../Audio/PitchEngine.h"
#include "../Edit/ClipStretchMath.h"
#include "../Localisation.h"

namespace
{
namespace Math = ClipStretchMath;

// クリップが鳴らしている元の音 (伸縮・キー変更する前のファイル) と、その中の範囲
struct Original
{
    juce::File       file;
    Math::SourceSpan span;
    double           ratio;
    int              semitones;
};

Original originalOf(const AudioClip& c)
{
    const auto& st = c.getStretch();
    if (st.isActive())
        return { st.source, Math::spanOf(c.getFileOffset(), c.getDuration(), true, st.ratio, st.srcStart),
                 st.ratio, juce::roundToInt(st.semitones) };
    const auto origin = KeyChange::originOf(c.getFile());
    return { origin.file, { c.getFileOffset(), c.getDuration() }, 1.0, origin.semitones };
}

// 作った (または前に作ってあった) ファイルと、クリップがその中のどこを鳴らすか
struct Rendered
{
    juce::File      file;
    ClipStretch     stretch;   // 伸縮しない時は空
    Math::Placement place;
};

// 同じ名前のファイルが既にあれば使い回す。失敗は案内し、キャンセルなら黙って false
bool makeFile(const juce::File& file, const juce::String& progressTitle, const juce::String& failTitle,
              const juce::String& failText, const std::function<bool(const std::function<bool(double)>&)>& render)
{
    if (file.existsAsFile()) return true;
    const auto result = ProgressJob::run(progressTitle, [&](ProgressJob& job) { return render(job.progressFn()); });
    if (result == ProgressJob::Result::done) return true;
    file.deleteFile();
    if (result == ProgressJob::Result::failed) Notice::warn(failTitle, failText);
    return false;
}
}

int ClipStretchTools::replaceFiles(EditSession& s, const std::map<juce::String, juce::File>& fileMap, const juce::String& undoName)
{
    auto mapped = [&fileMap](const juce::File& f)
    {
        const auto it = fileMap.find(f.getFullPathName());
        return it != fileMap.end() ? it->second : f;
    };
    std::vector<AudioClip*> clips;
    s.tracks.forEachAudioClip([&](AudioClip& c) { clips.push_back(&c); return true; });
    return s.edit.change(clips, [&](AudioClip& c)
    {
        if (const auto f = mapped(c.getFile()); f != c.getFile()) c.replaceFile(f);
        auto stretch = c.getStretch();
        if (! stretch.isActive()) return;
        stretch.source = mapped(stretch.source);
        c.setStretch(stretch);
    }, undoName);
}

bool ClipStretchTools::apply(EditSession& s, Track* track, AudioClip* clip, double ratio, bool anchorEnd, std::optional<int> newKey)
{
    if (track == nullptr || clip == nullptr) return false;
    const auto original  = originalOf(*clip);
    const int  semitones = newKey.value_or(original.semitones);
    const auto title     = newKey.has_value() ? tr(u8"キー変更") : tr(u8"タイムストレッチ");
    ratio = Math::clampRatio(std::round(ratio * 10000.0) / 10000.0);

    auto& formats = track->getFormatManager();
    const double start = clip->getStartPosition(), end = clip->getEndPosition(), oldLength = clip->getDuration();
    const auto missing = [&title] { Notice::warn(title, tr(u8"元の音声ファイルが見つかりませんでした。")); return false; };
    if (! original.file.existsAsFile()) return missing();

    Rendered made;
    if (Math::isUnity(ratio))
    {
        // 元の音をそのまま、またはキーだけを変えたファイルを使う
        made.place = Math::placeUnstretched(original.span, start, end, anchorEnd);
        made.file  = semitones == 0 ? original.file : KeyChange::fileFor(original.file, semitones);
        if (! makeFile(made.file, tr(u8"キーを ") + KeyChange::signedText(semitones) + tr(u8" へ変換中..."),
                       title, tr(u8"ピッチシフト処理に失敗しました。"), [&](const auto& progress)
                       { return PitchEngine::processFile(original.file, made.file, formats, semitones, 32, progress); }))
            return false;
    }
    else
    {
        double rate = 0.0, sourceLength = 0.0;
        if (std::unique_ptr<juce::AudioFormatReader> r { formats.createReaderFor(original.file) }; r != nullptr && r->sampleRate > 0.0)
        {
            rate         = r->sampleRate;
            sourceLength = (double) r->lengthInSamples / rate;
        }
        if (rate <= 0.0) return missing();

        // クリップの範囲と前後の余白だけを作る。範囲はサンプルの境目に揃えて、クリップの位置と一致させる
        auto region = Math::renderRegion(original.span, sourceLength);
        const auto from  = (juce::int64) std::llround(region.start * rate);
        const auto count = (juce::int64) std::llround(region.duration * rate);
        region = { (double) from / rate, (double) count / rate };

        made.place   = Math::place(original.span, ratio, region, start, end, anchorEnd);
        made.stretch.ratio     = ratio;
        made.stretch.source    = original.file;
        made.stretch.srcStart  = region.start;
        made.stretch.semitones = semitones;
        made.file = original.file.getSiblingFile(original.file.getFileNameWithoutExtension()
            + "_st" + juce::String(juce::roundToInt(ratio * 10000.0))
            + (semitones != 0 ? "_k" + KeyChange::signedText(semitones) : juce::String())
            + "_" + juce::String(from) + "_" + juce::String(count) + ".wav");
        if (! makeFile(made.file, tr(u8"タイムストレッチ中..."), title, tr(u8"タイムストレッチの処理に失敗しました。"), [&](const auto& progress)
                       { return PitchEngine::renderRegion(original.file, made.file, formats, from, count, semitones, ratio, progress); }))
            return false;
    }

    s.edit.change({ clip }, [&](AudioClip& c)
    {
        if (c.getFile() != made.file) c.replaceFile(made.file);
        c.setStretch(made.stretch);
        c.setStartPosition(made.place.startPos);
        c.setDuration(made.place.duration);
        c.setFileOffset(made.place.fileOffset);
        if (oldLength > 0.0)   // 音量の線も同じ比率で伸び縮みさせる
            for (auto& point : c.getGainPointsRW()) point.time *= made.place.duration / oldLength;
    }, newKey.has_value() ? "Change key" : "Time stretch");
    return true;
}

// 伸縮の倍率はそのままで、キーだけを変える。必ず元の音から作る (変えた音をさらに変えると劣化が重なる)
void ClipStretchTools::changeKey(EditSession& s, const ClipRef& ref, int semitones)
{
    if (const auto now = originalOf(*ref.clip); now.semitones != semitones)
        apply(s, ref.track, ref.clip, now.ratio, /*anchorEnd*/ false, semitones);
}
