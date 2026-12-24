// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ControlEvents.h"
#include "../Localisation.h"
#include <algorithm>

static int controllerNumber(ControlKind kind)   // コントロールチェンジの番号
{
    switch (kind)
    {
        case ControlKind::Modulation: return 1;
        case ControlKind::Pan:        return 10;
        case ControlKind::Expression: return 11;
        case ControlKind::Sustain:    return 64;
        default:                      return -1;
    }
}

juce::String Control::name(ControlKind kind)
{
    switch (kind)
    {
        case ControlKind::PitchBend:  return tr(u8"ピッチベンド");
        case ControlKind::Modulation: return tr(u8"モジュレーション");
        case ControlKind::Expression: return tr(u8"エクスプレッション");
        case ControlKind::Pan:        return tr(u8"パン");
        case ControlKind::Sustain:    return tr(u8"サスティーン");
        default:                      return "Velocity";
    }
}

juce::String Control::shortName(ControlKind kind)
{
    static const char* const names[] = { "Vel", "PB", "Mod", "Exp", "Pan", "Sus" };
    return names[(size_t) kind];
}

int  Control::highest(ControlKind kind)   { return kind == ControlKind::PitchBend ? 16383 : 127; }
bool Control::hasCentre(ControlKind kind) { return kind == ControlKind::PitchBend || kind == ControlKind::Pan; }

int Control::resting(ControlKind kind)
{
    if (hasCentre(kind)) return (highest(kind) + 1) / 2;
    return kind == ControlKind::Expression ? 127 : 0;   // エクスプレッションは、何も無ければ全開で鳴る
}

juce::String Control::text(ControlKind kind, int value)
{
    const int fromCentre = value - resting(kind);
    if (kind == ControlKind::PitchBend) return (fromCentre > 0 ? "+" : "") + juce::String(fromCentre);
    if (kind == ControlKind::Pan)       return fromCentre == 0 ? juce::String("C") : (fromCentre < 0 ? "L" : "R") + juce::String(std::abs(fromCentre));
    if (kind == ControlKind::Sustain)   return value >= 64 ? "ON" : "OFF";
    return juce::String(value);
}

bool Control::matches(const juce::MidiMessage& m, ControlKind kind)
{
    return kind == ControlKind::PitchBend ? m.isPitchWheel() : m.isController() && m.getControllerNumber() == controllerNumber(kind);
}

int Control::valueOf(const juce::MidiMessage& m, ControlKind kind)
{
    return kind == ControlKind::PitchBend ? m.getPitchWheelValue() : m.getControllerValue();
}

juce::MidiMessage Control::message(ControlKind kind, int value, double secs, int channel1)
{
    value = juce::jlimit(0, highest(kind), value);
    if (kind == ControlKind::PitchBend) return juce::MidiMessage::pitchWheel(channel1, value).withTimeStamp(secs);
    if (kind == ControlKind::Sustain)   value = value >= 64 ? 127 : 0;
    return juce::MidiMessage::controllerEvent(channel1, controllerNumber(kind), value).withTimeStamp(secs);
}

//==============================================================================
int ControlEvents::valueAt(double secs, ControlKind kind) const
{
    int value = Control::resting(kind);
    for (const auto& m : list)
    {
        if (m.getTimeStamp() > secs) break;
        if (Control::matches(m, kind)) value = Control::valueOf(m, kind);
    }
    return value;
}

void ControlEvents::remove(double from, double to, ControlKind kind)
{
    list.erase(std::remove_if(list.begin(), list.end(), [&](const juce::MidiMessage& m)
    { return m.getTimeStamp() >= from && m.getTimeStamp() <= to && Control::matches(m, kind); }), list.end());
}

int ControlEvents::insert(const juce::MidiMessage& m)
{
    const auto at = std::upper_bound(list.begin(), list.end(), m.getTimeStamp(),
                                     [](double t, const juce::MidiMessage& x) { return t < x.getTimeStamp(); });
    return (int) std::distance(list.begin(), list.insert(at, m));
}

int ControlEvents::move(int index, const juce::MidiMessage& to)
{
    list.erase(list.begin() + index);
    return insert(to);
}

void ControlEvents::removeOthersAt(int index, ControlKind kind)
{
    const double at = list[(size_t) index].getTimeStamp();
    for (int i = (int) list.size(); --i >= 0;)
    {
        if (i == index || ! Control::matches(list[(size_t) i], kind) || std::abs(list[(size_t) i].getTimeStamp() - at) >= 1e-4) continue;
        list.erase(list.begin() + i);
        if (i < index) --index;
    }
}
