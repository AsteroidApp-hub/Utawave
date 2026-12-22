// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// TimelineView のマウスイベント処理。
// mouseMove / mouseExit / mouseDoubleClick / mouseDown / mouseDrag / mouseUp / mouseWheelMove
// および getMidiClipAt / クリップ名インライン編集を含む。
// TimelineView.cpp が肥大化したため分割。

#include "TimelineView.h"
#include "../MIDI/MidiClipCarve.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../Tracks/MidiClip.h"
#include "../Edit/SilenceDetector.h"
#include "../Edit/ClipInsertGeometry.h"
#include "../Audio/BpmDetector.h"
#include "../Audio/LufsMeter.h"
#include "../Audio/PitchEngine.h"
#include "TextImageCache.h"
#include <set>
#include <map>

void TimelineView::mouseMove(const juce::MouseEvent& e)
{
    // フェードハンドルのホバー強調用: 現在マウスが乗っている AudioClip と、
    // カーソルが当たっているフェードハンドル (FadeIn / FadeOut) を記録。
    // 変化したときだけ repaint (クリップ境界 / ハンドル境界を跨いだ瞬間のみ)。
    {
        auto hr = getClipAt(e.x, e.y);
        AudioClip* nowHover  = hr.valid() ? hr.clip : nullptr;
        DragMode   nowHandle = DragMode::None;
        // Alt (カット / ペンシル) 中は別モードなのでハンドル判定しない
        if (hr.valid() && !e.mods.isAltDown())
        {
            auto dm = getDragMode(hr, e.x, e.y);
            if (dm == DragMode::FadeIn || dm == DragMode::FadeOut
                || dm == DragMode::StretchLeft || dm == DragMode::StretchRight)
                nowHandle = dm;
        }
        if (nowHover != hoveredClip || nowHandle != hoveredHandle)
        {
            hoveredClip   = nowHover;
            hoveredHandle = nowHandle;
            repaint();
        }
    }

    // MIDI クリップ上のカーソル (端=リサイズ / タイトル=ハンド)。
    // Alt (カット/ペンシル) 中はここで早期 return せず、下の Alt ブロックで
    // 十字カーソル (カット可) を出す。
    if (auto mh = getMidiClipAt(e.x, e.y); mh.clip != nullptr && !e.mods.isAltDown())
    {
        if (mh.leftEdge || mh.rightEdge)
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        else if (mh.isHeader)
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        else
            setMouseCursor(juce::MouseCursor::NormalCursor);
        showCutLine = false;
        return;
    }

    // MIDI トラックの空きエリア + Option → ペンシル (十字カーソル)
    if (e.mods.isAltDown())
    {
        int mti = -1;
        if (midiTrackAtY(e.y, mti) != nullptr)
        {
            setMouseCursor(juce::MouseCursor::CrosshairCursor);
            showCutLine = false;
            return;
        }
    }

    auto ref = getClipAt(e.x, e.y);

    // Alt (Mac は Option) ホールド = ハサミ（カット）モード
    if (e.mods.isAltDown())
    {
        showCutLine = ref.valid();
        cutLineX    = e.x;
        setMouseCursor(ref.valid() ? juce::MouseCursor::CrosshairCursor
                                   : juce::MouseCursor::NormalCursor);
        return;
    }

    showCutLine = false;

    if (!ref.valid())
    {
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    // クロスフェードハンドルのカーソル検出 (双方向: ref が左でも右でも検出)
    {
        const double bps_ = bpm / 60.0;
        auto* lane = ref.track->getLane(ref.laneIdx);
        if (lane)
        {
            for (auto& cPtr : lane->clips)
            {
                auto* nb = cPtr.get();
                if (nb == ref.clip) continue;
                const double rS = ref.clip->getStartPosition();
                const double rE = ref.clip->getEndPosition();
                const double nS = nb->getStartPosition();
                const double nE = nb->getEndPosition();
                const double overlap = juce::jmin(rE, nE) - juce::jmax(rS, nS);
                if (overlap <= kOverlapEpsilonSecs) continue;

                AudioClip* clipA = (rS <= nS) ? ref.clip : nb;
                AudioClip* clipB = (rS <= nS) ? nb       : ref.clip;
                // 同一連続音声 (Alt+Click 分割) のクロスフェードも、描画 (drawCrossfadeOverlay)
                // と同じく扱う (#I2 撤去)。既定 Linear は gainA+gainB=1 で完全再構成されコームが
                // 出ないため、選択/移動カーソルも許可する (描画が X を出すのに掴めない不整合を防ぐ)。
                // 描画と同じ条件でのみクロスフェードとして扱う (#L3)。X が見えない
                // (autoCrossfade OFF かつ両フェードが小の単なる重なり) ときはカーソルを変えない。
                if (!isCrossfadeInteractive(clipA, clipB)) continue;
                const int xL = (int)(clipB->getStartPosition() * bps_ * pixelsPerBeat - scrollX);
                const int xR = (int)(clipA->getEndPosition()   * bps_ * pixelsPerBeat - scrollX);

                if (std::abs(e.x - xL) <= kXfadeHandleHitPx || std::abs(e.x - xR) <= kXfadeHandleHitPx)
                {
                    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
                    return;
                }
                if (e.x > xL + kXfadeHandleHitPx && e.x < xR - kXfadeHandleHitPx)
                {
                    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
                    return;
                }
            }
        }
    }

    switch (getDragMode(ref, e.x, e.y))
    {
        case DragMode::FadeIn:
        case DragMode::FadeOut:
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); break;
        case DragMode::StretchLeft:
            setMouseCursor(juce::MouseCursor::BottomLeftCornerResizeCursor); break;
        case DragMode::StretchRight:
            setMouseCursor(juce::MouseCursor::BottomRightCornerResizeCursor); break;
        case DragMode::Gain:
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor); break;
        case DragMode::Selection:
            setMouseCursor(juce::MouseCursor::IBeamCursor); break;
        default:
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);   break;
    }
}

void TimelineView::mouseExit(const juce::MouseEvent&)
{
    showCutLine = false;
    if (hoveredClip != nullptr || hoveredHandle != DragMode::None)
    {
        hoveredClip   = nullptr;
        hoveredHandle = DragMode::None;
        repaint();
    }
}

void TimelineView::mouseDown(const juce::MouseEvent& e)
{
    mouseDownContentX = e.x + scrollX;
    preDragOrder.clear();

    // クリップ名編集中なら、別箇所のクリックで確定して閉じる
    if (nameEditor != nullptr && !nameEditor->getBounds().contains(e.x, e.y))
        finishNameEditing(true);

    // ── Alt+クリック (Mac は Option) on MIDI クリップ → 分割 ──
    if (e.mods.isLeftButtonDown() && e.mods.isAltDown())
    {
        auto mh = getMidiClipAt(e.x, e.y);
        if (mh.clip != nullptr)
        {
            splitMidiClip(mh.track, mh.clip, juce::jmax(0.0, xToPosition(e.x)));
            return;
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
            return;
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
                midiResizeOrigSeq   = mh.clip->getSequence();
                return;
            }
            // ヘッダ → 移動ドラッグ開始
            if (mh.isHeader)
            {
                draggingMidiClip   = mh.clip;
                midiDragOrigStart  = mh.clip->getStartPosition();
                midiDragStartX     = e.x;
                return;
            }
            // ボディクリック: 選択のみ
            return;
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
                return;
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

            // メニュー構築 + 表示は callAsync で遅延させる (macOS で mouseDown 内の同期表示が
            // 直後のイベントで即閉じされる「出たり出なかったり」を防ぐ・音声クリップと同じ理由)。
            // 選択ハイライトの repaint までは同期で済ませ即時フィードバックする
            juce::MessageManager::callAsync(
                [safe = juce::Component::SafePointer<TimelineView>(this),
                 clip = mh.clip, track = mh.track]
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
            return;
        }
    }

    // 右クリックでクリップのコンテキストメニュー
    if (e.mods.isRightButtonDown())
    {
        auto rcRef = getClipAt(e.x, e.y);
        if (rcRef.valid())
        {
            // メニュー表示は callAsync で 1 フレーム遅延させる。macOS では mouseDown 内で
            // 同期表示すると、直後の rightMouseUp や別ウィンドウから戻った直後のアクティベート
            // クリックが開いたばかりのモーダルを即閉じし、「右クリックメニューが出たり出なかったり」
            // になる。イベント対を drain してから開くことで安定する (MIDI/ルーラーも同様)
            juce::MouseEvent me = e;
            juce::MessageManager::callAsync(
                [safe = juce::Component::SafePointer<TimelineView>(this), rcRef, me]
                {
                    if (auto* tv = safe.getComponent())
                        if (tv->clipStillExists(rcRef.clip))
                            tv->showAudioClipContextMenu(rcRef, me);
                });
            return;
        }
    }

    if (isShowing() || isOnDesktop()) grabKeyboardFocus();   // 画面に載せないテストでは呼ばない
    selectedCrossfade.clear();

    auto ref = getClipAt(e.x, e.y);
    const double bps = bpm / 60.0;
    dragStartSecs = (e.x + scrollX) / (bps * pixelsPerBeat);

    if (swipeCompEnabled && beginSwipeComp(e, ref))
        return;

    // 空白部クリック (Alt = 分割モードなので空白では何もしない)。
    // Cmd は「グリッドスナップの一時解除」修飾として通す (Cmd+ドラッグで自由位置の範囲選択)
    if (!ref.valid() && !e.mods.isShiftDown() && !e.mods.isAltDown())
    {
        // 範囲ツール (Selection or Both) なら時間範囲選択を開始
        if (appSettings.toolMode == ToolMode::Selection
            || appSettings.toolMode == ToolMode::Both)
        {
            // クリップ未選択でも DragMode::Selection を発動
            clearAllSelections();
            dragMode = DragMode::Selection;
            // 空エリアの場合はフォーカスレーンを y 位置から推定
            auto area = getContentArea();
            int relY = e.y - area.getY() + scrollY;
            int trackIdx = trackManager.trackAtY(relY);
            int laneIdx  = 0;
            if (trackIdx >= 0)
            {
                auto* tr = trackManager.getTrack(trackIdx);
                int trackTopRel = trackManager.getTrackY(trackIdx);
                int yInTrack = relY - trackTopRel;
                if (!tr->isLanesCollapsed() && tr->getLaneCount() > 1)
                {
                    int mainH = tr->getMainHeight();
                    if (yInTrack < mainH) laneIdx = 0;
                    else laneIdx = 1 + (yInTrack - mainH) / tr->getLaneHeight();
                    if (laneIdx >= tr->getLaneCount()) laneIdx = tr->getLaneCount() - 1;
                }
            }
            selectionFocusTrackIdx    = trackIdx;
            selectionFocusLaneIdx     = laneIdx;
            selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
            selectionFocusLaneEndIdx  = -1;
            // 既存範囲はクリア（mouseDrag で新規設定される）
            if (loopEndTV > loopStartTV + 0.001 && onSetSelectionRange)
                onSetSelectionRange(0.0, 0.0);
            // 再生バー追従 (Cmd 押下中はスナップを一時解除)
            if (appSettings.playheadFollowsSelection && onSeek)
                onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
            repaint();
            return;
        }

        // それ以外 → ラバーバンド（クリップ複数選択）
        clearAllSelections();
        rubberBandActive = true;
        rubberBandStart = { e.x, e.y };
        rubberBandEnd   = { e.x, e.y };
        repaint();
        return;
    }

    // Shift+Click → 追加選択（プライマリ単一選択を維持しつつ、複数選択に追加）
    if (ref.valid() && e.mods.isShiftDown() && !e.mods.isCommandDown() && !e.mods.isAltDown())
    {
        if (!selectedClip.valid())
        {
            selectedClip = ref;
        }
        else if (selectedClip.clip == ref.clip)
        {
            // 既に primary → 何もしない
        }
        else
        {
            // 既に extra にあるなら除去（トグル）、なければ追加
            bool found = false;
            for (auto it = extraSelections.begin(); it != extraSelections.end(); ++it)
                if (it->clip == ref.clip) { extraSelections.erase(it); found = true; break; }
            if (!found) extraSelections.push_back(ref);
        }
        dragMode = DragMode::None;
        notifySelectionChanged();  // Shift+クリックで primary が変わる場合があるため
        repaint();
        return;
    }

    // ── Phase 1: クロスフェード中央クリック → クロスフェード選択（最優先）──
    // (Alt = 分割モードのときはクロスフェード選択せず分割へ抜ける)
    if (ref.valid() && !e.mods.isCommandDown() && !e.mods.isAltDown())
    {
        const double bps_ = bpm / 60.0;
        auto* lane = ref.track->getLane(ref.laneIdx);
        if (lane)
        {
            for (auto& cPtr : lane->clips)
            {
                auto* nb = cPtr.get();
                if (nb == ref.clip) continue;

                // ref と nb の overlap を計算 (双方向対応)
                const double rS = ref.clip->getStartPosition();
                const double rE = ref.clip->getEndPosition();
                const double nS = nb->getStartPosition();
                const double nE = nb->getEndPosition();
                const double overlap = juce::jmin(rE, nE) - juce::jmax(rS, nS);
                if (overlap <= kOverlapEpsilonSecs) continue;

                // 左右を確定 (smaller start = clipA = 左, larger start = clipB = 右)
                AudioClip* clipA = (rS <= nS) ? ref.clip : nb;
                AudioClip* clipB = (rS <= nS) ? nb       : ref.clip;
                const double overlapStart = clipB->getStartPosition();
                const double overlapEnd   = clipA->getEndPosition();

                // 同一連続音声 (Alt+Click 分割) のクロスフェードも、描画 (drawCrossfadeOverlay)
                // と同じく選択/移動を許可する (#I2 撤去)。これをしないと「X は描かれるのに掴むと
                // クリップが選ばれてしまう」不整合になる (分割片同士のクロスフェードで発生していた)。
                // 描画と同じ条件でのみクロスフェード選択を許可する (#L3)。X が見えない
                // 重なりを誤って「クロスフェード」として掴めてしまうのを防ぐ。
                if (!isCrossfadeInteractive(clipA, clipB)) continue;

                int xL = (int)(overlapStart * bps_ * pixelsPerBeat - scrollX);
                int xR = (int)(overlapEnd   * bps_ * pixelsPerBeat - scrollX);

                if (std::abs(e.x - xR) <= kXfadeHandleHitPx)
                {
                    // 右端ハンドル → clipA.end をドラッグ
                    selectedCrossfade.clipA = clipA;
                    selectedCrossfade.clipB = clipB;
                    selectedClip.clear();
                    crossfadeNeighbor = clipA;
                    clipOrigStart     = clipB->getStartPosition();
                    clipOrigEnd       = clipA->getEndPosition();
                    clipBOrigEnd      = clipB->getEndPosition();
                    origFileOffset    = clipB->getFileOffset();
                    dragMode          = DragMode::CrossfadeRight;
                    preDragStates.clear();
                    EditActions::ClipState sA; sA.capture(clipA);
                    EditActions::ClipState sB; sB.capture(clipB);
                    preDragStates.push_back(sA); preDragStates.push_back(sB);
                    repaint();
                    return;
                }
                else if (std::abs(e.x - xL) <= kXfadeHandleHitPx)
                {
                    // 左端ハンドル → clipB.start をドラッグ
                    selectedCrossfade.clipA = clipA;
                    selectedCrossfade.clipB = clipB;
                    selectedClip.clear();
                    crossfadeNeighbor = clipA;
                    clipOrigStart     = clipB->getStartPosition();
                    clipOrigEnd       = clipA->getEndPosition();
                    clipBOrigEnd      = clipB->getEndPosition();
                    origFileOffset    = clipB->getFileOffset();
                    dragMode          = DragMode::CrossfadeLeft;
                    preDragStates.clear();
                    // clipA(=crossfadeNeighbor) も fadeOut を変更するため両方捕捉する
                    // (clipB のみだと Undo で clipA の fadeOut が戻らず左右非対称に壊れる)
                    EditActions::ClipState sA; sA.capture(clipA);
                    EditActions::ClipState sB; sB.capture(clipB);
                    preDragStates.push_back(sA); preDragStates.push_back(sB);
                    repaint();
                    return;
                }
                else if (e.x > xL + kXfadeHandleHitPx && e.x < xR - kXfadeHandleHitPx)
                {
                    // 中央 → クロスフェード選択
                    selectedCrossfade.clipA = clipA;
                    selectedCrossfade.clipB = clipB;
                    selectedClip.clear();
                    crossfadeNeighbor = clipA;
                    clipOrigEnd       = clipA->getEndPosition();
                    clipOrigStart     = clipB->getStartPosition();
                    clipBOrigEnd      = clipB->getEndPosition();
                    origFileOffset    = clipB->getFileOffset();
                    dragMode          = DragMode::CrossfadeCenter;
                    preDragStates.clear();
                    EditActions::ClipState sA; sA.capture(clipA);
                    EditActions::ClipState sB; sB.capture(clipB);
                    preDragStates.push_back(sA); preDragStates.push_back(sB);
                    repaint();
                    return;
                }
            }
        }
    }

    // ── Phase 2: 通常のクリップ選択 ──
    // 既に複数選択中のクリップをドラッグした場合は selection を維持
    bool clickedClipInSelection = ref.valid() && isClipInSelection(ref.clip);
    if (!clickedClipInSelection)
    {
        // 別のクリップ（または空白）をクリック → selection をリセット
        extraSelections.clear();
        selectedClip = ref;
    }

    // クリップのクリックで選択範囲（loop range）もクリア。
    // clickedClipInSelection (= 範囲が乗っている選択中クリップの別位置を再クリック) の場合も
    // 解除する。これをしないと「同じ波形の他の場所をクリックしても範囲が消えない」不具合になる。
    // 上半分の Selection ドラッグなら直後の mouseDrag で新しい範囲が即座に再設定される。
    if (ref.valid() && (loopEndTV > loopStartTV + 0.001))
    {
        if (onSetSelectionRange) onSetSelectionRange(0.0, 0.0);
        selectionFocusTrackIdx    = -1;
        selectionFocusLaneIdx     = -1;
        selectionFocusTrackEndIdx = -1;
        selectionFocusLaneEndIdx  = -1;
    }
    notifySelectionChanged();  // 選択クリップ確定 → ヘッダの採用ボタン活性を更新
    if (!ref.valid()) { repaint(); return; }

    crossfadeNeighbor = nullptr;
    draggedGainPointIdx = -1;
    dragMode          = getDragMode(ref, e.x, e.y);

    if (dragMode == DragMode::StretchLeft || dragMode == DragMode::StretchRight)
    {
        beginClipStretch(ref, dragMode == DragMode::StretchLeft);
        dragMode = DragMode::None;
        return;
    }

    // 範囲選択ドラッグはクリックしたクリップの (track, lane) をフォーカス対象に
    if (dragMode == DragMode::Selection)
    {
        selectionFocusTrackIdx    = ref.trackIdx;
        selectionFocusLaneIdx     = ref.laneIdx;
        selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
        selectionFocusLaneEndIdx  = -1;
        // 再生バー追従: ドラッグ開始位置にシーク (Cmd 押下中はスナップを一時解除)
        if (appSettings.playheadFollowsSelection && onSeek)
            onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
    }
    // クリップを単純にクリック（Move/Selection以外の通常選択）した場合も、
    // 設定が ON なら再生バーをクリップ先頭に移動
    else if (appSettings.playheadFollowsSelection && onSeek
             && ref.valid() && dragMode == DragMode::Move)
    {
        onSeek(ref.clip->getStartPosition());
    }
    clipOrigStart     = ref.clip->getStartPosition();
    clipOrigEnd       = ref.clip->getEndPosition();
    origFadeIn        = ref.clip->getFadeInSecs();
    origFadeOut       = ref.clip->getFadeOutSecs();
    origFileOffset    = ref.clip->getFileOffset();
    origClipGain      = ref.clip->getGain();

    // Move / Resize ドラッグ開始時、対象クリップを lane の末尾へ移動して描画順を上に。
    // (ドラッグ中も他クリップの上に表示される)
    if ((dragMode == DragMode::Move
         || dragMode == DragMode::ResizeLeft
         || dragMode == DragMode::ResizeRight)
        && ref.lane && ref.clip)
    {
        auto moveClipToBack = [](Lane* lane, AudioClip* clip)
        {
            if (lane == nullptr || clip == nullptr) return;
            auto& clips = lane->clips;
            for (auto it = clips.begin(); it != clips.end(); ++it)
            {
                if (it->get() == clip)
                {
                    auto ptr = std::move(*it);
                    clips.erase(it);
                    clips.push_back(std::move(ptr));
                    return;
                }
            }
        };
        // 動かさずに離した時 (クリックで選んだだけ) は元の並びへ戻す。並びは重なった部分で
        // どちらの音が聞こえるかを決めるので、選択だけで変わってはいけない
        preDragOrder.clear();
        auto rememberOrder = [this](Lane* lane)
        {
            if (lane == nullptr) return;
            for (auto& po : preDragOrder) if (po.first == lane) return;
            std::vector<AudioClip*> order;
            for (auto& cp : lane->clips) order.push_back(cp.get());
            preDragOrder.push_back({ lane, std::move(order) });
        };
        rememberOrder(ref.lane);
        for (auto& r : extraSelections) rememberOrder(r.lane);
        moveClipToBack(ref.lane, ref.clip);
        for (auto& r : extraSelections) moveClipToBack(r.lane, r.clip);
    }

    // GainPoint モード: 既存ポイントクリック or ライン上の新規追加
    if (dragMode == DragMode::GainPoint)
    {
        const double bps_ = bpm / 60.0;
        auto& pts = ref.clip->getGainPointsRW();

        // クリップ座標
        auto area2     = getContentArea();
        int trackTop2  = area2.getY() + trackManager.getTrackY(ref.trackIdx) - scrollY;
        int lTop2      = trackTop2 + (ref.laneIdx == 0 ? 0
                          : ref.track->getMainHeight() + (ref.laneIdx - 1) * ref.track->getLaneHeight());
        int lH2        = ref.laneIdx == 0
                          ? juce::jmin(ref.track->getMainHeight(), ref.track->getTotalHeight())
                          : ref.track->getLaneHeight();
        int clipTopY2  = lTop2 + 1;
        int clipBotY2  = lTop2 + lH2 - 2;
        int clipMidY2  = (clipTopY2 + clipBotY2) / 2;
        int halfH2     = (clipBotY2 - clipTopY2) / 2;
        int cx2        = (int)(ref.clip->getStartPosition() * bps_ * pixelsPerBeat - scrollX);

        // 既存ポイントヒット
        auto dbToNormY = [](float dB) -> float {
            if (dB >= 0.0f) return juce::jlimit(0.0f, 1.0f, dB / 12.0f);
            return juce::jlimit(-1.0f, 0.0f, dB / 60.0f);
        };
        const float baseDB = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
        int hitIndex = -1;
        for (size_t i = 0; i < pts.size(); ++i)
        {
            int px = cx2 + (int)(pts[i].time * bps_ * pixelsPerBeat);
            int py = clipMidY2 - (int)(dbToNormY(baseDB + pts[i].dB) * halfH2);
            if (std::abs(e.x - px) <= kHandleHitPx && std::abs(e.y - py) <= kHandleHitPx) { hitIndex = (int)i; break; }
        }

        // Option+クリック = 削除
        if (hitIndex >= 0 && e.mods.isAltDown())
        {
            // Undo 用に状態保存
            preDragStates.clear();
            EditActions::ClipState s; s.capture(ref.clip);
            preDragStates.push_back(s);
            pts.erase(pts.begin() + hitIndex);
            // すぐに Undo アクション作成
            if (undoManager)
            {
                std::vector<EditActions::ClipState> newStates;
                EditActions::ClipState ns; ns.capture(ref.clip);
                newStates.push_back(ns);
                undoManager->beginNewTransaction();
                undoManager->perform(new EditActions::ClipsPropertyAction(
                    std::move(preDragStates), std::move(newStates), editChangeCb, clipResolver()));
            }
            preDragStates.clear();
            dragMode = DragMode::None;
            repaint();
            return;
        }

        if (hitIndex >= 0)
        {
            // 既存ポイントをドラッグ
            draggedGainPointIdx = hitIndex;
        }
        else
        {
            // ライン上クリック → 新規ポイント追加（既存エンベロープのdBを維持）
            // Undo 用に追加前の状態を記録 (削除と同じ作法。これが無いと追加だけ Undo できない)
            preDragStates.clear();
            EditActions::ClipState s; s.capture(ref.clip);
            preDragStates.push_back(s);

            double timeInClip = juce::jlimit(0.0, ref.clip->getDuration(),
                                              dragStartSecs - ref.clip->getStartPosition());
            // 現在のラインの上に置く（クリックYは無視）。ポイントの値はクリップゲインに掛かる
            // 増減なので、最初の 1 点は 0 dB = 足しただけでは音量が変わらない
            const float dB = ref.clip->getEnvelopeDBAt(timeInClip);
            size_t insertAt = 0;
            while (insertAt < pts.size() && pts[insertAt].time < timeInClip) ++insertAt;
            pts.insert(pts.begin() + insertAt, GainPoint { timeInClip, dB });
            if (undoManager)
            {
                std::vector<EditActions::ClipState> newStates;
                EditActions::ClipState ns; ns.capture(ref.clip);
                newStates.push_back(ns);
                undoManager->beginNewTransaction();
                undoManager->perform(new EditActions::ClipsPropertyAction(
                    std::move(preDragStates), std::move(newStates), editChangeCb, clipResolver()));
            }
            preDragStates.clear();
            // ドラッグせず、追加だけ。再クリックで掴んで調整する流れ
            draggedGainPointIdx = -1;
            dragMode            = DragMode::None;
            // GAIN 編集中のポイント追加はここで完結させる。後段の分割 (Alt+クリック) へ
            // 抜けると「ポイント追加と同時にクリップ分割」が起きてしまうため return する。
            repaint();
            return;
        }
    }

    // Undo 用に編集対象クリップの状態を記録（Selection は記録不要）
    preDragStates.clear();
    extraOrigStarts.clear();
    if (dragMode != DragMode::None && dragMode != DragMode::CrossfadeRight
        && dragMode != DragMode::Selection)
    {
        EditActions::ClipState s;
        s.capture(ref.clip);
        preDragStates.push_back(s);

        // Move モードで複数選択がある場合、追加クリップの状態も記録
        if (dragMode == DragMode::Move)
        {
            for (auto& er : extraSelections)
            {
                EditActions::ClipState es; es.capture(er.clip);
                preDragStates.push_back(es);
                extraOrigStarts.push_back(er.clip->getStartPosition());
            }
        }
    }

    // Alt+Click (Mac は Option) = クリップ分割
    if (e.mods.isAltDown() && ref.valid())
    {
        double splitSecs = dragStartSecs;
        double cs = ref.clip->getStartPosition();
        double ce = ref.clip->getEndPosition();

        if (splitSecs > cs + 0.01 && splitSecs < ce - 0.01)
        {
            auto& fmt   = ref.track->getFormatManager();
            auto& cache = ref.track->getThumbnailCache();

            if (undoManager)
            {
                undoManager->beginNewTransaction();
                // editBeforeChangeCb (= audioEngine.clearPlayback) を渡す。これを渡さないと
                // 再生中に Alt+Click 分割を Undo した際、left/right 破棄と invalidatePlayback の
                // 間にオーディオスレッドが破棄済み AudioClip を読む UAF の窓が開く。
                undoManager->perform(new EditActions::ClipSplitAction(
                    ref.lane, ref.clip, splitSecs, fmt, cache, editChangeCb, editBeforeChangeCb));
            }
            else
            {
                auto* left = ref.lane->addClip(ref.clip->getFile(), cs,
                                                splitSecs - cs, fmt, cache);
                if (left) { left->setFileOffset(ref.clip->getFileOffset()); left->setStretch(ref.clip->getStretch()); left->setAra(ref.clip->getAra()); }
                auto* right = ref.lane->addClip(ref.clip->getFile(), splitSecs,
                                                 ce - splitSecs, fmt, cache);
                if (right) { right->setFileOffset(ref.clip->getFileOffset() + (splitSecs - cs)); right->setStretch(ref.clip->getStretch()); right->setAra(ref.clip->getAra()); }
                auto& clips = ref.lane->clips;
                clips.erase(std::remove_if(clips.begin(), clips.end(),
                    [&](const auto& c){ return c.get() == ref.clip; }), clips.end());
            }

            selectedClip.clear();
        }
        // Alt はカット専用モード。分割できない位置 (クリップ端付近など) でも、getDragMode が
        // 返した Resize/Move が dragMode に残っていると後続の mouseDrag が誤ってリサイズ/移動して
        // しまうため、分割の成否に関わらず必ず dragMode を無効化してから抜ける。
        preDragStates.clear();
        dragMode = DragMode::None;
        repaint();
        return;
    }

    repaint();
}

void TimelineView::mouseDrag(const juce::MouseEvent& e)
{
    if (stretchActive)
    {
        updateClipStretch(e);
        return;
    }

    if (swipeActive)
    {
        swipeCurX   = e.x;
        swipeNoSnap = e.mods.isCommandDown();
        const double raw = juce::jmax(0.0, xToPosition(e.x));
        swipeCurSecs = swipeNoSnap ? raw : snapTime(raw);
        repaint();
        return;
    }

    // ── MIDI クリップ 左右リサイズ (GRID 単位) ──
    if (resizingMidiClip != nullptr)
    {
        // Cmd (Mac)/Ctrl 押下中はスナップを一時解除して微調整 (音声リサイズと同じ操作感)。
        const bool noSnap = e.mods.isCommandDown();
        const double unit = gridUnitSecs();   // GRID Off でも 1 拍 (gridUnitSecs が floor する)
        const double t    = juce::jmax(0.0, xToPosition(e.x));
        const double minSize = noSnap ? 0.01 : unit;  // Cmd 微調整中だけ最低尺を 10ms へ下げる
        if (isClickJitter(e))   // クリックの手ぶれでは変えない
        {
            resizingMidiClip->setStartPosition(midiResizeOrigStart);
            resizingMidiClip->setDuration(midiResizeOrigEnd - midiResizeOrigStart);
            resizingMidiClip->getSequence() = midiResizeOrigSeq;
            repaint();
            return;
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
        return;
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
        return;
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
        return;
    }

    // ラバーバンド範囲選択
    if (rubberBandActive)
    {
        rubberBandEnd = { e.x, e.y };
        // 範囲内のクリップを選択
        clearAllSelections();
        const double bps_ = bpm / 60.0;
        int x1 = juce::jmin(rubberBandStart.x, rubberBandEnd.x);
        int x2 = juce::jmax(rubberBandStart.x, rubberBandEnd.x);
        int y1 = juce::jmin(rubberBandStart.y, rubberBandEnd.y);
        int y2 = juce::jmax(rubberBandStart.y, rubberBandEnd.y);

        bool primarySet = false;
        auto area2 = getContentArea();
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* track = trackManager.getTrack(ti);
            int trackTop2 = area2.getY() + trackManager.getTrackY(ti) - scrollY;
            int trackH    = track->getTotalHeight();
            if (trackTop2 + trackH < y1 || trackTop2 > y2) continue;

            int laneCount = track->getLaneCount();
            int visible   = track->isLanesCollapsed() ? 1 : laneCount;
            for (int li = 0; li < visible; ++li)
            {
                int lTop2 = trackTop2 + (li == 0 ? 0
                            : track->getMainHeight() + (li - 1) * track->getLaneHeight());
                int lH2 = track->isLanesCollapsed() ? trackH
                         : (li == 0 ? juce::jmin(track->getMainHeight(), trackH)
                                    : track->getLaneHeight());
                if (lTop2 + lH2 < y1 || lTop2 > y2) continue;
                auto* lane = track->getLane(li);
                if (!lane) continue;
                for (auto& cPtr : lane->clips)
                {
                    auto* c = cPtr.get();
                    int cx_ = (int)(c->getStartPosition() * bps_ * pixelsPerBeat - scrollX);
                    int cw_ = juce::jmax(4, (int)(c->getDuration() * bps_ * pixelsPerBeat));
                    if (cx_ + cw_ < x1 || cx_ > x2) continue;
                    ClipRef ref;
                    ref.track = track; ref.lane = lane; ref.clip = c;
                    ref.trackIdx = ti; ref.laneIdx = li;
                    if (!primarySet) { selectedClip = ref; primarySet = true; }
                    else extraSelections.push_back(ref);
                }
            }
        }
        repaint();
        notifySelectionChanged();  // ラバーバンド選択確定 → 採用ボタン活性を更新
        return;
    }

    if (dragMode == DragMode::None) return;
    // Selection ドラッグはクリップ未選択でも空エリアから行えるよう除外
    if (dragMode != DragMode::Selection
        && !selectedClip.valid() && !selectedCrossfade.valid() && !crossfadeNeighbor)
        return;

    const double bps    = bpm / 60.0;
    const double curSec = (e.x + scrollX) / (bps * pixelsPerBeat);
    const double delta  = curSec - dragStartSecs;

    // リサイズ端のスナップ: GRID 設定に従う (snapTime は GRID Off なら恒等)。Cmd (Mac)/Ctrl
    // 押下中は一時的にスナップを外して微調整できるようにする。
    const bool resizeNoSnap = e.mods.isCommandDown();
    auto snapEdge = [this, resizeNoSnap](double t){ return resizeNoSnap ? t : snapTime(t); };
    // クリックの手ぶれ (数 px 未満の横の動き) では時刻を動かさない。動かすと、グリッドから外れて
    // 録音されたクリップが、クリックで選んだだけでグリッドへ吸着して音がずれる
    const bool jitter = isClickJitter(e);
    // 左端を動かしたクリップの音量カーブを、音に対して動かさない (ドラッグ前の形から毎回作る)
    auto keepEnvelope = [this](AudioClip* c, double shift)
    {
        for (auto& st : preDragStates)
            if (st.clip == c && ! st.gainPoints.empty())
                c->getGainPointsRW() = AudioClip::trimmedEnvelope(st.gainPoints, shift);
    };

    switch (dragMode)
    {
        case DragMode::Move:
        {
            // Cmd (Mac) / Ctrl 押下中は左右（時間）を固定し、トラック間の上下移動だけを許す。
            // 別トラックへ「同じ位置のまま」移し替えたいときのため。
            const bool lockHorizontal = e.mods.isCommandDown() || jitter;
            // プライマリの新しい位置（snap適用）
            double newStart = clipOrigStart;
            if (! lockHorizontal)
            {
                newStart = juce::jmax(0.0, clipOrigStart + delta);
                newStart = snapTime(newStart);
            }
            double effectiveDelta = newStart - clipOrigStart;
            // 複数選択はそろって動かす: 左へは「いちばん左のクリップが曲頭に着くまで」に抑える
            // (1 つずつ 0 で止めると、主クリップより左のクリップが曲頭で重なって間隔が崩れていた)
            {
                double minOrig = clipOrigStart;
                for (size_t i = 0; i < extraSelections.size() && i < extraOrigStarts.size(); ++i)
                    minOrig = juce::jmin(minOrig, extraOrigStarts[i]);
                if (effectiveDelta < -minOrig)
                {
                    effectiveDelta = -minOrig;
                    newStart = clipOrigStart + effectiveDelta;
                }
            }
            selectedClip.clip->setStartPosition(newStart);
            for (size_t i = 0; i < extraSelections.size() && i < extraOrigStarts.size(); ++i)
            {
                double newPos = juce::jmax(0.0, extraOrigStarts[i] + effectiveDelta);
                extraSelections[i].clip->setStartPosition(newPos);
            }

            // 縦方向のホバー先トラック/レーンを判定
            auto area2 = getContentArea();
            dragHoverTrackIdx = -1;
            dragHoverLaneIdx  = 0;
            for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
            {
                auto* track = trackManager.getTrack(ti);
                int trackTop2 = area2.getY() + trackManager.getTrackY(ti) - scrollY;
                int trackH    = track->getTotalHeight();
                if (e.y >= trackTop2 && e.y < trackTop2 + trackH)
                {
                    dragHoverTrackIdx = ti;
                    int laneCount = track->getLaneCount();
                    bool collapsed = track->isLanesCollapsed();
                    int visible = collapsed ? 1 : laneCount;
                    for (int li = 0; li < visible; ++li)
                    {
                        int lTop2 = trackTop2 + (li == 0 ? 0
                                    : track->getMainHeight() + (li - 1) * track->getLaneHeight());
                        int lH2 = collapsed ? trackH
                                  : (li == 0 ? juce::jmin(track->getMainHeight(), trackH)
                                             : track->getLaneHeight());
                        if (e.y >= lTop2 && e.y < lTop2 + lH2)
                        { dragHoverLaneIdx = li; break; }
                    }
                    break;
                }
            }
            break;
        }
        case DragMode::FadeIn:
        {
            const double fadeLen = juce::jmax(0.0, origFadeIn + (jitter ? 0.0 : delta));
            selectedClip.clip->setFadeInSecs(fadeLen);
            break;
        }
        case DragMode::FadeOut:
        {
            const double fadeLen = juce::jmax(0.0, origFadeOut - (jitter ? 0.0 : delta));
            selectedClip.clip->setFadeOutSecs(fadeLen);
            break;
        }
        case DragMode::ResizeLeft:
        {
            // 左端ドラッグ：開始位置を動かし右端は固定。開始位置を GRID にスナップ (Cmd で一時解除)。
            // fileOffset が 0 未満にならないよう、引き伸ばし上限を制限
            // タイムラインの 0 秒より前にも出さない (移動やクロスフェードの左端と同じ)
            double minStart = juce::jmin(juce::jmax(0.0, clipOrigStart - origFileOffset),
                                         clipOrigEnd - 0.05);
            double newStart = jitter ? clipOrigStart
                                     : juce::jlimit(minStart, clipOrigEnd - 0.05, snapEdge(clipOrigStart + delta));
            double newFO    = origFileOffset + (newStart - clipOrigStart);
            double newDur   = clipOrigEnd - newStart;
            selectedClip.clip->setStartPosition(newStart);
            selectedClip.clip->setFileOffset(juce::jmax(0.0, newFO));
            selectedClip.clip->setDuration(newDur);
            keepEnvelope(selectedClip.clip, newStart - clipOrigStart);
            break;
        }
        case DragMode::ResizeRight:
        {
            // 右端ドラッグ：終了位置を GRID にスナップ (Cmd で一時解除)、尺をファイル長で制限。
            double fileLen = selectedClip.clip->getThumbnail().getTotalLength();
            double maxDur  = (fileLen > 0.0)
                             ? fileLen - selectedClip.clip->getFileOffset()
                             : clipOrigEnd - clipOrigStart;
            maxDur = juce::jmax(0.05, maxDur);  // jlimit の下限 0.05 を下回らないよう保証 (下限>上限の反転防止)
            double newEnd  = snapEdge(clipOrigEnd + delta);
            double newDur  = jitter ? clipOrigEnd - clipOrigStart
                                    : juce::jlimit(0.05, maxDur, newEnd - clipOrigStart);
            selectedClip.clip->setDuration(newDur);
            break;
        }
        case DragMode::CrossfadeRight:
        {
            if (crossfadeNeighbor)
            {
                AudioClip* cb = selectedCrossfade.valid() ? selectedCrossfade.clipB
                                : (selectedClip.valid() ? selectedClip.clip : nullptr);
                if (!cb) break;
                // 左クリップは音声ファイルの終わりより先へは伸ばさない (右端リサイズと同じ制限。
                // 超えると音の無い区間がフェードアウトの対象になる)
                const double fileLen = crossfadeNeighbor->getThumbnail().getTotalLength();
                const double fileEnd = (fileLen > 0.0)
                    ? crossfadeNeighbor->getStartPosition() + fileLen - crossfadeNeighbor->getFileOffset()
                    : juce::jmax(clipOrigEnd, crossfadeNeighbor->getEndPosition());
                const double lo = crossfadeNeighbor->getStartPosition() + 0.05;
                const double hi = juce::jmax(lo, juce::jmin(cb->getEndPosition() - 0.01, fileEnd));
                double newEnd = juce::jlimit(lo, hi, clipOrigEnd + delta);
                crossfadeNeighbor->setDuration(newEnd - crossfadeNeighbor->getStartPosition());
                const double newOverlap = newEnd - cb->getStartPosition();
                if (newOverlap > 0.001)
                {
                    // 両クリップ長の半分でクランプしてから同値を入れる (#M1)。個別 setter の
                    // duration*0.5 クランプで左右非対称になり、描画 (対称な X) と実音 (レベル
                    // ディップ) がずれるのを防ぐ。
                    const double xf = juce::jmin(newOverlap,
                                                 crossfadeNeighbor->getDuration() * 0.5,
                                                 cb->getDuration() * 0.5);
                    crossfadeNeighbor->setFadeOutSecs(xf);
                    cb->setFadeInSecs(xf);
                }
                else
                {
                    // overlap が無くなった → クロスフェードを完全に解除
                    crossfadeNeighbor->setFadeOutSecs(0.0);
                    cb->setFadeInSecs(0.0);
                }
            }
            break;
        }
        case DragMode::CrossfadeLeft:
        {
            if (selectedCrossfade.valid())
            {
                auto* clipB = selectedCrossfade.clipB;
                if (clipB)
                {
                    const double minNewStart = juce::jmax(0.0, clipOrigStart - origFileOffset);
                    const double maxNewStart = clipBOrigEnd - 0.05;
                    const double newStart    = juce::jlimit(minNewStart, maxNewStart,
                                                            clipOrigStart + delta);
                    const double shift       = newStart - clipOrigStart;
                    clipB->setStartPosition(newStart);
                    clipB->setFileOffset(origFileOffset + shift);
                    clipB->setDuration(clipBOrigEnd - newStart);
                    keepEnvelope(clipB, shift);
                    const double newOverlap = clipOrigEnd - newStart;
                    if (newOverlap > 0.001)
                    {
                        // 両クリップ長の半分でクランプしてから同値を入れる (#M1、左右対称)
                        const double halfA = crossfadeNeighbor ? crossfadeNeighbor->getDuration() * 0.5
                                                               : newOverlap;
                        const double xf = juce::jmin(newOverlap, clipB->getDuration() * 0.5, halfA);
                        clipB->setFadeInSecs(xf);
                        if (crossfadeNeighbor)
                            crossfadeNeighbor->setFadeOutSecs(xf);
                    }
                    else
                    {
                        clipB->setFadeInSecs(0.0);
                        if (crossfadeNeighbor)
                            crossfadeNeighbor->setFadeOutSecs(0.0);
                    }
                }
            }
            break;
        }
        case DragMode::Gain:
        {
            // 縦ドラッグでクリップゲインを調整（4px = 1dB、上=大）
            double deltaY  = e.getDistanceFromDragStartY();
            float  origDB  = juce::Decibels::gainToDecibels(origClipGain, -60.0f);
            float  newDB   = juce::jlimit(-60.0f, 12.0f, origDB - (float)(deltaY * 0.25));
            float  newGain = juce::Decibels::decibelsToGain(newDB, -60.0f);
            selectedClip.clip->setGain(newGain);
            break;
        }
        case DragMode::Selection:
        {
            // クリップ上半分のドラッグで選択範囲（ループ範囲）を更新。
            // Cmd (Mac)/Ctrl 押下中はグリッドスナップを一時解除して自由位置で選択
            // (リサイズと同じ操作感。ドラッグ途中の押下/解放にも追従する)
            const bool noSnap = e.mods.isCommandDown();
            double t1 = dragStartSecs;
            double t2 = curSec;
            if (t1 > t2) std::swap(t1, t2);
            if (!noSnap)
            {
                t1 = snapTime(t1);
                t2 = snapTime(t2);
            }

            // 縦方向: ドラッグ先の行 (トラック, 可視レーン) までスパンを広げる
            // (複数トラック / 複数テイクレーンまたぎ選択)。アンカー (フォーカス) は
            // mouseDown の行のまま、もう一端だけを更新する。Lane 0 で止めれば
            // テイクレーンは含まれない。トラック域の外は端の行へクランプ。
            if (selectionFocusTrackIdx >= 0)
            {
                auto area = getContentArea();
                int  relY = e.y - area.getY() + scrollY;
                int  endT = -1, endL = -1;
                if (laneRowAtY(relY, endT, endL))
                {
                    if (endT == selectionFocusTrackIdx
                        && endL == juce::jmax(0, selectionFocusLaneIdx))
                    {
                        selectionFocusTrackEndIdx = -1;   // アンカー行に戻った = 単一行
                        selectionFocusLaneEndIdx  = -1;
                    }
                    else
                    {
                        selectionFocusTrackEndIdx = endT;
                        selectionFocusLaneEndIdx  = endL;
                    }
                }
            }

            if (onSetSelectionRange) onSetSelectionRange(t1, t2);
            break;
        }
        case DragMode::GainPoint:
        {
            if (!selectedClip.valid() || draggedGainPointIdx < 0) break;
            auto& pts = selectedClip.clip->getGainPointsRW();
            if (draggedGainPointIdx >= (int)pts.size()) break;

            // 現在マウス位置 → クリップ内時刻 / dB
            double timeInClip = juce::jlimit(0.0, selectedClip.clip->getDuration(),
                                              curSec - selectedClip.clip->getStartPosition());
            // Y → dB
            auto area2     = getContentArea();
            int trackTop2  = area2.getY() + trackManager.getTrackY(selectedClip.trackIdx) - scrollY;
            int lTop2      = trackTop2 + (selectedClip.laneIdx == 0 ? 0
                              : selectedClip.track->getMainHeight()
                              + (selectedClip.laneIdx - 1) * selectedClip.track->getLaneHeight());
            int lH2        = selectedClip.laneIdx == 0
                              ? juce::jmin(selectedClip.track->getMainHeight(),
                                            selectedClip.track->getTotalHeight())
                              : selectedClip.track->getLaneHeight();
            int clipMidY2  = lTop2 + lH2 / 2;
            int halfH2     = (lH2 - 4) / 2;
            // 縦マッピング: 上=norm+1(+12dB)、中央=0(0dB)、下=norm-1(-60dB)
            float norm = juce::jlimit(-1.0f, 1.0f,
                                       -(float)(e.y - clipMidY2) / juce::jmax(1, halfH2));
            float dB = (norm >= 0.0f) ? (norm * 12.0f) : (norm * 60.0f);

            pts[draggedGainPointIdx].time = timeInClip;
            // 線は「クリップゲイン + ポイント」の高さで描いているので、ポイントにはその差を入れる
            pts[draggedGainPointIdx].dB   = juce::jlimit(-60.0f, 60.0f,
                dB - juce::Decibels::gainToDecibels(selectedClip.clip->getGain(), -60.0f));

            // 時間順を維持: 隣接ポイントとの順序が崩れたら入れ替え
            while (draggedGainPointIdx > 0
                   && pts[draggedGainPointIdx].time < pts[draggedGainPointIdx - 1].time)
            {
                std::swap(pts[draggedGainPointIdx], pts[draggedGainPointIdx - 1]);
                --draggedGainPointIdx;
            }
            while (draggedGainPointIdx < (int)pts.size() - 1
                   && pts[draggedGainPointIdx].time > pts[draggedGainPointIdx + 1].time)
            {
                std::swap(pts[draggedGainPointIdx], pts[draggedGainPointIdx + 1]);
                ++draggedGainPointIdx;
            }
            break;
        }
        case DragMode::CrossfadeCenter:
        {
            if (!crossfadeNeighbor) break;

            AudioClip* clipB = selectedCrossfade.valid()
                               ? selectedCrossfade.clipB
                               : (selectedClip.valid() ? selectedClip.clip : nullptr);

            if (selectedCrossfade.valid() && clipB)
            {
                // ── 選択状態: オーバーラップ幅を保ったまま両クリップを同量シフト ──
                // clip B の右端は固定したまま start と fileOffset と duration を調整

                // clip A のファイル実尺から右移動上限
                double fileLen    = crossfadeNeighbor->getThumbnail().getTotalLength();
                double maxByFileA = (fileLen > 0.0)
                                    ? crossfadeNeighbor->getStartPosition()
                                      + fileLen - crossfadeNeighbor->getFileOffset()
                                    : 1e9;
                // clip B の右端を固定するため、newBStart < clipBOrigEnd - 0.05
                double maxByClipB = clipBOrigEnd - 0.05 - clipOrigStart;

                // 左移動下限: clip B の fileOffset / start が負にならない
                // clip A も最低 0.05 秒は残す (左へ動かし過ぎて A の長さが 0 になるのを防ぐ)
                double minDelta = juce::jmax(juce::jmax(-origFileOffset, -clipOrigStart),
                                             crossfadeNeighbor->getStartPosition() + 0.05 - clipOrigEnd);
                double maxDelta = juce::jmin(maxByFileA - clipOrigEnd, maxByClipB);
                if (maxDelta < minDelta) maxDelta = minDelta;

                double clampedDelta = juce::jlimit(minDelta, maxDelta, delta);

                // clip A の終端を移動
                crossfadeNeighbor->setDuration(
                    clipOrigEnd + clampedDelta - crossfadeNeighbor->getStartPosition());

                // clip B: start + fileOffset + duration を更新して右端を維持
                double newBStart    = clipOrigStart + clampedDelta;
                double newFO        = origFileOffset + clampedDelta;
                double newBDuration = clipBOrigEnd - newBStart;
                if (newBStart >= 0.0 && newFO >= 0.0 && newBDuration > 0.05)
                {
                    clipB->setStartPosition(newBStart);
                    clipB->setFileOffset(newFO);
                    clipB->setDuration(newBDuration);  // 右端固定
                    keepEnvelope(clipB, clampedDelta);
                }
            }
            else
            {
                // ── 非選択（ハンドルドラッグ）: clip A の終端のみ調整 ──
                double fileLen   = crossfadeNeighbor->getThumbnail().getTotalLength();
                double maxByFile = (fileLen > 0.0)
                                   ? crossfadeNeighbor->getStartPosition()
                                     + fileLen - crossfadeNeighbor->getFileOffset()
                                   : 1e9;
                double maxByClipB = clipB ? clipB->getEndPosition() - 0.01 : 1e9;
                double newAEnd = juce::jlimit(
                    crossfadeNeighbor->getStartPosition() + 0.05,
                    juce::jmin(maxByFile, maxByClipB),
                    clipOrigEnd + delta);
                crossfadeNeighbor->setDuration(newAEnd - crossfadeNeighbor->getStartPosition());
            }
            break;
        }
        default: break;
    }
    repaint();
}

void TimelineView::mouseUp(const juce::MouseEvent& e)
{
    if (swipeActive)
    {
        finishSwipeComp();
        return;
    }

    if (stretchActive)
    {
        finishClipStretch();
        return;
    }

    // MIDI クリップ リサイズ終了 (start/duration の変化を Undo 対応で記録)
    if (resizingMidiClip != nullptr)
    {
        auto* clip = resizingMidiClip;
        resizingMidiClip = nullptr;
        const double oldStart = midiResizeOrigStart;
        const double oldDur   = midiResizeOrigEnd - midiResizeOrigStart;
        const double newStart = clip->getStartPosition();
        const double newDur   = clip->getDuration();
        if (undoManager && (newStart != oldStart || newDur != oldDur))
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
        return;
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
        return;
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
        return;
    }

    // ラバーバンド終了
    if (rubberBandActive)
    {
        rubberBandActive = false;
        repaint();
        return;
    }

    // Move ドラッグ完了時: マウスのY位置から別トラック/レーンへ移動するか判定
    if (dragMode == DragMode::Move && selectedClip.valid())
    {
        auto area2 = getContentArea();
        const int mouseY = e.y;
        Track* destTrack = nullptr;
        Lane*  destLane  = nullptr;
        int    destLaneIdx = 0, destTrackIdx = -1;

        // 移動するクリップのパラメータを取得する共通ヘルパ。端のフェードがソースレーンでの
        // クロスフェード由来 (= その端に別クリップが重なっていた) なら、移動先には相手が
        // いない/別の相手なので「元の巨大フェード」を持ち込まず小さな既定値に戻す
        // (コピー/複製と同じ作法)。別トラック移動と新規トラック移動の双方で使う。
        auto buildMovedClipParams = [](AudioClip* clip, Lane* srcLane)
        {
            EditActions::ClipParams p;
            p.file       = clip->getFile();
            p.startPos   = clip->getStartPosition();
            p.duration   = clip->getDuration();
            p.fileOffset = clip->getFileOffset();
            auto edgeOverlapsNeighbor = [](Lane* lane, AudioClip* self, double edgeTime)
            {
                if (!lane) return false;
                for (auto& cp : lane->clips)
                {
                    auto* o = cp.get();
                    if (o == self) continue;
                    if (o->getStartPosition() < edgeTime - 0.001
                        && o->getEndPosition() > edgeTime + 0.001)
                        return true;
                }
                return false;
            };
            const double minEdgeFade = juce::jmin(0.010, clip->getDuration() * 0.5);
            p.fadeIn  = edgeOverlapsNeighbor(srcLane, clip, clip->getStartPosition())
                            ? minEdgeFade : clip->getFadeInSecs();
            p.fadeOut = edgeOverlapsNeighbor(srcLane, clip, clip->getEndPosition())
                            ? minEdgeFade : clip->getFadeOutSecs();
            p.gain    = clip->getGain();
            p.name    = clip->getName();
            p.colour  = clip->getColour();
            p.customColour = clip->hasCustomColour();   // トラック色追従なら追従のまま移す
            p.stretch = clip->getStretch();
            p.ara = clip->getAra();
            p.copyCurvesFrom(*clip);
            return p;
        };

        // クリップを「ドラッグ前の位置」へ巻き戻してから移動用パラメータを取得するヘルパ。
        // これで 2 点を正す:
        //  (1) フェードのリセット判定 (buildMovedClipParams の edgeOverlapsNeighbor) を
        //      ドラッグ後の一時的な重なりではなく「元の隣接関係」で行う (本物のフェードを
        //      ドラッグ中の通過で誤って 10ms に消さない)。
        //  (2) 元クリップを ClipDelete の前に元位置へ戻すので、undo が元クリップを元の位置へ
        //      正しく戻す (ドラッグ後の位置に戻して既存波形へ上乗せされる不具合を防ぐ)。
        // 返す startPos はドロップ位置 (= 移動先での配置位置) を尊重する。
        auto rewindAndBuildParams = [&](AudioClip* clip, Lane* clipLane)
        {
            const double droppedStart = clip->getStartPosition();   // ドラッグ後 = ドロップ位置
            for (auto& s : preDragStates)
                if (s.clip == clip) { s.restore(); break; }         // 元位置へ巻き戻す
            EditActions::ClipParams pp = buildMovedClipParams(clip, clipLane);  // 元位置基準
            pp.startPos = droppedStart;                             // 配置はドロップ位置
            return pp;
        };

        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* track = trackManager.getTrack(ti);
            int trackTop2 = area2.getY() + trackManager.getTrackY(ti) - scrollY;
            int trackH    = track->getTotalHeight();
            // フォルダ/アプリケーション/MIDI/CLICK トラック行へは波形クリップを置けない (音が鳴らない)。
            // 非表示行 (高さ 0) は範囲に入らないので自然にスキップされる。
            if (! canHoldAudioClips(track)) continue;
            if (mouseY >= trackTop2 && mouseY < trackTop2 + trackH)
            {
                destTrack    = track;
                destTrackIdx = ti;
                int laneCount = track->getLaneCount();
                bool collapsed = track->isLanesCollapsed();
                int visible = collapsed ? 1 : laneCount;
                for (int li = 0; li < visible; ++li)
                {
                    int lTop2 = trackTop2 + (li == 0 ? 0
                                : track->getMainHeight() + (li - 1) * track->getLaneHeight());
                    int lH2 = collapsed ? trackH
                              : (li == 0 ? juce::jmin(track->getMainHeight(), trackH)
                                         : track->getLaneHeight());
                    if (mouseY >= lTop2 && mouseY < lTop2 + lH2)
                    {
                        destLane = track->getLane(li);
                        destLaneIdx = li;
                        break;
                    }
                }
                break;
            }
        }

        // 全トラックより下の空き領域へドロップ → 新規トラックを作ってそこへ移す
        // (単一クリップのみ対象。複数選択ドラッグは従来どおり元の位置へ戻す)。
        // トラック生成 + Undo 配線は MainComponent が担う (onMoveClipToNewTrack)。
        if (!destTrack && selectedClip.valid() && extraSelections.empty()
            && onMoveClipToNewTrack)
        {
            int lastBottom = area2.getY() - scrollY;
            const int tc = trackManager.getTrackCount();
            if (tc > 0)
            {
                const int li = tc - 1;
                lastBottom = area2.getY() + trackManager.getTrackY(li) - scrollY
                             + trackManager.getTrack(li)->getTotalHeight();
            }
            if (mouseY >= lastBottom)
            {
                // 新トラックへはドロップ位置に置き、元クリップは元位置へ巻き戻してから削除させる
                // (rewindAndBuildParams が両方を担う)。これで undo は元の位置へ正しく戻る。
                EditActions::ClipParams p = rewindAndBuildParams(selectedClip.clip,
                                                                 selectedClip.lane);
                const bool stereo = selectedClip.track != nullptr
                                        && selectedClip.track->isStereo();
                onMoveClipToNewTrack(p, stereo, selectedClip.lane, selectedClip.clip);
                dragMode = DragMode::None;
                preDragStates.clear();
                return;
            }
        }

        // 別レーン/トラックへ移動。複数選択は、主クリップと同じだけ上下へずらした行へ全員を移す
        // (旧実装は主クリップだけを移し、残りは横にだけ動いて元に戻す履歴にも入らなかった)。
        // 移せない行 (MIDI やフォルダ、範囲外) に当たるクリップが 1 つでもあれば上下には動かさない
        struct GroupMove { ClipRef ref; Track* track { nullptr }; Lane* lane { nullptr }; EditActions::ClipParams params; };
        std::vector<GroupMove> moves;
        if (destTrack && destLane && destLane != selectedClip.lane)
        {
            const int srcTrackIdx = trackManager.indexOf(selectedClip.track);
            auto resolve = [&](const ClipRef& r) -> GroupMove
            {
                GroupMove g; g.ref = r;
                if (r.lane == selectedClip.lane) { g.track = destTrack; g.lane = destLane; return g; }
                const int from = trackManager.indexOf(r.track);
                const int ti   = from + (destTrackIdx - srcTrackIdx);
                const int li   = destTrackIdx == srcTrackIdx ? r.laneIdx + (destLaneIdx - selectedClip.laneIdx)
                                                             : r.laneIdx;
                if (from < 0 || ti < 0 || ti >= trackManager.getTrackCount()) return g;
                auto* t = trackManager.getTrack(ti);
                if (! canHoldAudioClips(t) || li < 0 || li >= t->getLaneCount()) return g;
                g.track = t; g.lane = t->getLane(li);
                return g;
            };
            moves.push_back(resolve(selectedClip));
            for (auto& r : extraSelections)
                if (r.valid() && r.clip != selectedClip.clip) moves.push_back(resolve(r));
            for (auto& g : moves)
                if (g.lane == nullptr) { moves.clear(); break; }
        }
        if (! moves.empty())
        {
            // 元から削除して移動先に新規作成（Undo は元に戻す ClipDeleteAction + ClipAddAction の組み合わせ）
            if (undoManager) undoManager->beginNewTransaction("Move to Track");

            // 元のレーンでの前後 (重なりでどちらが聞こえるか) を保つため、レーンの並び順で追加する
            auto stackIndex = [](const GroupMove& g)
            {
                for (size_t n = 0; n < g.ref.lane->clips.size(); ++n)
                    if (g.ref.lane->clips[n].get() == g.ref.clip) return (int) n;
                return 0;
            };
            std::stable_sort(moves.begin(), moves.end(),
                             [&](const GroupMove& x, const GroupMove& y) { return stackIndex(x) < stackIndex(y); });

            // 先に全員をドラッグ前の位置へ戻してからパラメータを作る (端のフェードを既定へ戻すかは
            // 元の隣接関係で決める)。これで undo も元クリップを元の位置へ正しく戻す
            std::vector<double> dropped;
            for (auto& g : moves) dropped.push_back(g.ref.clip->getStartPosition());
            for (auto& s : preDragStates) s.restore();
            for (size_t n = 0; n < moves.size(); ++n)
            {
                auto& g = moves[n];
                g.params = buildMovedClipParams(g.ref.clip, g.ref.lane);
                // 重なっている相手も一緒に同じ行へ動くなら、クロスフェードはそのまま持っていく
                const double cs = g.ref.clip->getStartPosition(), ce = g.ref.clip->getEndPosition();
                for (auto& o : moves)
                {
                    if (o.ref.clip == g.ref.clip || o.ref.lane != g.ref.lane) continue;
                    const double os = o.ref.clip->getStartPosition(), oe = o.ref.clip->getEndPosition();
                    if (os < cs - 0.001 && oe > cs + 0.001) g.params.fadeIn  = g.ref.clip->getFadeInSecs();
                    if (os < ce - 0.001 && oe > ce + 0.001) g.params.fadeOut = g.ref.clip->getFadeOutSecs();
                }
                g.params.startPos = dropped[n];
            }

            if (undoManager)
            {
                for (auto& g : moves)
                    undoManager->perform(new EditActions::ClipDeleteAction(g.ref.lane, g.ref.clip, editChangeCb));
                std::vector<std::pair<AudioClip*, GroupMove*>> movedClips;
                for (auto& g : moves)
                {
                    auto* addAction = new EditActions::ClipAddAction(
                        g.lane, g.params, g.track->getFormatManager(), g.track->getThumbnailCache(), editChangeCb);
                    undoManager->perform(addAction);
                    if (auto* c = addAction->getAddedClip()) movedClips.push_back({ c, &g });
                }
                auto isMoved = [&movedClips](AudioClip* c)
                {
                    for (auto& mc : movedClips) if (mc.first == c) return true;
                    return false;
                };
                bool needFront = false;

                // 移動先で既存クリップと重なった場合の整理 (within-lane ドラッグと同じ作法):
                //   ・完全に覆われたクリップは削除 (ClipDeleteAction = インスタンス退避で Undo 可)
                //   ・部分的に重なるクリップはトリムして隣接させる
                //   ・接合部のクロスフェードは最小サイズ kMinCrossfadeSecs に留める (巨大 X を防ぐ)
                //   ・幾何は ClipInsertGeometry::planInsertOverlap、末尾分割は makeSplitTail に一本化
                // すべて同じ "Move to Track" トランザクションに積むので Cmd+Z 1 回で戻る。
                for (auto& mc : movedClips)
                {
                    auto* moved     = mc.first;
                    auto* moveLane  = mc.second->lane;
                    auto* moveTrack = mc.second->track;
                    const double dS = moved->getStartPosition();
                    const double dE = moved->getEndPosition();
                    std::vector<EditActions::ClipState> trimBefore, trimAfter;
                    std::vector<AudioClip*> covered;
                    // 内包クリップを分割した「右側末尾」を後でまとめて makeSplitTail で追加する予約。
                    struct RightPart
                    {
                        EditActions::ClipParams params;
                        FadeCurve               fadeOutCurve { FadeCurve::Linear };
                        bool                    hasCustomColour { false };
                        std::vector<GainPoint>  srcGainPoints;
                        double                  splitLocal { 0.0 };
                        float                   dbAtSplit { 0.0f };
                    };
                    std::vector<RightPart> rightParts;
                    EditActions::ClipState movedBefore; movedBefore.capture(moved);

                    // 幾何 (どう切る / 何 ms 重ねる) は ClipInsertGeometry に一本化。録音は in-place
                    // 変更 + バッチ ClipsPropertyAction (この経路の従来作法) のまま。
                    for (auto& cp : moveLane->clips)
                    {
                        auto* c = cp.get();
                        if (isMoved(c)) continue;   // 一緒に動かしたクリップ同士は切らない
                        using K = ClipInsertGeometry::OverlapKind;
                        const ClipInsertGeometry::Plan plan = ClipInsertGeometry::planInsertOverlap(
                            c->getStartPosition(), c->getEndPosition(), dS, dE,
                            moved->getDuration(), kMinCrossfadeSecs, 0.001);
                        if (plan.kind == K::None) continue;
                        if (plan.kind == K::Covered) { covered.push_back(c); continue; }

                        EditActions::ClipState before; before.capture(c);
                        const bool isSplit = (plan.kind == K::Split);

                        if (plan.kind == K::LeftCut || isSplit)
                        {
                            // 内包なら右側末尾を c のトリム前に控える (moved はこの後最前面へ移すので
                            // 重なり領域で分割片が手前にずれて見えない)。
                            if (isSplit)
                            {
                                RightPart rp;
                                rp.params.file       = c->getFile();
                                rp.params.stretch    = c->getStretch();
                                rp.params.ara    = c->getAra();
                                rp.params.startPos   = plan.rightStart;
                                rp.params.duration   = plan.rightDuration;
                                rp.params.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                                rp.params.fadeIn     = (plan.rightFadeIn > 0.001) ? plan.rightFadeIn
                                                       : juce::jmin(0.010, plan.rightDuration * 0.5);
                                rp.params.fadeOut    = before.fadeOut;   // 元の末尾フェードを維持
                                rp.params.gain       = before.gain;
                                rp.params.name       = before.name;
                                rp.params.colour     = c->getColour();
                                rp.fadeOutCurve      = before.fadeOutCurve;
                                rp.hasCustomColour   = c->hasCustomColour();
                                rp.srcGainPoints     = before.gainPoints;
                                rp.splitLocal        = plan.rightFileOffsetDelta;
                                rp.dbAtSplit         = ! before.gainPoints.empty()
                                                       ? c->getEnvelopeDBAt(rp.splitLocal) : 0.0f;
                                rightParts.push_back(std::move(rp));
                                if (plan.insFadeOut > 0.001) moved->setFadeOutSecs(plan.insFadeOut);
                            }
                            c->setDuration(plan.leftDuration);
                            if (plan.leftFadeOut > 0.001)
                            {
                                c->setFadeOutSecs(plan.leftFadeOut);
                                moved->setFadeInSecs(plan.insFadeIn);
                            }
                        }
                        else  // RightCut: 既存の頭を詰めて右部分にする
                        {
                            c->setStartPosition(plan.rightStart);
                            c->setFileOffset(c->getFileOffset() + plan.rightFileOffsetDelta);
                            c->getGainPointsRW() = AudioClip::trimmedEnvelope(before.gainPoints, plan.rightFileOffsetDelta);
                            c->setDuration(plan.rightDuration);
                            if (plan.rightFadeIn > 0.001)
                            {
                                c->setFadeInSecs(plan.rightFadeIn);
                                moved->setFadeOutSecs(plan.insFadeOut);
                            }
                        }
                        trimBefore.push_back(before);
                        EditActions::ClipState after; after.capture(c);
                        trimAfter.push_back(after);
                    }

                    EditActions::ClipState movedAfter; movedAfter.capture(moved);
                    if (movedBefore.differsFrom(movedAfter))
                    {
                        trimBefore.push_back(movedBefore);
                        trimAfter.push_back(movedAfter);
                    }
                    if (!trimBefore.empty())
                        undoManager->perform(new EditActions::ClipsPropertyAction(
                            std::move(trimBefore), std::move(trimAfter), editChangeCb,
                            clipResolver()));
                    for (auto* c : covered)
                        undoManager->perform(new EditActions::ClipDeleteAction(
                            moveLane, c, editChangeCb));
                    // 内包クリップを分割した右側末尾を追加 (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
                    for (auto& rp : rightParts)
                        makeSplitTail(moveLane, rp.params, rp.fadeOutCurve, rp.hasCustomColour,
                                      rp.srcGainPoints, rp.splitLocal, rp.dbAtSplit,
                                      moveTrack->getFormatManager(), moveTrack->getThumbnailCache());
                    if (!rightParts.empty()) needFront = true;
                }
                // 動かしたクリップをリスト末尾 (最前面) へ移す。分割で足した右側の残りが手前に来て、
                // 重なり部分で動かしたクリップが隠れるのを防ぐ (並び順だけの調整・Undo 非対象)
                if (needFront)
                    for (auto& mc : movedClips)
                    {
                        auto& cl = mc.second->lane->clips;
                        for (auto it = cl.begin(); it != cl.end(); ++it)
                            if (it->get() == mc.first)
                            {
                                auto ptr = std::move(*it);
                                cl.erase(it);
                                cl.push_back(std::move(ptr));
                                break;
                            }
                    }
            }
            preDragStates.clear();
            extraOrigStarts.clear();
            selectedClip.clear();
            extraSelections.clear();
            dragMode = DragMode::None;
            repaint();
            return;
        }
    }

    // === Move / Resize / CrossfadeCenter 完了: 全 mutation 後に 1 トランザクションで記録 ===
    // ドラッグ中は dragged clip の位置だけを live 変更している。ここで
    //   (1) クロスフェードのフェード長同期 (Move/CrossfadeCenter)
    //   (2) リサイズ時のクロスフェード解除 (ResizeLeft/Right)
    //   (3) 重なりクリップのカット/削除 (Move/Resize)
    // をまとめて行い、影響を受けた全クリップ (dragged + 隣接 + 削除) を 1 つの Undo
    // トランザクションに積む。これにより隣接のフェード同期/トリムや、覆われたクリップの
    // 削除も undo→redo で対称に復元できる。旧実装は dragged clip のみ ClipsPropertyAction で
    // 記録し、その後にフェード同期/カットを行っていたため (a) フェード同期が記録の後で非対称、
    // (b) 覆われたクリップを clips.erase で即破棄 → Undo 不能 + 再生中 UAF、という不具合があった。
    // 覆われたクリップは ClipDeleteAction (インスタンスを退避保持・破棄しない) で削除するので
    // UAF は起きず、Undo でそのまま復活する。dragged clip は in-place 更新で identity を保つ
    // (Move 後も選択が外れない)。

    // dragged clip の before 状態 (mouseDown 時点) と preDrag 位置を控える
    std::map<AudioClip*, std::pair<double, double>> preDragBounds;
    std::map<AudioClip*, EditActions::ClipState>    beforeByClip;
    for (auto& oldS : preDragStates)
    {
        preDragBounds[oldS.clip] = { oldS.startPos, oldS.startPos + oldS.duration };
        beforeByClip[oldS.clip]  = oldS;
    }
    preDragStates.clear();

    // dragged clip が実際に変化したか
    bool didMove = false;
    for (auto& kv : beforeByClip)
    {
        EditActions::ClipState now; now.capture(kv.first);
        if (kv.second.differsFrom(now)) { didMove = true; break; }
    }

    if (! didMove)
        for (auto& [lane, order] : preDragOrder)
        {
            auto indexIn = [&order = order](const std::unique_ptr<AudioClip>& c)
            { return std::find(order.begin(), order.end(), c.get()) - order.begin(); };
            std::stable_sort(lane->clips.begin(), lane->clips.end(),
                             [&](const auto& x, const auto& y) { return indexIn(x) < indexIn(y); });
        }
    preDragOrder.clear();

    const bool isMoveDrag      = (dragMode == DragMode::Move
                                  || dragMode == DragMode::CrossfadeCenter);
    const bool isResizeDrag    = (dragMode == DragMode::ResizeLeft
                                  || dragMode == DragMode::ResizeRight);
    const bool isReshapingDrag = (dragMode == DragMode::Move || isResizeDrag);

    if (didMove)
    {
        // 影響を受けるレーンを集約。dragged clip 群 (selectedClip / extraSelections) のレーンに
        // 加え、preDragStates 由来の全クリップ (beforeByClip) のレーンも含める。
        // クロスフェードのハンドルドラッグ (CrossfadeLeft/Right/Center) は mouseDown で
        // selectedClip をクリアし clipA/clipB を preDragStates に積むだけなので、これが無いと
        // lanes が空になり記録が漏れる (= ハンドルドラッグが Undo できない回帰を防ぐ)。
        std::vector<Lane*> lanes;
        auto addLane = [&lanes](Lane* l)
        {
            if (!l) return;
            for (auto* x : lanes) if (x == l) return;
            lanes.push_back(l);
        };
        auto laneOfClip = [this](AudioClip* c) -> Lane*
        {
            if (!c) return nullptr;
            for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
                if (auto* tr = trackManager.getTrack(ti))
                    for (int li = 0; li < tr->getLaneCount(); ++li)
                        if (auto* ln = tr->getLane(li))
                            for (auto& cp : ln->clips)
                                if (cp.get() == c) return ln;
            return nullptr;
        };
        if (selectedClip.valid()) addLane(selectedClip.lane);
        for (auto& r : extraSelections) addLane(r.lane);
        for (auto& kv : beforeByClip) addLane(laneOfClip(kv.first));

        // mutation 前に、影響レーンの全クリップの before を捕捉 (dragged は preDragStates 由来を
        // 優先。隣接は drag で未変更なので「今の値」がそのまま before になる)
        for (auto* lane : lanes)
            for (auto& cp : lane->clips)
                if (beforeByClip.find(cp.get()) == beforeByClip.end())
                {
                    EditActions::ClipState s; s.capture(cp.get());
                    beforeByClip[cp.get()] = s;
                }

        // (1) クロスフェードのフェード長同期 (Move/CrossfadeCenter)
        if (isMoveDrag)
        {
            // ドラッグ前のクリップ境界 (動かしたクリップは preDragBounds、未変更クリップは現在値)。
            // 「その重なりがドラッグで新しく作られたか」を判定するために使う。
            auto preBoundsOf = [&preDragBounds](AudioClip* c) -> std::pair<double, double>
            {
                auto it = preDragBounds.find(c);
                if (it != preDragBounds.end()) return it->second;
                return { c->getStartPosition(), c->getEndPosition() };
            };
            // 差し込み (新しく作られた重なり) のクロスフェードは最小サイズ kMinCrossfadeSecs に
            // する。重なり全体に伸ばすと、元のフェード長や大きな重なりぶんの巨大な X になり使いづらい。
            auto syncLaneCrossfades = [&preBoundsOf](Lane* lane)
            {
                if (!lane) return;
                for (size_t i = 0; i < lane->clips.size(); ++i)
                {
                    for (size_t j = i + 1; j < lane->clips.size(); ++j)
                    {
                        auto* a = lane->clips[i].get();
                        auto* b = lane->clips[j].get();
                        AudioClip* cA = (a->getStartPosition() <= b->getStartPosition()) ? a : b;
                        AudioClip* cB = (a->getStartPosition() <= b->getStartPosition()) ? b : a;
                        // cB が cA に内包される (cB.end <= cA.end) のは正規のクロスフェード境界では
                        // ない (cA のフェードアウトが cB の無い位置に来る)。同期しない。
                        if (cB->getEndPosition() <= cA->getEndPosition() + 0.001) continue;
                        const double rawOverlap = cA->getEndPosition() - cB->getStartPosition();
                        // どちらかにフェードがあれば overlap に同期。ただし両クリップ長の半分で
                        // クランプしてから両側に同値を入れる (#M1)。個別 setter の duration*0.5
                        // クランプで左右非対称になり、描画 (対称な X) と実音がずれるのを防ぐ。
                        if (rawOverlap > 0.001
                            && (cA->getFadeOutSecs() > 0.0 || cB->getFadeInSecs() > 0.0))
                        {
                            // ドラッグ前から重なっていた = 既存クロスフェードの微調整 → 従来どおり
                            // 重なり全体に同期。新たに作られた重なり (差し込み) → 最小サイズに留める。
                            auto pa = preBoundsOf(cA);
                            auto pb = preBoundsOf(cB);
                            const double preOverlap = juce::jmin(pa.second, pb.second)
                                                      - juce::jmax(pa.first, pb.first);
                            const bool existed = preOverlap > 0.001;
                            const double cap = existed ? rawOverlap
                                                       : juce::jmin(rawOverlap, kMinCrossfadeSecs);
                            const double xf = juce::jmin(cap,
                                                         cA->getDuration() * 0.5,
                                                         cB->getDuration() * 0.5);
                            cA->setFadeOutSecs(xf);
                            cB->setFadeInSecs(xf);
                        }
                    }
                }
            };
            for (auto* lane : lanes) syncLaneCrossfades(lane);
        }

        // (2) リサイズで動かした側のクロスフェードのみ解除
        if (isResizeDrag && selectedClip.valid() && selectedClip.lane)
        {
            auto* d = selectedClip.clip;
            const double dS = d->getStartPosition();
            const double dE = d->getEndPosition();
            for (auto& cPtr : selectedClip.lane->clips)
            {
                auto* c = cPtr.get();
                if (c == d) continue;
                const double cS = c->getStartPosition();
                const double cE = c->getEndPosition();
                const double overlap = juce::jmin(dE, cE) - juce::jmax(dS, cS);
                if (overlap <= -0.001) continue;  // 完全に離れていればスキップ

                if (cS < dS && dragMode == DragMode::ResizeLeft)
                {
                    c->setFadeOutSecs(0.0);
                    d->setFadeInSecs(0.0);
                }
                else if (cS >= dS && dragMode == DragMode::ResizeRight)
                {
                    c->setFadeInSecs(0.0);
                    d->setFadeOutSecs(0.0);
                }
            }
        }

        // (3) 重なりクリップのカット (覆われたクリップは即破棄せず toDelete に集め、
        //     後で ClipDeleteAction で削除する = Undo 可 + 破棄遅延で UAF 回避)
        std::vector<std::pair<Lane*, AudioClip*>> toDelete;
        // 内包クリップ (dragged を跨ぐ) を分割した「右側の残り」を新クリップとして追加する予約。
        // 末尾を捨てず moved の後ろに残すため (B 方針)。記録セクションで ClipAddAction する。
        struct PendingRightClip
        {
            Lane*                   lane { nullptr };
            EditActions::ClipParams params;
            FadeCurve               fadeOutCurve { FadeCurve::Linear };
            bool                    hasCustomColour { false };
            std::vector<GainPoint>  srcGainPoints;   // 元クリップの全ポイント (makeSplitTail でシフト)
            double                  splitLocal { 0.0 };
            float                   dbAtSplit { 0.0f };
        };
        std::vector<PendingRightClip> rightAdds;
        if (isReshapingDrag)
        {
            auto moveClipToBack = [](Lane* lane, AudioClip* clip)
            {
                if (lane == nullptr || clip == nullptr) return;
                auto& clips = lane->clips;
                for (auto it = clips.begin(); it != clips.end(); ++it)
                {
                    if (it->get() == clip)
                    {
                        auto ptr = std::move(*it);
                        clips.erase(it);
                        clips.push_back(std::move(ptr));
                        return;
                    }
                }
            };
            auto cutOverlappedClips = [&preDragBounds, &toDelete, &rightAdds, &beforeByClip]
                                      (Lane* lane, AudioClip* dragged)
            {
                if (lane == nullptr || dragged == nullptr) return;
                const double dS = dragged->getStartPosition();
                const double dE = dragged->getEndPosition();

                double preDS = dS, preDE = dE;
                auto it = preDragBounds.find(dragged);
                if (it != preDragBounds.end()) { preDS = it->second.first; preDE = it->second.second; }

                for (auto& cp : lane->clips)
                {
                    auto* c = cp.get();
                    if (c == dragged) continue;
                    // 一緒に動かしているクリップ同士は位置関係が変わらないので、互いに切らない
                    // (片方の「動かす前」ともう片方の「動かした後」を比べて、クロスフェードを切っていた)
                    if (preDragBounds.count(c) > 0) continue;

                    const double cS = c->getStartPosition();
                    const double cE = c->getEndPosition();
                    if (cE <= dS || cS >= dE) continue;

                    // 既にドラッグ前から C と重なっていた → カットしない (既存クロスフェード保持)
                    const double preOverlap = juce::jmin(preDE, cE) - juce::jmax(preDS, cS);
                    if (preOverlap > 0.001) continue;

                    if (cS >= dS && cE <= dE)
                    {
                        // C 全体が D に覆われる → 削除予約 (即 erase しない)
                        toDelete.push_back({ lane, c });
                    }
                    else if (cS < dS && cE > dS && cE <= dE)
                    {
                        const double newDur = juce::jmax(0.01, dS - cS);
                        c->setDuration(newDur);
                        if (c->getFadeOutSecs() > newDur * 0.5)
                            c->setFadeOutSecs(newDur * 0.5);
                    }
                    else if (cS >= dS && cS < dE && cE > dE)
                    {
                        const double shift = dE - cS;
                        c->setStartPosition(dE);
                        c->setFileOffset(c->getFileOffset() + shift);
                        c->getGainPointsRW() = AudioClip::trimmedEnvelope(c->getGainPoints(), shift);
                        const double newDur = juce::jmax(0.01, cE - dE);
                        c->setDuration(newDur);
                        if (c->getFadeInSecs() > newDur * 0.5)
                            c->setFadeInSecs(newDur * 0.5);
                    }
                    else if (cS < dS && cE > dE)
                    {
                        // c が dragged を完全内包 → 左 [cS,dS] + 右 [dE,cE] へ分割し、末尾を
                        // 新クリップとして残す (B 方針: 末尾を捨てない)。元の値は beforeByClip
                        // (ドラッグ前) を優先参照。
                        const EditActions::ClipState* orig = nullptr;
                        auto bit = beforeByClip.find(c);
                        if (bit != beforeByClip.end()) orig = &bit->second;
                        const double origFO      = orig ? orig->fileOffset : c->getFileOffset();
                        const double origFadeOut = orig ? orig->fadeOut    : c->getFadeOutSecs();
                        const float  origGain    = orig ? orig->gain       : c->getGain();
                        const FadeCurve origFOC  = orig ? orig->fadeOutCurve : c->getFadeOutCurve();
                        const std::vector<GainPoint>& origPts =
                            orig ? orig->gainPoints : c->getGainPoints();
                        const double splitLocal  = dE - cS;   // c ローカル時刻 (右側の開始)
                        const float  dbAtSplit   = !origPts.empty()
                                                   ? c->getEnvelopeDBAt(splitLocal) : 0.0f;

                        // 末尾は moved に隣接 (この経路は重ねず adjacency)。色/カーブ/エンベロープの
                        // 引き継ぎは記録セクションの makeSplitTail に任せる (3 経路で共通)。
                        PendingRightClip rc;
                        rc.lane              = lane;
                        rc.params.file       = c->getFile();
                        rc.params.stretch    = c->getStretch();
                        rc.params.ara    = c->getAra();
                        rc.params.startPos   = dE;
                        rc.params.duration   = juce::jmax(0.01, cE - dE);
                        rc.params.fileOffset = origFO + splitLocal;
                        rc.params.fadeIn     = juce::jmin(0.010, (cE - dE) * 0.5);  // カット端の小フェード
                        rc.params.fadeOut    = origFadeOut;                          // 元の末尾フェード維持
                        rc.params.gain       = origGain;
                        rc.params.name       = c->getName();
                        rc.params.colour     = c->getColour();
                        rc.fadeOutCurve      = origFOC;
                        rc.hasCustomColour   = c->hasCustomColour();
                        rc.srcGainPoints     = origPts;
                        rc.splitLocal        = splitLocal;
                        rc.dbAtSplit         = dbAtSplit;
                        rightAdds.push_back(std::move(rc));

                        // 左部分にトリム (隣接)
                        const double newDur = juce::jmax(0.01, dS - cS);
                        c->setDuration(newDur);
                        if (c->getFadeOutSecs() > newDur * 0.5)
                            c->setFadeOutSecs(newDur * 0.5);
                    }
                }
            };
            if (selectedClip.valid())
            {
                cutOverlappedClips(selectedClip.lane, selectedClip.clip);
                moveClipToBack(selectedClip.lane, selectedClip.clip);
            }
            for (auto& r : extraSelections)
            {
                cutOverlappedClips(r.lane, r.clip);
                moveClipToBack(r.lane, r.clip);
            }
        }

        // 記録: 生存し変化したクリップ → ClipsPropertyAction、覆われたクリップ → ClipDeleteAction。
        // 全て同一トランザクションなので Cmd+Z 1 回で移動・フェード同期・カット・削除が丸ごと戻る。
        auto isDeleted = [&toDelete](AudioClip* c)
        {
            for (auto& d : toDelete) if (d.second == c) return true;
            return false;
        };
        // rc.lane を所有する Track を解決 (新クリップ追加に format manager / cache が要る)
        auto trackForLane = [this](Lane* ln) -> Track*
        {
            for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
                if (auto* tr = trackManager.getTrack(ti))
                    for (int li = 0; li < tr->getLaneCount(); ++li)
                        if (tr->getLane(li) == ln) return tr;
            return nullptr;
        };
        if (undoManager)
        {
            std::vector<EditActions::ClipState> befores, afters;
            for (auto* lane : lanes)
                for (auto& cp : lane->clips)
                {
                    auto* c = cp.get();
                    if (isDeleted(c)) continue;
                    auto bit = beforeByClip.find(c);
                    if (bit == beforeByClip.end()) continue;
                    EditActions::ClipState after; after.capture(c);
                    if (bit->second.differsFrom(after))
                    {
                        befores.push_back(bit->second);
                        afters.push_back(after);
                    }
                }

            if (!befores.empty() || !toDelete.empty() || !rightAdds.empty())
            {
                undoManager->beginNewTransaction();
                if (!befores.empty())
                    undoManager->perform(new EditActions::ClipsPropertyAction(
                        std::move(befores), std::move(afters), editChangeCb,
                        clipResolver()));
                // 覆われたクリップが (別の dragged clip により) ドラッグ前にトリムされていた場合、
                // ClipDeleteAction はその時点のインスタンスを退避するため、削除前に before 状態へ
                // 戻しておくと undo で元の形状のまま復活する (削除されるので最終状態には影響しない)。
                for (auto& d : toDelete)
                {
                    auto bit = beforeByClip.find(d.second);
                    if (bit != beforeByClip.end()) bit->second.restore();
                }
                for (auto& d : toDelete)
                    undoManager->perform(new EditActions::ClipDeleteAction(
                        d.first, d.second, editChangeCb));
                // 内包クリップを分割した右側末尾を追加 (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
                for (auto& rc : rightAdds)
                    if (auto* tr = trackForLane(rc.lane))
                        makeSplitTail(rc.lane, rc.params, rc.fadeOutCurve, rc.hasCustomColour,
                                      rc.srcGainPoints, rc.splitLocal, rc.dbAtSplit,
                                      tr->getFormatManager(), tr->getThumbnailCache());
            }
        }
        else
        {
            // undoManager 無し (テスト等のフォールバック): 覆われたクリップを直接除去
            for (auto& d : toDelete)
            {
                auto& clips = d.first->clips;
                clips.erase(std::remove_if(clips.begin(), clips.end(),
                    [&](const std::unique_ptr<AudioClip>& c){ return c.get() == d.second; }),
                    clips.end());
            }
            // 内包分割の右側末尾を直接追加 (makeSplitTail が undoManager 無しも処理)
            for (auto& rc : rightAdds)
                if (auto* tr = trackForLane(rc.lane))
                    makeSplitTail(rc.lane, rc.params, rc.fadeOutCurve, rc.hasCustomColour,
                                  rc.srcGainPoints, rc.splitLocal, rc.dbAtSplit,
                                  tr->getFormatManager(), tr->getThumbnailCache());
            if (editChangeCb) editChangeCb();
        }

        // 覆われて削除したクリップが選択集合に残っていると、レーンから外れたクリップを
        // 指す不整合な選択になる (次の Cmd+Z までクリアされない)。ここで取り除く。
        if (!toDelete.empty())
        {
            bool selectionChanged = false;
            for (auto& d : toDelete)
            {
                if (selectedClip.clip == d.second) { selectedClip.clear(); selectionChanged = true; }
                const auto before = extraSelections.size();
                extraSelections.erase(
                    std::remove_if(extraSelections.begin(), extraSelections.end(),
                        [&](const ClipRef& r){ return r.clip == d.second; }),
                    extraSelections.end());
                if (extraSelections.size() != before) selectionChanged = true;
            }
            // 選択が変わったらヘッダのトラック選択ハイライト/採用ボタン活性も更新する
            if (selectionChanged) notifySelectionChanged();
        }
    }

    dragMode          = DragMode::None;
    showCutLine       = false;
    dragHoverTrackIdx = -1;
    dragHoverLaneIdx  = -1;
    repaint();
}
void TimelineView::mouseWheelMove(const juce::MouseEvent& e,
                                   const juce::MouseWheelDetails& w)
{
    if (e.mods.isShiftDown() && e.mods.isAltDown())
    {
        // Shift+Option+スクロール = 波形振幅の縦ズーム
        // deltaX/deltaY 両軸を見て、感度を高めに
        double delta = (std::abs(w.deltaY) > std::abs(w.deltaX)) ? w.deltaY : w.deltaX;
        // 倍率変化（指数的）にする方が体感的に分かりやすい
        waveformZoom = juce::jlimit(0.1, 6.0, waveformZoom * std::pow(1.5, delta));
        repaint();
        return;
    }
    else if (e.mods.isCommandDown())
    {
        // ズーム範囲: 1 px/beat（極端な縮小=全体ビュー）〜 200000 px/beat（サンプル単位）。
        // レンジが 5 桁以上あるため、加算式だと端から端まで何十回もスクロールが要る。
        // 1 ノッチ = 倍率一定 (×2) の指数ズームにして、現在値に依らず素早く拡大縮小できるようにする
        const double bps      = bpm / 60.0;
        const double contentW = (double)getContentArea().getWidth();

        // ズーム支点 (秒) の決定:
        //  - appSettings.zoomToMousePosition == true:  マウスカーソル位置の時刻
        //  - false (デフォルト): 再生バーの時刻
        double anchorTime;
        double anchorX;  // コンテンツ領域内 x (px)
        if (appSettings.zoomToMousePosition)
        {
            const auto contentArea = getContentArea();
            const int mouseX = juce::jlimit(0, juce::jmax(0, contentArea.getWidth() - 1),
                                              e.x - contentArea.getX());
            anchorTime = (mouseX + scrollX) / juce::jmax(1e-9, pixelsPerBeat * bps);
            anchorX    = (double) mouseX;
        }
        else
        {
            anchorTime = playheadSecs;
            anchorX    = contentW * 0.5;  // 画面中央
        }

        // 1 ノッチ ≒ 2 倍 / 1/2 の指数ズーム。macOS のマウスホイールは 1 ノッチの
        // deltaY が ~0.19 しかないため、ゲイン (≈ 1/0.19) を掛けて 2^(deltaY*gain) ≒ 2 にする。
        // トラックパッド (細かい delta が多数) でも比例して滑らかに連続変化する
        const double kWheelZoomGain = 5.3;
        pixelsPerBeat = juce::jlimit(1.0, maxPixelsPerBeat(),
                                     pixelsPerBeat * std::pow(2.0, w.deltaY * kWheelZoomGain));

        // anchorTime が anchorX に来るよう scrollX を再計算
        scrollX = juce::jmax(0.0, anchorTime * bps * pixelsPerBeat - anchorX);

        // ルーラーのプレイヘッド絶対座標も新しい pixelsPerBeat で再計算
        ruler.setPlayheadX(playheadSecs * bps * pixelsPerBeat);
        ruler.setPixelsPerBeat(pixelsPerBeat);
        ruler.setScrollX(scrollX);
        // dontSendNotification: 非同期 scrollBarMoved の往復 (二重 repaint = paint 2 倍) を断つ。
        // ルーラー同期・resized・repaint はこのハンドラでインライン実施済み。
        hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);
        resized();
        // 連続ズーム中は波形キャッシュ再生成を抑止 (既存を拡縮 blit)。止まって少し後に
        // タイマーが綺麗に再描画する。これでズームのもたつきを解消する。
        // ディレイが短いほど停止後すぐシャープに戻るが、連続ズームの合間で再生成が走りやすくなる。
        zoomActive = true;
        startTimer(70);
    }
    else if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))
    {
        // Shift+スクロール または トラックパッドで横スワイプ
        // macOSはShift押下時にdeltaYがdeltaXに切り替わることがあるため両軸を見る
        double delta = (std::abs(w.deltaX) > std::abs(w.deltaY)) ? w.deltaX : w.deltaY;
        scrollX = juce::jmax(0.0, scrollX - delta * 200.0);
        ruler.setScrollX(scrollX);
        // dontSendNotification: 非同期 scrollBarMoved の往復を断つ (放置すると二重 repaint = paint が
        // 2 倍になる)。ルーラー同期・noteHorizontalScroll・repaint はこのハンドラでインライン実施済み。
        hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);
        // 直前のズーム (zoomActive) が 70ms タイマーで残っていると、巨大クリップ Path-2 が
        // 帯の再生成を抑止したまま横移動して端が一瞬空白になりうる。横スクロールは確定的な
        // ナビゲーションなので zoomActive を解除し、新しい位置で帯を正しく再生成させる。
        zoomActive = false;
        // スクロール中は巨大クリップの帯再生成を遅延し、止まってから再生成 (一瞬カクつき防止)。
        noteHorizontalScroll();
    }
    else if (std::abs(w.deltaY) > 1.0e-4)
    {
        // 縦スクロールはスナップ境界 (トラック先頭 / テイクリスト展開中はテイクレーン先頭) を
        // 1 つずつ送る (scrollByTracks)。ホイール delta を累積し量に比例した数だけ送る
        // (速いフリックほど機敏)。deltaY > 0 = 上 / deltaY < 0 = 下。
        // しきい値は「1 ノッチ ≒ 1 境界 (折りたたみ中はトラック / 展開中はレーン)」になるよう
        // 調整 (mac の 1 ノッチ deltaY ≒ 0.19)。
        constexpr double kStepPerTrack = 0.15;
        const juce::uint32 now = juce::Time::getMillisecondCounter();
        const bool idle = (now - lastWheelMs > 150);   // 連続フリックでない孤立ノッチか
        lastWheelMs = now;
        if (idle)
        {
            // 孤立ノッチ (ゆっくり): delta の大きさに依らず確実に 1 トラック送る。微スクロールで
            // しきい値に届かず動かない事故を防ぎ、ゆっくり時は厳密に 1 トラック/ノッチにする。
            wheelAccumY = 0.0;
            scrollByTracks((w.deltaY > 0.0) ? -1 : +1);   // deltaY>0 → 上(-1)
        }
        else
        {
            // 連続フリック / トラックパッド: delta を累積しスクロール量に比例して複数トラック送る。
            if ((w.deltaY > 0.0) != (wheelAccumY > 0.0)) wheelAccumY = 0.0;  // 方向反転でリセット
            wheelAccumY += w.deltaY;
            int steps = (int) (wheelAccumY / kStepPerTrack);                 // deltaY>0=上(+) / <0=下(-)
            if (steps != 0)
            {
                wheelAccumY -= steps * kStepPerTrack;
                steps = juce::jlimit(-16, 16, steps);                        // 1 イベントでの過剰ジャンプ防止
                scrollByTracks(-steps);   // deltaY>0(steps>0) → 上 (scrollByTracks は +下/-上)
            }
        }
    }
    repaint();
}

// ── スワイプ・コンピング ──
// テイクレーン上の素のドラッグ (Shift/Option なし。Cmd はスナップ一時解除) を掴む。
// フェード / リサイズ / ゲインのハンドル上は従来操作を優先する。
bool TimelineView::beginSwipeComp(const juce::MouseEvent& e, const ClipRef& ref)
{
    if (!e.mods.isLeftButtonDown() || e.mods.isShiftDown() || e.mods.isAltDown())
        return false;

    const auto area = getContentArea();
    if (!area.contains(e.x, e.y)) return false;
    const int relY = e.y - area.getY() + scrollY;
    const int t = trackManager.trackAtY(relY);
    if (t < 0) return false;
    int ti = -1, li = -1;
    if (!laneRowAtY(relY, ti, li) || ti != t || li <= 0) return false;

    auto* track = trackManager.getTrack(t);
    if (track == nullptr || track->isMidiTrack() || track->isFolderTrack()
        || track->isClickTrack() || track->isAppCaptureTrack())
        return false;

    if (ref.valid() && ref.track == track && ref.laneIdx == li)
    {
        const auto dm = getDragMode(ref, e.x, e.y);
        if (dm != DragMode::None && dm != DragMode::Move && dm != DragMode::Selection)
            return false;
    }

    clearAllSelections();
    if (loopEndTV > loopStartTV + 0.001 && onSetSelectionRange)
        onSetSelectionRange(0.0, 0.0);

    swipeActive     = true;
    swipeTrack      = track;
    swipeLaneIdx    = li;
    swipeClickRef   = (ref.valid() && ref.track == track && ref.laneIdx == li) ? ref : ClipRef{};
    swipeNoSnap     = e.mods.isCommandDown();
    const double raw = juce::jmax(0.0, xToPosition(e.x));
    swipeAnchorSecs = swipeNoSnap ? raw : snapTime(raw);
    swipeCurSecs    = swipeAnchorSecs;
    swipeStartX     = swipeCurX = e.x;
    repaint();
    return true;
}

void TimelineView::swipeRange(double& t1, double& t2) const
{
    t1 = juce::jmin(swipeAnchorSecs, swipeCurSecs);
    t2 = juce::jmax(swipeAnchorSecs, swipeCurSecs);
}

void TimelineView::finishSwipeComp()
{
    swipeActive = false;
    auto* track = trackManager.indexOf(swipeTrack) >= 0 ? swipeTrack : nullptr;
    swipeTrack = nullptr;
    if (track == nullptr) { repaint(); return; }

    if (std::abs(swipeCurX - swipeStartX) < 4)
    {
        if (swipeClickRef.valid() && clipStillExists(swipeClickRef.clip))
        {
            selectedClip = swipeClickRef;
            notifySelectionChanged();
        }
        repaint();
        return;
    }

    double t1 = 0.0, t2 = 0.0;
    swipeRange(t1, t2);
    if (auto* lane = track->getLane(swipeLaneIdx); lane != nullptr && t2 > t1 + 0.01)
        promoteRangeToLane0(track, lane, t1, t2);
    repaint();
}
