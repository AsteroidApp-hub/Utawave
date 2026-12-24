// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 範囲を選ぶ / 囲んで選ぶ / テイクの行をなぞって採用する

#include "TimelineGesture.h"
#include "../Edit/TakeCommands.h"

TimelineGesture::TimelineGesture(TimelineScene& s, const juce::MouseEvent& e)
    : scene(s), session(s.session), startContentX(e.x + s.layout.scrollX), startSecs(s.layout.timeAt(e.x)) {}

namespace
{
class SelectRange : public TimelineGesture
{
public:
    using TimelineGesture::TimelineGesture;
    ClipGrip grip() const override { return ClipGrip::Range; }

    void drag(const juce::MouseEvent& e) override
    {
        double from = startSecs, to = timeAt(e);
        if (from > to) std::swap(from, to);
        from = scene.snapUnlessFree(from, e);
        to   = scene.snapUnlessFree(to, e);
        // 縦は、押し始めた行からマウスのある行までの見えている行。一番上の行で止めれば、テイクの行は含まない
        if (session.range.row().track >= 0)
            if (const auto row = scene.layout.nearestRow(e.y)) session.range.extendTo(*row);
        if (scene.selectRange) scene.selectRange(from, to);
        scene.repaint();
    }
    void release(const juce::MouseEvent&) override {}
};

class RubberBand : public TimelineGesture
{
public:
    RubberBand(TimelineScene& s, const juce::MouseEvent& e) : TimelineGesture(s, e), from(e.getPosition()), to(from) {}

    void drag(const juce::MouseEvent& e) override
    {
        to = e.getPosition();
        session.selection.clear();
        const auto box = juce::Rectangle<int>(from, to);
        std::vector<ClipRef> inside;
        for (int ti = 0; ti < scene.tracks.getTrackCount(); ++ti)
        {
            auto* track = scene.tracks.getTrack(ti);
            for (int li = 0; li < track->getVisibleLaneCount(); ++li)   // 閉じたフォルダの中は 0 行
            {
                const auto row = scene.layout.laneSpan(ti, li);
                if (row.bottom() < box.getY() || row.top > box.getBottom()) continue;
                for (auto& c : track->getLane(li)->clips)
                    if (const int left = scene.layout.left(*c); left + scene.layout.width(*c) >= box.getX() && left <= box.getRight())
                        inside.push_back({ track, track->getLane(li), c.get(), ti, li });
            }
        }
        session.selection.set(inside);
        session.selection.notify();
        scene.repaint();
    }
    void release(const juce::MouseEvent&) override {}

    void paintOnTop(juce::Graphics& g) const override
    {
        const auto box  = juce::Rectangle<int>(from, to);
        const auto blue = juce::Colour(0xff5a8aaa);
        g.setColour(blue.withAlpha(0.15f));
        g.fillRect(box);
        g.setColour(blue.withAlpha(0.8f));
        g.drawRect(box.toFloat(), 1.0f);
    }

private:
    juce::Point<int> from, to;
};

// テイクの行をなぞって、その範囲を一番上の行へ採用する (スワイプ・コンピング)
class SwipeTake : public TimelineGesture
{
public:
    SwipeTake(TimelineScene& s, const juce::MouseEvent& e, Track& t, int lane, const ClipRef& under)
        : TimelineGesture(s, e), track(&t), laneIdx(lane), pressed(under), startX(e.x), nowX(e.x)
    {
        anchor = now = scene.snapUnlessFree(juce::jmax(0.0, timeAt(e)), e);
    }

    void drag(const juce::MouseEvent& e) override
    {
        nowX = e.x;
        now  = scene.snapUnlessFree(juce::jmax(0.0, timeAt(e)), e);
        scene.repaint();
    }
    void release(const juce::MouseEvent&) override
    {
        const double from = juce::jmin(anchor, now), to = juce::jmax(anchor, now);
        if (scene.tracks.indexOf(track) < 0) return;
        if (std::abs(nowX - startX) < 4)   // 動かさずに離した = そのクリップを選ぶ
        {
            if (! ClipLookup::locate(scene.tracks, pressed.clip).valid()) return;
            session.selection.primary = pressed;
            session.selection.notify();
        }
        else if (to > from + 0.01 && TakeCommands::promote(session, track, track->getLane(laneIdx), from, to))
            scene.tracksChanged();
    }

    // 採用元のテイクを塗り、採用先 (一番上の行) は薄く
    void paintUnderPlayhead(juce::Graphics& g) const override
    {
        const int index = scene.tracks.indexOf(track);
        if (index < 0 || track->getVisibleLaneCount() <= 1) return;
        const int x1 = (int) scene.layout.xOf(juce::jmin(anchor, now));
        const int x2 = juce::jmax(x1 + 1, (int) scene.layout.xOf(juce::jmax(anchor, now)));
        const auto mark = [&](int lane, float fill, float frame)
        {
            const auto row = scene.layout.laneSpan(index, lane);
            const juce::Colour orange { 0xffffa040 };
            g.setColour(orange.withAlpha(fill));
            g.fillRect(x1, row.top, x2 - x1, row.height);
            g.setColour(orange.withAlpha(frame));
            g.drawRect(x1, row.top, x2 - x1, row.height, 1);
        };
        mark(laneIdx, 0.30f, 0.9f);
        mark(0,       0.10f, 0.6f);
    }

private:
    Track*  track;
    int     laneIdx;
    ClipRef pressed;
    int     startX, nowX;
    double  anchor, now;
};
}

TimelineGestures::Ptr TimelineGestures::selectRange(TimelineScene& s, const juce::MouseEvent& e) { return std::make_shared<SelectRange>(s, e); }
TimelineGestures::Ptr TimelineGestures::rubberBand(TimelineScene& s, const juce::MouseEvent& e)  { return std::make_shared<RubberBand>(s, e); }

TimelineGestures::Ptr TimelineGestures::swipeTake(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& ref)
{
    const auto row = s.layout.area().contains(e.x, e.y) ? s.layout.rowAt(e.y) : std::nullopt;
    if (! row || row->lane <= 0) return nullptr;
    auto* track = s.tracks.getTrack(row->track);
    if (track->isMidiTrack() || track->isFolderTrack() || track->isClickTrack() || track->isAppCaptureTrack()) return nullptr;
    // フェード / 端 / 音量を掴む所は、いつもの操作を優先する
    const auto grip = ClipGrips::at(s, ref, e.x, e.y);
    if (grip != ClipGrip::None && grip != ClipGrip::Move && grip != ClipGrip::Range) return nullptr;

    s.session.selection.clear();
    if (s.session.range.exists() && s.selectRange) s.selectRange(0.0, 0.0);
    return std::make_shared<SwipeTake>(s, e, *track, row->lane, ref);
}
