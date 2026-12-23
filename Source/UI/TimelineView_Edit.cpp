// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// TimelineView の編集系操作 (削除/コピー/ペースト/カット/複製/結合/無音カット/
// クロスフェード/分割/選択/ナッジ/横ズーム/全体フィット 等)。
// マーカー操作・名前編集も含む。
// TimelineView.cpp が肥大化したため分割。

#include "TimelineView.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../Tracks/MidiClip.h"
#include "../Edit/SilenceDetector.h"
#include "../Edit/ClipInsertGeometry.h"
#include "TextImageCache.h"
#include <set>
#include <map>
#include <utility>

void TimelineView::deleteSelectedClips()
{
    pruneStaleClipSelections();
    if (!selectedClip.valid() && extraSelections.empty()) return;

    // 全選択クリップを集約
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    for (auto& r : extraSelections) all.push_back(r);

    if (undoManager) undoManager->beginNewTransaction();
    for (auto& r : all)
    {
        if (undoManager)
            undoManager->perform(new EditActions::ClipDeleteAction(r.lane, r.clip, editChangeCb));
        else
        {
            auto& clips = r.lane->clips;
            clips.erase(std::remove_if(clips.begin(), clips.end(),
                [&](const auto& c){ return c.get() == r.clip; }), clips.end());
        }
    }
    clearAllSelections();
    repaint();
}

void TimelineView::deleteSelectionRange()
{
    if (!hasSelectionRange() || !undoManager) return;
    const double t1 = loopStartTV;
    const double t2 = loopEndTV;

    // 対象レーンはハイライト表示 (drawTrackRows の選択範囲描画) と一致させる:
    // 選択中の行 (トラック, 可視レーン) 群 = getSelectionLaneRows()。単一行選択は
    // フォーカスレーンのみ、複数行またぎは Lane 0 / テイクレーンを視覚どおりに対象
    // (Lane 0 で止めた選択はテイクレーンを含まない)。フォーカス無効 (どのトラック上
    // でもない場所からの選択 = 全トラックが全高でハイライトされる) は全トラック・全レーン。
    const auto targets = getSelectionTargetLanes();
    if (targets.empty()) return;

    // クリップ選択は範囲編集で破棄され得るので先に解除 (stale ポインタ防止)。
    // 範囲選択とフォーカスレーンは残す。
    clearAllSelections();

    using namespace ClipInsertGeometry;
    constexpr double kEps = 1e-4;
    const auto clipAlive = clipResolver();

    undoManager->beginNewTransaction();
    for (auto& [track, lane] : targets)
    {
        // アクションがレーンを変更するので live イテレートしない
        std::vector<AudioClip*> snap;
        for (auto& cp : lane->clips) snap.push_back(cp.get());
        const auto beforeCut = CrossfadeKeeper::find(*lane);
        for (auto* c : snap)
        {
            // kXf=0: 削除は接合相手がいないのでクロスフェードは作らない (隙間が残る)。
            // 切り口には小さな既定フェード (0.010) を置いてプチッ音を防ぐ。
            const Plan plan = planInsertOverlap(c->getStartPosition(), c->getEndPosition(),
                                                t1, t2, t2 - t1, 0.0, kEps);
            if (plan.kind == OverlapKind::None) continue;
            if (plan.kind == OverlapKind::Covered)
            {
                undoManager->perform(new EditActions::ClipDeleteAction(lane, c, editChangeCb));
                continue;
            }

            EditActions::ClipState before; before.capture(c);
            const bool   isSplit    = (plan.kind == OverlapKind::Split);
            const double splitLocal = plan.rightFileOffsetDelta;
            const float  dbAtSplit  = (isSplit && ! before.gainPoints.empty())
                                      ? c->getEnvelopeDBAt(splitLocal) : 0.0f;

            if (plan.kind == OverlapKind::LeftCut || isSplit)
            {
                // 既存を「左部分」へ縮める
                EditActions::ClipState after = before;
                after.duration = plan.leftDuration;
                after.fadeOut  = juce::jmin(0.010, plan.leftDuration * 0.5);
                if (isSplit || after.differsFrom(before, EditActions::ClipState::kRounding))   // 最短の長さで止まっていて変わらない時は積まない
                    undoManager->perform(new EditActions::ClipsPropertyAction(
                        { before }, { after }, editChangeCb, clipAlive));
            }
            else  // RightCut: 既存の頭を詰めて右部分にする
            {
                EditActions::ClipState after = before;
                after.startPos   = plan.rightStart;
                after.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                after.gainPoints = AudioClip::trimmedEnvelope(before.gainPoints, plan.rightFileOffsetDelta);
                after.duration   = plan.rightDuration;
                after.fadeIn     = juce::jmin(0.010, plan.rightDuration * 0.5);
                if (after.differsFrom(before, EditActions::ClipState::kRounding))
                    undoManager->perform(new EditActions::ClipsPropertyAction(
                        { before }, { after }, editChangeCb, clipAlive));
            }

            if (isSplit)
            {
                // 右側末尾を新クリップとして残す (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
                EditActions::ClipParams rp;
                rp.file       = c->getFile();
                rp.stretch    = c->getStretch();
                rp.ara    = c->getAra();
                rp.startPos   = plan.rightStart;
                rp.duration   = plan.rightDuration;
                rp.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                rp.gain       = before.gain;
                rp.name       = before.name;
                rp.colour     = c->getColour();
                rp.fadeIn     = juce::jmin(0.010, plan.rightDuration * 0.5);
                rp.fadeOut    = juce::jmin(before.fadeOut, plan.rightDuration * 0.5);
                makeSplitTail(lane, rp, before.fadeOutCurve, c->hasCustomColour(),
                              before.gainPoints, splitLocal, dbAtSplit,
                              track->getFormatManager(), track->getThumbnailCache(), c);
            }
        }
        keepCrossfades(lane, beforeCut);
    }

    // MIDI トラックも範囲の部分を消す (範囲の外へはみ出した部分は断片として残す)。
    // 同じトランザクションに積むので Cmd+Z 1 回で音声と一緒に戻る
    std::vector<Track*> midiTracks;
    for (auto& [track, lane] : targets)
        if (track->isMidiTrack()
            && std::find(midiTracks.begin(), midiTracks.end(), track) == midiTracks.end())
            midiTracks.push_back(track);
    for (auto* track : midiTracks)
    {
        std::vector<MidiClip*> removes;
        std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> adds;
        carveMidiRange(track, t1, t2, removes, adds);
        if (! removes.empty())
            pushMidiReplaceAction(track, std::move(removes), std::move(adds), /*newTransaction*/ false);
    }
    repaint();
}

// 選択中の音声クリップと MIDI クリップをまとめて削除する (Cmd+A で両方を選んだ時など)。
// 1 つのトランザクション = Cmd+Z 1 回で両方戻る
void TimelineView::deleteSelectedAudioAndMidi()
{
    const auto midi = liveMidiSelection();   // 音声の削除で選択が外れる前に控える
    pruneStaleClipSelections();               // deleteSelectedClips と同じ判定にそろえる
    const bool anyAudio = selectedClip.valid() || ! extraSelections.empty();
    if (anyAudio) deleteSelectedClips();      // ここでトランザクションを始める
    if (midi.empty()) return;
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> byTrack;
    for (auto& [c, t] : midi)
    {
        auto it = std::find_if(byTrack.begin(), byTrack.end(), [t = t](auto& q) { return q.first == t; });
        if (it == byTrack.end()) { byTrack.push_back({ t, {} }); it = byTrack.end() - 1; }
        it->second.push_back(c);
    }
    clearAllSelections();
    bool first = ! anyAudio;
    for (auto& [t, clips] : byTrack)
    {
        pushMidiReplaceAction(t, std::move(clips), {}, first);
        first = false;
    }
}

void TimelineView::deleteSelectedMidiClip()
{
    if (!selectedMidiClip || !selectedMidiTrack) return;
    // 複数選択 (トラックまたぎ可) をトラック単位にまとめ、全体を 1 トランザクションで削除
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> byTrack;
    auto addTo = [&](Track* t, MidiClip* c)
    {
        for (auto& p : byTrack)
            if (p.first == t) { p.second.push_back(c); return; }
        byTrack.push_back({ t, { c } });
    };
    addTo(selectedMidiTrack, selectedMidiClip);
    for (const auto& p : extraMidiSelections)
        if (p.first != nullptr && p.second != nullptr)
            addTo(p.second, p.first);
    clearAllSelections();  // 削除されるクリップを指す選択を先に解除
    // Undo 対応で削除 (内部で onMidiClipWillBeRemoved でピアノロールを閉じる)。
    // 2 トラック目以降は同一トランザクションへ合流 = Cmd+Z 1 回で全部戻る
    bool first = true;
    for (auto& p : byTrack)
    {
        pushMidiReplaceAction(p.first, std::move(p.second), {}, first);
        first = false;
    }
}


bool TimelineView::clipStillExists(AudioClip* target) const
{
    if (!target) return false;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        if (!track) continue;
        for (int li = 0; li < track->getLaneCount(); ++li)
        {
            auto* lane = track->getLane(li);
            if (!lane) continue;
            for (auto& cp : lane->clips)
                if (cp.get() == target) return true;
        }
    }
    return false;
}

AudioClip* TimelineView::findClipByUid(juce::int64 uid) const
{
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        if (auto* track = trackManager.getTrack(ti))
            for (int li = 0; li < track->getLaneCount(); ++li)
                if (auto* lane = track->getLane(li))
                    if (auto* c = EditActions::findClipByUid(*lane, uid)) return c;
    return nullptr;
}

void TimelineView::pruneStaleClipSelections()
{
    if (!selectedClip.valid() && extraSelections.empty()) return;

    // 生ポインタは解放済みメモリを指しうるので参照外しせず、現在のレーン内容とアドレス比較で
    // 探し直す。見つかれば track/lane/index を今の位置で引き直す
    auto relocate = [this](ClipRef& r) -> bool
    {
        if (!r.valid()) return false;
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* track = trackManager.getTrack(ti);
            if (!track) continue;
            for (int li = 0; li < track->getLaneCount(); ++li)
            {
                auto* lane = track->getLane(li);
                if (!lane) continue;
                for (auto& cp : lane->clips)
                    if (cp.get() == r.clip)
                    {
                        r.track = track; r.lane = lane; r.trackIdx = ti; r.laneIdx = li;
                        return true;
                    }
            }
        }
        return false;
    };

    extraSelections.erase(std::remove_if(extraSelections.begin(), extraSelections.end(),
        [&](ClipRef& r) { return !relocate(r); }), extraSelections.end());

    if (selectedClip.valid() && !relocate(selectedClip))
    {
        selectedClip.clear();
        if (!extraSelections.empty())
        {
            selectedClip = extraSelections.front();
            extraSelections.erase(extraSelections.begin());
        }
    }
}

bool TimelineView::midiClipStillExists(MidiClip* target, Track* owner) const
{
    if (!target || !owner) return false;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        if (track != owner) continue;
        for (int ci = 0; ci < track->getMidiClipCount(); ++ci)
            if (track->getMidiClip(ci) == target) return true;
        return false;  // track は生存しているがクリップは破棄済み
    }
    return false;
}

void TimelineView::deleteSelectedCrossfade()
{
    if (!selectedCrossfade.valid()) return;

    AudioClip* clipA = selectedCrossfade.clipA;
    AudioClip* clipB = selectedCrossfade.clipB;

    // UAF 防止: 選択中のクロスフェードが Undo / 削除等の構造編集で既に解放されていないか検証。
    // (selectedCrossfade は生ポインタ。構造編集後にクリアされず残ると解放済みメモリを指す)
    if (!clipStillExists(clipA) || !clipStillExists(clipB))
    {
        selectedCrossfade.clear();
        repaint();
        return;
    }
    // 選んだ後に片方が動かされて、もう重なっていない (離れた / 前後が入れ替わった) 場合は
    // 何もしない。そのまま進むと clipA を clipB の開始位置まで伸ばしてしまう
    if (! (clipB->getStartPosition() > clipA->getStartPosition()
           && clipA->getStartPosition() + clipA->getDuration() > clipB->getStartPosition()))
    {
        selectedCrossfade.clear();
        repaint();
        return;
    }

    EditActions::ClipState oldA; oldA.capture(clipA);
    EditActions::ClipState oldB; oldB.capture(clipB);

    // 重なりを解消: clipA を clipB の手前で終わらせる
    double newDur = clipB->getStartPosition() - clipA->getStartPosition();
    if (newDur > 0.01)
        clipA->setDuration(newDur);  // setDuration が fadeOut を新 duration に再クランプ

    // クロスフェード由来の長いフェードを既定値に戻す。これをしないと clipA に過大な
    // fadeOut が、clipB に重なり相手のいない長い fadeIn が残り、無音から立ち上がる等の
    // 想定外のフェードになる。両クリップを通常の突き合わせ状態へ戻す。
    clipA->setFadeOutSecs(0.010);
    clipB->setFadeInSecs(0.010);

    EditActions::ClipState newA; newA.capture(clipA);
    EditActions::ClipState newB; newB.capture(clipB);

    if (undoManager && (oldA.differsFrom(newA) || oldB.differsFrom(newB)))
    {
        undoManager->beginNewTransaction();
        undoManager->perform(new EditActions::ClipsPropertyAction(
            { oldA, oldB }, { newA, newB }, editChangeCb, clipResolver()));
    }
    else if (editChangeCb) editChangeCb();

    selectedCrossfade.clear();
    repaint();
}

void TimelineView::copySelectedClips()
{
    pruneStaleClipSelections();
    // 何も選んでいない (クリップも MIDI も範囲も無い) ときはクリップボードに触らない
    // (空にすると、選択を外した後の Cmd+C で前にコピーした内容が消えていた)
    if (! hasSelectionRange() && ! selectedClip.valid() && extraSelections.empty()
        && liveMidiSelection().empty())
        return;
    clipboard.clear();
    clipboardSelectionStart = -1.0;
    copySelectedMidiToClipboard();   // MIDI クリップも一緒に (範囲選択なら範囲の部分)

    // クロスフェード由来のフェード判定は clipEdgeOverlapsNeighbor を使う。
    // コピー先には重なり相手がいないため、重なり端 (クロスフェード由来) のフェードは小さな
    // 既定値にリセットしてコピーする。重なり相手のいない端の意図的フェードは保持。
    auto& edgeIsCrossfade = clipEdgeOverlapsNeighbor;

    // ── 選択範囲がある場合: 範囲と重なるクリップ部分だけをコピー ──
    if (hasSelectionRange())
    {
        const double t1 = loopStartTV;
        const double t2 = loopEndTV;
        clipboardSelectionStart = t1;

        // 範囲コピーは選択中の行 (トラック × レーン) が対象。1 行だけなら範囲を作ったトラックの
        // フォーカスレーン。複数行にまたがる選択は、ハイライトと範囲削除 (deleteSelectionRange) と
        // 同じ行を全部コピーする (旧実装はアンカーの 1 行だけをコピーしていたため、複数行の範囲を
        // カットすると他の行の中身はクリップボードに残らず消えていた)。
        auto copyLane = [&](Track* track, int playLaneIdx)
        {
            auto* lane = (playLaneIdx >= 0 && playLaneIdx < track->getLaneCount())
                         ? track->getLane(playLaneIdx) : nullptr;
            if (!lane) return;

            // クリップを順に走査し、後の clip による重なりミュートを反映してコピー
            for (size_t i = 0; i < lane->clips.size(); ++i)
            {
                auto* clip = lane->clips[i].get();
                double origCS = clip->getStartPosition();
                double origCE = clip->getEndPosition();

                // 後の clip (前面) に覆われていない「見える区間」を区間減算で求める。
                // 中抜き (中央被覆) でも head/tail の複数区間に正しく分割され、再生
                // (overlap-mute の #H9 対応) と一致する。
                std::vector<std::pair<double, double>> visible;
                visible.push_back({ origCS, origCE });
                for (size_t j = i + 1; j < lane->clips.size(); ++j)
                {
                    auto* clipJ = lane->clips[j].get();
                    const double js = clipJ->getStartPosition();
                    const double je = clipJ->getEndPosition();
                    std::vector<std::pair<double, double>> next;
                    for (auto& seg : visible)
                    {
                        const double s = seg.first, e2 = seg.second;
                        if (je <= s || js >= e2) { next.push_back(seg); continue; }  // 重ならない
                        if (js > s)  next.push_back({ s, juce::jmin(js, e2) });        // 左側の残り
                        if (je < e2) next.push_back({ juce::jmax(je, s), e2 });        // 右側の残り
                        // [max(js,s), min(je,e2)] は覆われるので捨てる
                    }
                    visible.swap(next);
                    if (visible.empty()) break;
                }

                for (auto& seg : visible)
                {
                    const double effCS = seg.first;
                    const double effCE = seg.second;
                    if (effCE <= effCS + 0.001) continue;

                    // 選択範囲との交差
                    const double interStart = juce::jmax(effCS, t1);
                    const double interEnd   = juce::jmin(effCE, t2);
                    const double interDur   = interEnd - interStart;
                    if (interDur < 0.005) continue;

                    ClipboardEntry e;
                    e.params.file       = clip->getFile();
                    e.params.startPos   = interStart;
                    e.params.duration   = interDur;
                    e.params.fileOffset = clip->getFileOffset() + (interStart - origCS);
                    e.params.fadeIn     = (interStart <= origCS + 0.001 && !edgeIsCrossfade(lane, clip, origCS))
                                          ? clip->getFadeInSecs()  : 0.010;
                    e.params.fadeOut    = (interEnd   >= origCE - 0.001 && !edgeIsCrossfade(lane, clip, origCE))
                                          ? clip->getFadeOutSecs() : 0.010;
                    e.params.gain       = clip->getGain();
                    e.params.name       = clip->getName();
                    e.params.colour     = clip->getColour();
                    e.params.customColour = clip->hasCustomColour();
                    e.params.stretch      = clip->getStretch();
                    e.params.ara      = clip->getAra();
                    e.params.copyCurvesFrom(*clip, interStart - origCS);
                    e.sourceTrack       = track;
                    e.sourceLaneIdx     = playLaneIdx;
                    clipboard.push_back(e);
                }
            }
        };

        if (isSelectionMultiRow())
        {
            for (auto [ti, li] : getSelectionLaneRows())
                if (auto* tr = trackManager.getTrack(ti)) copyLane(tr, li);
        }
        else
        {
            // どのトラック上でもない場所での選択 (フォーカス無効) はコピーしない
            const int focusTi = selectionFocusTrackIdx;
            if (auto* track = (focusTi >= 0 && focusTi < trackManager.getTrackCount())
                              ? trackManager.getTrack(focusTi) : nullptr)
            {
                // フォーカスレーンが無効/隠れている時は再生するレーン
                int playLaneIdx = track->getPlayLaneIndex();
                const int fl = selectionFocusLaneIdx;
                if (fl == 0 || (fl > 0 && fl < track->getVisibleLaneCount())) playLaneIdx = fl;
                copyLane(track, playLaneIdx);
            }
        }
        return;
    }

    // ── 範囲がない場合: 選択クリップを丸ごとコピー（従来動作） ──
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    for (auto& r : extraSelections) all.push_back(r);
    if (all.empty()) return;

    for (auto& r : all)
    {
        ClipboardEntry e;
        e.params.file       = r.clip->getFile();
        e.params.startPos   = r.clip->getStartPosition();
        e.params.duration   = r.clip->getDuration();
        e.params.fileOffset = r.clip->getFileOffset();
        e.params.fadeIn     = edgeIsCrossfade(r.lane, r.clip, r.clip->getStartPosition())
                              ? 0.010 : r.clip->getFadeInSecs();
        e.params.fadeOut    = edgeIsCrossfade(r.lane, r.clip, r.clip->getEndPosition())
                              ? 0.010 : r.clip->getFadeOutSecs();
        e.params.gain       = r.clip->getGain();
        e.params.name       = r.clip->getName();
        e.params.colour     = r.clip->getColour();
        e.params.customColour = r.clip->hasCustomColour();
        e.params.stretch      = r.clip->getStretch();
        e.params.ara      = r.clip->getAra();
        e.params.copyCurvesFrom(*r.clip);
        e.sourceTrack       = r.track;
        e.sourceLaneIdx     = juce::jmax(0, r.laneIdx);
        clipboard.push_back(e);
    }
}

void TimelineView::cutSelectedClips()
{
    pruneStaleClipSelections();
    // 範囲選択があるときは、コピーが範囲の部分だけを取るので、削除も範囲だけにする
    // (Delete キーと同じ)。旧実装は選択クリップを丸ごと消し、範囲外の部分まで失っていた
    if (hasSelectionRange())
    {
        copySelectedClips();
        deleteSelectionRange();
        return;
    }
    const bool anyMidi = ! liveMidiSelection().empty();
    if (!selectedClip.valid() && extraSelections.empty() && ! anyMidi) return;
    copySelectedClips();
    deleteSelectedAudioAndMidi();
}

void TimelineView::pasteAtPlayhead(Track* preferredTrack)
{
    if (clipboard.empty() && midiClipboard.empty()) return;

    // アンカー: 範囲コピー時は selection 開始、それ以外は最早の clip start (音声と MIDI の両方で
    // 共通 = 一緒にコピーしたクリップの相対位置を保つ)
    double earliest;
    if (clipboardSelectionStart >= 0.0)
        earliest = clipboardSelectionStart;
    else if (midiClipboardRangeStart >= 0.0)
        earliest = midiClipboardRangeStart;
    else
    {
        earliest = std::numeric_limits<double>::max();
        for (auto& e : clipboard)     earliest = juce::jmin(earliest, e.params.startPos);
        for (auto& e : midiClipboard) earliest = juce::jmin(earliest, e.clip.startPos);
    }

    // 複数の行 (トラック × レーン) からコピーした時は、選択中のトラック 1 本へまとめず、それぞれ
    // コピー元の行へ貼る (まとめると別の行のクリップ同士が重なり、MIDI は音が二重に鳴る)
    {
        std::vector<std::pair<Track*, int>> srcRows;
        auto addSrc = [&](Track* t, int lane) {
            const std::pair<Track*, int> key { t, lane };
            if (t != nullptr && trackManager.indexOf(t) >= 0
                && std::find(srcRows.begin(), srcRows.end(), key) == srcRows.end())
                srcRows.push_back(key);
        };
        for (auto& e : clipboard)     addSrc(e.sourceTrack, e.sourceLaneIdx);
        for (auto& e : midiClipboard) addSrc(e.sourceTrack, 0);
        if (srcRows.size() > 1) preferredTrack = nullptr;
    }

    if (undoManager) undoManager->beginNewTransaction();
    if (undoManager && ! midiClipboard.empty()) pasteMidiClipboard(preferredTrack, earliest);

    // ペーストは「最新 (上) を優先」: 追加するクリップと重なる既存クリップの重なり分をカットして
    // 重ならないようにする (録音やドラッグ重ねと同じ挙動)。重なったままだと最小クロスフェードを
    // 組めないことがあったため。すでに追加したペーストクリップ同士はカットしない (コピーした塊を保つ)。
    std::vector<AudioClip*> pastedClips;
    // 重なる既存クリップをカットし、接合部に最小クロスフェードを作る。ペーストクリップは後で
    // 最前面に追加されるので、重なり領域では既存側が下に隠れて「ずれ」て見えない。leftXfOut /
    // rightXfOut にペースト左右端のクロスフェード長を返し、呼び出し側がペーストクリップへ反映する。
    auto cutOverlapForPaste =
        [this](Lane* lane, double pStart, double pEnd,
               juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
               const std::vector<AudioClip*>& pasted,
               double& leftXfOut, double& rightXfOut)
    {
        if (!lane || !undoManager) return;
        using namespace ClipInsertGeometry;
        constexpr double kEps = 1e-4;
        const double pasteDur = pEnd - pStart;
        // 先に対象を集める (アクションがレーンを変更するので live イテレートしない)
        std::vector<AudioClip*> targets;
        for (auto& cp : lane->clips)
        {
            auto* c = cp.get();
            bool isPasted = false;
            for (auto* p : pasted) if (p == c) { isPasted = true; break; }
            if (!isPasted) targets.push_back(c);
        }
        const auto beforeCut = CrossfadeKeeper::find(*lane);
        const auto clipAlive = clipResolver();  // ループ外で 1 回構築 (各アクションへはコピー)
        for (auto* c : targets)
        {
            const Plan plan = planInsertOverlap(c->getStartPosition(), c->getEndPosition(),
                                                pStart, pEnd, pasteDur, kMinCrossfadeSecs, kEps);
            if (plan.kind == OverlapKind::None) continue;
            if (plan.kind == OverlapKind::Covered)
            {
                undoManager->perform(new EditActions::ClipDeleteAction(lane, c, editChangeCb));
                continue;
            }

            EditActions::ClipState before; before.capture(c);
            // Split は右側末尾を c のトリム前に控える (エンベロープ値 dbAtSplit を正確に取る)
            const bool isSplit = (plan.kind == OverlapKind::Split);
            const double splitLocal = plan.rightFileOffsetDelta;
            const float  dbAtSplit  = (isSplit && ! before.gainPoints.empty())
                                      ? c->getEnvelopeDBAt(splitLocal) : 0.0f;

            if (plan.kind == OverlapKind::LeftCut || plan.kind == OverlapKind::Split)
            {
                // 既存を「左部分」へ縮める + 接合部クロスフェード (0 のとき元フェードを尺で再クランプ)
                EditActions::ClipState after = before;
                after.duration = plan.leftDuration;
                after.fadeOut  = (plan.leftFadeOut > 0.001) ? plan.leftFadeOut
                                                            : juce::jmin(before.fadeOut, plan.leftDuration * 0.5);
                undoManager->perform(new EditActions::ClipsPropertyAction(
                    { before }, { after }, editChangeCb, clipAlive));
                leftXfOut = juce::jmax(leftXfOut, plan.insFadeIn);
            }
            else // RightCut
            {
                EditActions::ClipState after = before;
                after.startPos   = plan.rightStart;
                after.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                after.gainPoints = AudioClip::trimmedEnvelope(before.gainPoints, plan.rightFileOffsetDelta);
                after.duration   = plan.rightDuration;
                after.fadeIn     = (plan.rightFadeIn > 0.001) ? plan.rightFadeIn
                                                              : juce::jmin(before.fadeIn, plan.rightDuration * 0.5);
                undoManager->perform(new EditActions::ClipsPropertyAction(
                    { before }, { after }, editChangeCb, clipAlive));
                rightXfOut = juce::jmax(rightXfOut, plan.insFadeOut);
            }

            if (isSplit)
            {
                // 右側末尾を新クリップとして残す (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
                EditActions::ClipParams rp;
                rp.file       = c->getFile();
                rp.stretch    = c->getStretch();
                rp.ara    = c->getAra();
                rp.startPos   = plan.rightStart;
                rp.duration   = plan.rightDuration;
                rp.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                rp.gain       = before.gain;
                rp.name       = before.name;
                rp.colour     = c->getColour();
                rp.fadeIn     = (plan.rightFadeIn > 0.001) ? plan.rightFadeIn
                                                           : juce::jmin(0.010, plan.rightDuration * 0.5);
                rp.fadeOut    = juce::jmin(before.fadeOut, plan.rightDuration * 0.5);
                makeSplitTail(lane, rp, before.fadeOutCurve, c->hasCustomColour(),
                              before.gainPoints, splitLocal, dbAtSplit, fmt, cache, c);
                rightXfOut = juce::jmax(rightXfOut, plan.insFadeOut);
            }
        }
        keepCrossfades(lane, beforeCut, pasted);
    };

    for (auto& e : clipboard)
    {
        Track* targetTrack = nullptr;
        Lane*  targetLane  = nullptr;
        // 1) preferredTrack（選択中トラック）が指定されていればそこへ
        if (preferredTrack && trackManager.indexOf(preferredTrack) >= 0
            && !preferredTrack->isClickTrack() && !preferredTrack->isMidiTrack())
        {
            targetTrack = preferredTrack;
            targetLane  = preferredTrack->getLane(0);
        }
        // 2) 元のトラックが残っていればそこへ（クリックトラック除外）
        // (削除済みで解放されているかもしれないので、中を見る前に今もあるか確かめる)
        if (!targetTrack && e.sourceTrack && trackManager.indexOf(e.sourceTrack) >= 0
            && !e.sourceTrack->isClickTrack())
        {
            targetTrack = e.sourceTrack;
            targetLane  = e.sourceTrack->getLane(
                e.sourceLaneIdx < e.sourceTrack->getLaneCount() ? e.sourceLaneIdx : 0);
        }
        // 3) フォールバック: 最初のオーディオトラック（クリックトラック除外）
        if (!targetTrack)
        {
            for (int i = 0; i < trackManager.getTrackCount(); ++i)
            {
                auto* t = trackManager.getTrack(i);
                if (!t->isClickTrack() && !t->isMidiTrack() && !t->isFolderTrack() && !t->isAppCaptureTrack())
                { targetTrack = t; targetLane = t->getLane(0); break; }
            }
        }
        if (!targetTrack || !targetLane) continue;

        auto params = e.params;
        params.startPos = playheadSecs + (e.params.startPos - earliest);

        if (undoManager)
        {
            auto& fmt   = targetTrack->getFormatManager();
            auto& cache = targetTrack->getThumbnailCache();
            // 先に重なる既存クリップをカット (最新=ペーストを上に・録音と同様に重ねない)。
            // 接合部の最小クロスフェード長を受け取り、ペーストクリップの端フェードへ反映する
            // (両側にフェードが揃って初めて X が描かれ、等パワーで繋がる)。
            double leftXf = 0.0, rightXf = 0.0;
            cutOverlapForPaste(targetLane, params.startPos,
                               params.startPos + params.duration, fmt, cache, pastedClips,
                               leftXf, rightXf);
            if (leftXf  > 0.001) params.fadeIn  = juce::jmin(leftXf,  params.duration * 0.5);
            if (rightXf > 0.001) params.fadeOut = juce::jmin(rightXf, params.duration * 0.5);
            // ペーストクリップを追加し、以降のカット対象から除外するため記録する
            auto* add = new EditActions::ClipAddAction(targetLane, params, fmt, cache, editChangeCb);
            if (undoManager->perform(add))
                if (auto* added = add->getAddedClip())
                    pastedClips.push_back(added);
        }
    }
    repaint();
}

void TimelineView::duplicateSelectedClips()
{
    pruneStaleClipSelections();
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    for (auto& r : extraSelections) all.push_back(r);
    const bool anyMidi = ! liveMidiSelection().empty();
    if (all.empty() && ! anyMidi) return;

    // レーンごとに選択群の幅だけ後ろへ並べる (MIDI と同じ)。1 つずつ自分の末尾へ置くと、
    // 並んだクリップを複数選んだ時に複製が隣の元クリップに重なって隠していた
    std::vector<std::pair<Lane*, double>> laneOffsets;
    for (auto& r : all)
    {
        double minS = std::numeric_limits<double>::max(), maxE = 0.0;
        bool seen = false;
        for (auto& lo : laneOffsets) if (lo.first == r.lane) { seen = true; break; }
        if (seen) continue;
        for (auto& o : all)
            if (o.lane == r.lane)
            {
                minS = juce::jmin(minS, o.clip->getStartPosition());
                maxE = juce::jmax(maxE, o.clip->getEndPosition());
            }
        laneOffsets.push_back({ r.lane, maxE - minS });
    }

    if (undoManager) undoManager->beginNewTransaction();
    if (undoManager && anyMidi) duplicateSelectedMidiClips();
    for (auto& r : all)
    {
        auto* c = r.clip;
        double offset = c->getDuration();
        for (auto& lo : laneOffsets) if (lo.first == r.lane) { offset = lo.second; break; }
        EditActions::ClipParams p;
        p.file       = c->getFile();
        p.startPos   = c->getStartPosition() + offset;
        p.duration   = c->getDuration();
        p.fileOffset = c->getFileOffset();
        // クロスフェード由来の端フェードは複製先に相手がいないのでリセット (コピペと同じ)
        p.fadeIn     = clipEdgeOverlapsNeighbor(r.lane, c, c->getStartPosition())
                       ? 0.010 : c->getFadeInSecs();
        p.fadeOut    = clipEdgeOverlapsNeighbor(r.lane, c, c->getEndPosition())
                       ? 0.010 : c->getFadeOutSecs();
        p.gain       = c->getGain();
        p.name       = c->getName();
        p.colour     = c->getColour();
        p.customColour = c->hasCustomColour();
        p.stretch      = c->getStretch();
        p.ara      = c->getAra();
        p.copyCurvesFrom(*c);

        if (undoManager)
        {
            undoManager->perform(new EditActions::ClipAddAction(
                r.lane, p,
                r.track->getFormatManager(),
                r.track->getThumbnailCache(),
                editChangeCb));
        }
    }
    repaint();
}


void TimelineView::setSelectionFocus(int trackIdx, int laneIdx)
{
    selectionFocusTrackIdx    = trackIdx;
    selectionFocusLaneIdx     = laneIdx;
    selectionFocusTrackEndIdx = -1;   // 外部からの単一レーン指定はスパンを畳む
    selectionFocusLaneEndIdx  = -1;
    repaint();
}

bool TimelineView::getSelectionTrackSpan(int& lo, int& hi) const
{
    const int count = trackManager.getTrackCount();
    if (selectionFocusTrackIdx < 0 || selectionFocusTrackIdx >= count) return false;
    lo = hi = selectionFocusTrackIdx;
    if (selectionFocusTrackEndIdx >= 0)
    {
        const int end = juce::jlimit(0, count - 1, selectionFocusTrackEndIdx);
        lo = juce::jmin(lo, end);
        hi = juce::jmax(hi, end);
    }
    return true;
}

std::vector<std::pair<Track*, Lane*>> TimelineView::getSelectionTargetLanes() const
{
    std::vector<std::pair<Track*, Lane*>> targets;
    const auto rows = getSelectionLaneRows();
    if (!rows.empty())
    {
        for (auto& [ti, li] : rows)
        {
            auto* track = trackManager.getTrack(ti);
            auto* lane  = track ? track->getLane(li) : nullptr;
            if (track && lane) targets.push_back({ track, lane });
        }
    }
    else
    {
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* track = trackManager.getTrack(ti);
            if (!track) continue;
            for (int li = 0; li < track->getLaneCount(); ++li)
                if (auto* lane = track->getLane(li))
                    targets.push_back({ track, lane });
        }
    }
    return targets;
}

std::vector<std::pair<int, int>> TimelineView::getSelectionLaneRows() const
{
    std::vector<std::pair<int, int>> rows;
    const int count = trackManager.getTrackCount();
    if (selectionFocusTrackIdx < 0 || selectionFocusTrackIdx >= count) return rows;

    // アンカー行ともう一端の行を視覚順 (トラック昇順 → レーン昇順) に正規化
    int tA = selectionFocusTrackIdx;
    int lA = juce::jmax(0, selectionFocusLaneIdx);
    int tB = tA, lB = lA;
    if (selectionFocusTrackEndIdx >= 0)
    {
        tB = juce::jlimit(0, count - 1, selectionFocusTrackEndIdx);
        lB = juce::jmax(0, selectionFocusLaneEndIdx);
    }
    if (tB < tA || (tB == tA && lB < lA))
    {
        std::swap(tA, tB);
        std::swap(lA, lB);
    }

    for (int t = tA; t <= tB; ++t)
    {
        auto* tr = trackManager.getTrack(t);
        if (!tr) continue;
        // 見えている行だけ (閉じたフォルダの中のトラックと、閉じたテイクリストのレーンは対象外)
        const int lastLane = tr->getVisibleLaneCount() - 1;
        if (lastLane < 0) continue;
        const int from = (t == tA) ? juce::jmin(lA, lastLane) : 0;
        const int to   = (t == tB) ? juce::jmin(lB, lastLane) : lastLane;
        for (int l = from; l <= to; ++l)
            rows.push_back({ t, l });
    }
    return rows;
}

bool TimelineView::isSelectionMultiRow() const
{
    return getSelectionLaneRows().size() > 1;
}

bool TimelineView::selectionRangeCoversTrack(int trackIdx) const
{
    if (!hasSelectionRange()) return false;
    int lo = 0, hi = 0;
    if (!getSelectionTrackSpan(lo, hi))
        return true;   // フォーカス無効 = 全トラック対象 (全高ハイライトと一致)
    return trackIdx >= lo && trackIdx <= hi;
}

bool TimelineView::laneRowAtY(int relY, int& trackIdx, int& laneIdx) const
{
    const int count = trackManager.getTrackCount();
    if (count <= 0) return false;

    int t = trackManager.trackAtY(relY);
    if (t < 0)
    {
        if (relY < 0) { trackIdx = 0; laneIdx = 0; return true; }   // 先頭より上
        // 末尾より下 → 最後の「可視」トラック (高さ 0 = 閉じたフォルダ配下は飛ばす) の
        // 最終可視レーンへクランプ
        t = count - 1;
        while (t > 0 && trackManager.getTrack(t)->getVisibleLaneCount() <= 0) --t;
        trackIdx = t;
        laneIdx  = juce::jmax(0, trackManager.getTrack(t)->getVisibleLaneCount() - 1);
        return true;
    }

    trackIdx = t;
    laneIdx  = trackManager.getTrack(t)->getLaneAtY(relY - trackManager.getTrackY(t));
    return true;
}

std::vector<int> TimelineView::getInvolvedTrackIndices() const
{
    std::set<int> s;   // 自動でソート + 重複排除
    if (selectedClip.valid() && selectedClip.trackIdx >= 0)
        s.insert(selectedClip.trackIdx);
    for (auto& r : extraSelections)
        if (r.valid() && r.trackIdx >= 0)
            s.insert(r.trackIdx);
    if (selectedMidiClip != nullptr && selectedMidiTrack != nullptr)
        for (int i = 0; i < trackManager.getTrackCount(); ++i)
            if (trackManager.getTrack(i) == selectedMidiTrack) { s.insert(i); break; }
    for (const auto& p : extraMidiSelections)
        if (p.second != nullptr)
            for (int i = 0; i < trackManager.getTrackCount(); ++i)
                if (trackManager.getTrack(i) == p.second) { s.insert(i); break; }
    if (hasSelectionRange())
    {
        int lo = 0, hi = 0;
        if (getSelectionTrackSpan(lo, hi))
            for (int ti = lo; ti <= hi; ++ti)
                s.insert(ti);
    }
    return std::vector<int>(s.begin(), s.end());
}

bool TimelineView::moveSelectionFocusLane(int delta)
{
    if (selectionFocusTrackIdx < 0
        || selectionFocusTrackIdx >= trackManager.getTrackCount())
        return false;
    // 複数行 (トラック/テイクレーン) またぎ選択中の ↑↓ はまずアンカー行単体へ畳む
    // (フォーカスレーン移動はテイク比較用の単一レーン操作のため)
    if (isSelectionMultiRow())
    {
        selectionFocusTrackEndIdx = -1;
        selectionFocusLaneEndIdx  = -1;
        repaint();
        return true;
    }
    auto* track = trackManager.getTrack(selectionFocusTrackIdx);
    if (!track) return false;

    int newIdx = selectionFocusLaneIdx + delta;
    if (newIdx < 0 || newIdx >= track->getLaneCount()) return false;

    selectionFocusLaneIdx = newIdx;
    repaint();
    return true;
}

bool TimelineView::toggleFocusLaneSolo()
{
    pruneStaleClipSelections();   // 消えたクリップ/トラックを指す古い選択を使わない
    Track* track = nullptr;
    Lane*  lane  = nullptr;

    // ① フォーカスレーンが Take レーンならそれを使う
    if (selectionFocusTrackIdx >= 0
        && selectionFocusLaneIdx > 0
        && selectionFocusTrackIdx < trackManager.getTrackCount())
    {
        track = trackManager.getTrack(selectionFocusTrackIdx);
        if (track) lane = track->getLane(selectionFocusLaneIdx);
    }
    // ② フォーカス無しでも、Take レーン上のクリップが選択されていればそれを使う
    else if (selectedClip.valid()
             && selectedClip.laneIdx > 0
             && selectedClip.track != nullptr
             && selectedClip.lane  != nullptr)
    {
        track = selectedClip.track;
        lane  = selectedClip.lane;
    }

    if (!track || !lane) return false;

    bool newState = !lane->soloed;
    // 排他: 同じトラックの他レーンの Solo を解除
    for (int li = 1; li < track->getLaneCount(); ++li)
        if (auto* l = track->getLane(li)) l->soloed = false;
    lane->soloed = newState;

    if (editChangeCb) editChangeCb();
    repaint();
    return true;
}

void TimelineView::selectAllClips()
{
    clearAllSelections();
    bool primarySet = false;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        // 見えているクリップだけを選ぶ (範囲選択と同じく見たまま)。閉じたフォルダの中の
        // トラックと、折りたたんで隠しているテイクレーンは除く (Cmd+A → Delete で見えない
        // テイクまで消えていた)
        if (track == nullptr) continue;
        for (int li = 0; li < juce::jmin(track->getVisibleLaneCount(), track->getLaneCount()); ++li)
        {
            auto* lane = track->getLane(li);
            if (!lane) continue;
            for (auto& cPtr : lane->clips)
            {
                ClipRef ref;
                ref.track = track; ref.lane = lane; ref.clip = cPtr.get();
                ref.trackIdx = ti; ref.laneIdx = li;
                if (!primarySet) { selectedClip = ref; primarySet = true; }
                else extraSelections.push_back(ref);
            }
        }
        // MIDI クリップも選択する
        for (int ci = 0; ci < track->getMidiClipCount(); ++ci)
            if (auto* mc = track->getMidiClip(ci))
            {
                if (selectedMidiClip == nullptr) { selectedMidiClip = mc; selectedMidiTrack = track; }
                else extraMidiSelections.push_back({ mc, track });
            }
    }
    notifySelectionChanged();
    repaint();
}

void TimelineView::nudgeSelectedClips(double seconds)
{
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    for (auto& r : extraSelections) all.push_back(r);
    if (all.empty()) return;

    // 複数選択はそろって動かす: 左へ動かす量は「いちばん左のクリップが曲頭に着くまで」に抑える
    // (1 つずつ 0 で止めると、そのクリップだけ止まってクリップ同士の間隔が崩れていた)
    if (seconds < 0.0)
    {
        double minStart = std::numeric_limits<double>::max();
        for (auto& r : all) minStart = juce::jmin(minStart, r.clip->getStartPosition());
        seconds = juce::jmax(seconds, -minStart);
        if (seconds >= 0.0) return;
    }

    std::vector<EditActions::ClipState> oldStates, newStates;
    for (auto& r : all)
    {
        EditActions::ClipState oldS; oldS.capture(r.clip);
        oldStates.push_back(oldS);
        double newStart = juce::jmax(0.0, r.clip->getStartPosition() + seconds);
        r.clip->setStartPosition(newStart);
        EditActions::ClipState newS; newS.capture(r.clip);
        newStates.push_back(newS);
    }

    if (undoManager)
    {
        bool changed = false;
        for (size_t i = 0; i < oldStates.size(); ++i)
            if (oldStates[i].differsFrom(newStates[i])) { changed = true; break; }
        if (changed)
        {
            undoManager->beginNewTransaction("Nudge");
            undoManager->perform(new EditActions::ClipsPropertyAction(
                std::move(oldStates), std::move(newStates), editChangeCb, clipResolver()));
        }
    }
    repaint();
}
void TimelineView::applyHorizontalZoomStep(double deltaY)
{
    // Cmd+スクロールと同じロジック (再生バー中心)。1 ステップ = 倍率一定 (×2 / ÷2) の指数ズーム
    const double bps      = bpm / 60.0;
    const double contentW = (double) getContentArea().getWidth();
    pixelsPerBeat = juce::jlimit(1.0, maxPixelsPerBeat(), pixelsPerBeat * std::pow(2.0, deltaY));
    scrollX = juce::jmax(0.0, playheadSecs * bps * pixelsPerBeat - contentW * 0.5);
    ruler.setPlayheadX(playheadSecs * bps * pixelsPerBeat);
    ruler.setPixelsPerBeat(pixelsPerBeat);
    ruler.setScrollX(scrollX);
    hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize());
    resized();
    repaint();
}

AudioClip* TimelineView::makeSplitTail(Lane* lane, const EditActions::ClipParams& params,
                                       FadeCurve srcFadeOutCurve, bool srcHasCustomColour,
                                       const std::vector<GainPoint>& srcGainPoints,
                                       double splitLocalSecs, float dbAtSplit,
                                       juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                                       const AudioClip* source)
{
    AudioClip* tail = nullptr;
    const juce::int64 sourceUid = source != nullptr ? source->getUid() : 0;
    if (undoManager)
    {
        // ClipAddAction は同一インスタンスを延命所有するので、追加後に設定した値は undo/redo を跨ぐ
        auto* add = new EditActions::ClipAddAction(lane, params, fmt, cache, editChangeCb, sourceUid);
        undoManager->perform(add);
        tail = add->getAddedClip();
    }
    else
    {
        // undoManager 無し (テスト等のフォールバック): 直接追加
        tail = lane->addClip(params.file, params.startPos, params.duration, fmt, cache);
        if (tail)
        {
            tail->setFileOffset(params.fileOffset);
            tail->setFadeInSecs(params.fadeIn);
            tail->setFadeOutSecs(params.fadeOut);
            tail->setGain(params.gain);
            if (params.name.isNotEmpty()) tail->setName(params.name);
            tail->setStretch(params.stretch);
            tail->setAra(params.ara);
            EditActions::placeLastAfter(*lane, sourceUid);
        }
    }
    if (tail != nullptr)
    {
        tail->setFadeOutCurve(srcFadeOutCurve);
        // 色は params.customColour に依らずここで確定する (setColour は無条件で
        // customColour 化するため、元がトラック色追従なら resetColour で追従に戻す)。
        if (srcHasCustomColour) tail->setColour(params.colour);
        else                    tail->resetColour();
        // ゲインエンベロープの右側を時刻シフトして引き継ぐ
        if (! srcGainPoints.empty())
            tail->getGainPointsRW() = ClipInsertGeometry::shiftRightEnvelope(
                srcGainPoints, splitLocalSecs, dbAtSplit);
    }
    return tail;
}

void TimelineView::keepCrossfades(Lane* lane, const CrossfadeKeeper::Snapshot& beforeCut,
                                  const std::vector<AudioClip*>& added)
{
    if (lane == nullptr || beforeCut.junctions.empty()) return;
    std::vector<EditActions::ClipState> before, after;
    CrossfadeKeeper::shorten(*lane, beforeCut,
        [&before](AudioClip* c)
        {
            for (auto& b : before) if (b.clip == c) return;
            before.emplace_back();
            before.back().capture(c);
        },
        [&added](AudioClip* c) { return std::find(added.begin(), added.end(), c) != added.end(); });
    if (before.empty() || undoManager == nullptr) return;
    for (auto& b : before) { after.emplace_back(); after.back().capture(b.clip); }
    undoManager->perform(new EditActions::ClipsPropertyAction(
        std::move(before), std::move(after), editChangeCb, clipResolver()));
}

void TimelineView::scrollByTracks(int steps)
{
    // 縦スクロールを「スナップ境界」単位で送る。境界は各トラックの先頭 + テイクリストが
    // 展開されているトラックの各テイクレーン先頭。これにより、折りたたみ中はトラック 1 つずつ、
    // テイクリスト展開中はテイクレーン 1 つずつスクロールできる (テイクが増えても一気に飛ばない)。
    // メイン部 (≤maxHeight) もレーン (laneHeight) も常にビューポートより低いので、境界スナップ
    // だけで全域に届く (旧来の「トラックがビューポートより高い時のページ送り」は不要になった)。
    const int count = trackManager.getTrackCount();
    if (count <= 0 || steps == 0) return;

    const int viewportH = getContentArea().getHeight();
    const int totalH    = trackManager.getTotalHeight();
    // maxScroll は vScrollBar と同じ「末尾余白込み」(jmax(400, totalH+200)) で計算する。
    // これを合わせないとホイールがスクロールバーより手前 (余白の分) で止まる。
    const int maxScroll = juce::jmax(0, juce::jmax(400, totalH + 200) - viewportH);

    // スナップ境界を昇順で収集 (トラックを上から走査するので自然に昇順)。
    std::vector<int> bounds;
    bounds.reserve((size_t) count * 2 + 1);
    int y = 0;
    for (int i = 0; i < count; ++i)
    {
        auto* t = trackManager.getTrack(i);
        if (t == nullptr) continue;
        // 見えている行の先頭 (閉じたフォルダの中は 0 行 = 境界を作らない)
        for (int l = 0; l < t->getVisibleLaneCount(); ++l)
        {
            const int ly = y + t->getLaneTop(l);
            if (l > 0 && ly > maxScroll) break;           // 範囲外 (下端余白に入る分) は maxScroll で代表
            bounds.push_back(ly);
        }
        y += t->getTotalHeight();
    }
    // 末尾 (下端余白込みの最大スクロール) まで届くよう maxScroll を最終境界に加える。
    if (bounds.empty() || bounds.back() < maxScroll)
        bounds.push_back(maxScroll);

    // 現在位置 (scrollY 以下で最大の境界) のインデックス。
    int idx = 0;
    for (int i = 0; i < (int) bounds.size(); ++i)
    {
        if (bounds[(size_t) i] <= scrollY) idx = i;
        else break;
    }

    // 下: idx+steps。上: scrollY が境界からズレている (途中にいる) なら基準を 1 つ繰り上げる
    // (例: 途中で 1 つ上へ = 直前の境界 = bounds[idx] へ snap)。
    int targetIdx = idx + steps;
    if (steps < 0 && bounds[(size_t) idx] != scrollY) targetIdx += 1;
    targetIdx = juce::jlimit(0, (int) bounds.size() - 1, targetIdx);

    const int target = juce::jlimit(0, maxScroll, bounds[(size_t) targetIdx]);
    if (target == scrollY) return;
    scrollY = target;
    vScrollBar.setCurrentRange(scrollY, vScrollBar.getCurrentRangeSize());
    if (onVerticalScroll) onVerticalScroll(scrollY);
    repaint();
}

void TimelineView::scrollTrackIntoView(int trackIdx)
{
    auto* t = trackManager.getTrack(trackIdx);
    if (t == nullptr || t->getTotalHeight() <= 0) return;   // 閉じたフォルダ配下は対象外

    const int viewportH = getContentArea().getHeight();
    if (viewportH <= 0) return;
    // maxScroll は vScrollBar / scrollByTracks と同じ「末尾余白込み」で計算する
    const int maxScroll = juce::jmax(0, juce::jmax(400, trackManager.getTotalHeight() + 200)
                                            - viewportH);

    // メイン部 (テイクレーンを除くヘッダ相当の高さ) が収まる位置まで最小移動する
    const int top = trackManager.getTrackY(trackIdx);
    const int h   = juce::jmin(t->getMainHeight(), viewportH);

    int target = scrollY;
    if      (top < scrollY)                  target = top;                    // 上にはみ出し
    else if (top + h > scrollY + viewportH)  target = top + h - viewportH;    // 下にはみ出し
    target = juce::jlimit(0, maxScroll, target);
    if (target == scrollY) return;

    scrollY = target;
    vScrollBar.setCurrentRange(scrollY, vScrollBar.getCurrentRangeSize());
    if (onVerticalScroll) onVerticalScroll(scrollY);
    repaint();
}

void TimelineView::applyVerticalZoomStep(double deltaY)
{
    // Shift+Option+スクロールと同じ (波形振幅ズーム)
    waveformZoom = juce::jlimit(0.1, 6.0, waveformZoom * std::pow(1.5, deltaY));
    repaint();
}
void TimelineView::resetVerticalZoom()
{
    // 波形振幅を既定 (ピーク 0dB がレーン全高まで届く見た目) に戻す
    waveformZoom = 1.0;
    repaint();
}
void TimelineView::zoomToFitAll()
{
    // 全クリップの末尾を集計
    double contentEndSec = 0.0;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* tr = trackManager.getTrack(ti);
        if (!tr) continue;
        for (int li = 0; li < tr->getLaneCount(); ++li)
        {
            auto* ln = tr->getLane(li);
            if (!ln) continue;
            for (auto& c : ln->clips)
                if (c) contentEndSec = juce::jmax(contentEndSec, c->getEndPosition());
        }
        for (int ci = 0; ci < tr->getMidiClipCount(); ++ci)
            if (auto* mc = tr->getMidiClip(ci))
                contentEndSec = juce::jmax(contentEndSec, mc->getEndPosition());
    }

    // 2 小節分のマージン (4/4 なら 8 拍)
    const int meterNum = juce::jmax(1, appSettings.meterNumerator);
    const double extraBeats = 2.0 * meterNum;
    const double bps = bpm / 60.0;
    const double totalBeats = juce::jmax(8.0, contentEndSec * bps + extraBeats);

    const double contentW = (double)getContentArea().getWidth();
    if (contentW <= 0.0 || totalBeats <= 0.0) return;

    const double newPxPerBeat = juce::jlimit(1.0, 2000.0, contentW / totalBeats);
    pixelsPerBeat = newPxPerBeat;
    scrollX = 0.0;

    ruler.setPlayheadX(playheadSecs * bps * pixelsPerBeat);
    ruler.setPixelsPerBeat(pixelsPerBeat);
    ruler.setScrollX(scrollX);
    hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize());
    resized();
    repaint();
}


//==============================================================================
// D&D ドロップターゲット
//==============================================================================
