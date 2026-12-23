// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// TimelineView の MIDI クリップ系ヘルパ・ダブルクリック生成・クリップ名インライン編集
// (TimelineView_Mouse.cpp から分割)。

#include "../MIDI/MidiClipCarve.h"
#include "TimelineView.h"
#include "../MIDI/MidiRecorder.h"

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

void TimelineView::pushMidiReplaceAction(Track* track,
                                         std::vector<MidiClip*> toRemove,
                                         std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> toAdd,
                                         bool newTransaction)
{
    if (track == nullptr) return;
    auto onChange = [this]
    {
        clearMidiSelectionIfStale();
        if (editChangeCb) editChangeCb();
        repaint();
    };
    auto willRemove = [this](MidiClip* c) { if (onMidiClipWillBeRemoved) onMidiClipWillBeRemoved(c); };
    if (newTransaction) undoManager->beginNewTransaction();
    undoManager->perform(new EditActions::MidiClipReplaceAction(track, std::move(toRemove), std::move(toAdd), onChange, willRemove));
}

void TimelineView::splitMidiClip(Track* track, MidiClip* clip, double absSplitTime)
{
    if (!track || !clip) return;
    const double cs = clip->getStartPosition();
    const double ce = clip->getEndPosition();
    // 分割位置を GRID にスナップ (Off なら正確なクリック位置)
    const double splitAbs = snapTime(absSplitTime);
    if (splitAbs <= cs + 1e-4 || splitAbs >= ce - 1e-4) return;  // 端すぎ → 何もしない
    const double relSplit = splitAbs - cs;

    // left / right を NewMidiClip として組み立て (元クリップは Undo 用に保持して差し替え)
    using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;
    NewMidiClip left, right;
    left.startPos  = cs;       left.duration  = relSplit;
    right.startPos = splitAbs;  right.duration = ce - splitAbs;
    for (auto* np : { &left, &right })
    {
        np->name    = clip->getName();
        np->colour  = clip->getColour();
        np->channel = clip->getChannel();
    }

    // ノートを開始位置で左右に振り分け (境界を跨ぐノートは左側で relSplit に切り詰め)
    auto& seq = clip->getSequence();
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        auto* ev = seq.getEventPointer(i);
        const auto& m = ev->message;
        if (!m.isNoteOn())
        {
            // CC / ピッチベンド等 (ピアノロールの下部レーンで編集) も時刻で振り分けて保全する
            if (!m.isNoteOff())
            {
                auto copy = m;
                if (m.getTimeStamp() < relSplit - 1.0e-6)
                    left.sequence.addEvent(copy);
                else
                {
                    copy.setTimeStamp(juce::jmax(0.0, m.getTimeStamp() - relSplit));
                    right.sequence.addEvent(copy);
                }
            }
            continue;
        }
        const double onT  = m.getTimeStamp();
        const int    offI = seq.getIndexOfMatchingKeyUp(i);
        const double offT = (offI >= 0) ? seq.getEventPointer(offI)->message.getTimeStamp() : onT + 0.25;

        auto addNote = [&](NewMidiClip& dst, double on, double off)
        {
            if (off - on <= 0.001) return;
            auto nOn  = juce::MidiMessage::noteOn (m.getChannel(), m.getNoteNumber(), m.getFloatVelocity());
            auto nOff = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
            nOn.setTimeStamp(on); nOff.setTimeStamp(off);
            dst.sequence.addEvent(nOn);
            dst.sequence.addEvent(nOff);
        };

        if (onT < relSplit) addNote(left,  onT,            juce::jmin(offT, relSplit));
        else                addNote(right, onT - relSplit, offT - relSplit);
    }
    left.sequence.updateMatchedPairs();
    right.sequence.updateMatchedPairs();

    clearAllSelections();  // 元クリップを指す選択を先に解除 (差し替えで破棄されるため)
    pushMidiReplaceAction(track, { clip }, { std::move(left), std::move(right) });
}

// 選択中の MIDI クリップ (プライマリ + 追加選択) のうち track 上のものを 1 クリップへ結合する。
// 範囲 = [最小開始, 最大終端]。ノート/CC はクリップ相対時刻を保ったまま結合クリップへ写す
// (録音でクリップが複数に分かれた時に 1 つへまとめる用途・要望 2026-07)。1 Undo で往復
void TimelineView::mergeSelectedMidiClips(Track* track)
{
    if (track == nullptr) return;
    std::vector<MidiClip*> targets;
    for (auto& [c, owner] : liveMidiSelection())
        if (owner == track) targets.push_back(c);
    if ((int) targets.size() < 2) return;

    // 開始順に並べ、範囲と結合シーケンスを組み立てる
    std::sort(targets.begin(), targets.end(),
              [](const MidiClip* a, const MidiClip* b)
              { return a->getStartPosition() < b->getStartPosition(); });
    const double newStart = targets.front()->getStartPosition();
    double newEnd = newStart;
    for (auto* c : targets) newEnd = juce::jmax(newEnd, c->getEndPosition());

    using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;
    NewMidiClip merged;
    merged.startPos = newStart;
    merged.duration = newEnd - newStart;
    merged.name     = targets.front()->getName();
    merged.colour   = targets.front()->getColour();
    merged.channel  = targets.front()->getChannel();
    // 各クリップで鳴っている分だけを写す (端を縮めて隠れたノートを結合で復活させない)
    std::vector<juce::MidiMessage> events;
    for (auto* c : targets) c->appendPlayableEvents(events, c->getStartPosition() - newStart);
    MidiNotes::writeTo(merged.sequence, std::move(events));

    clearAllSelections();  // 元クリップを指す選択を先に解除 (差し替えで破棄されるため)
    pushMidiReplaceAction(track, std::move(targets), { std::move(merged) });
}

// 動かした / 作ったクリップの下になった部分を取り除く (今の Undo のまとまりに足す)
void TimelineView::replaceMidiUnderClip(MidiClip* c)
{
    auto* track = ownerOfMidiClip(c);
    if (track == nullptr) return;
    std::vector<MidiClip*> removes { c };   // c 自身は切り抜かない
    std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> adds;
    MidiClipCarve::carveRange(*track, c->getStartPosition(), c->getEndPosition(), removes, adds);
    removes.erase(removes.begin());
    if (! removes.empty()) pushMidiReplaceAction(track, std::move(removes), std::move(adds), /*newTransaction*/ false);
}

// ── MIDI 録音の確定配置 ──────────────────────────────────────────────────
// キャプチャ列 (タイムライン秒タイムスタンプ) を小節単位のクリップにして track へ置く。
// 重なった既存クリップは置換し、録音範囲の外へはみ出した部分だけを断片として残す
// (音声のパンチイン trimAndCrossfadeOnLane0 と同じ「上書き」作法・テイクレーンは作らない)。
// 全体を 1 つの MidiClipReplaceAction で積む = Cmd+Z 1 回で録音前へ戻る
bool TimelineView::placeRecordedMidiClip(Track* track,
                                         const std::vector<juce::MidiMessage>& absEvents,
                                         double stopPos, bool newTransaction)
{
    if (track == nullptr) return false;
    double firstOn = 0.0, lastEnd = 0.0;
    if (!MidiRecorder::noteSpan(absEvents, stopPos, firstOn, lastEnd))
        return false;   // ノートが 1 つも無ければクリップを作らない (CC だけの誤爆防止)
    firstOn = juce::jmax(0.0, firstOn);
    lastEnd = juce::jmax(lastEnd, firstOn + 0.01);

    // クリップ範囲は小節単位 (MIDI クリップの既存仕様)。先頭 = 最初のノートを含む小節頭、
    // 末尾 = 最後のノート終端を含む小節の次の小節頭 (境界ちょうどはそのまま)
    const double clipStart = ruler.barStartSecs(ruler.barAtTime(firstOn));
    const double clipEnd   = ruler.barStartSecs(
        ruler.barAtTime(juce::jmax(clipStart, lastEnd) - 1e-6) + 1);
    if (clipEnd <= clipStart + 1e-6) return false;

    using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;
    NewMidiClip np;
    np.startPos = clipStart;
    np.duration = clipEnd - clipStart;
    np.name     = track->getName();
    np.sequence = MidiRecorder::buildClipSequence(absEvents, clipStart, clipEnd, stopPos);

    std::vector<MidiClip*>   removes;
    std::vector<NewMidiClip> adds;
    MidiClipCarve::carveRange(*track, clipStart, clipEnd, removes, adds);
    adds.push_back(std::move(np));

    clearAllSelections();   // 置換で破棄されるクリップを指す選択を先に解除
    pushMidiReplaceAction(track, std::move(removes), std::move(adds), newTransaction);
    return true;
}

// ── MIDI クリップのクォンタイズ (タイムライン右クリック) ─────────────────
// 全ノートの開始位置を GRID へスナップする (長さは維持・CC 等はそのまま)。スナップは
// タイムライン絶対位置で行うので途中テンポ/変拍子にも追従する (snapTime = GridSnapMath)。
// クリップのインスタンスは保つ (MidiSequenceAction) ため、開いているピアノロールは
// onMidiClipContentChanged → reloadNotesFromClip で追従する
void TimelineView::quantizeMidiClip(Track* track, MidiClip* clip)
{
    if (track == nullptr || clip == nullptr) return;
    if (snapModeUnitSecs(appSettings.snapMode, bpm) <= 0.0) return;   // GRID Off

    const double cs  = clip->getStartPosition();
    const double dur = clip->getDuration();
    auto& seq = clip->getSequence();

    std::vector<juce::MidiMessage> events;
    bool changed = false;
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        auto* ev = seq.getEventPointer(i);
        const auto& m = ev->message;
        if (m.isNoteOff()) continue;                       // ペアの off は on 側で出す
        if (!m.isNoteOn()) { events.push_back(m); continue; } // CC / ピッチベンド等は保持
        const double onT  = m.getTimeStamp();
        if (onT < 0.0 || onT >= dur)
        {
            // 端を縮めて隠れたノートは触らない (クリップ内へ引き込むと鳴り出してしまう)
            events.push_back(m);
            const int hiddenOff = seq.getIndexOfMatchingKeyUp(i);
            if (hiddenOff >= 0) events.push_back(seq.getEventPointer(hiddenOff)->message);
            continue;
        }
        const int    offI = seq.getIndexOfMatchingKeyUp(i);
        const double offT = (offI >= 0)
            ? seq.getEventPointer(offI)->message.getTimeStamp() : onT + 0.25;
        double s = snapTime(cs + onT) - cs;
        s = juce::jlimit(0.0, juce::jmax(0.0, dur - 0.01), s);
        const double len = juce::jmax(0.01, juce::jmin(offT - onT, dur - s));
        if (std::abs(s - onT) > 1e-9) changed = true;
        auto nOn  = juce::MidiMessage::noteOn (m.getChannel(), m.getNoteNumber(),
                                               m.getFloatVelocity());
        auto nOff = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
        nOn.setTimeStamp(s);
        nOff.setTimeStamp(s + len);
        events.push_back(nOn);
        events.push_back(nOff);
    }
    if (!changed) return;   // 既にグリッド上 → Undo に積まない
    juce::MidiMessageSequence after;
    MidiNotes::writeTo(after, std::move(events));

    auto onApplied = [this](MidiClip* c)
    {
        if (onMidiClipContentChanged) onMidiClipContentChanged(c);
        if (editChangeCb) editChangeCb();
        repaint();
    };
    juce::MidiMessageSequence before;
    before.addSequence(seq, 0.0);

    undoManager->beginNewTransaction();
    undoManager->perform(new EditActions::MidiSequenceAction(clip, std::move(before), std::move(after), onApplied));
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
            EditActions::MidiClipReplaceAction::NewMidiClip np;
            np.startPos = from;
            np.duration = to - from;
            np.name     = mt->getName();
            pushMidiReplaceAction(mt, {}, { std::move(np) });  // Undo 対応で作成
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
    if (ref.clip->getAra().isActive() && onOpenAraEditor)
        onOpenAraEditor(ref.track, ref.clip);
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
            editClips({ editingNameClip }, [&name](AudioClip& c) { c.setName(name); });
    removeChildComponent(nameEditor.get());
    nameEditor.reset();
    editingNameClip = nullptr;
    repaint();
}

