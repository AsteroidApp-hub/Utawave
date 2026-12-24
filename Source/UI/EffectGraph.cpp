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
        g.setColour(AppColours::textDim);
        g.drawText(juce::String(db), (int) labelX, (int) y - 6, (int) labelW, 12, juce::Justification::right);
    }
}

void drawVerticalMark(juce::Graphics& g, float x, Area lines, int labelY, const juce::String& label, float alpha)
{
    g.setColour(AppColours::rulerLine.withAlpha(alpha));
    g.drawVerticalLine((int) x, lines.getY(), lines.getBottom());
    g.setColour(AppColours::textDim);
    g.drawText(label, (int) x - 16, labelY, 32, 13, juce::Justification::centred);
}

Area plotArea(Area graph)
{
    return graph.reduced(8.0f).withTrimmedLeft(26.0f).withTrimmedRight(32.0f).withTrimmedBottom(14.0f);
}

Area sideBar(Area graph, float width)
{
    return { graph.getRight() - width - 4.0f, graph.getY() + 6.0f, width, juce::jmax(1.0f, graph.getHeight() - 24.0f) };
}

void drawBarLabel(juce::Graphics& g, Area bar, const juce::String& label)
{
    g.setColour(AppColours::textDim);
    g.setFont(10.0f);
    g.drawText(label, bar.getX() - 6, bar.getBottom() + 2, bar.getWidth() + 12, 12, juce::Justification::centred);
}

void drawLevelBar(juce::Graphics& g, Area bar, float db, const Axis& axis, juce::Colour colour, const juce::String& label)
{
    g.setColour(AppColours::meterBg);
    g.fillRoundedRectangle(bar, 2.0f);
    const float frac = axis.norm(db);
    if (frac > 0.001f)
    {
        g.setGradientFill({ colour, bar.getX(), bar.getBottom(), colour.brighter(0.4f), bar.getX(), bar.getY(), false });
        g.fillRoundedRectangle(bar.withTop(bar.getBottom() - bar.getHeight() * frac), 2.0f);
    }
    drawBarLabel(g, bar, label);
}

void drawReductionBar(juce::Graphics& g, Area bar, float reductionDb, float fullScaleDb)
{
    g.setColour(AppColours::meterBg);
    g.fillRoundedRectangle(bar, 2.0f);
    const float frac = juce::jlimit(0.0f, 1.0f, reductionDb / juce::jmax(1.0f, fullScaleDb));
    if (frac <= 0.001f) return;
    g.setColour(frac > 0.8f ? AppColours::meterRed : frac > 0.4f ? AppColours::meterYellow : AppColours::accent);
    g.fillRoundedRectangle(bar.withHeight(bar.getHeight() * frac), 2.0f);
}

MeterColumn::MeterColumn(Area graph, float width, float scaleWidth, float barWidth, int numBars)
    : area(graph.withWidth(width).reduced(8.0f).withTrimmedBottom(14)), scaleW(scaleWidth), barW(barWidth),
      gap((area.getWidth() - scaleWidth - barWidth * (float) numBars) / (float) (numBars - 1))
{
}

Area MeterColumn::bar(int index) const
{
    return { area.getX() + scaleW + (barW + gap) * (float) index, area.getY(), barW, area.getHeight() };
}

void MeterColumn::drawScale(juce::Graphics& g, const Axis& axis, int step, float alpha) const
{
    drawLevelScale(g, axis, area.withTrimmedLeft(scaleW - 2.0f), area.getX() - 2.0f, scaleW, (int) axis.min, (int) axis.max, step, alpha);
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
