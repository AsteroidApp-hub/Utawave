// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールのテストで共通の部品: 本物の PianoRollEditor と MIDI クリップを 1 組用意し、
// 画面の位置を求めて、キーとマウスで動かす

#pragma once
#include <JuceHeader.h>
#include <set>
#include "../Source/UI/PianoRollEditor.h"
#include "../Source/Tracks/MidiClip.h"

namespace
{

struct RollNote
{
    int pitch; double on, off; int vel;
    bool operator== (const RollNote& o) const
    { return pitch == o.pitch && vel == o.vel && std::abs(on - o.on) < 1.0e-7 && std::abs(off - o.off) < 1.0e-7; }
    bool operator< (const RollNote& o) const
    { return std::abs(on - o.on) > 1.0e-7 ? on < o.on : pitch < o.pitch; }
    double len() const { return off - on; }
};
using RollNotes = std::vector<RollNote>;

constexpr int kShift = juce::ModifierKeys::shiftModifier, kCmd = juce::ModifierKeys::commandModifier, kAlt = juce::ModifierKeys::altModifier;

inline int  selectedCount(PianoRollEditor& ed)  { return (int) ed.getNotes().selected.size(); }
inline int  furthestScroll(PianoRollEditor& ed) { return ed.getScene().layout.maxScrollX(ed.getScene().contentSecs()); }
inline void setStepInput(PianoRollEditor& ed, bool on)
{
    ed.setMidiInputAvailable(true);   // ボタンは MIDI キーボードをつないでいる間だけ使える
    ed.getToolbar().step.setToggleState(on, juce::sendNotificationSync);
}
template <typename Kind> Kind* childOf(juce::Component& parent)
{
    for (auto* c : parent.getChildren()) if (auto* found = dynamic_cast<Kind*>(c)) return found;
    return nullptr;
}
inline juce::TextEditor* valueBox(PianoRollEditor& ed) { return childOf<juce::TextEditor>(ed); }   // 値を数字で入れる欄

struct Scene
{
    MidiClip          clip;
    juce::UndoManager um;
    std::unique_ptr<PianoRollEditor> ed;

    explicit Scene(double length = 6.0) : clip(4.0, length)
    {
        ed = std::make_unique<PianoRollEditor>(clip, 120.0);
        ed->setSize(1400, 560);
        ed->getNotes().setUndoManager(&um);
        juce::Component::SafePointer<PianoRollEditor> safe(ed.get());
        ed->getNotes().onReload = [safe] (MidiClip*) { if (auto* p = safe.getComponent()) p->reloadNotesFromClip(); };
    }
    void put(int pitch, double on, double off, int vel)
    {
        clip.getSequence().addEvent(juce::MidiMessage::noteOn (1, pitch, (juce::uint8) vel), on);
        clip.getSequence().addEvent(juce::MidiMessage::noteOff(1, pitch), off);
    }
    void loaded() { clip.getSequence().updateMatchedPairs(); ed->reloadNotesFromClip(); }
    RollNotes notes() const
    {
        RollNotes out;
        juce::MidiMessageSequence seq(clip.getSequence());
        seq.updateMatchedPairs();
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            auto* e = seq.getEventPointer(i);
            if (e->message.isNoteOn())
                out.push_back({ e->message.getNoteNumber(), e->message.getTimeStamp(),
                                e->noteOffObject != nullptr ? e->noteOffObject->message.getTimeStamp() : -1.0, e->message.getVelocity() });
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    // 音以外のイベント + クリップの長さ
    juce::String rest() const
    {
        juce::StringArray a;
        for (auto* e : clip.getSequence())
            if (! e->message.isNoteOnOrOff())
                a.add(juce::String(e->message.getTimeStamp(), 6) + ":" + juce::String::toHexString(e->message.getRawData(), e->message.getRawDataSize()));
        a.sort(false);
        return a.joinIntoString(" ");
    }
    void settle()   // 編集の確定 (次のメッセージで積まれる) を待つ
    {
        bool done = false;
        juce::MessageManager::callAsync([&done] { done = true; });
        for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
    }
    int   y(int pitch)  const { return ed->getScene().layout.yOf(pitch) + 6; }
    int   x(double sec) const { return ed->getScene().layout.xOf(sec); }
    int   pitchAt(int yy) const { return ed->getScene().layout.pitchAt(yy); }
    juce::MouseEvent ev(juce::Point<int> p, int mods, int button = juce::ModifierKeys::leftButtonModifier)
    {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), juce::ModifierKeys(button | mods),
                                0.0f, 0.0f, 0.0f, 0.0f, 0.0f, ed.get(), ed.get(), juce::Time::getCurrentTime(), p.toFloat(), juce::Time::getCurrentTime(), 1, false);
    }
    void click(juce::Point<int> p, int mods = 0) { juce::Component& c = *ed; c.mouseDown(ev(p, mods)); c.mouseUp(ev(p, mods)); }
    void drag(juce::Point<int> a, juce::Point<int> b, int mods = 0)
    { juce::Component& c = *ed; c.mouseDown(ev(a, mods)); c.mouseDrag(ev(b, mods)); c.mouseUp(ev(b, mods)); }
    juce::Point<int> middle(const RollNote& n) const { return { x((n.on + n.off) * 0.5), y(n.pitch) }; }
    void key(int code, int mods = 0) { ed->keyPressed(juce::KeyPress(code, juce::ModifierKeys(mods), 0)); }
    void unselect() { click({ x(5.95), 60 + 26 }); }
};

} // namespace
