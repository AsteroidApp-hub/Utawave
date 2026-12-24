// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// クリップ名の入力と、マーカー (追加・前後への移動・名前)

#include "TimelineView.h"

void TimelineView::editClipName(const ClipRef& ref)
{
    const int left = layout.left(*ref.clip), width = juce::jmax(40, (int) layout.widthOf(ref.clip->getDuration()));
    clipName.open(*this, { left + 6, layout.laneSpan(ref.trackIdx, ref.laneIdx).top + 1, juce::jmin(width - 8, 240), 16 }, ref.clip->getName(),
                  { juce::Colours::white, juce::Colours::black.withAlpha(0.7f), juce::Colour(0xffaaaaaa) },
                  [this, clip = ref.clip](const juce::String& text)
    {
        // 入力している間に、別の曲を開くなどで消えていることがある
        if (const auto name = text.trim(); name.isNotEmpty() && ClipLookup::locate(scene.tracks, clip).valid())
            edit.change({ clip }, [&name](AudioClip& c) { c.setName(name); });
    });
}

//==============================================================================
// n 個目に置くマーカーの色。順に変えて、隣どうしを見分けやすくする
static juce::Colour markerColour(size_t n)
{
    static const juce::uint32 palette[] = { 0xffffaa44, 0xffff5555, 0xff55cc55, 0xff5599ff, 0xffffdd44, 0xffaa66cc, 0xffff66aa, 0xff44cccc };
    return juce::Colour(palette[n % std::size(palette)]);
}

static Marker newMarker(double secs, const juce::String& name, size_t n)
{
    Marker m;
    m.time   = secs;
    m.name   = name;
    m.colour = markerColour(n);
    return m;
}

void TimelineView::addMarkerAtTime(double secs, const juce::String& name)
{
    auto list = ruler.getMarkers();
    const double at = scene.snap(secs);
    list.push_back(newMarker(at, name, list.size()));
    ruler.setMarkers(list);

    const auto& now = ruler.getMarkers();   // 時刻順。同じ位置に既にあれば、足したものが後ろに来る
    for (int i = (int) now.size() - 1; i >= 0; --i)
        if (std::abs(now[(size_t) i].time - at) < 1e-6) return beginMarkerNameEdit(i);
}

void TimelineView::addMarkersNoEdit(const std::vector<std::pair<double, juce::String>>& added)
{
    auto list = ruler.getMarkers();
    for (const auto& [secs, name] : added) list.push_back(newMarker(juce::jmax(0.0, secs), name, list.size()));
    ruler.setMarkers(list);
}

bool TimelineView::jumpToNextMarker(double from, double& found) const
{
    for (const auto& m : ruler.getMarkers())
        if (m.time > from + 0.01) { found = m.time; return true; }
    return false;
}

bool TimelineView::jumpToPrevMarker(double from, double& found) const
{
    const auto& list = ruler.getMarkers();
    const auto it = std::find_if(list.rbegin(), list.rend(), [from](const Marker& m) { return m.time < from - 0.05; });
    if (it == list.rend()) return false;
    found = it->time;
    return true;
}

void TimelineView::beginMarkerNameEdit(int index)
{
    markerName.close(true);
    const auto& list = ruler.getMarkers();
    if (index < 0 || index >= (int) list.size()) return;
    const juce::Colour orange { 0xffffaa44 };
    markerName.open(*this, { (int) layout.xOf(list[(size_t) index].time) + 16, 0, 200, 16 }, list[(size_t) index].name,
                    { orange, juce::Colours::black.withAlpha(0.85f), orange },
                    [this, index, was = list[(size_t) index]](const juce::String& text) { renameMarker(index, was, text); });
}

// 入力している間に並びが変わっていても (別のマーカーを足した / 動かした)、始めた時のマーカーを探し直す
void TimelineView::renameMarker(int index, const Marker& was, const juce::String& name)
{
    auto list = ruler.getMarkers();
    const auto isIt = [&was](const Marker& m) { return m.time == was.time && m.name == was.name; };
    auto it = index < (int) list.size() && isIt(list[(size_t) index]) ? list.begin() + index : std::find_if(list.begin(), list.end(), isIt);
    if (it == list.end() || it->name == name) return;
    ruler.beginMusicEdit();   // 1 回の Undo にする
    it->name = name;
    ruler.setMarkers(list);
    ruler.commitMusicEdit();
}
