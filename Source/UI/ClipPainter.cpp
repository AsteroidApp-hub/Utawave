// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipPainter.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../Tracks/TakeUsage.h"
#include "TextImageCache.h"
#include "TimelineDrawParts.h"

namespace
{
const juce::Colour kStretchOrange { 0xffffa040 };

struct Painter
{
    juce::Graphics&      g;
    const TimelineScene& scene;
    AudioClip&           clip;
    juce::Rectangle<int> box;
    juce::Colour         colour;
    bool                 selected;

    // 採用区間は元の色を残す。波形の後、編集用のハンドルや選択枠の前に影を重ねる。
    void shadeUnused(const Lane& main, float alpha)
    {
        const auto visible = box.getIntersection(g.getClipBounds());
        int cursor = visible.getX();
        const auto dimUntil = [&](int right)
        {
            if (right <= cursor) return;
            g.setColour(AppColours::unusedTakeShade.withMultipliedAlpha(alpha));
            g.fillRect(cursor, visible.getY(), right - cursor, visible.getHeight());
        };

        // usedRanges は開始順で、重複は結合済み。短い採用区間も最低 1 px 残す。
        for (const auto& used : TakeUsage::usedRanges(clip, main))
        {
            const int left = juce::jmin(box.getRight() - 1, (int) std::floor(scene.layout.xOf(used.start)));
            if (left >= visible.getRight()) break;
            const int right = used.end >= clip.getEndPosition() ? box.getRight()
                            : (int) std::ceil(scene.layout.xOf(used.end));
            if (right <= cursor) continue;
            dimUntil(left);
            const int start = juce::jmax(cursor, left);
            cursor = juce::jmin(visible.getRight(), right);
            g.setColour(juce::Colours::white.withAlpha(0.5f * alpha));
            g.fillRect(start, box.getY(), cursor - start, 1);
            if (cursor >= visible.getRight()) return;
        }
        dimUntil(visible.getRight());
    }

    //==============================================================================
    // フェード。クロスフェードになっている側は重なりの X (LanePainter) が受け持つので、ここでは描かない
    void fades(const Lane& lane)
    {
        bool crossIn = false, crossOut = false;
        for (const auto& other : lane.clips)
        {
            if (other.get() == &clip
                || juce::jmin(clip.getEndPosition(), other->getEndPosition())
                 - juce::jmax(clip.getStartPosition(), other->getStartPosition()) <= 0.001) continue;
            // どちらかのフェードが意図した長さなら、その側はクロスフェード (小さな既定のフェード同士は 1 つずつ描く)
            const auto isCross = [](double a, double b) { return juce::jmax(a, b) >= ClipGrips::kCrossfadeFadeMinSecs; };
            if (other->getStartPosition() < clip.getStartPosition()) crossIn  = crossIn  || isCross(clip.getFadeInSecs(),  other->getFadeOutSecs());
            else                                                     crossOut = crossOut || isCross(clip.getFadeOutSecs(), other->getFadeInSecs());
        }
        if (! crossIn)  fade(clip.getFadeInSecs(),  true,  clip.getFadeInCurve());
        if (! crossOut) fade(clip.getFadeOutSecs(), false, clip.getFadeOutCurve());
    }

    void fade(double secs, bool isIn, FadeCurve curve)
    {
        if (secs <= 0.0) return;
        // 幅は小数のまま扱う (整数に丸めると、拡大縮小で 0 と 1px をまたぐたびに縦線が点滅する)。
        // 幅 3px 以下は見せず、14px まで滑らかに濃くする (掴む場所は角の三角が示す)
        const float w     = juce::jmin((float) scene.layout.widthOf(secs), (float) box.getWidth());
        const float alpha = juce::jlimit(0.0f, 1.0f, (w - 3.0f) / 11.0f);
        if (w <= 0.5f || alpha <= 0.001f) return;

        const float top = (float) box.getY(), bottom = (float) box.getBottom();
        const float x   = isIn ? (float) box.getX() : (float) box.getRight() - w;
        juce::Path shade;   // 波形が透けるように、薄く
        shade.addTriangle(x, top, x + w, top, isIn ? x : x + w, bottom);
        g.setColour(juce::Colours::black.withAlpha(0.30f * alpha));
        g.fillPath(shade);
        TimelineDraw::fadeCurve(g, x, w, bottom, bottom - top, isIn, curve, 0.85f * alpha);
    }

    // 掴む三角 (上 = フェード / 下 = 伸縮)。いつも出すと煩わしいので、マウスが載ったクリップだけに出す
    void fadeHandles()
    {
        if (&clip != scene.hoveredClip) return;
        const float top = (float) box.getY() + 1.0f, l = (float) box.getX(), r = (float) box.getRight();
        const auto  handle = [&](float x, float dx, ClipGrip grip)
        {
            TimelineDraw::cornerHandle(g, juce::jlimit(l, r, x), top, dx, 1.0f, juce::Colours::white, 0.9f, scene.hoveredGrip == grip);
        };
        handle(l + (float) scene.layout.widthOf(clip.getFadeInSecs()),   1.0f, ClipGrip::FadeIn);
        handle(r - (float) scene.layout.widthOf(clip.getFadeOutSecs()), -1.0f, ClipGrip::FadeOut);
    }
    void stretchHandles()
    {
        const bool stretching = scene.heldGrip == ClipGrip::StretchLeft || scene.heldGrip == ClipGrip::StretchRight;
        if (! scene.timeStretch || &clip != scene.hoveredClip || stretching || box.getWidth() < 24 || box.getHeight() < 24) return;
        const float bottom = (float) box.getBottom() - 1.0f;
        TimelineDraw::cornerHandle(g, (float) box.getX(),     bottom,  1.0f, -1.0f, kStretchOrange, 0.85f, scene.hoveredGrip == ClipGrip::StretchLeft);
        TimelineDraw::cornerHandle(g, (float) box.getRight(), bottom, -1.0f, -1.0f, kStretchOrange, 0.85f, scene.hoveredGrip == ClipGrip::StretchRight);
    }

    //==============================================================================
    // 右下: 伸縮の倍率と ARA の印 (左下の音量と重ならないように)
    void badges()
    {
        if (box.getHeight() < 28) return;
        const bool stretched = clip.getStretch().isActive() && box.getWidth() >= 60;   // 100% に戻せることが分かるように
        if (stretched)
            TextImageCache::getInstance().drawText(g, juce::String(juce::roundToInt(clip.getStretch().ratio * 100.0)) + "%",
                box.withTrimmedRight(14).withTrimmedBottom(2).removeFromBottom(14),
                TimelineDraw::nameFont(), kStretchOrange.withAlpha(0.9f), juce::Justification::bottomRight);

        if (! clip.getAra().isActive() || box.getWidth() < 36) return;
        const int rightPad = stretched ? 52 : 4;
        juce::String text = "ARA";
        int width = 30;
        if (const auto it = scene.araAnalysing.find(clip.getFile().getFullPathName()); it != scene.araAnalysing.end())
        {
            // 解析中は進み具合も添える (幅が足りなければ印だけ)
            const auto full = "ARA " + tr(u8"解析中") + (it->second >= 0.0f ? " " + juce::String(juce::roundToInt(it->second * 100.0f)) + "%"
                                                                             : juce::String::fromUTF8(u8"…"));
            const int w = juce::GlyphArrangement::getStringWidthInt(TimelineDraw::smallFont(), full) + 4;
            if (box.getWidth() >= w + rightPad + 40) { text = full; width = w; }
        }
        g.setColour(colour.brighter(0.9f).withAlpha(clip.getAra().bypass ? 0.25f : 0.55f));   // バイパス中はさらに薄く
        g.setFont(TimelineDraw::smallFont());
        g.drawText(text, box.withTrimmedRight(rightPad).withTrimmedBottom(3).removeFromBottom(13).removeFromRight(width),
                   juce::Justification::centredRight);
    }

    //==============================================================================
    // 音量の線。実際に聞こえる音量 = クリップのゲイン + 点。最初の点の前と最後の点の後は水平
    void gainLine()
    {
        const auto& points = clip.getGainPoints();
        const float base   = juce::Decibels::gainToDecibels(clip.getGain(), -60.0f);
        const int   middle = box.getCentreY(), half = box.getHeight() / 2 - 2, left = box.getX(), right = box.getRight();
        const auto  y = [&](float dB) { return middle - (int) (ClipGrips::gainLineNorm(dB) * half); };
        const auto  x = [&](double t) { return juce::jlimit(left, right, left + (int) scene.layout.widthOf(t)); };

        g.setColour(juce::Colour(0xffffaa44).withAlpha(0.85f));
        if (points.empty())
        {
            g.drawHorizontalLine(y(base), (float) (left + 4), (float) (right - 4));
            return;
        }
        juce::Point<int> last { left, y(base + points.front().dB) };
        const auto lineTo = [&](juce::Point<int> p) { g.drawLine({ last.toFloat(), p.toFloat() }, 1.5f); last = p; };
        for (const auto& p : points) lineTo({ x(p.time), y(base + p.dB) });
        lineTo({ right, last.y });
        for (const auto& p : points) g.fillEllipse((float) (x(p.time) - 4), (float) (y(base + p.dB) - 4), 8.0f, 8.0f);
    }

    // 左下: クリップのゲイン (ここを縦に動かして変える)。既定の 0 dB は控えめに、変えてあれば少しはっきり
    void gainValue()
    {
        if (box.getWidth() < 70 || box.getHeight() < 30) return;
        const juce::Rectangle<int> area { box.getX() + 4, box.getBottom() - 14, 56, 12 };
        g.setColour(juce::Colours::black.withAlpha(0.38f));
        g.fillRoundedRectangle(area.toFloat(), 2.0f);
        const float dB = juce::Decibels::gainToDecibels(clip.getGain(), -60.0f);
        g.setColour(colour.brighter(0.9f).withAlpha(std::abs(dB) < 0.05f ? 0.55f : 0.95f));
        g.setFont(TimelineDraw::smallFont());
        g.drawText(juce::String::formatted("%+.1f dB", dB), area, juce::Justification::centred);
    }

    //==============================================================================
    void edgeGrips()   // 左右の端の縦線 2 本ずつ
    {
        if (box.getWidth() < 20) return;
        const int h = juce::jmin(20, box.getHeight() / 2), top = box.getCentreY() - h / 2;
        g.setColour(juce::Colours::white.withAlpha(0.45f));
        for (const int x : { box.getX() + 3, box.getX() + 5, box.getRight() - 5, box.getRight() - 3 })
            g.drawLine((float) x, (float) top, (float) x, (float) (top + h), 1.5f);
    }
    void name()
    {
        const auto area = box.withTrimmedLeft(8).withTrimmedTop(1).withHeight(juce::jmin(14, box.getHeight()));
        if (area.intersects(g.getClipBounds()))
            TextImageCache::getInstance().drawText(g, clip.getName(), area, TimelineDraw::nameFont(),
                                                   juce::Colours::white.withAlpha(0.9f), juce::Justification::topLeft);
    }
    // 枠線と、上半分 = 範囲を選ぶ / 下半分 = 動かす の境目の点線
    void frame()
    {
        g.setColour(selected ? juce::Colour(0xffff8800).withAlpha(0.9f) : colour.brighter(0.4f).withAlpha(0.8f));
        g.drawRoundedRectangle(box.toFloat(), 2.0f, selected ? 2.0f : 1.0f);

        if (box.getHeight() < 30) return;
        const float y = (float) box.getCentreY();
        g.setColour(juce::Colours::white.withAlpha(selected ? 0.18f : 0.08f));
        // 描き直す範囲だけ描く (点の位置はクリップの左端が基準)。全長を描くと、長いクリップを拡大した時に
        // 数万本の線になり、再生バーの近くを描き直すだけで 1 回 18ms かかる
        const auto  visible = g.getClipBounds();
        const float start   = (float) box.getX() + 4.0f;
        const float end     = (float) juce::jmin(box.getRight() - 4, visible.getRight() + 1);
        for (float x = start + 6.0f * juce::jmax(0.0f, std::floor(((float) visible.getX() - 3.0f - start) / 6.0f)); x < end; x += 6.0f)
            g.drawLine(x, y, x + 3.0f, y, 0.6f);
    }
};
}

// 後から描くものが手前に見える
void ClipPainter::draw(juce::Graphics& g, const TimelineScene& scene, ClipWaveImages& waves, AudioClip& clip,
                       const Track& track, const Lane& lane, juce::Rectangle<int> row)
{
    const juce::Rectangle<int> box { scene.layout.left(clip), row.getY() + 1, scene.layout.width(clip), row.getHeight() - 2 };
    if (! box.intersects(waves.screen) || ! box.intersects(g.getClipBounds())) return;

    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(row);
    Painter p { g, scene, clip, box, clip.hasCustomColour() ? clip.getColour() : track.getColour(),
                scene.session.selection.contains(&clip) };

    const bool  moving = scene.heldGrip == ClipGrip::Move;
    const float alpha  = moving && p.selected ? 0.45f : 1.0f;   // 動かしているクリップは半透明
    g.setColour(p.colour.withAlpha(0.55f * alpha));
    g.fillRoundedRectangle(box.toFloat(), 2.0f);
    const auto* mainLane = track.getLane(0);
    const bool highlight = scene.highlightUsedTakes && mainLane != nullptr && mainLane != &lane;
    auto waveColour = p.colour.brighter(0.9f);
    if (highlight) waveColour = waveColour.interpolatedWith(juce::Colours::white, 0.55f);
    waves.draw(g, clip, box.reduced(0, 4), waveColour.withAlpha(0.9f * alpha));
    if (highlight) p.shadeUnused(*mainLane, alpha);

    // 動かしている間は、ほかのクリップのフェードを隠す (合わせる所を見やすく)
    if (p.selected || ! (moving || scene.heldGrip == ClipGrip::ResizeLeft || scene.heldGrip == ClipGrip::ResizeRight))
    {
        p.fades(lane);
        p.fadeHandles();
    }
    p.stretchHandles();
    p.badges();
    if (scene.settings.showClipGain) p.gainLine();
    p.gainValue();
    p.edgeGrips();
    p.name();
    p.frame();
}
