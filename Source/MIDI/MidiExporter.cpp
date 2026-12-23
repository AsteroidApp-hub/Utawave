// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MidiExporter.h"
#include "../Tracks/TrackManager.h"
#include "../Tracks/Track.h"
#include "../Tracks/MidiClip.h"
#include "../AppSettings.h"
#include "../Localisation.h"

namespace
{
    constexpr int kPPQ = 960;  // ticks per quarter note (書き出し解像度)

    int microsPerQuarter(double bpm)
    {
        bpm = juce::jmax(1.0, bpm);
        return juce::jmin(0xffffff, juce::roundToInt(60000000.0 / bpm));   // SMF のテンポは 3 バイトまで
    }

    // 絶対タイムライン秒 → ティック。AppSettings のテンポマップ (bpmChanges) を考慮した
    // 累積拍数を使うため、途中テンポ変化があっても正しい位置になる。
    double secsToTicks(const AppSettings& s, double absSec)
    {
        return s.beatsAtTime(absSec) * (double) kPPQ;
    }

    // 1-based 小節の開始ティック。アプリのモデルでは 1 拍 = 四分音符・1 小節 = numerator 拍
    // として扱う (拍子の分母は小節長計算に使わない)。ティックは拍数に比例するためテンポ非依存。
    double barStartTicks(const AppSettings& s, int bar1)
    {
        double beats = 0.0;
        for (int b = 1; b < bar1; ++b)
        {
            int n, d; s.getMeterAtBar(b, n, d);
            beats += juce::jmax(1, n);
        }
        return beats * (double) kPPQ;
    }

    // 1 本目: 曲のテンポと拍子
    juce::MidiMessageSequence conductorTrack(const AppSettings& s)
    {
        using Message = juce::MidiMessage;
        juce::MidiMessageSequence out;
        out.addEvent(Message::tempoMetaEvent(microsPerQuarter(s.initialBpm)), 0.0);
        out.addEvent(Message::timeSignatureMetaEvent(s.meterNumerator, s.meterDenominator), 0.0);
        for (const auto& c : s.bpmChanges)
            out.addEvent(Message::tempoMetaEvent(microsPerQuarter(c.bpm)), secsToTicks(s, c.timeSec));
        for (const auto& c : s.meterChanges)
            out.addEvent(Message::timeSignatureMetaEvent(c.numerator, c.denominator), barStartTicks(s, c.barIndex + 1));
        out.sort();
        return out;
    }

    bool isPlayable(const juce::MidiMessage& m)
    {
        return m.isNoteOnOrOff() || m.isPitchWheel() || m.isController() || m.isProgramChange()
            || m.isAftertouch() || m.isChannelPressure();
    }

    // 1 トラック分。トラックの移調とクリップのチャンネル (10 = ドラム) を反映する。notes = 書いたノートの数
    juce::MidiMessageSequence noteTrack(const Track& track, const AppSettings& s, int& notes)
    {
        std::vector<juce::MidiMessage> events { juce::MidiMessage::textMetaEvent(3, track.getName()) };   // 3 = トラック名
        const int transpose = track.getTotalTransposeSemitones();
        notes = 0;
        for (int i = 0; i < track.getMidiClipCount(); ++i)
        {
            const auto* clip = track.getMidiClip(i);
            if (clip == nullptr) continue;
            // 再生と同じく、クリップの範囲の中だけ (はみ出したノートは終わりで止める)
            std::vector<juce::MidiMessage> played;
            clip->appendPlayableEvents(played, clip->getStartPosition());
            for (auto& m : played)
            {
                if (! isPlayable(m)) continue;
                if (transpose != 0 && m.isNoteOnOrOff())
                    m.setNoteNumber(juce::jlimit(0, 127, m.getNoteNumber() + transpose));
                m.setChannel(juce::jlimit(1, 16, clip->getChannel() + 1));   // 0 始まり → 1 始まり
                m.setTimeStamp(secsToTicks(s, m.getTimeStamp()));
                if (m.isNoteOn()) ++notes;
                events.push_back(m);
            }
        }
        juce::MidiMessageSequence out;
        MidiNotes::writeTo(out, std::move(events));
        return out;
    }
}

MidiExporter::Result MidiExporter::save(const juce::File& dest, const TrackManager& tracks, const AppSettings& settings)
{
    Result r;
    juce::MidiFile file;
    file.setTicksPerQuarterNote(kPPQ);
    file.addTrack(conductorTrack(settings));
    for (int i = 0; i < tracks.getTrackCount(); ++i)
    {
        const auto* track = tracks.getTrack(i);
        if (track == nullptr || ! track->isMidiTrack()) continue;
        int notes = 0;
        const auto sequence = noteTrack(*track, settings, notes);
        if (notes == 0) continue;   // ノートの無いトラックは書かない
        file.addTrack(sequence);
        ++r.trackCount;
        r.noteCount += notes;
    }

    // 一時ファイルに書いてから差し替える (失敗した時に、上書き先の元のファイルを失わない)
    juce::MemoryOutputStream out;
    if (r.noteCount == 0)
        r.error = tr(u8"書き出せる MIDI ノートがありません");
    else if (! file.writeTo(out, 1) || ! dest.replaceWithData(out.getData(), out.getDataSize()))   // 1 = トラックごとに分ける形式
        r.error = tr(u8"書き出しに失敗しました");
    r.ok = r.error.isEmpty();
    return r;
}

bool MidiExporter::hasNotes(const Track& track)
{
    for (int i = 0; i < track.getMidiClipCount(); ++i)
    {
        std::vector<juce::MidiMessage> events;
        if (auto* clip = track.getMidiClip(i)) clip->appendPlayableEvents(events, 0.0);
        if (std::any_of(events.begin(), events.end(), [](auto& m) { return m.isNoteOn(); })) return true;
    }
    return false;
}
