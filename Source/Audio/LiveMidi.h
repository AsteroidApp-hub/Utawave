// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>

struct PlaybackSnapshot;

/** 曲のクリップではない MIDI: ピアノロールなどの試聴と、MIDI キーボード。
    溜めておき、音のスレッドがブロックの先頭で受け取る (取り込み中でロックが取れなければ、次のブロックで)。 */
class LiveMidi
{
public:
    LiveMidi() { events.ensureSize(4096); }

    // ── 画面から ──
    void preview(int track, int note, float velocity, bool on);   // 内蔵シンセで 1 音
    void stopAllNotes();                                          // 全トラックの内蔵シンセを止める
    void setTarget(int track)          { target.store(track); }   // キーボードで鳴らすトラック (−1 = 無し)
    int  getTarget() const             { return target.load(); }
    // ── MIDI のスレッドから ──
    void push(const juce::MidiMessage&);

    // ── 音のスレッドから ──
    void receive(PlaybackSnapshot&, int targetNow);               // 試聴とキーボード。内蔵シンセへはここで直接渡す
    const juce::MidiBuffer& getEvents() const { return events; }  // このブロックでキーボードから来たもの (INS の音源へ渡す)
    // 弾く先を切り替えた後、INS の音源で押しっぱなしの音を止めるトラック (−1 = 無し)
    int  getTrackToSilence() const     { return silence; }
    void silenced()                    { silence = -1; }

private:
    void playPreviews(PlaybackSnapshot&);
    void takeKeyboardEvents();

    struct Preview { int track, note; float velocity; bool on; };   // note < 0 = 全部止める
    juce::CriticalSection          previewLock, keyboardLock;
    std::vector<Preview>           previews;
    std::vector<juce::MidiMessage> played;
    std::atomic<int>               target { -1 };

    juce::MidiBuffer               events;                          // ここから下は音のスレッドだけ
    int                            lastTarget { -1 }, silence { -1 };
};
