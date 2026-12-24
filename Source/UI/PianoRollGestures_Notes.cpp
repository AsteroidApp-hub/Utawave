// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ノートを動かす・長さを変える・描く・囲んで選ぶ

#include "PianoRollGesture.h"
#include "../AppColours.h"

namespace
{
class SelectedNotesGesture : public PianoRollGesture   // 選んだノートに、押した時の値からの差を付ける
{
public:
    SelectedNotesGesture(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at), indices(edit.selected)
    {
        for (const int i : indices) origins.push_back(edit.notes[(size_t) i]);
    }
    bool lostItsNotes() const override { return reloaded() || edit.selected != indices; }
    void release() override { edit.store(); }

protected:
    template <typename Fn> void eachNote(Fn&& change)      // change(今のノート, 元のノート)
    {
        size_t k = 0;
        for (const int i : indices) change(edit.notes[(size_t) i], origins[k++]);
    }
    const std::set<int>   indices;
    std::vector<MidiNote> origins;
};

class MoveNotes : public SelectedNotesGesture
{
    using SelectedNotesGesture::SelectedNotesGesture;
    void drag(juce::Point<int>, const juce::ModifierKeys&) override
    {
        if (origins.empty()) return;
        // 最初のノートをグリッドに合わせ、同じだけ全員を動かす。横にほとんど動かしていない時は時刻を変えない
        // (グリッドから外して弾いた音が、クリックや上下のドラッグだけで線に寄ってしまう)
        const double first = origins.front().start;
        double secs      = std::abs(by.x) < kDragStartPx ? 0.0 : edit.grid.snap(first + layout.secsOf(by.x)) - first;
        int    semitones = -by.y / layout.pitchHeight;
        edit.clampMove(origins, secs, semitones);
        eachNote([&](MidiNote& n, const MidiNote& origin)
        {
            n.start = origin.start + secs;
            n.pitch = origin.pitch + semitones;
        });
    }
};

class ResizeNotes : public SelectedNotesGesture
{
public:
    ResizeNotes(PianoRollScene& s, juce::Point<int> at, bool left) : SelectedNotesGesture(s, at), fromLeft(left) {}

private:
    void drag(juce::Point<int>, const juce::ModifierKeys&) override
    {
        eachNote([this](MidiNote& n, const MidiNote& origin)
        {
            n = origin;
            if (std::abs(by.x) < kDragStartPx) return;
            const double secs = layout.secsOf(by.x);
            if (fromLeft)
            {
                n.start  = juce::jmin(edit.grid.snap(juce::jmax(0.0, origin.start + secs)), origin.end() - NoteEditor::kShortestSecs);
                n.length = juce::jmax(NoteEditor::kShortestSecs, origin.end() - n.start);
            }
            else
                n.length = juce::jmax(NoteEditor::kShortestSecs, juce::jmin(edit.grid.snap(origin.end() + secs), edit.endSecs()) - origin.start);
        });
    }
    const bool fromLeft;
};

class DrawNote : public PianoRollGesture
{
public:
    DrawNote(PianoRollScene& s, juce::Point<int> at, int created)
        : PianoRollGesture(s, at), index(created), start(edit.notes[(size_t) created].start) {}
    bool lostItsNotes() const override { return reloaded() || index >= (int) edit.notes.size(); }
    void release() override { edit.store(); }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override
    {
        auto& n = edit.notes[(size_t) index];
        const double shortest = edit.grid.on() ? edit.grid.cellEnd(start) : start + NoteEditor::kShortestSecs;
        const double end      = juce::jmin(juce::jmax(edit.grid.snap(layout.timeAt(pos.x)), shortest), edit.endSecs());
        n.length = juce::jmax(NoteEditor::kShortestSecs, end - start);
        const int pitch = layout.pitchAt(pos.y);
        if (pitch == n.pitch) return;
        n.pitch = pitch;
        scene.preview.sound(n.pitch, n.velocity, n.length);
    }
    const int    index;
    const double start;
};

class RubberBand : public PianoRollGesture
{
public:
    RubberBand(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at), already(edit.selected) {}
    bool lostItsNotes() const override { return reloaded(); }
    void paint(juce::Graphics& g) const override
    {
        if (frame.isEmpty()) return;
        g.setColour(AppColours::accent.withAlpha(0.15f));
        g.fillRect(frame);
        g.setColour(AppColours::accent.withAlpha(0.8f));
        g.drawRect(frame, 1);
    }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override
    {
        frame         = juce::Rectangle<int>(pressed, pos);
        edit.selected = already;
        for (int i = 0; i < (int) edit.notes.size(); ++i)
        {
            const auto& n = edit.notes[(size_t) i];
            const int   y = layout.yOf(n.pitch);
            if (layout.xOf(n.end()) >= frame.getX() && layout.xOf(n.start) <= frame.getRight()
                && y + layout.pitchHeight >= frame.getY() && y <= frame.getBottom()) edit.selected.insert(i);
        }
    }
    const std::set<int>  already;
    juce::Rectangle<int> frame;
};
}

namespace PianoRollGestures
{
    Ptr moveNotes(PianoRollScene& s, juce::Point<int> at)                       { return std::make_unique<MoveNotes>(s, at); }
    Ptr resizeNotes(PianoRollScene& s, juce::Point<int> at, bool fromLeft)      { return std::make_unique<ResizeNotes>(s, at, fromLeft); }
    Ptr drawNote(PianoRollScene& s, juce::Point<int> at, int created)           { return std::make_unique<DrawNote>(s, at, created); }
    Ptr rubberBand(PianoRollScene& s, juce::Point<int> at)                      { return std::make_unique<RubberBand>(s, at); }
}
