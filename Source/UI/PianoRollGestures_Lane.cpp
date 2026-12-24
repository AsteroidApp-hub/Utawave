// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 音の強さと、ピッチベンド / コントロールチェンジ (下の欄)

#include "PianoRollGesture.h"
#include "../AppColours.h"
#include "../Localisation.h"

namespace
{
class ChangeVelocity : public PianoRollGesture
{
public:
    ChangeVelocity(PianoRollScene& s, juce::Point<int> at, int note)
        : PianoRollGesture(s, at), grabbed(note), grabbedOrigin(edit.notes[(size_t) note].velocity),
          fromBar(s.layout.zoneAt(at) == PianoRollLayout::Zone::Lane)
    {
        edit.begin();
        const auto group = edit.selected.count(note) > 0 ? edit.selected : std::set<int> { note };
        for (const int i : group) origins.emplace_back(i, edit.notes[(size_t) i].velocity);
        showValue(at);
    }
    bool lostItsNotes() const override { return reloaded() || grabbed >= (int) edit.notes.size(); }
    void release() override { edit.store(); }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override
    {
        if (! moved) return;   // 棒をクリックしただけの手ぶれで、ポインタの高さへ飛ばない
        // 棒は掴んだ高さに合わせる。ノートの面で掴んだ時 (和音は棒が重なって掴めない) は 150px で端から端まで
        const float delta = fromBar ? layout.velocityAt(pos.y) - grabbedOrigin : (float) -by.y / 150.0f;
        for (const auto& [i, origin] : origins)
            if (i < (int) edit.notes.size()) edit.notes[(size_t) i].velocity = juce::jlimit(NoteEditor::kQuietest, 1.0f, origin + delta);
        showValue(pos);
    }
    void showValue(juce::Point<int> pos) { scene.showReadout(PianoRollScene::velocityText(edit.notes[(size_t) grabbed].velocity), pos); }

    const int   grabbed;
    const float grabbedOrigin;
    const bool  fromBar;
    std::vector<std::pair<int, float>> origins;   // (ノートの番号, もとの強さ)
};

class RampVelocity : public PianoRollGesture
{
public:
    RampVelocity(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at), from(pointAt(at)), to(from)
    {
        edit.begin();
        for (const auto& n : edit.notes) origins.push_back(n.velocity);
    }
    bool lostItsNotes() const override { return reloaded(); }
    void release() override { edit.store(); }
    void paint(juce::Graphics& g) const override
    {
        const auto yOf = [this](float v) { return (float) (layout.laneBottom() - (int) (v * (float) (layout.laneBottom() - layout.laneTop()))); };
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(layout.laneArea());
        g.setColour(AppColours::accent.withAlpha(0.9f));
        g.drawLine((float) layout.xOf(from.secs), yOf(from.velocity), (float) layout.xOf(to.secs), yOf(to.velocity), 1.5f);
    }

private:
    struct Point { double secs; float velocity; };
    Point pointAt(juce::Point<int> p) const { return { juce::jmax(0.0, layout.timeAt(p.x)), layout.velocityAt(p.y) }; }

    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override
    {
        if (! moved) return;
        to = pointAt(pos);
        for (size_t i = 0; i < juce::jmin(origins.size(), edit.notes.size()); ++i)
            edit.notes[i].velocity = origins[i];   // 線を戻して範囲から外れた音は、元の強さに戻す
        const auto& a = from.secs <= to.secs ? from : to;
        const auto& b = from.secs <= to.secs ? to : from;
        if (b.secs - a.secs > 1e-6)
            for (auto& n : edit.notes)
                if (n.start >= a.secs - 1e-9 && n.start <= b.secs + 1e-9)
                    n.velocity = juce::jlimit(NoteEditor::kQuietest, 1.0f,
                                              a.velocity + (float) ((n.start - a.secs) / (b.secs - a.secs)) * (b.velocity - a.velocity));
        scene.showReadout(PianoRollScene::velocityText(to.velocity), pos);
    }
    const Point        from;
    Point              to;
    std::vector<float> origins;
};

class DrawControl : public PianoRollGesture
{
public:
    DrawControl(PianoRollScene& s, juce::Point<int> at, PianoRollGestures::Pen p)
        : PianoRollGesture(s, at), erasing(p == PianoRollGestures::Pen::Erase), onGrid(p == PianoRollGestures::Pen::Draw && s.edit.grid.on())
    {
        edit.begin();
        sweepTo(at);
    }
    void release() override { edit.store(); }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override { sweepTo(pos); }

    void sweepTo(juce::Point<int> pos)
    {
        const auto   kind  = scene.lane;
        const double t     = scene.controlTimeAt(pos.x, onGrid);
        const int    value = layout.valueAt(pos.y, kind);
        const bool   first = lastSecs < 0.0;
        const double from  = first ? t : juce::jmin(lastSecs, t), to = first ? t : juce::jmax(lastSecs, t);
        // 通った所に前からあった点を消す。描いている時は、直前に置いた点を残す (消すと、線を引いても最後の 1 点しか残らない)
        const bool keepFrom = ! erasing && ! first && t > lastSecs, keepTo = ! erasing && ! first && t < lastSecs;
        edit.controls.remove(from + (keepFrom ? 1e-6 : -1e-6), to + (keepTo ? -1e-6 : 1e-6), kind);
        if (! erasing)
        {
            // 速く動かしても間が空かないように、直前の点との間を埋める (ON / OFF だけのサスティーンは埋めない)
            if (! first && kind != ControlKind::Sustain)
            {
                static constexpr double kFreeStepSecs = 0.01;
                const auto next = [this](double at) { return onGrid ? edit.grid.nextLine(at) : at + kFreeStepSecs; };
                for (double at = next(from); at < to - 1e-6; at = next(at))
                    put(lastValue + juce::jlimit(0.0, 1.0, (at - lastSecs) / (t - lastSecs)) * (value - lastValue), at);
            }
            put(value, t);
        }
        lastSecs  = t;
        lastValue = value;
        scene.showReadout(erasing ? tr(u8"消去") : Control::text(kind, value), pos);
    }
    void put(double value, double at)
    {
        edit.controls.insert(Control::message(scene.lane, (int) std::lround(value), at, edit.channel1()));
    }

    const bool erasing, onGrid;
    double lastSecs { -1.0 };
    int    lastValue { 0 };
};

class MoveControlPoint : public PianoRollGesture
{
public:
    MoveControlPoint(PianoRollScene& s, juce::Point<int> at, int point) : PianoRollGesture(s, at), index(point)
    {
        edit.begin();
        scene.showReadout(Control::text(scene.lane, Control::valueOf(edit.controls.list[(size_t) index], scene.lane)), at);
    }
    bool lostItsNotes() const override { return reloaded() || index >= (int) edit.controls.list.size(); }
    void release() override
    {
        // 離した所にもとからあった点は消す (同じ時刻に 2 つ置かない)。通り過ぎただけの点は消さない
        if (! lostItsNotes()) edit.controls.removeOthersAt(index, scene.lane);
        edit.store();
    }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys& mods) override
    {
        if (! moved) return;
        const bool freely = mods.isCommandDown() && mods.isAltDown();   // 描く時と同じ
        const int  value  = layout.valueAt(pos.y, scene.lane);
        index = edit.controls.move(index, Control::message(scene.lane, value, scene.controlTimeAt(pos.x, ! freely), edit.channel1()));
        scene.showReadout(Control::text(scene.lane, value), pos);
    }
    int index;
};

class SelectLaneRange : public PianoRollGesture
{
public:
    SelectLaneRange(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at), anchor(s.clipTimeAt(at.x))
    {
        scene.laneRange = { true, anchor, anchor };
    }
    void release() override { if (scene.laneRange.to - scene.laneRange.from < 1.0e-4) scene.laneRange.active = false; }   // クリックしただけ

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override
    {
        const double t = scene.clipTimeAt(pos.x);
        scene.laneRange = { true, juce::jmin(anchor, t), juce::jmax(anchor, t) };
    }
    const double anchor;
};
}

namespace PianoRollGestures
{
    Ptr changeVelocity(PianoRollScene& s, juce::Point<int> at, int note)     { return std::make_unique<ChangeVelocity>(s, at, note); }
    Ptr rampVelocity(PianoRollScene& s, juce::Point<int> at)                 { return std::make_unique<RampVelocity>(s, at); }
    Ptr drawControl(PianoRollScene& s, juce::Point<int> at, Pen pen)         { return std::make_unique<DrawControl>(s, at, pen); }
    Ptr moveControlPoint(PianoRollScene& s, juce::Point<int> at, int point)  { return std::make_unique<MoveControlPoint>(s, at, point); }
    Ptr selectLaneRange(PianoRollScene& s, juce::Point<int> at)              { return std::make_unique<SelectLaneRange>(s, at); }
}
