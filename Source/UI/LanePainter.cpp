// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "LanePainter.h"
#include "../AppColours.h"
#include "../Tracks/MidiClip.h"
#include "../Tracks/TakeUsage.h"
#include "ClipPainter.h"
#include "TextImageCache.h"
#include "TimelineDrawParts.h"
#include <algorithm>

namespace
{
const juce::Colour kSelectedOrange { 0xffff8800 };

// 重なりの X と両端の濃さ。縮小して重なりが細くなるほど薄くし、白い縦線が目立たないようにする
float crossfadeAlpha(float width) { return juce::jlimit(0.28f, 1.0f, (width + 1.0f) / 13.0f); }

// 始まりの順に並べた隣どうしだけを見る。全部の組で描くと、3 つ以上重ねた時に再生と食い違う X が出る
template <typename Fn> void forEachNeighbours(const Lane& lane, Fn fn)
{
    std::vector<AudioClip*> sorted;
    for (const auto& c : lane.clips) sorted.push_back(c.get());
    std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->getStartPosition() < b->getStartPosition(); });
    for (size_t i = 0; i + 1 < sorted.size(); ++i) fn(*sorted[i], *sorted[i + 1]);
}

// 重なり全体に、角から角への X を描く。左右のフェードの長さが少し違っても、いつも対称な X に見える
void drawCrossfades(juce::Graphics& g, const TimelineScene& scene, const Lane& lane, juce::Rectangle<int> row)
{
    const int height = row.getHeight() - 8;
    if (height <= 0) return;
    forEachNeighbours(lane, [&](AudioClip& a, AudioClip& b)
    {
        const double from = b.getStartPosition(), to = juce::jmin(a.getEndPosition(), b.getEndPosition());
        const double out = a.getFadeOutSecs(), in = b.getFadeInSecs();
        if (to - from < ClipEditor::kOverlapEpsilonSecs
            || (out < ClipGrips::kCrossfadeFadeMinSecs && in < ClipGrips::kCrossfadeFadeMinSecs)) return;   // クリック防止の短いフェードは X にしない
        const int left = (int) scene.layout.xOf(from), right = (int) scene.layout.xOf(to);
        if (right <= left) return;

        const float x = (float) scene.layout.xOf(from), width = (float) scene.layout.xOf(to) - x, alpha = crossfadeAlpha(width);
        {
            juce::Graphics::ScopedSaveState saved(g);
            g.reduceClipRegion(row);
            const auto curve = [&](double secs, bool rising, FadeCurve shape)
            { if (secs > 0.001) TimelineDraw::fadeCurve(g, x, width, (float) (row.getBottom() - 4), (float) height, rising, shape, 0.42f * alpha); };
            curve(out, false, a.getFadeOutCurve());
            curve(in,  true,  b.getFadeInCurve());
        }
        const bool selected = scene.session.selection.crossfade.is(&a, &b);
        g.setColour(selected ? kSelectedOrange.withAlpha(0.95f) : juce::Colours::white.withAlpha(0.22f * alpha));
        for (const int edge : { left, right })
            g.drawLine((float) edge, (float) (row.getY() + 2), (float) edge, (float) (row.getBottom() - 2), selected ? 2.0f : 1.0f);
    });
}

// テイクのうち、一番上の行に採用中の区間を緑で強調する
void drawUsedTakes(juce::Graphics& g, const TimelineScene& scene, const Lane& take, const Lane& top, juce::Rectangle<int> row)
{
    const auto visible = g.getClipBounds();
    if (! row.intersects(visible)) return;
    const double pxPerSec = (scene.layout.bpm / 60.0) * scene.layout.pixelsPerBeat;
    const auto   x = [&](double secs) { return secs * pxPerSec - scene.layout.scrollX; };
    for (const auto& clip : take.clips)
    {
        // 再生中は再生バーの近くだけを毎回描き直すので、見えていないクリップは調べない
        if (x(clip->getStartPosition() + clip->getDuration()) < visible.getX() || x(clip->getStartPosition()) > visible.getRight()) continue;
        for (const auto& used : TakeUsage::usedRanges(*clip, top))
        {
            const int x1 = (int) std::floor(x(used.start)), x2 = (int) std::ceil(x(used.end));
            const juce::Rectangle<int> box { x1, row.getY() + 1, juce::jmax(2, x2 - x1), row.getHeight() - 2 };
            if (! box.intersects(visible)) continue;
            g.setColour(AppColours::takeInUse.withAlpha(0.07f));
            g.fillRect(box);
            g.setColour(AppColours::takeInUse.withAlpha(0.55f));
            g.fillRect(box.withHeight(2));
            g.setColour(AppColours::takeInUse.withAlpha(0.45f));
            g.drawRect(box, 1);
        }
    }
}

//==============================================================================
void drawMidiNotes(juce::Graphics& g, const MidiClip& clip, juce::Rectangle<int> area)
{
    if (area.getHeight() < 8 || area.getWidth() < 8) return;
    int lowest = 0, highest = 0;
    clip.getNoteRange(lowest, highest);
    if (highest <= lowest) highest = lowest + 1;
    const int    rows   = highest - lowest + 1;
    const double length = juce::jmax(0.001, clip.getDuration());
    const auto   x      = [&](double t) { return (float) area.getX() + (float) (t / length) * area.getWidth(); };
    const float  left   = (float) g.getClipBounds().getX(), right = (float) g.getClipBounds().getRight();

    g.setColour(juce::Colours::white.withAlpha(0.85f));
    const auto& notes = clip.getSequence();
    for (int i = 0; i < notes.getNumEvents(); ++i)
    {
        const auto* event = notes.getEventPointer(i);
        if (! event->message.isNoteOn()) continue;
        // 先頭がクリップの外のノートは鳴らないので描かない (MidiClip::appendPlayableEvents と同じ)
        const double start = event->message.getTimeStamp();
        const double end   = event->noteOffObject != nullptr ? event->noteOffObject->message.getTimeStamp() : start + 0.1;
        if (start < 0.0 || start >= length) continue;
        const float x0 = x(start), x1 = x(juce::jmin(end, length));
        if (x0 > right) break;   // 時刻の順に並んでいる
        if (x1 < left) continue;
        const int row = juce::jlimit(0, rows, highest - event->message.getNoteNumber());
        g.fillRect(juce::Rectangle<float>(x0, (float) area.getY() + (float) row / (float) rows * (float) area.getHeight(),
                                          juce::jmax(1.0f, x1 - x0), juce::jmax(1.0f, (float) area.getHeight() / (float) rows - 0.5f)));
    }
}

void drawMidiClip(juce::Graphics& g, const TimelineScene& scene, const MidiClip& clip, juce::Colour colour, juce::Rectangle<int> row)
{
    const juce::Rectangle<int> box { scene.layout.left(clip), row.getY() + 1, scene.layout.width(clip), row.getHeight() - 2 };
    if (box.getRight() < row.getX() || box.getX() > row.getRight()) return;

    g.setColour(colour.withAlpha(0.25f));
    g.fillRoundedRectangle(box.toFloat(), 2.0f);
    if (scene.session.selection.contains(&clip))
    {
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.fillRoundedRectangle(box.toFloat(), 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawRoundedRectangle(box.toFloat().reduced(0.5f), 2.0f, 2.0f);
    }
    else
    {
        g.setColour(colour.withAlpha(0.7f));
        g.drawRoundedRectangle(box.toFloat(), 2.0f, 1.0f);
    }

    const int titleH = juce::jmin(14, box.getHeight() / 4);
    if (titleH >= 10)
    {
        g.setColour(colour.withAlpha(0.5f));
        g.fillRect(box.withHeight(titleH));
        const juce::Rectangle<int> area { box.getX() + 4, box.getY(), box.getWidth() - 8, titleH };
        if (area.intersects(g.getClipBounds()))
            TextImageCache::getInstance().drawText(g, clip.getName().isEmpty() ? juce::String("MIDI") : clip.getName(), area,
                                                   TimelineDraw::nameFont(), juce::Colours::white.withAlpha(0.85f),
                                                   juce::Justification::centredLeft);
    }
    drawMidiNotes(g, clip, box.withTrimmedTop(titleH + 1).reduced(2, 2));
}
}

//==============================================================================
void LanePainter::drawClips(juce::Graphics& g, const TimelineScene& scene, ClipWaveImages& waves,
                            const Track& track, int laneIdx, juce::Rectangle<int> row)
{
    const auto* lane = track.getLane(laneIdx);
    if (lane == nullptr || lane->clips.empty()) return;
    for (const auto& clip : lane->clips)
    {
        if (laneIdx == 0 && lane->clips.size() > 1)   // 下のクリップを消してから描き、重なりは手前のものだけを見せる
        {
            g.setColour(AppColours::trackBg);
            g.fillRect(scene.layout.left(*clip), row.getY(), scene.layout.width(*clip), row.getHeight());
        }
        ClipPainter::draw(g, scene, waves, *clip, track, *lane, row);
    }
    if (laneIdx > 0 && scene.highlightUsedTakes) drawUsedTakes(g, scene, *lane, *track.getLane(0), row);
    drawCrossfades(g, scene, *lane, row);   // 全部のクリップの上に
}

// 「自動クロスフェード」は動かした時に作るかどうかの設定で、もうあるものは OFF でも必ず出す
void LanePainter::drawCrossfadeGrips(juce::Graphics& g, const TimelineScene& scene, const Lane& lane, juce::Rectangle<int> row)
{
    if (lane.clips.size() < 2) return;
    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(row);
    const int top = row.getY(), h = row.getHeight();
    forEachNeighbours(lane, [&](AudioClip& a, AudioClip& b)
    {
        if (a.getEndPosition() - b.getStartPosition() < ClipEditor::kOverlapEpsilonSecs || ! ClipGrips::isCrossfade(scene, a, b)) return;
        const auto x     = [&](double secs) { return (int) scene.layout.xOf(secs); };
        const int  left  = juce::jmax(x(a.getStartPosition()), x(b.getStartPosition()));
        const int  right = juce::jmin(x(a.getEndPosition()),   x(b.getEndPosition()));
        if (right <= left) return;

        g.setColour(juce::Colours::black.withAlpha(0.16f));   // 重なりを、波形が透ける程度に暗く
        g.fillRect(left, top, right - left, h);

        const bool selected = scene.session.selection.crossfade.is(&a, &b);
        if (selected)
        {
            g.setColour(kSelectedOrange.withAlpha(0.9f));
            g.drawLine((float) left,  (float) (top + 2), (float) right, (float) (top + h - 2), 2.0f);
            g.drawLine((float) right, (float) (top + 2), (float) left,  (float) (top + h - 2), 2.0f);
            g.setColour(kSelectedOrange.withAlpha(0.6f));
            g.drawRect(juce::Rectangle<int>(left, top + 1, right - left, h - 2).toFloat(), 1.5f);
        }
        g.setColour(selected ? kSelectedOrange.withAlpha(0.85f)
                             : juce::Colours::white.withAlpha(0.16f * crossfadeAlpha((float) (right - left))));
        g.fillRect(left - 2,  top + 2, 3, h - 4);
        g.fillRect(right - 1, top + 2, 3, h - 4);
    });
}

void LanePainter::drawMidiClips(juce::Graphics& g, const TimelineScene& scene, const Track& track, juce::Rectangle<int> row)
{
    for (int i = 0; i < track.getMidiClipCount(); ++i) drawMidiClip(g, scene, *track.getMidiClip(i), track.getColour(), row);
}
