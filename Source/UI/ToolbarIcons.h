// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../AppColours.h"

// ツールバーの、絵だけのボタンの見た目 (再生 / 録音などと、ループ / ツールの切り替え)
namespace ToolbarIcons
{
    using Rect = juce::Rectangle<float>;

    inline Rect squareIn(Rect r)
    {
        const float side = juce::jmin(r.getWidth(), r.getHeight());
        return Rect(side, side).withCentre(r.getCentre());
    }
    inline juce::Path triangle(float x1, float y1, float x2, float y2, float x3, float y3)
    {
        juce::Path p;
        p.addTriangle(x1, y1, x2, y2, x3, y3);
        return p;
    }

    // ── 再生まわり: ふつうのボタンの上に、文字の代わりに絵を描く ──
    inline void rewind(juce::Graphics& g, Rect r)   // 縦棒 + 左向きの三角 2 つ
    {
        const float half = (r.getWidth() - 3.0f) / 2.0f, x = r.getX() + 3.0f, middle = r.getCentreY();
        g.fillRect(r.withWidth(2.0f));
        auto both = triangle(x + half, r.getY(), x + half, r.getBottom(), x, middle);
        both.addTriangle(r.getRight(), r.getY(), r.getRight(), r.getBottom(), x + half, middle);
        g.fillPath(both);
    }
    inline void stop(juce::Graphics& g, Rect r)   { g.fillRoundedRectangle(squareIn(r), 1.5f); }
    inline void record(juce::Graphics& g, Rect r) { g.fillEllipse(squareIn(r)); }
    inline void play(juce::Graphics& g, Rect r)   { g.fillPath(triangle(r.getX(), r.getY(), r.getX(), r.getBottom(), r.getRight(), r.getCentreY())); }
    inline void pause(juce::Graphics& g, Rect r)
    {
        const auto  sq  = squareIn(r);
        const float bar = sq.getWidth() * 0.34f;
        g.fillRoundedRectangle(sq.withWidth(bar), 1.0f);
        g.fillRoundedRectangle(sq.withTrimmedLeft(sq.getWidth() - bar), 1.0f);
    }

    class TransportLook : public juce::LookAndFeel_V4
    {
    public:
        enum class Icon { rewind, stop, play, pause, record };
        explicit TransportLook(Icon i) : icon(i) {}

        Icon icon;
        bool lit { false };   // 枠を光らせる (再生中)

        void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
        {
            const auto r = b.getLocalBounds().toFloat().reduced(10.0f, 8.0f);
            g.setColour(b.findColour(b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId));
            switch (icon)
            {
                case Icon::rewind: rewind(g, r); break;
                case Icon::stop:   stop(g, r);   break;
                case Icon::play:   play(g, r);   break;
                case Icon::pause:  pause(g, r);  break;
                case Icon::record: record(g, r); break;
            }
            if (! lit) return;
            g.setColour(juce::Colours::white.withAlpha(0.75f));
            g.drawRoundedRectangle(b.getLocalBounds().toFloat().reduced(1.5f), 4.0f, 1.5f);
        }
    };

    // ── 点いたり消えたりする四角の中に絵を描く ──
    class SwitchLook : public juce::LookAndFeel_V4
    {
    public:
        enum class Icon { loop, arrow, chain, beam };
        SwitchLook(Icon i, juce::Colour whenOn) : icon(i), onColour(whenOn) {}

        void drawButtonText(juce::Graphics&, juce::TextButton&, bool, bool) override {}
        void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool, bool) override
        {
            const auto r  = b.getLocalBounds().toFloat().reduced(2.0f);
            const bool on = b.getToggleState();
            g.setColour(on ? onColour : juce::Colour(0xff2a2a2a));
            g.fillRoundedRectangle(r, 4.0f);
            g.setColour(on ? juce::Colours::white.withAlpha(0.6f) : juce::Colour(0xff666666));
            g.drawRoundedRectangle(r, 4.0f, 1.0f);
            g.setColour(on ? juce::Colours::white : juce::Colour(0xffaaaaaa));
            drawIcon(g, r, r.getCentreX(), r.getCentreY());
        }

    private:
        Icon         icon;
        juce::Colour onColour;

        void drawIcon(juce::Graphics& g, Rect area, float cx, float cy) const
        {
            juce::Path p;
            switch (icon)
            {
                case Icon::loop:    // 上下に向きの異なるリピート矢印
                {
                    for (float side : { 1.0f, -1.0f })
                    {
                        p.startNewSubPath(-9 * side, -side);
                        p.lineTo(-9 * side, -3 * side);
                        p.quadraticTo(-9 * side, -6 * side, -6 * side, -6 * side);
                        p.lineTo(7 * side, -6 * side);
                        p.startNewSubPath(3.5f * side, -9.5f * side);
                        p.lineTo(7 * side, -6 * side);
                        p.lineTo(3.5f * side, -2.5f * side);
                    }
                    const float scale = juce::jmin(area.getWidth(), area.getHeight()) / 32.0f;
                    g.strokePath(p, juce::PathStrokeType(2.1f * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                                 juce::AffineTransform::scale(scale).translated(cx, cy));
                    break;
                }
                case Icon::arrow:   // 矢印のカーソル
                    p.startNewSubPath(cx - 4.0f, cy - 6.0f);
                    for (auto [x, y] : { std::pair(-4.0f, 5.0f), { -1.0f, 2.0f }, { 1.0f, 6.0f }, { 2.5f, 5.0f }, { 0.5f, 1.0f }, { 4.0f, 0.5f } })
                        p.lineTo(cx + x, cy + y);
                    p.closeSubPath();
                    g.fillPath(p);
                    break;
                case Icon::chain:   // 両端の開いた輪と中央の線をまとめて右上がりにする
                {
                    for (float side : { 1.0f, -1.0f })
                    {
                        p.startNewSubPath(3 * side, -5);
                        p.lineTo(5 * side, -5);
                        p.cubicTo(11.67f * side, -5, 11.67f * side, 5, 5 * side, 5);
                        p.lineTo(3 * side, 5);
                    }
                    p.startNewSubPath(-4.5f, 0);
                    p.lineTo(4.5f, 0);
                    const float scale = juce::jmin(area.getWidth(), area.getHeight()) / 30.0f;
                    g.strokePath(p, juce::PathStrokeType(2.5f * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                                 juce::AffineTransform::rotation(-juce::MathConstants<float>::pi / 4).scaled(scale).translated(cx, cy));
                    break;
                }
                case Icon::beam:    // 範囲選択のカーソル (I の形)
                    g.fillRect(cx - 0.75f, cy - 6.0f, 1.5f, 12.0f);
                    g.fillRect(cx - 4.5f,  cy - 6.0f, 9.0f, 1.5f);
                    g.fillRect(cx - 4.5f,  cy + 4.5f, 9.0f, 1.5f);
                    break;
            }
        }
    };

    // 背の低いボタン (縦に 2 つ並べる) の文字
    class SmallTextLook : public juce::LookAndFeel_V4
    {
    public:
        juce::Font getTextButtonFont(juce::TextButton&, int) override { return juce::Font(juce::FontOptions(11.5f).withStyle("Bold")); }
    };
}
