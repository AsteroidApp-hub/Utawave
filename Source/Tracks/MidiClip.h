// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace MidiNotes
{
// 時刻順に並べる。同じ高さの音が続く時は、前の音を次の音の頭までで止める。
// グリッドで並べた連打は「開始 + 長さ」の端数で前の音の終わりが次の音の頭をわずかに越えることが
// あり、そのままだと note-off が次の音の後ろに並んで、次の音が長さ 0 になる (= 音が消える)。
// events は note-on の直後にその音の note-off が並ぶこと (MidiClip::appendPlayableEvents の形)
inline void sortForPlayback(std::vector<juce::MidiMessage>& events)
{
    struct Group { double time; size_t first, count; };
    std::vector<Group> groups;
    groups.reserve(events.size());
    for (size_t i = 0; i < events.size();)
    {
        const size_t count = events[i].isNoteOn() && i + 1 < events.size() && events[i + 1].isNoteOff() ? 2 : 1;
        groups.push_back({ events[i].getTimeStamp(), i, count });
        i += count;
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.time < b.time; });

    std::vector<double> nextOn((size_t) 16 * 128, -1.0), laterOn((size_t) 16 * 128, -1.0);
    for (size_t g = groups.size(); g-- > 0;)
    {
        const auto& on = events[groups[g].first];
        if (! on.isNoteOn()) continue;
        const auto   key = (size_t) ((on.getChannel() - 1) * 128 + on.getNoteNumber());
        const double t   = on.getTimeStamp();
        if (nextOn[key] > t + 1.0e-6) laterOn[key] = nextOn[key];   // 同時に始まる音は「次」に数えない
        nextOn[key] = t;
        if (groups[g].count == 2 && laterOn[key] >= 0.0)
        {
            auto& off = events[groups[g].first + 1];
            off.setTimeStamp(juce::jmin(off.getTimeStamp(), laterOn[key]));
        }
    }

    std::vector<juce::MidiMessage> sorted;
    sorted.reserve(events.size());
    for (const auto& g : groups)
        for (size_t k = 0; k < g.count; ++k) sorted.push_back(std::move(events[g.first + k]));
    std::stable_sort(sorted.begin(), sorted.end(), [](const juce::MidiMessage& a, const juce::MidiMessage& b)
                     { return a.getTimeStamp() < b.getTimeStamp(); });
    events.swap(sorted);
}

// 同じ高さで同時に始まる音は、長い方の 1 つだけ残す (シーケンスでは区別できず、片方が長さ 0 の音になって残る)。
// 音を移動・クォンタイズして重なった時や、クリップをまとめた時に起きる。events は sortForPlayback と同じ形
inline void dropDoubles(std::vector<juce::MidiMessage>& events)
{
    struct Placed { double on, off; size_t at; };
    std::map<int, std::vector<Placed>> byKey;
    std::vector<bool> drop(events.size(), false);
    for (size_t i = 0; i + 1 < events.size(); ++i)
    {
        if (! events[i].isNoteOn() || ! events[i + 1].isNoteOff()) continue;
        auto& placed = byKey[events[i].getChannel() * 128 + events[i].getNoteNumber()];
        const Placed now { events[i].getTimeStamp(), events[i + 1].getTimeStamp(), i };
        const auto same = std::find_if(placed.begin(), placed.end(), [&now](const Placed& p) { return std::abs(p.on - now.on) <= 1.0e-6; });
        if (same == placed.end()) { placed.push_back(now); continue; }
        const size_t shorter = now.off > same->off ? same->at : now.at;
        drop[shorter] = drop[shorter + 1] = true;
        if (shorter == same->at) *same = now;
    }
    size_t kept = 0;
    for (size_t i = 0; i < events.size(); ++i)
        if (! drop[i]) { if (kept != i) events[kept] = std::move(events[i]); ++kept; }
    events.resize(kept);
}

// events (sortForPlayback と同じ形) をシーケンスへ書く
inline void writeTo(juce::MidiMessageSequence& seq, std::vector<juce::MidiMessage> events)
{
    dropDoubles(events);
    sortForPlayback(events);
    seq.clear();
    for (const auto& m : events) seq.addEvent(m);
    seq.updateMatchedPairs();
}
}

/**
    MIDI クリップ。タイムライン上の時刻範囲と juce::MidiMessageSequence を保持する。
    シーケンス内のイベント時刻はクリップ先頭からの秒数で管理する。
*/
class MidiClip
{
public:
    MidiClip(double startPos, double durationSecs)
        : startPosition(startPos), duration(juce::jmax(0.0, durationSecs)) {}

    std::unique_ptr<MidiClip> createCopy() const
    {
        auto copy = std::make_unique<MidiClip>(startPosition, duration);
        copy->name     = name;
        copy->colour   = colour;
        copy->channel  = channel;
        copy->sequence = sequence;
        return copy;
    }

    double getStartPosition() const { return startPosition; }
    double getDuration()      const { return duration; }
    double getEndPosition()   const { return startPosition + duration; }
    const juce::String& getName() const { return name; }
    juce::Colour getColour()  const { return colour; }
    int  getChannel()         const { return channel; }
    bool isDrumChannel()      const { return channel == 9; }   // MIDI ch10 (0-based 9)

    void setStartPosition(double pos) { startPosition = pos; }
    void setDuration(double d)        { duration = juce::jmax(0.0, d); }
    void setName(const juce::String& n) { name = n; }
    void setColour(juce::Colour c)    { colour = c; }
    void setChannel(int ch)           { channel = juce::jlimit(0, 15, ch); }

    juce::MidiMessageSequence&       getSequence()       { return sequence; }
    const juce::MidiMessageSequence& getSequence() const { return sequence; }

    // 再生/書き出しで鳴らすイベント。クリップの範囲 [0, 尺) の外は鳴らさず、範囲内で始まって
    // 外まで伸びるノートはクリップの終わりで止める (右端を縮めると見えないノートが鳴っていた)。
    // timeOffset はタイムスタンプに足す値 (通常はクリップの開始位置)。ノートは on→off の順で並ぶ
    void appendPlayableEvents(std::vector<juce::MidiMessage>& out, double timeOffset) const
    {
        juce::MidiMessageSequence seq(sequence);   // 対応関係を必ず付け直す (元は触らない)
        seq.updateMatchedPairs();
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto* ev = seq.getEventPointer(i);
            auto m = ev->message;
            const double t = m.getTimeStamp();
            if (m.isNoteOff()) continue;                 // on 側でまとめて出す
            if (t < 0.0 || t >= duration) continue;
            m.setTimeStamp(t + timeOffset);
            out.push_back(m);
            if (! m.isNoteOn()) continue;
            auto off = ev->noteOffObject != nullptr ? ev->noteOffObject->message
                                                    : juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
            const double offT = ev->noteOffObject != nullptr ? juce::jmin(off.getTimeStamp(), duration) : duration;
            off.setTimeStamp(juce::jmax(t, offT) + timeOffset);
            out.push_back(off);
        }
    }

    // ── 編集機能 ──
    // 全ノートを半音単位で移調（範囲外は -127..127 にクランプ）
    void transposeSemitones(int semitones)
    {
        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            auto* ev = sequence.getEventPointer(i);
            auto& m = ev->message;
            if (m.isNoteOnOrOff())
            {
                const int newNote = juce::jlimit(0, 127, m.getNoteNumber() + semitones);
                m.setNoteNumber(newNote);
            }
        }
    }
    // 全ノートのベロシティに倍率を掛ける（0.0〜2.0 程度を想定）
    void scaleVelocity(float factor)
    {
        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            auto* ev = sequence.getEventPointer(i);
            auto& m = ev->message;
            if (m.isNoteOn())
            {
                int v = juce::jlimit(1, 127, juce::roundToInt(m.getVelocity() * factor));
                m.setVelocity((float) v / 127.0f);
            }
        }
    }

    // ノート範囲（描画時のスケーリングに使う）。空シーケンスでは {60, 72} を返す
    void getNoteRange(int& minNote, int& maxNote) const
    {
        minNote = 127; maxNote = 0;
        bool any = false;
        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            const auto& m = sequence.getEventPointer(i)->message;
            if (m.isNoteOn())
            {
                minNote = juce::jmin(minNote, m.getNoteNumber());
                maxNote = juce::jmax(maxNote, m.getNoteNumber());
                any = true;
            }
        }
        if (!any) { minNote = 60; maxNote = 72; }
    }

private:
    double startPosition { 0.0 };
    double duration      { 0.0 };
    juce::String name;
    juce::Colour colour { juce::Colour(0xff7a5aa5) };   // MIDI は紫系で区別
    int channel { 0 };
    juce::MidiMessageSequence sequence;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiClip)
};
