// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 左のトラック欄: ドラッグでの並べ替えと、フォルダへの出し入れ

#include "TrackHeaderPanel.h"
#include "../AppColours.h"

namespace
{
    bool isIn(const std::vector<Track*>& list, const Track* t) { return std::find(list.begin(), list.end(), t) != list.end(); }
}

void TrackHeaderPanel::mouseDrag(const juce::MouseEvent& e)
{
    if (pressedTrack < 0) return;
    const auto p = e.getEventRelativeTo(this).getPosition();
    if (!reordering)
    {
        if (p.getDistanceFrom(pressedAt) <= 6) return;
        reordering = true;
        if (selectedIndices.count(pressedTrack) == 0) setSelectedTrack(pressedTrack);
    }
    showDropPlace(p.y);
}

// フォルダの行の真ん中はフォルダの中へ、それ以外は一番近いトラックの間へ
void TrackHeaderPanel::showDropPlace(int y)
{
    int gap = (int) headerViews.size(), folder = -1;
    for (int i = (int) headerViews.size(); --i >= 0;)
    {
        const auto row = headerViews[(size_t) i]->getBounds();
        if (y < row.getY() + row.getHeight() / 2) gap = i;

        const auto* t = trackManager.getTrack(i);
        const auto middle = row.reduced(0, juce::jmax(4, row.getHeight() / 4));
        if (t != nullptr && t->isFolderTrack() && row.getHeight() > 0 && selectedIndices.count(i) == 0
            && y >= middle.getY() && y < middle.getBottom())
            folder = i;
    }
    if (gap == dropGap && folder == dropFolder) return;
    dropGap    = gap;
    dropFolder = folder;
    repaint();
}

void TrackHeaderPanel::mouseUp(const juce::MouseEvent&)
{
    const bool moved = std::exchange(reordering, false);
    const int  gap = std::exchange(dropGap, -1), folder = std::exchange(dropFolder, -1), only = std::exchange(collapseTo, -1);
    pressedTrack = -1;
    repaint();

    if (auto* into = moved ? trackManager.getTrack(folder) : nullptr)
        performReorder(trackManager.folderRunEnd(folder), into);   // フォルダの一番下へ
    else if (moved && gap >= 0)
        performReorder(gap);
    else if (!moved && only >= 0)
    {
        setSelectedTrack(only);
        if (onTrackSelected) onTrackSelected(only);
    }
}

void TrackHeaderPanel::paintOverChildren(juce::Graphics& g)
{
    if (!reordering || headerViews.empty()) return;
    if (dropFolder >= 0 && dropFolder < (int) headerViews.size())
    {
        const auto row = headerViews[(size_t) dropFolder]->getBounds().toFloat().reduced(1.5f);
        g.setColour(AppColours::accentHover.withAlpha(0.18f));
        g.fillRoundedRectangle(row, 4.0f);
        g.setColour(AppColours::accentHover);
        g.drawRoundedRectangle(row, 4.0f, 2.0f);
        return;
    }
    if (dropGap < 0) return;
    const int at = dropGap < (int) headerViews.size() ? headerViews[(size_t) dropGap]->getY() : headerViews.back()->getBottom();
    const auto y = (float) juce::jlimit(rulerH, getHeight(), at);
    constexpr float left = 3.0f, cap = 4.0f;
    const float right = (float) getWidth() - 3.0f;
    g.setColour(AppColours::accentHover);
    g.fillRect(left, y - 1.5f, right - left, 3.0f);
    juce::Path ends;   // 両端の三角
    ends.addTriangle(left,  y - cap, left,  y + cap, left + cap,  y);
    ends.addTriangle(right, y - cap, right, y + cap, right - cap, y);
    g.fillPath(ends);
}

// ── 並べ替えの本体 ──────────────────────────────────────────────────

// 選択中のトラック。フォルダは中のトラックも一緒に動かす
std::vector<Track*> TrackHeaderPanel::tracksToMove() const
{
    std::vector<Track*> moving;
    const auto add = [&moving](Track* t) { if (t != nullptr && !isIn(moving, t)) moving.push_back(t); };
    for (int i : selectedIndices)
    {
        auto* t = trackManager.getTrack(i);
        add(t);
        if (t != nullptr && t->isFolderTrack())
            for (auto* child : trackManager.getFolderChildren(t)) add(child);
    }
    return moving;
}

// この位置に落とすと、どのフォルダの中になるか (nullptr = フォルダの外)。
// 閉じたフォルダには入れない (入れたい時はフォルダの行へ直接落とす)
Track* TrackHeaderPanel::folderAtGap(int dropIndex, const std::vector<Track*>& moving) const
{
    Track *before = nullptr, *after = nullptr;   // 動かさないトラックのうち、この位置の前と後ろ
    const auto tracks = trackManager.getTracks();
    for (int i = 0; i < (int) tracks.size(); ++i)
    {
        auto* t = tracks[(size_t) i];
        if (isIn(moving, t)) continue;
        if (i < dropIndex)    before = t;
        else if (!after)      after = t;
    }
    const auto open = [&moving](Track* f) { return f != nullptr && f->isFolderTrack() && f->isFolderOpen() && !isIn(moving, f); };
    if (after != nullptr && open(after->getFolderParent())) return after->getFolderParent();
    return open(before) ? before : nullptr;
}

void TrackHeaderPanel::moveBefore(int dropIndex, const std::vector<Track*>& moving)
{
    const int count = trackManager.getTrackCount();
    Track* anchor = nullptr;   // 動かさないトラックのうち、この位置から後ろで最初のもの (無ければ一番下へ)
    for (int i = juce::jmax(0, dropIndex); i < count && anchor == nullptr; ++i)
        if (!isIn(moving, trackManager.getTrack(i))) anchor = trackManager.getTrack(i);

    for (auto* t : moving)
    {
        const int from = trackManager.indexOf(t), end = anchor != nullptr ? trackManager.indexOf(anchor) : count;
        const int to   = from < end ? end - 1 : end;
        if (from != to) trackManager.moveTrack(from, to);
    }
}

void TrackHeaderPanel::performReorder(int dropIndex, Track* intoFolder)
{
    auto moving = tracksToMove();
    if (moving.empty()) return;
    auto* folder = intoFolder != nullptr ? intoFolder : folderAtGap(dropIndex, moving);
    if (isIn(moving, folder)) folder = nullptr;

    auto before = trackManager.getTracks();
    moveBefore(dropIndex, moving);

    std::vector<std::pair<Track*, Track*>> oldFolders;   // 入っているフォルダが変わったトラック
    for (auto* t : moving)
    {
        auto* now = t->getFolderParent();
        const bool withFolder = now != nullptr && isIn(moving, now);   // フォルダごと動かした
        if (t->isFolderTrack() || t->isClickTrack() || withFolder || now == folder) continue;
        oldFolders.emplace_back(t, now);
        t->setFolderParent(folder);
    }
    trackManager.normalizeFolderContiguity();   // フォルダの中のトラックは、必ずフォルダのすぐ下に並べる
    auto after = trackManager.getTracks();

    std::vector<int> moved;
    for (int i = 0; i < (int) after.size(); ++i)
        if (isIn(moving, after[(size_t) i])) moved.push_back(i);
    setSelectedTracks(moved);

    if (!oldFolders.empty())
    {
        if (onTracksReorderedToFolder)
            onTracksReorderedToFolder(std::move(before), std::move(after), std::move(moving), std::move(oldFolders), folder);
    }
    else if (before != after && onTracksReordered)
        onTracksReordered(std::move(before), std::move(after), std::move(moving));
    if (onTrackChanged) onTrackChanged();
}
