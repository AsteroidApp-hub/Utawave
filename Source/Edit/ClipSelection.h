// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>
#include <vector>
#include "../Tracks/TrackManager.h"

// クリップと、それがある場所。クリップは元に戻す・録音などで作り直されるので、覚えておいたものは
// 使う前に ClipLookup::locate で今の場所を探し直す
struct ClipRef
{
    Track*     track { nullptr };
    Lane*      lane { nullptr };
    AudioClip* clip { nullptr };
    int        trackIdx { -1 };
    int        laneIdx  { -1 };

    bool valid() const { return clip != nullptr; }
    bool operator==(const ClipRef& o) const { return clip == o.clip; }
};

struct MidiClipRef
{
    MidiClip* clip { nullptr };
    Track*    track { nullptr };
};

// 重なっている 2 つ (左の終わりが、右の始まりより後ろ)
struct CrossfadeRef
{
    AudioClip* clipA { nullptr };  // 左
    AudioClip* clipB { nullptr };  // 右
    bool valid() const { return clipA != nullptr && clipB != nullptr; }
    bool is(const AudioClip* a, const AudioClip* b) const { return valid() && clipA == a && clipB == b; }
};

// 番地を比べるだけなので、もう消えたクリップを渡しても安全
namespace ClipLookup
{
    ClipRef    locate(TrackManager&, const AudioClip*);        // もう無ければ valid() が false
    AudioClip* findByUid(TrackManager&, juce::int64 uid);
    Track*     ownerOf(TrackManager&, const MidiClip*);
}

/** 選んでいるクリップ (波形 / MIDI / クロスフェード)。 */
class ClipSelection
{
public:
    explicit ClipSelection(TrackManager& tm) : tracks(tm) {}

    std::function<void()> onChanged;   // 選択が変わった
    std::function<void()> onCleared;   // 全部外した (クリップが消えるかもしれないので、覚えている番地も捨てる)
    void notify() const { if (onChanged) onChanged(); }

    // ── 波形 ──
    ClipRef              primary;      // 最後に掴んだもの
    std::vector<ClipRef> others;       // 一緒に選んでいるもの
    CrossfadeRef         crossfade;

    std::vector<ClipRef> clips() const;                     // primary + others
    bool contains(const AudioClip*) const;
    void set(const std::vector<ClipRef>& list);             // 先頭が primary
    void toggle(const ClipRef&);                            // Shift + クリック
    void refresh();                                         // 残っているものだけに絞り、今の場所を引き直す

    // ── MIDI ──
    bool hasMidi() const { return ! midiClips.empty(); }
    bool contains(const MidiClip*) const;
    void setMidi(std::vector<MidiClipRef> list) { midiClips = std::move(list); }
    void toggleMidi(const MidiClipRef&);
    void refreshMidi() { midiClips = midi(); }
    std::vector<MidiClipRef> midi() const;                  // 今もあるものだけ。トラックも今の持ち主にする
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> midiByTrack() const;

    // ── 全部 ──
    void clear();
    void selectAllVisible();
    std::vector<std::pair<double, double>> spans() const;   // 選んでいるクリップの [始まり, 終わり]

private:
    TrackManager&            tracks;
    std::vector<MidiClipRef> midiClips;
};
