// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// TimelineView の MIDI クリップ系ヘルパ・ダブルクリック生成・クリップ名インライン編集
// (TimelineView_Mouse.cpp から分割)。

#include "TimelineView.h"
#include "../Edit/MidiClipCommands.h"

TimelineView::MidiClipHit TimelineView::getMidiClipAt(int x, int y) const
{
    MidiClipHit r;
    auto area = getContentArea();
    const double bps = bpm / 60.0;
    const double tSec = (x - area.getX() + scrollX) / juce::jmax(1e-9, pixelsPerBeat * bps);

    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* tr = trackManager.getTrack(ti);
        if (!tr || !tr->isMidiTrack()) continue;
        const auto row = laneRow(ti, 0);
        if (! row.contains(y)) continue;
        for (int ci = 0; ci < tr->getMidiClipCount(); ++ci)
        {
            auto* mc = tr->getMidiClip(ci);
            if (!mc) continue;
            if (tSec >= mc->getStartPosition() && tSec <= mc->getEndPosition())
            {
                r.clip     = mc;
                r.track    = tr;
                r.trackIdx = ti;
                // ヘッダ (タイトル) 領域: クリップ上端から min(14, 行の高さ/4) px
                const int headerH = juce::jmin(14, row.height / 4);
                r.isHeader = (y >= row.top + 1 && y <= row.top + headerH);
                // 左右端 6px = リサイズハンドル (クリップ幅が十分にあるとき)
                const double bps2 = bpm / 60.0;
                const int cx = (int)(mc->getStartPosition() * bps2 * pixelsPerBeat - scrollX);
                const int cw = juce::jmax(4, (int)(mc->getDuration() * bps2 * pixelsPerBeat));
                if (cw >= 16)
                {
                    if (x <= cx + 6)        { r.leftEdge  = true; r.isHeader = false; }
                    else if (x >= cx + cw - 6) { r.rightEdge = true; r.isHeader = false; }
                }
                return r;
            }
        }
    }
    return r;
}

Track* TimelineView::midiTrackAtY(int y, int& outTrackIdx) const
{
    outTrackIdx = -1;
    int ti = -1, li = 0;
    if (rowUnder(y, ti, li) && li == 0)
        if (auto* tr = trackManager.getTrack(ti); tr->isMidiTrack())
        {
            outTrackIdx = ti;
            return tr;
        }
    return nullptr;
}

double TimelineView::gridUnitSecs() const
{
    const double unit = snapModeUnitSecs(appSettings.snapMode, bpm);
    // Off 時の最小サイズは 1 拍 (四分音符)
    return unit > 0.0 ? unit : (60.0 / juce::jmax(1.0, bpm));
}

void TimelineView::splitMidiClip(Track* track, MidiClip* clip, double at)
{
    if (track != nullptr && clip != nullptr) MidiClipCommands::split(session, *track, *clip, snapTime(at));
}

void TimelineView::mergeSelectedMidiClips(Track* track)
{
    if (track != nullptr) MidiClipCommands::merge(session, *track);
}

void TimelineView::quantizeMidiClip(Track*, MidiClip* clip)
{
    if (clip != nullptr && snapModeUnitSecs(appSettings.snapMode, bpm) > 0.0)
        MidiClipCommands::quantize(session, *clip, [this](double t) { return snapTime(t); });
}

bool TimelineView::placeRecordedMidiClip(Track* track, const std::vector<juce::MidiMessage>& absEvents, double stopPos, bool newTransaction)
{
    // 先頭 = 最初のノートを含む小節の頭、末尾 = 最後のノートの終わりを含む小節の次の頭 (境界ちょうどはそのまま)
    const auto barsAround = [this](double from, double to)
    {
        const double start = ruler.barStartSecs(ruler.barAtTime(from));
        return std::make_pair(start, ruler.barStartSecs(ruler.barAtTime(juce::jmax(start, to) - 1e-6) + 1));
    };
    return track != nullptr && MidiClipCommands::placeRecorded(session, *track, absEvents, stopPos, barsAround,
                                                               newTransaction ? ClipEditor::Step::New : ClipEditor::Step::Same);
}

void TimelineView::mouseDoubleClick(const juce::MouseEvent& e)
{
    // ── MIDI クリップのダブルクリック → ピアノロール起動 ──
    {
        const auto h = getMidiClipAt(e.x, e.y);
        if (h.clip != nullptr)
        {
            if (onMidiClipDoubleClicked) onMidiClipDoubleClicked(h.clip, h.track);
            return;
        }
    }

    // ── MIDI トラックの空きエリアをダブルクリック → 1 小節クリップを作成 ──
    {
        int mti = -1;
        if (auto* mt = midiTrackAtY(e.y, mti); mt != nullptr)
        {
            // 小節の位置はルーラーに合わせる (途中で拍子/テンポが変わる曲でもずれない)。
            // 同じ小節に既存のクリップがあれば、重ならない空き部分だけに作る
            const double t = juce::jmax(0.0, xToPosition(e.x));
            const int    bar1 = ruler.barAtTime(t);
            double from = ruler.barStartSecs(bar1), to = ruler.barStartSecs(bar1 + 1);
            for (int ci = 0; ci < mt->getMidiClipCount(); ++ci)
                if (auto* c = mt->getMidiClip(ci))
                {
                    if (c->getEndPosition() <= t)        from = juce::jmax(from, c->getEndPosition());
                    else if (c->getStartPosition() >= t) to   = juce::jmin(to, c->getStartPosition());
                }
            if (to - from < 0.01) return;
            ClipEditor::NewMidiClip np;
            np.startPos = from;
            np.duration = to - from;
            np.name     = mt->getName();
            edit.replaceMidi(*mt, {}, { std::move(np) });
            return;
        }
    }

    auto ref = getClipAt(e.x, e.y);
    if (!ref.valid()) return;

    // クリップ上部（タイトル領域 約16px）をダブルクリック → 名前編集
    const int lTop2 = laneRow(ref.trackIdx, ref.laneIdx).top;
    if (e.y >= lTop2 + 1 && e.y <= lTop2 + 16)
    {
        beginNameEditing(ref);
        return;
    }

    // ARA 適用済みクリップの波形部分 → ARA エディタ (Melodyne 等)
    ara.openEditorFor(ref);
}

void TimelineView::beginNameEditing(const ClipRef& ref)
{
    if (!ref.valid()) return;
    finishNameEditing(true);   // 入力中の別のクリップ名は捨てずに確定する

    editingNameClip = ref.clip;

    // クリップの位置とサイズ
    const double bps = bpm / 60.0;
    int cx = clipLeftX(*ref.clip);
    int cw = juce::jmax(40, (int)(ref.clip->getDuration() * bps * pixelsPerBeat));
    const int lTop2 = laneRow(ref.trackIdx, ref.laneIdx).top;

    nameEditor = std::make_unique<juce::TextEditor>();
    nameEditor->setBounds(cx + 6, lTop2 + 1, juce::jmin(cw - 8, 240), 16);
    nameEditor->setText(ref.clip->getName(), juce::dontSendNotification);
    nameEditor->setFont(juce::FontOptions(11.0f));
    nameEditor->setColour(juce::TextEditor::backgroundColourId, juce::Colours::black.withAlpha(0.7f));
    nameEditor->setColour(juce::TextEditor::textColourId,        juce::Colours::white);
    nameEditor->setColour(juce::TextEditor::highlightColourId,   juce::Colour(0xff5a8aaa));
    nameEditor->setColour(juce::TextEditor::outlineColourId,     juce::Colour(0xffaaaaaa));
    nameEditor->setBorder({1, 1, 1, 1});
    nameEditor->onReturnKey = [this] { finishNameEditing(true); };
    nameEditor->onEscapeKey = [this] { finishNameEditing(false); };
    nameEditor->onFocusLost = [this] { finishNameEditing(true); };
    addAndMakeVisible(nameEditor.get());
    nameEditor->grabKeyboardFocus();
    nameEditor->selectAll();
}

void TimelineView::finishNameEditing(bool commit)
{
    if (!nameEditor) return;
    // 編集中にクリップが消えていることがある (別プロジェクトを開いた等)。生ポインタを触る前に確かめる
    if (commit && clipStillExists(editingNameClip))
        if (const auto name = nameEditor->getText().trim(); name.isNotEmpty())
            edit.change({ editingNameClip }, [&name](AudioClip& c) { c.setName(name); });
    removeChildComponent(nameEditor.get());
    nameEditor.reset();
    editingNameClip = nullptr;
    repaint();
}

