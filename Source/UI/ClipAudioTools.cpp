// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipAudioTools.h"
#include "Notice.h"
#include "ProgressJob.h"
#include "StripSilenceDialog.h"
#include "../Audio/BpmDetector.h"
#include "../Audio/LufsMeter.h"
#include "../Audio/SoundFileWriter.h"
#include "../Edit/ClipMixdown.h"
#include "../Edit/SilenceDetector.h"
#include "../Localisation.h"
#include <algorithm>

// ── 結合 ────────────────────────────────────────────────────────────
namespace
{
using Readers = std::vector<std::unique_ptr<juce::AudioFormatReader>>;

// 結合する全部のファイルを開く。1 つでも扱えなければ、その理由を返す (何も変えない)
juce::String openAll(const std::vector<ClipRef>& clips, juce::AudioFormatManager& formats, Readers& readers)
{
    for (auto& r : clips)
    {
        if (r.clip->getAra().isRendered())
            return tr(u8"ARA を使っているクリップは結合できません。先に右クリックの「レンダー」で音声ファイルにしてください。");
        readers.emplace_back(formats.createReaderFor(r.clip->getFile()));
        auto* reader = readers.back().get();
        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels <= 0)
            return tr(u8"元の音声ファイルが見つかりませんでした。");
        if (std::abs(reader->sampleRate - readers.front()->sampleRate) > 0.5)
            return tr(u8"サンプリングレートの違う音声は結合できません。");
    }
    return {};
}
}

void ClipAudioTools::consolidate(EditSession& s, juce::File folder)
{
    s.selection.refresh();
    const auto all = s.selection.clips();
    if (all.size() < 2) return;
    auto* const track = all.front().track;
    auto* const lane  = all.front().lane;
    if (std::any_of(all.begin(), all.end(), [&](const ClipRef& r) { return r.lane != lane; })) return;   // 同じ行の中だけ

    // 重なりの前後関係を再生と合わせるため、レーンの並び順にする (選んだ順ではなく)
    std::vector<ClipRef> ordered;
    for (auto& c : lane->clips)
        for (auto& r : all) if (r.clip == c.get()) ordered.push_back(r);

    const auto fail = [](const juce::String& reason) { Notice::warn(tr(u8"クリップを結合できませんでした"), reason); };
    Readers readers;
    if (const auto reason = openAll(ordered, track->getFormatManager(), readers); reason.isNotEmpty()) return fail(reason);

    std::vector<AudioClip*> clips;
    int channels = 1;
    double start = ordered.front().clip->getStartPosition(), end = start;
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        clips.push_back(ordered[i].clip);
        channels = juce::jmax(channels, juce::jmin(2, (int) readers[i]->numChannels));
        start    = juce::jmin(start, ordered[i].clip->getStartPosition());
        end      = juce::jmax(end,   ordered[i].clip->getEndPosition());
    }
    const double rate = readers.front()->sampleRate, length = end - start;
    if (length < 0.05 || length * rate > 1.0e9) return;

    // 範囲が長いと数 GB になる。確保に失敗すると例外でアプリごと落ちるため、案内して止める
    juce::AudioBuffer<float> mix;
    try
    {
        mix.setSize(channels, (int) std::ceil(length * rate) + 1);
    }
    catch (const std::bad_alloc&)
    {
        return fail(tr(u8"結合する範囲が長すぎて、メモリが足りませんでした。結合するクリップを減らしてください。"));
    }
    mix.clear();
    ClipMixdown::mix(clips, readers, rate, start, mix);
    readers.clear();

    // プロジェクトの Audio フォルダへ書く (外に置くと、プロジェクトを移した時に音が出なくなる)
    if (folder == juce::File()) folder = clips.front()->getFile().getParentDirectory();
    folder.createDirectory();
    const auto file = folder.getChildFile("Consolidated_" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S") + ".wav")
                            .getNonexistentSibling(false);
    SoundFileWriter out(file, { rate, channels, 32, true, {} });
    if (! out.write(mix) || ! out.finish())
        return fail(tr(u8"音声ファイルを書き出せませんでした。ディスクの空き容量を確認してください。"));

    // 元のクリップと入れ替える (1 つの Undo)
    s.edit.begin();
    for (auto* c : clips) s.edit.remove(*lane, c);
    ClipState joined;
    joined.file     = file;
    joined.startPos = start;
    joined.duration = length;
    joined.name     = "Consolidated";
    joined.colour   = track->getColour();
    s.edit.add(*track, *lane, joined);
    s.selection.clear();
    s.edit.redraw();
}

// ── 無音カット ──────────────────────────────────────────────────────
void ClipAudioTools::askStripSilence(EditSession& s, const ClipRef& ref)
{
    // 画面を開いている間に、録音などでクリップが消えたり別の行へ移ったりすることがある
    StripSilenceDialog::open([session = juce::WeakReference<EditSession>(&s), uid = ref.clip->getUid()]
                             (const StripSilenceDialog::Settings& chosen)
    {
        if (session == nullptr) return;
        if (const auto now = ClipLookup::locate(session->tracks, ClipLookup::findByUid(session->tracks, uid)); now.valid())
            stripSilence(*session, now, { chosen.thresholdDb, chosen.minSilenceMs / 1000.0, chosen.padBeforeMs / 1000.0,
                                          chosen.padAfterMs / 1000.0, chosen.fadeMs / 1000.0 });
    });
}

void ClipAudioTools::stripSilence(EditSession& s, const ClipRef& ref, const Silence& settings)
{
    const auto silence = SilenceDetector::detect(ref.clip->getFile(), ref.clip->getFileOffset(), ref.clip->getDuration(),
                                                 juce::Decibels::decibelsToGain((float) settings.thresholdDb), settings.minSecs,
                                                 ref.track->getFormatManager());
    if (silence.empty())
        return Notice::info(tr(u8"無音区間なし"), tr(u8"指定条件で無音区間は見つかりませんでした。"));

    std::vector<EditActions::StripSilenceAction::Segment> keep;
    for (auto& r : SilenceDetector::regionsToKeep(silence, ref.clip->getDuration(), settings.padBefore, settings.padAfter))
        keep.push_back({ r.start, r.end });
    if (keep.empty())
        return Notice::warn(tr(u8"全体が無音"), tr(u8"クリップ全体が無音と判定されました。実行を中止します。"));

    s.edit.begin();
    s.edit.cutIntoPieces(ref, std::move(keep), settings.fade);
    s.selection.clear();
    s.edit.redraw();
}

// ── テンポの検出 (ファイル全体を読むので、進み具合の窓を出す) ───────────
void ClipAudioTools::detectTempo(EditSession& s, const ClipRef& ref, std::function<void(double)> useIt)
{
    const auto title = tr(u8"テンポ検出");
    double bpmFound = 0.0;
    const auto result = ProgressJob::run(title, [&, file = ref.clip->getFile(), offset = ref.clip->getFileOffset(),
                                                 length = ref.clip->getDuration()](ProgressJob& job)
    {
        job.status(tr(u8"テンポを検出中…"));
        bpmFound = BpmDetector::detect(file, ref.track->getFormatManager(), offset, length, job.progressFn());
        return bpmFound > 0.0;
    });
    if (result == ProgressJob::Result::cancelled) return;
    if (result == ProgressJob::Result::failed)
        return Notice::warn(title, tr(u8"テンポを検出できませんでした。\nクリップが短すぎるか、明確なビートが見つかりません。"));

    Notice::ask(title, tr(u8"検出されたテンポ: ") + juce::String(juce::roundToInt(bpmFound)) + " BPM\n\n" + tr(u8"プロジェクトに適用しますか?"),
                tr(u8"適用"), [session = juce::WeakReference<EditSession>(&s), useIt = std::move(useIt), bpmFound]
                { if (session != nullptr && useIt) useIt(bpmFound); });
}

// ── ラウドネスを合わせる ─────────────────────────────────────────────
void ClipAudioTools::matchLoudness(EditSession& s, const ClipRef& ref, double target)
{
    const float  gain     = ref.clip->getGain();
    const double measured = LufsMeter::measureFileSegment(ref.clip->getFile(), ref.track->getFormatManager(),
                                                          ref.clip->getFileOffset(), ref.clip->getDuration(), gain);
    if (! std::isfinite(measured))
        return Notice::warn(tr(u8"ラウドネス測定"), tr(u8"ラウドネスを測定できませんでした。\nクリップが短すぎるか、無音が多すぎます。"));

    const double change = target - measured, now = juce::Decibels::gainToDecibels((double) gain, -240.0);
    const auto db = [](double v) { return (v >= 0.0 ? "+" : "") + juce::String(v, 1) + " dB"; };
    Notice::ask(tr(u8"ラウドネス調整"),
                tr(u8"現在のラウドネス: ") + juce::String(measured, 1) + " LUFS\n"
                + tr(u8"ターゲット: ") + juce::String(target, 1) + " LUFS\n"
                + tr(u8"クリップゲイン: ") + db(now) + juce::String::fromUTF8(u8" → ") + db(now + change) + " (" + db(change) + ")\n\n"
                + tr(u8"適用しますか?"),
                tr(u8"適用"), s.forClip(*ref.clip, [&s, next = gain * (float) std::pow(10.0, change / 20.0)](const ClipRef& r)
                { s.edit.change({ r.clip }, [next](AudioClip& c) { c.setGain(next); }); }));
}
