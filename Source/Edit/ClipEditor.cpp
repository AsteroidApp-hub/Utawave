// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipEditor.h"
#include "ClipInsertGeometry.h"
#include "../MIDI/MidiClipCarve.h"
#include <algorithm>

std::function<void()> EditSession::forClip(const AudioClip& clip, std::function<void(const ClipRef&)> action)
{
    return [session = juce::WeakReference<EditSession>(this), uid = clip.getUid(), action = std::move(action)]
    {
        if (session == nullptr) return;
        if (const auto ref = ClipLookup::locate(session->tracks, ClipLookup::findByUid(session->tracks, uid)); ref.valid()) action(ref);
    };
}

// ── 変えて、積む ──
int ClipEditor::record(const std::vector<ClipState>& touched, const juce::String& name, Step step)
{
    std::vector<ClipState> before, after;
    bool fileChanged = false;
    for (auto& old : touched)
    {
        const auto now = ClipState::of(old.clip);
        if (! now.differsFrom(old, ClipState::kRounding))
        {
            if (now.differsFrom(old)) old.restore();   // 計算の端数だけの差は残さない
            continue;
        }
        fileChanged = fileChanged || now.file != old.file;
        before.push_back(old);
        after.push_back(now);
    }
    const int changed = (int) after.size();
    if (changed > 0)
    {
        if (step == Step::New) begin(name);
        // クリップは作り直されることがあるので、元に戻す時は通し番号で探し直す
        perform(new EditActions::ClipsPropertyAction(std::move(before), std::move(after), onEdited,
                                                     [this](juce::int64 uid) { return ClipLookup::findByUid(tracks, uid); }));
        if (fileChanged && onFilesChanged) onFilesChanged();
    }
    redraw();
    return changed;
}

int ClipEditor::change(const std::vector<AudioClip*>& clips, const std::function<void(AudioClip&)>& with,
                       const juce::String& name, Step step)
{
    std::vector<ClipState> before;
    for (auto* c : clips) before.push_back(ClipState::of(c));
    for (auto* c : clips) with(*c);
    return record(before, name, step);
}

// ── 1 つずつの操作 ──
AudioClip* ClipEditor::add(Track& track, Lane& lane, const ClipState& clip, juce::int64 behindUid)
{
    auto* action = new EditActions::ClipAddAction(&lane, clip, track.getFormatManager(), track.getThumbnailCache(), onEdited, behindUid);
    return perform(action) ? action->getAddedClip() : nullptr;
}

void ClipEditor::remove(Lane& lane, AudioClip* clip)
{
    perform(new EditActions::ClipDeleteAction(&lane, clip, onEdited));
}

void ClipEditor::cutIntoPieces(const ClipRef& ref, std::vector<EditActions::StripSilenceAction::Segment> keep, double fade)
{
    perform(new EditActions::StripSilenceAction(ref.lane, ref.clip, std::move(keep), fade, ref.track->getFormatManager(),
                                                ref.track->getThumbnailCache(), onEdited, discard));
}

void ClipEditor::split(const ClipRef& ref, double at)
{
    const auto beforeCut = CrossfadeKeeper::find(*ref.lane);
    perform(new EditActions::ClipSplitAction(ref.lane, ref.clip, at, ref.track->getFormatManager(),
                                             ref.track->getThumbnailCache(), onEdited, discard));
    keepCrossfades(*ref.lane, beforeCut);
}

void ClipEditor::recordLane(Track& track, Lane& lane, std::vector<ClipState> before)
{
    perform(new EditActions::LaneSnapshotAction(&lane, std::move(before), ClipState::allOf(&lane), track.getFormatManager(),
                                                track.getThumbnailCache(), onEdited, discard));
}

void ClipEditor::recordOrder(Lane& lane, const std::vector<juce::int64>& before)
{
    if (auto now = EditActions::LaneOrderAction::orderOf(lane); now != before)
        perform(new EditActions::LaneOrderAction(&lane, before, std::move(now), onEdited));
}

// ── 場所を空ける ──
ClipEditor::JoinFades ClipEditor::clearSpace(Track& track, Lane& lane, double from, double to, double crossfade,
                                             const std::vector<AudioClip*>& keep, CutEdge edge)
{
    using Kind = ClipInsertGeometry::OverlapKind;
    JoinFades joined;
    std::vector<AudioClip*> others;   // 途中でレーンの並びが変わるので、先に集める
    for (auto& c : lane.clips)
        if (std::find(keep.begin(), keep.end(), c.get()) == keep.end()) others.push_back(c.get());

    // 切り口のフェード。重ねる相手がいればクロスフェード、いなければ元のフェード (範囲の削除では短いフェード)
    auto fadeAt = [=](double joint, double original, double length)
    { return juce::jmin(joint > 0.001 ? joint : edge == CutEdge::ShortFade ? kShortFadeSecs : original, length * 0.5); };

    const auto crossfades = CrossfadeKeeper::find(lane);
    for (auto* c : others)
    {
        const auto plan = ClipInsertGeometry::planInsertOverlap(c->getStartPosition(), c->getEndPosition(),
                                                                from, to, to - from, crossfade, kOverlapEpsilonSecs);
        if (plan.kind == Kind::None) continue;
        if (plan.kind == Kind::Covered) { remove(lane, c); continue; }

        const auto whole = ClipState::of(c);
        auto right = whole;   // 範囲より後ろに残る分
        if (plan.kind != Kind::LeftCut)
        {
            right.trimStart(plan.rightFileOffsetDelta);
            right.startPos = plan.rightStart;
            right.duration = plan.rightDuration;
            right.fadeIn   = fadeAt(plan.rightFadeIn, whole.fadeIn, right.duration);
            joined.right   = juce::jmax(joined.right, plan.insFadeOut);
        }
        if (plan.kind == Kind::RightCut)
        {
            change({ c }, [&right](AudioClip& clip) { right.restoreTo(&clip); }, {}, Step::Same);
            continue;
        }
        joined.left = juce::jmax(joined.left, plan.insFadeIn);
        change({ c }, [&](AudioClip& clip)
        {
            clip.setDuration(plan.leftDuration);
            clip.setFadeOutSecs(fadeAt(plan.leftFadeOut, whole.fadeOut, plan.leftDuration));
        }, {}, Step::Same);
        if (plan.kind == Kind::Split)
        {
            const double joint = plan.rightFadeIn > 0.001 ? plan.rightFadeIn : (double) kShortFadeSecs;
            right.fadeIn      = juce::jmin(joint, right.duration * 0.5);
            right.fadeInCurve = FadeCurve::Linear;
            add(track, lane, right, whole.uid);   // 元のクリップと同じ前後関係に置く
        }
    }
    keepCrossfades(lane, crossfades, keep);
    return joined;
}

// ── 置く ──
std::vector<AudioClip*> ClipEditor::place(const std::vector<Placement>& list)
{
    std::vector<AudioClip*> placed;   // 一緒に置くもの同士は切らない (元の重なりのまま)
    for (auto& p : list)
    {
        auto clip = p.clip;
        const auto joined = clearSpace(*p.track, *p.lane, clip.startPos, clip.end(), kMinCrossfadeSecs, placed);
        if (joined.left  > 0.001) clip.fadeIn  = juce::jmin(joined.left,  clip.duration * 0.5);
        if (joined.right > 0.001) clip.fadeOut = juce::jmin(joined.right, clip.duration * 0.5);
        if (auto* added = add(*p.track, *p.lane, clip)) placed.push_back(added);
    }
    return placed;
}

void ClipEditor::keepCrossfades(Lane& lane, const CrossfadeKeeper::Snapshot& beforeCut, const std::vector<AudioClip*>& added)
{
    if (beforeCut.junctions.empty()) return;
    std::vector<ClipState> before;
    CrossfadeKeeper::shorten(lane, beforeCut,
        [&before](AudioClip* c)
        {
            if (std::none_of(before.begin(), before.end(), [c](const ClipState& b) { return b.clip == c; })) before.push_back(ClipState::of(c));
        },
        [&added](AudioClip* c) { return std::find(added.begin(), added.end(), c) != added.end(); });
    record(before, {}, Step::Same);
}

// 隣のクリップと重なっている端のフェードは、クロスフェードのためのもの。持っていった先に相手はいないので
// 短くする (そのまま持っていくと、無音から立ち上がる長いフェードになる)
ClipState ClipEditor::withoutCrossfades(AudioClip& clip, const Lane& lane)
{
    auto overlapped = [&](double edge)
    {
        return std::any_of(lane.clips.begin(), lane.clips.end(), [&](const std::unique_ptr<AudioClip>& other)
        { return other.get() != &clip && other->getStartPosition() < edge - 0.001 && other->getEndPosition() > edge + 0.001; });
    };
    auto s = ClipState::of(&clip);
    const double shortFade = juce::jmin((double) kShortFadeSecs, s.duration * 0.5);
    if (overlapped(s.startPos)) s.fadeIn  = shortFade;
    if (overlapped(s.end()))    s.fadeOut = shortFade;
    return s;
}

// ── MIDI ──
void ClipEditor::replaceMidi(Track& track, std::vector<MidiClip*> removed, std::vector<NewMidiClip> added, Step step)
{
    const auto changed = [this]
    {
        if (onMidiReplaced) onMidiReplaced();
        edited();
        redraw();
    };
    if (step == Step::New) begin();
    perform(new EditActions::MidiClipReplaceAction(&track, std::move(removed), std::move(added), changed,
                                                   [this](MidiClip* c) { if (onMidiWillBeRemoved) onMidiWillBeRemoved(c); }));
}

void ClipEditor::placeMidi(Track& track, std::vector<NewMidiClip> clips, Step step)
{
    std::vector<std::pair<double, double>> ranges;   // 実際に置く所だけ (間の空きにある既存のクリップは消さない)
    for (const auto& c : clips) ranges.push_back({ c.startPos, c.startPos + c.duration });
    std::vector<MidiClip*>   removed;
    std::vector<NewMidiClip> added;
    MidiClipCarve::carveRanges(track, std::move(ranges), removed, added);
    for (auto& c : clips) added.push_back(std::move(c));
    replaceMidi(track, std::move(removed), std::move(added), step);
}

void ClipEditor::clearMidi(Track& track, double from, double to)
{
    std::vector<MidiClip*>   removed;
    std::vector<NewMidiClip> added;
    MidiClipCarve::carveRange(track, from, to, removed, added);
    if (! removed.empty()) replaceMidi(track, std::move(removed), std::move(added), Step::Same);
}

void ClipEditor::clearMidiUnder(MidiClip& clip)
{
    auto* track = ClipLookup::ownerOf(tracks, &clip);
    if (track == nullptr) return;
    std::vector<MidiClip*>   removed { &clip };   // clip 自身は切り抜かない
    std::vector<NewMidiClip> added;
    MidiClipCarve::carveRange(*track, clip.getStartPosition(), clip.getEndPosition(), removed, added);
    removed.erase(removed.begin());
    if (! removed.empty()) replaceMidi(*track, std::move(removed), std::move(added), Step::Same);
}

void ClipEditor::recordMidiBounds(MidiClip& clip, double oldStart, double oldDuration)
{
    perform(new EditActions::MidiClipPropertyAction(&clip, oldStart, oldDuration, clip.getStartPosition(), clip.getDuration(),
                                                    [this] { edited(); redraw(); }));
}

void ClipEditor::recordMidiNotes(MidiClip& clip, juce::MidiMessageSequence before, juce::MidiMessageSequence after)
{
    perform(new EditActions::MidiSequenceAction(&clip, std::move(before), std::move(after), [this](MidiClip* c)
    {
        if (onMidiNotesChanged) onMidiNotesChanged(c);
        edited();
        redraw();
    }));
}
