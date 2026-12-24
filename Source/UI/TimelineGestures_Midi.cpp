// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MIDI クリップを動かす / 長さを変える / 描く。動かしている間は見た目だけを変え、離した時に 1 回だけ積む
// (再生の準備をやり直すのも、その 1 回だけ)

#include "TimelineGesture.h"

namespace
{
class MidiGesture : public TimelineGesture
{
public:
    MidiGesture(TimelineScene& s, const juce::MouseEvent& e, MidiClip& c, Track& t)
        : TimelineGesture(s, e), clip(&c), track(&t), start(c.getStartPosition()), length(c.getDuration()) {}

protected:
    bool   isAlive() const { return ClipLookup::ownerOf(scene.tracks, clip) == track; }
    double mouseSecs(const juce::MouseEvent& e) const { return juce::jmax(0.0, timeAt(e)); }

    MidiClip* clip;
    Track*    track;
    const double start, length;   // 掴んだ時
};

class DragMidi : public MidiGesture
{
public:
    using Part = TimelineLayout::MidiHit::Part;
    DragMidi(TimelineScene& s, const juce::MouseEvent& e, MidiClip& c, Track& t, Part p)
        : MidiGesture(s, e, c, t), part(p), pressedX(e.x), notes(c.getSequence()) {}

    void drag(const juce::MouseEvent& e) override
    {
        if (! isAlive()) return;
        const bool jitter = isJitter(e);
        if (part == Part::title)
        {
            const double by = (e.x - pressedX) / juce::jmax(1.0e-9, scene.layout.pixelsPerBeat * scene.layout.bpm / 60.0);
            clip->setStartPosition(jitter ? start : scene.snap(juce::jmax(0.0, start + by)));
        }
        else
        {
            // 最低 1 グリッド (吸着を解除している間は 10ms)。元からそれより短いクリップは、今の長さまで許す
            // (許さないと、触っただけで長くなり、曲頭の近くでは開始が 0 秒より前になる)
            const double shortest = juce::jmin(e.mods.isCommandDown() ? 0.01 : scene.gridUnitSecs(), length);
            const double at       = scene.snapUnlessFree(mouseSecs(e), e);
            if (part == Part::rightEdge) clip->setDuration(jitter ? length : juce::jmax(shortest, at - start));
            else                         moveStart(jitter ? start : juce::jlimit(0.0, start + length - shortest, at), jitter);
        }
        scene.repaint();
    }

    // 積んで、下になったほかのクリップの部分は置き換える
    void release(const juce::MouseEvent&) override
    {
        if (! isAlive()) return;
        const auto differs = [](double a, double b) { return std::abs(a - b) > ClipState::kRounding; };   // 計算の端数だけなら変わっていない
        if (! differs(clip->getStartPosition(), start) && ! differs(clip->getDuration(), length)) return session.edit.edited();
        session.edit.begin();
        session.edit.recordMidiBounds(*clip, start, length);
        if (part == Part::leftEdge) session.edit.recordMidiNotes(*clip, notes, clip->getSequence());
        session.edit.clearMidiUnder(*clip);
    }

private:
    // ノートの時刻はクリップの先頭からの秒なので、先頭が動いた分だけ逆にずらして、曲の中の位置を保つ
    // (前へはみ出したノートは鳴らさず、左端を戻すと元に戻る)
    void moveStart(double at, bool jitter)
    {
        clip->setStartPosition(at);
        clip->setDuration(jitter ? length : start + length - at);
        auto& now = clip->getSequence();
        now = notes;
        if (jitter) return;
        now.addTimeToMessages(start - at);
        now.updateMatchedPairs();
    }

    Part part;
    int  pressedX;
    juce::MidiMessageSequence notes;   // 掴んだ時
};

class DrawMidi : public MidiGesture
{
public:
    using MidiGesture::MidiGesture;

    void drag(const juce::MouseEvent& e) override
    {
        if (! isAlive()) return;
        clip->setDuration(juce::jmax(scene.gridUnitSecs(), scene.snap(mouseSecs(e)) - start));
        scene.repaint();
    }

    void release(const juce::MouseEvent&) override   // Undo できる形で作り直す
    {
        if (! isAlive()) return;
        ClipEditor::NewMidiClip made;
        made.startPos = clip->getStartPosition();
        made.duration = clip->getDuration();
        made.name     = clip->getName();
        made.colour   = clip->getColour();
        made.channel  = clip->getChannel();
        session.selection.setMidi({});   // 消すクリップを指したままにしない
        track->extractMidiClip(clip);
        std::vector<ClipEditor::NewMidiClip> list;
        list.push_back(std::move(made));
        session.edit.placeMidi(*track, std::move(list), ClipEditor::Step::New);
    }
};
}

TimelineGestures::Ptr TimelineGestures::dragMidi(TimelineScene& s, const juce::MouseEvent& e, const TimelineLayout::MidiHit& hit)
{
    if (hit.part == TimelineLayout::MidiHit::Part::body) return nullptr;
    return std::make_shared<DragMidi>(s, e, *hit.clip, *hit.track, hit.part);
}

TimelineGestures::Ptr TimelineGestures::drawMidi(TimelineScene& s, const juce::MouseEvent& e, Track& track)
{
    auto* clip = track.addMidiClip(s.snap(juce::jmax(0.0, s.layout.timeAt(e.x))), s.gridUnitSecs());
    if (clip == nullptr) return nullptr;
    clip->setName(track.getName());
    s.session.selection.clear();
    s.session.selection.setMidi({ { clip, &track } });
    return std::make_shared<DrawMidi>(s, e, *clip, track);
}
