// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectGraph.h"

namespace EffectGraph
{

float FrequencyAxis::toX(Area r, double hz)
{
    hz = juce::jlimit((double) kMin, (double) kMax, hz);
    return (float) (r.getX() + std::log(hz / kMin) / std::log((double) kMax / kMin) * r.getWidth());
}

double FrequencyAxis::fromX(Area r, float x)
{
    const double t = juce::jlimit(0.0, 1.0, (double) (x - r.getX()) / juce::jmax(1.0f, r.getWidth()));
    return kMin * std::pow((double) kMax / kMin, t);
}

juce::String FrequencyAxis::label(double hz)
{
    return hz >= 1000 ? juce::String((int) (hz / 1000)) + "k" : juce::String((int) hz);
}

void drawLevelScale(juce::Graphics& g, const Axis& axis, Area lines, float labelX, float labelW, int from, int to, int step, float alpha)
{
    g.setFont(9.5f);
    for (int db = from; db <= to; db += step)
    {
        const float y = axis.toY(lines, (float) db);
        g.setColour(AppColours::rulerLine.withAlpha(alpha));
        g.drawHorizontalLine((int) y, lines.getX(), lines.getRight());
        g.setColour(muted);
        g.drawText(juce::String(db), (int) labelX, (int) y - 6, (int) labelW, 12, juce::Justification::right);
    }
}

void drawVerticalMark(juce::Graphics& g, float x, Area lines, int labelY, const juce::String& label, float alpha)
{
    g.setColour(AppColours::rulerLine.withAlpha(alpha));
    g.drawVerticalLine((int) x, lines.getY(), lines.getBottom());
    g.setColour(muted);
    g.drawText(label, (int) x - 16, labelY, 32, 13, juce::Justification::centred);
}

Area plotArea(Area graph)
{
    return graph.reduced(8.0f).withTrimmedLeft(26.0f).withTrimmedRight(54.0f).withTrimmedBottom(14.0f);
}

Area sideBar(Area graph, float width)
{
    return { graph.getRight() - 24.0f - width * 0.5f, graph.getY() + 28.0f, width, juce::jmax(1.0f, graph.getHeight() - 56.0f) };
}

static void drawSegments(juce::Graphics& g, Area bar, float fraction, juce::Colour colour,
                         const juce::String& label, float db, bool fromTop)
{
    const int segments = juce::jmax(1, (int) (bar.getHeight() / 5));
    const float step = bar.getHeight() / (float) segments;
    for (int i = 0; i < segments; ++i)
    {
        const int level = fromTop ? i : segments - 1 - i;
        g.setColour((float) level < fraction * (float) segments ? colour : juce::Colour(0xff292b31));
        g.fillRect(bar.getCentreX() - 7, bar.getY() + (float) i * step, 14.0f, 3.0f);
    }
    g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    g.setColour(muted);
    g.drawText(label, Area(40, 16).withCentre({ bar.getCentreX(), bar.getY() - 13 }), juce::Justification::centred);
    g.setColour(colour);
    g.drawText(db <= -99.9f ? juce::String("--") : juce::String(std::abs(db) < 0.05f ? 0.0f : db, 1),
               Area(40, 16).withCentre({ bar.getCentreX(), bar.getBottom() + 12 }), juce::Justification::centred);
}

void drawLevelBar(juce::Graphics& g, Area bar, float db, const Axis& axis, juce::Colour colour, const juce::String& label)
{
    drawSegments(g, bar, axis.norm(db), colour, label, db, false);
}

void drawReductionBar(juce::Graphics& g, Area bar, float reductionDb, float fullScaleDb)
{
    const float frac = juce::jlimit(0.0f, 1.0f, reductionDb / juce::jmax(1.0f, fullScaleDb));
    drawSegments(g, bar, frac, frac > 0.8f ? AppColours::meterRed : ember, "GR", -reductionDb, true);
}

MeterColumn::MeterColumn(Area graph, float width, float scaleWidth, float barWidth, int numBars)
    : area(graph.withLeft(graph.getRight() - width).reduced(19.0f, 28.0f)), scaleW(scaleWidth), barW(barWidth),
      gap((area.getWidth() - scaleWidth - barWidth * (float) numBars) / (float) (numBars - 1))
{
}

Area MeterColumn::bar(int index) const
{
    return { area.getX() + scaleW + (barW + gap) * (float) index, area.getY(), barW, area.getHeight() };
}

void MeterColumn::drawScale(juce::Graphics& g, const Axis& axis, int step, float alpha) const
{
    drawLevelScale(g, axis, area.withTrimmedLeft(scaleW - 2.0f), area.getX() - 6.0f, scaleW, (int) axis.min, (int) axis.max, step, alpha);
}

FilledLine::FilledLine(Area a) : area(a)
{
    below.startNewSubPath(area.getX(), area.getBottom());
}

void FilledLine::add(float x, float y)
{
    if (std::exchange(started, true)) line.lineTo(x, y); else line.startNewSubPath(x, y);
    below.lineTo(x, y);
}

void FilledLine::fill(juce::Graphics& g, juce::Colour colour, float topAlpha, float bottomAlpha)
{
    below.lineTo(area.getRight(), area.getBottom());
    below.closeSubPath();
    g.setGradientFill({ colour.withAlpha(topAlpha), area.getX(), area.getY(), colour.withAlpha(bottomAlpha), area.getX(), area.getBottom(), false });
    g.fillPath(below);
}

void FilledLine::stroke(juce::Graphics& g, juce::Colour colour, float thickness) const
{
    g.setColour(colour);
    g.strokePath(line, juce::PathStrokeType(thickness));
}

void TransferCurve::drawGrid(juce::Graphics& g, int from, int step) const
{
    g.setFont(11.0f);
    for (int db = from; db <= 0; db += step)
    {
        g.setColour(muted);
        g.drawText(juce::String(db), Area(30, 14).withCentre({ axis.toX(area, (float) db), area.getBottom() + 13 }), juce::Justification::centred);
        g.drawText(juce::String(db), Area(26, 14).withCentre({ area.getX() - 18, axis.toY(area, (float) db) }), juce::Justification::centredRight);
    }
    g.setColour(AppColours::rulerLine.withAlpha(0.25f));
    for (int db = from; db <= 0; db += step)
    {
        g.drawVerticalLine  ((int) axis.toX(area, (float) db), area.getY(), area.getBottom());
        g.drawHorizontalLine((int) axis.toY(area, (float) db), area.getX(), area.getRight());
    }
    g.setColour(AppColours::rulerLine.withAlpha(0.45f));
    g.drawLine(area.getX(), area.getBottom(), area.getRight(), area.getY(), 1.0f);
}

void drawHandle(juce::Graphics& g, juce::Point<float> c, juce::Colour fill, juce::Colour ring, float ringThickness)
{
    const auto r = Area(12.0f, 12.0f).withCentre(c);
    g.setColour(fill); g.fillEllipse(r);
    g.setColour(ring); g.drawEllipse(r, ringThickness);
}

} // namespace EffectGraph
