#pragma once
// MIDI クリップの切り出し / 範囲の置き換え (タイムラインの範囲削除・コピー・貼り付け・複製・
// MIDI 録音の上書きで共用)。GUI に依存しないのでユニットテストから直接呼べる
#include <JuceHeader.h>
#include <algorithm>
#include <vector>
#include "../Tracks/Track.h"
#include "../Tracks/MidiClip.h"
#include "../Edit/EditActions.h"

namespace MidiClipCarve
{
using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;

// クリップ c の [pieceStart, pieceEnd] (タイムライン絶対秒) を切り出した新しいクリップを作る。
// ノートは境界でクランプ・CC 等は範囲内のものを保全・端を縮めて隠れたノートは運ばない
inline NewMidiClip makePiece(const MidiClip& c, double pieceStart, double pieceEnd)
{
    EditActions::MidiClipReplaceAction::NewMidiClip piece;
    piece.startPos = pieceStart;
    piece.duration = juce::jmax(0.0, pieceEnd - pieceStart);
    piece.name     = c.getName();
    piece.colour   = c.getColour();
    piece.channel  = c.getChannel();
    const double cs   = c.getStartPosition();
    const double relA = pieceStart - cs;
    const double relB = pieceEnd   - cs;
    const auto& seq = c.getSequence();
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        const auto& m = seq.getEventPointer(i)->message;
        if (!m.isNoteOn())
        {
            if (!m.isNoteOff())
            {
                // 切り口ちょうどのものは右側だけに入れる (計算の端数で両方に入ったり消えたりしない)
                const double t = m.getTimeStamp();
                if (t >= relA - 1.0e-6 && t < relB - 1.0e-6)
                {
                    auto copy = m;
                    copy.setTimeStamp(juce::jmax(0.0, t - relA));
                    piece.sequence.addEvent(copy);
                }
            }
            continue;
        }
        const double onT = m.getTimeStamp();
        if (onT < 0.0 || onT >= c.getDuration()) continue;
        const int    offI = seq.getIndexOfMatchingKeyUp(i);
        const double offT = (offI >= 0) ? seq.getEventPointer(offI)->message.getTimeStamp() : onT + 0.25;
        const double on  = juce::jmax(onT,  relA);
        const double off = juce::jmin(offT, relB);
        if (off - on <= 0.001) continue;
        auto nOn  = juce::MidiMessage::noteOn (m.getChannel(), m.getNoteNumber(), m.getFloatVelocity());
        auto nOff = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
        nOn.setTimeStamp (on  - relA);
        nOff.setTimeStamp(off - relA);
        piece.sequence.addEvent(nOn);
        piece.sequence.addEvent(nOff);
    }
    piece.sequence.updateMatchedPairs();
    return piece;
}

// track の MIDI クリップのうち [a, b] と重なるものを removes へ積み、範囲の外へはみ出した部分を
// 断片として adds へ積む
inline void carveRange(Track& track, double a, double b,
                       std::vector<MidiClip*>& removes, std::vector<NewMidiClip>& adds)
{
    if (b <= a) return;
    for (int ci = 0; ci < track.getMidiClipCount(); ++ci)
    {
        auto* c = track.getMidiClip(ci);
        if (c == nullptr) continue;
        if (std::find(removes.begin(), removes.end(), c) != removes.end()) continue;
        const double cs = c->getStartPosition();
        const double ce = c->getEndPosition();
        if (ce <= a + 1e-6 || cs >= b - 1e-6) continue;   // 重なりなし

        removes.push_back(c);
        auto addPiece = [&](double pieceStart, double pieceEnd)
        {
            if (pieceEnd - pieceStart <= 1e-4) return;
            adds.push_back(makePiece(*c, pieceStart, pieceEnd));
        };
        addPiece(cs, juce::jmin(a, ce));
        addPiece(juce::jmax(b, cs), ce);
    }
}
// carveRange の複数範囲版: 既存クリップから範囲の和 (重なる範囲はまとめる) を一度に切り抜き、
// 残る部分を断片として adds へ積む。範囲ごとに carveRange を呼ぶと、1 つ目で残した断片が
// 2 つ目の範囲と重なったまま残るため、複数の範囲 (貼り付け・複製) はこちらを使う
inline void carveRanges(Track& track, std::vector<std::pair<double, double>> ranges,
                        std::vector<MidiClip*>& removes, std::vector<NewMidiClip>& adds)
{
    ranges.erase(std::remove_if(ranges.begin(), ranges.end(),
                                [](const auto& r) { return r.second <= r.first; }), ranges.end());
    if (ranges.empty()) return;
    std::sort(ranges.begin(), ranges.end());
    std::vector<std::pair<double, double>> merged;
    for (const auto& r : ranges)
    {
        if (! merged.empty() && r.first <= merged.back().second + 1e-9)
            merged.back().second = std::max(merged.back().second, r.second);
        else
            merged.push_back(r);
    }
    for (int ci = 0; ci < track.getMidiClipCount(); ++ci)
    {
        auto* c = track.getMidiClip(ci);
        if (c == nullptr) continue;
        if (std::find(removes.begin(), removes.end(), c) != removes.end()) continue;
        const double cs = c->getStartPosition();
        const double ce = c->getEndPosition();
        bool overlaps = false;
        for (const auto& r : merged)
            if (ce > r.first + 1e-6 && cs < r.second - 1e-6) { overlaps = true; break; }
        if (! overlaps) continue;

        removes.push_back(c);
        double cursor = cs;
        for (const auto& r : merged)
        {
            if (r.second <= cursor) continue;
            if (r.first >= ce) break;
            if (r.first - cursor > 1e-4) adds.push_back(makePiece(*c, cursor, r.first));
            cursor = std::max(cursor, r.second);
        }
        if (ce - cursor > 1e-4) adds.push_back(makePiece(*c, cursor, ce));
    }
}
}
