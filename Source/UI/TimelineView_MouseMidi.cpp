// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MIDI クリップの上のマウス操作 (選択 / 分割 / 端のドラッグ / 移動 / 描く / 右クリックメニュー)。
// 受け持った時は true を返す (TimelineView_Mouse.cpp が振り分ける)

#include "TimelineView.h"
#include "../MIDI/MidiClipCarve.h"
#include "../Localisation.h"
#include "../Tracks/MidiClip.h"

bool TimelineView::pressOnMidi(const juce::MouseEvent& e)
{
    // ── Alt+クリック (Mac は Option) on MIDI クリップ → 分割 ──
    if (e.mods.isLeftButtonDown() && e.mods.isAltDown())
    {
        auto mh = getMidiClipAt(e.x, e.y);
        if (mh.clip != nullptr)
        {
            splitMidiClip(mh.track, mh.clip, juce::jmax(0.0, xToPosition(e.x)));
            return true;
        }
    }

    // ── MIDI クリップの Shift/Cmd+クリック = 複数選択トグル (トラックまたぎ可) ──
    if (e.mods.isLeftButtonDown() && (e.mods.isCommandDown() || e.mods.isShiftDown())
        && !e.mods.isAltDown())
    {
        if (auto mh = getMidiClipAt(e.x, e.y); mh.clip != nullptr)
        {
            if (selectedMidiClip == nullptr)
            {
                clearAllSelections();   // Audio 側の選択は混在させない
                selectedMidiClip  = mh.clip;
                selectedMidiTrack = mh.track;
            }
            else if (mh.clip == selectedMidiClip)
            {
                // 主選択をもう一度クリック = 外す (追加選択があれば 1 つ目を主選択へ繰り上げる)
                selectedMidiClip  = nullptr;
                selectedMidiTrack = nullptr;
                if (! extraMidiSelections.empty())
                {
                    selectedMidiClip  = extraMidiSelections.front().first;
                    selectedMidiTrack = extraMidiSelections.front().second;
                    extraMidiSelections.erase(extraMidiSelections.begin());
                }
            }
            else
            {
                bool found = false;
                for (auto it = extraMidiSelections.begin(); it != extraMidiSelections.end(); ++it)
                    if (it->first == mh.clip) { extraMidiSelections.erase(it); found = true; break; }
                if (!found) extraMidiSelections.emplace_back(mh.clip, mh.track);
            }
            notifySelectionChanged();
            repaint();
            return true;
        }
    }

    // ── MIDI トラック上の左ボタン操作 (選択 / リサイズ / 移動 / 作成) ──
    if (e.mods.isLeftButtonDown() && !e.mods.isCommandDown() && !e.mods.isShiftDown())
    {
        auto mh = getMidiClipAt(e.x, e.y);
        if (mh.clip != nullptr)
        {
            // クリックで選択状態にする (Audio クリップ選択はクリア)
            clearAllSelections();
            selectedMidiClip  = mh.clip;
            selectedMidiTrack = mh.track;
            repaint();

            // 左右端 → リサイズ開始
            if (mh.leftEdge || mh.rightEdge)
            {
                resizingMidiClip    = mh.clip;
                midiResizeLeft      = mh.leftEdge;
                midiResizeOrigStart = mh.clip->getStartPosition();
                midiResizeOrigEnd   = mh.clip->getEndPosition();
                midiResizeOrigDur   = mh.clip->getDuration();
                midiResizeOrigSeq   = mh.clip->getSequence();
                return true;
            }
            // ヘッダ → 移動ドラッグ開始
            if (mh.isHeader)
            {
                draggingMidiClip   = mh.clip;
                midiDragOrigStart  = mh.clip->getStartPosition();
                midiDragStartX     = e.x;
                return true;
            }
            // ボディクリック: 選択のみ
            return true;
        }
        else if (e.mods.isAltDown())
        {
            // Option + MIDI トラックの空きエリア → ペンシル: ドラッグでクリップ作成
            int mti = -1;
            if (auto* mt = midiTrackAtY(e.y, mti); mt != nullptr)
            {
                const double unit  = gridUnitSecs();
                const double t     = juce::jmax(0.0, xToPosition(e.x));
                const double start = snapTime(t);  // GRID 設定に従ってスナップ
                if (auto* clip = mt->addMidiClip(start, unit))  // 初期サイズ = 1 グリッド単位
                {
                    clip->setName(mt->getName());
                    creatingMidiClip = clip;
                    midiCreateAnchor = start;
                    clearAllSelections();
                    selectedMidiClip  = clip;
                    selectedMidiTrack = mt;
                    // 作成中は再描画のみ。確定 (rebuild) は mouseUp で 1 回。
                    repaint();
                }
                return true;
            }
        }
    }

    // 右クリック on MIDI クリップ → コンテキストメニュー (削除 / ピアノロール / 結合)
    if (e.mods.isRightButtonDown())
    {
        auto mh = getMidiClipAt(e.x, e.y);
        if (mh.clip != nullptr)
        {
            if (isShowing() || isOnDesktop()) grabKeyboardFocus();   // 画面に載せないテストでは呼ばない
            // 複数選択に含まれるクリップの右クリックは選択を保つ (トラックのまとめ削除と同じ作法)。
            // 選択外のクリップならそれ単体の選択に切り替える
            if (!isMidiClipSelected(mh.clip))
            {
                clearAllSelections();
                selectedMidiClip  = mh.clip;
                selectedMidiTrack = mh.track;
            }
            repaint();
            showMidiClipContextMenu(mh.clip, mh.track);
            return true;
        }
    }

    return false;
}

void TimelineView::showMidiClipContextMenu(MidiClip* clip, Track* track)
{
    // メニュー構築 + 表示は callAsync で遅延させる (macOS で mouseDown 内の同期表示が
    // 直後のイベントで即閉じされる「出たり出なかったり」を防ぐ・音声クリップと同じ理由)。
    // 選択ハイライトの repaint までは同期で済ませ即時フィードバックする
    juce::MessageManager::callAsync(
        [safe = juce::Component::SafePointer<TimelineView>(this),
         clip, track]
        {
            auto* tv = safe.getComponent();
            if (tv == nullptr || !tv->midiClipStillExists(clip, track)) return;

            // 結合対象 = 選択中クリップのうち右クリックしたトラック上のもの (2 つ以上で活性)
            int mergeCount = 0;
            if (tv->selectedMidiTrack == track && tv->selectedMidiClip != nullptr) ++mergeCount;
            for (const auto& p : tv->extraMidiSelections)
                if (p.second == track) ++mergeCount;
            const int selCount = tv->selectedMidiClipCount();

            juce::PopupMenu m;
            m.addItem(1, tr(u8"ピアノロールを開く"));
            // ノートの開始位置を GRID にスナップ (GRID:Off の間は選べない)
            m.addItem(3, tr(u8"クォンタイズ (GRID)"),
                      snapModeUnitSecs(tv->appSettings.snapMode, tv->bpm) > 0.0);
            if (mergeCount >= 2)
                m.addItem(4, tr(u8"選択したMIDIクリップを結合") + " (" + juce::String(mergeCount) + ")");
            m.addSeparator();
            m.addItem(2, selCount >= 2 ? tr(u8"削除") + " (" + juce::String(selCount) + ")"
                                       : tr(u8"削除"));
            // メニュー表示中にプロジェクトを閉じる / クリップが消えることがあるため、
            // this は SafePointer・clip/track は実行時に生存確認してから触る (UAF 防止)
            m.showMenuAsync(juce::PopupMenu::Options(),
                [safe, clip, track](int result)
                {
                    auto* tv2 = safe.getComponent();
                    if (tv2 == nullptr || !tv2->midiClipStillExists(clip, track)) return;
                    if (result == 1)
                    {
                        if (tv2->onMidiClipDoubleClicked) tv2->onMidiClipDoubleClicked(clip, track);
                    }
                    else if (result == 2)
                    {
                        // 選択全体 (右クリックしたクリップを含む) を一括削除
                        tv2->deleteSelectedMidiClip();
                    }
                    else if (result == 3)
                    {
                        tv2->quantizeMidiClip(track, clip);
                    }
                    else if (result == 4)
                    {
                        tv2->mergeSelectedMidiClips(track);
                    }
                });
        });
}

bool TimelineView::dragMidi(const juce::MouseEvent& e)
{
    // ── MIDI クリップ 左右リサイズ (GRID 単位) ──
    if (resizingMidiClip != nullptr)
    {
        // Cmd (Mac)/Ctrl 押下中はスナップを一時解除して微調整 (音声リサイズと同じ操作感)。
        const bool noSnap = e.mods.isCommandDown();
        const double unit = gridUnitSecs();   // GRID Off でも 1 拍 (gridUnitSecs が floor する)
        const double t    = juce::jmax(0.0, xToPosition(e.x));
        // 最低 1 グリッド (Cmd 微調整中だけ 10ms)。元からグリッドより短いクリップは今の長さまで許す
        // (許さないと、触っただけで長くなり、曲頭の近くでは開始が 0 秒より前になっていた)
        const double minSize = juce::jmin(noSnap ? 0.01 : unit, midiResizeOrigDur);
        if (isClickJitter(e))   // クリックの手ぶれでは変えない
        {
            resizingMidiClip->setStartPosition(midiResizeOrigStart);
            resizingMidiClip->setDuration(midiResizeOrigDur);
            resizingMidiClip->getSequence() = midiResizeOrigSeq;
            repaint();
            return true;
        }
        if (midiResizeLeft)
        {
            // 左端: GRID にスナップ (Cmd で解除)。最低 1 グリッド単位は残す。
            double newStart = noSnap ? t : snapTime(t);
            newStart = juce::jlimit(0.0, midiResizeOrigEnd - minSize, newStart);
            resizingMidiClip->setStartPosition(newStart);
            resizingMidiClip->setDuration(midiResizeOrigEnd - newStart);
            // ノートの時刻はクリップ先頭からの秒なので、先頭が動いた分だけ逆にずらして
            // タイムライン上の位置を保つ (前へはみ出したノートは鳴らさず、左端を戻すと元に戻る)
            auto& seq = resizingMidiClip->getSequence();
            seq = midiResizeOrigSeq;
            seq.addTimeToMessages(midiResizeOrigStart - newStart);
            seq.updateMatchedPairs();
        }
        else
        {
            // 右端: GRID にスナップ (Cmd で解除)。最低 1 グリッド単位。
            double newEnd = noSnap ? t : snapTime(t);
            newEnd = juce::jmax(midiResizeOrigStart + minSize, newEnd);
            resizingMidiClip->setDuration(newEnd - midiResizeOrigStart);
        }
        // ドラッグ中は再描画のみ (rebuild は mouseUp で 1 回)
        repaint();
        return true;
    }

    // ── MIDI クリップ 新規作成ドラッグ (Option) ──
    if (creatingMidiClip != nullptr)
    {
        const double unit = gridUnitSecs();
        const double t    = juce::jmax(0.0, xToPosition(e.x));
        double end = snapTime(t);  // GRID 設定に従ってスナップ
        end = juce::jmax(midiCreateAnchor + unit, end);  // 最低 1 グリッド単位
        creatingMidiClip->setDuration(end - midiCreateAnchor);
        // ドラッグ中は再描画のみ (rebuild は mouseUp で 1 回)
        repaint();
        return true;
    }

    // ── MIDI クリップ タイトル ドラッグ移動 ──
    if (draggingMidiClip != nullptr)
    {
        const double bps = bpm / 60.0;
        const double dt  = (double)(e.x - midiDragStartX) / juce::jmax(1e-9, pixelsPerBeat * bps);
        double ns = juce::jmax(0.0, midiDragOrigStart + dt);
        ns = isClickJitter(e) ? midiDragOrigStart : snapTime(ns);  // GRID 設定に従ってスナップ (Off なら自由移動)
        draggingMidiClip->setStartPosition(ns);
        // ドラッグ中は再描画のみ (再生キャッシュ rebuild は mouseUp で 1 回 → カクつき防止)
        repaint();
        return true;
    }

    return false;
}

bool TimelineView::finishMidiDrag()
{
    // MIDI クリップ リサイズ終了 (start/duration の変化を Undo 対応で記録)
    if (resizingMidiClip != nullptr)
    {
        auto* clip = resizingMidiClip;
        resizingMidiClip = nullptr;
        const double oldStart = midiResizeOrigStart;
        const double oldDur   = midiResizeOrigDur;
        const double newStart = clip->getStartPosition();
        const double newDur   = clip->getDuration();
        constexpr double kRounding = EditActions::ClipState::kRounding;   // 計算の端数だけなら変わっていない
        if (undoManager && (std::abs(newStart - oldStart) > kRounding || std::abs(newDur - oldDur) > kRounding))
        {
            undoManager->beginNewTransaction();
            undoManager->perform(new EditActions::MidiClipPropertyAction(
                clip, oldStart, oldDur, newStart, newDur,
                [this] { if (editChangeCb) editChangeCb(); repaint(); }));
            if (newStart != oldStart)   // 左端: ノートの時刻の付け替えも同じ Undo に積む
                undoManager->perform(new EditActions::MidiSequenceAction(
                    clip, midiResizeOrigSeq, clip->getSequence(),
                    [this](MidiClip* c)
                    {
                        if (onMidiClipContentChanged) onMidiClipContentChanged(c);
                        if (editChangeCb) editChangeCb();
                        repaint();
                    }));
            replaceMidiUnderClip(clip);   // 重なった他のクリップの部分は置き換える
        }
        else if (editChangeCb) editChangeCb();
        return true;
    }

    // MIDI クリップ 新規作成終了 (ライブ作成したクリップを Undo 対応で作り直す)
    if (creatingMidiClip != nullptr)
    {
        auto* live  = creatingMidiClip;
        auto* track = selectedMidiTrack;   // 作成時に設定済み
        creatingMidiClip = nullptr;
        if (track != nullptr)
        {
            EditActions::MidiClipReplaceAction::NewMidiClip np;
            np.startPos = live->getStartPosition();
            np.duration = live->getDuration();
            np.name     = live->getName();
            np.colour   = live->getColour();
            np.channel  = live->getChannel();
            np.sequence = live->getSequence();
            selectedMidiClip = nullptr;        // live を指す選択を先に外す
            track->extractMidiClip(live);      // ライブ作成分を取り除き
            // 重なった既存クリップの部分は置き換え、Undo 対応で作り直す
            std::vector<MidiClip*> removes;
            std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> adds;
            MidiClipCarve::carveRange(*track, np.startPos, np.startPos + np.duration, removes, adds);
            adds.push_back(std::move(np));
            pushMidiReplaceAction(track, std::move(removes), std::move(adds));
        }
        else if (editChangeCb) editChangeCb();
        return true;
    }

    // MIDI クリップ移動終了 (start の変化を Undo 対応で記録)
    if (draggingMidiClip != nullptr)
    {
        auto* clip = draggingMidiClip;
        draggingMidiClip = nullptr;
        const double oldStart = midiDragOrigStart;
        const double newStart = clip->getStartPosition();
        const double dur      = clip->getDuration();   // 移動では尺は不変
        if (undoManager && newStart != oldStart)
        {
            undoManager->beginNewTransaction();
            undoManager->perform(new EditActions::MidiClipPropertyAction(
                clip, oldStart, dur, newStart, dur,
                [this] { if (editChangeCb) editChangeCb(); repaint(); }));
            replaceMidiUnderClip(clip);   // 重なった他のクリップの部分は置き換える
        }
        else if (editChangeCb) editChangeCb();
        return true;
    }

    return false;
}
