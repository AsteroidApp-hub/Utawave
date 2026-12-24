// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipSelection.h"
#include "EditActions.h"
#include <algorithm>

namespace ClipLookup
{
ClipRef locate(TrackManager& tracks, const AudioClip* clip)
{
    if (clip != nullptr)
        for (int ti = 0; ti < tracks.getTrackCount(); ++ti)
        {
            auto* track = tracks.getTrack(ti);
            for (int li = 0; li < track->getLaneCount(); ++li)
                for (auto& c : track->getLane(li)->clips)
                    if (c.get() == clip) return { track, track->getLane(li), c.get(), ti, li };
        }
    return {};
}

AudioClip* findByUid(TrackManager& tracks, juce::int64 uid)
{
    for (int ti = 0; ti < tracks.getTrackCount(); ++ti)
        for (int li = 0; li < tracks.getTrack(ti)->getLaneCount(); ++li)
            if (auto* c = EditActions::findClipByUid(*tracks.getTrack(ti)->getLane(li), uid)) return c;
    return nullptr;
}

Track* ownerOf(TrackManager& tracks, const MidiClip* clip)
{
    if (clip != nullptr)
        for (int ti = 0; ti < tracks.getTrackCount(); ++ti)
            for (int i = 0; i < tracks.getTrack(ti)->getMidiClipCount(); ++i)
                if (tracks.getTrack(ti)->getMidiClip(i) == clip) return tracks.getTrack(ti);
    return nullptr;
}
}

// ── 波形 ──
std::vector<ClipRef> ClipSelection::clips() const
{
    std::vector<ClipRef> all;
    if (primary.valid()) all.push_back(primary);
    all.insert(all.end(), others.begin(), others.end());
    return all;
}

bool ClipSelection::contains(const AudioClip* clip) const
{
    return primary.clip == clip || std::any_of(others.begin(), others.end(), [clip](const ClipRef& r) { return r.clip == clip; });
}

void ClipSelection::set(const std::vector<ClipRef>& list)
{
    primary = list.empty() ? ClipRef {} : list.front();
    others.assign(list.begin() + (list.empty() ? 0 : 1), list.end());
}

void ClipSelection::toggle(const ClipRef& ref)
{
    if (! primary.valid())     { primary = ref; return; }
    if (primary == ref) return;
    const auto found = std::find(others.begin(), others.end(), ref);
    if (found != others.end()) others.erase(found);
    else                       others.push_back(ref);
}

void ClipSelection::refresh()
{
    std::vector<ClipRef> live;
    for (auto& r : clips())
        if (const auto now = ClipLookup::locate(tracks, r.clip); now.valid()) live.push_back(now);
    set(live);
}

// ── MIDI ──
bool ClipSelection::contains(const MidiClip* clip) const
{
    return clip != nullptr && std::any_of(midiClips.begin(), midiClips.end(), [clip](const MidiClipRef& r) { return r.clip == clip; });
}

void ClipSelection::toggleMidi(const MidiClipRef& ref)
{
    const auto found = std::find_if(midiClips.begin(), midiClips.end(), [&](const MidiClipRef& r) { return r.clip == ref.clip; });
    if (found != midiClips.end()) midiClips.erase(found);
    else                          midiClips.push_back(ref);
}

std::vector<MidiClipRef> ClipSelection::midi() const
{
    std::vector<MidiClipRef> live;
    for (auto& r : midiClips)
        if (auto* owner = ClipLookup::ownerOf(tracks, r.clip)) live.push_back({ r.clip, owner });
    return live;
}

std::vector<std::pair<Track*, std::vector<MidiClip*>>> ClipSelection::midiByTrack() const
{
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> groups;
    for (auto& r : midi())
    {
        auto it = std::find_if(groups.begin(), groups.end(), [&r](auto& g) { return g.first == r.track; });
        if (it == groups.end()) it = groups.insert(groups.end(), { r.track, {} });
        it->second.push_back(r.clip);
    }
    return groups;
}

// ── 全部 ──
void ClipSelection::clear()
{
    primary = {};
    others.clear();
    crossfade = {};
    midiClips.clear();
    if (onCleared) onCleared();
    notify();
}

// 見えているクリップだけを選ぶ (閉じたフォルダの中と、折りたたんで隠しているテイクは除く。
// Cmd+A → Delete で、見えないテイクまで消さないため)
void ClipSelection::selectAllVisible()
{
    clear();
    std::vector<ClipRef> all;
    for (int ti = 0; ti < tracks.getTrackCount(); ++ti)
    {
        auto* track = tracks.getTrack(ti);
        const int lanes = track->getVisibleLaneCount();
        for (int li = 0; li < lanes; ++li)
            for (auto& c : track->getLane(li)->clips) all.push_back({ track, track->getLane(li), c.get(), ti, li });
        if (lanes > 0)
            for (int i = 0; i < track->getMidiClipCount(); ++i) midiClips.push_back({ track->getMidiClip(i), track });
    }
    set(all);
    notify();
}

std::vector<std::pair<double, double>> ClipSelection::spans() const
{
    std::vector<std::pair<double, double>> list;
    for (auto& r : clips()) list.push_back({ r.clip->getStartPosition(), r.clip->getEndPosition() });
    for (auto& r : midi())  list.push_back({ r.clip->getStartPosition(), r.clip->getEndPosition() });
    return list;
}
