// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MainComponent のキーボードショートカット。
// keyPressed は「今キーを受け付けてよいか」を見て、分野ごとの関数へ順に渡すだけ。各関数は自分のキーなら処理して true を返す。
// キーを足す時は、合う関数に 1 つ足し、ショートカット一覧 (UI/ShortcutsWindow.cpp) とテスト
// (Tests/Flow/ShortcutTests.cpp・Tests/golden/keys_*.txt) にも足す。同じキーを 2 か所に書かないこと。

#include "MainComponent.h"
#include "Localisation.h"
#include "UI/GridKeys.h"

// 押されたキー。文字のキーは大文字・小文字を区別しない (Shift / CapsLock で変わるため)
struct MainComponent::PressedKey
{
    explicit PressedKey(const juce::KeyPress& k)
        : press(k), code(k.getKeyCode()), text(k.getTextCharacter()),
          cmd(k.getModifiers().isCommandDown()), shift(k.getModifiers().isShiftDown()),
          alt(k.getModifiers().isAltDown()), ctrl(k.getModifiers().isCtrlDown()) {}

    bool is(char lower) const { return code == lower || code == lower - 32; }   // 英字だけに使う
    bool plain() const        { return ! cmd && ! shift && ! alt; }
    // 修飾キーまで含めて一致するか (KeyPress の == と同じ)
    bool exactly(int keyCode) const { return press == juce::KeyPress(keyCode); }

    const juce::KeyPress&  press;
    const int              code;
    const juce::juce_wchar text;
    const bool             cmd, shift, alt, ctrl;
};

bool MainComponent::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    // 書き出しなどの間は何もしない (Undo でトラックが消えると、書き出しのスレッドが使っているものまで消える)
    if (isModalTaskBusy()) return true;

    const PressedKey k(key);
    const bool dragging = juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();
    if (keyUndoRedo(k, dragging)) return true;
    // ドラッグ中 (マウスボタンを押している間) は編集キー (Delete / カット / 貼り付け / 複製 /
    // ナッジ / テイク採用 / 録音の開始・停止 等) を受け付けない。タイムラインは掴んだクリップの
    // 生ポインタとドラッグ前の状態を持っており、途中で消されたり動かされたりすると食い違う
    // (消えたクリップを触る)。再生/停止だけは通す
    if (dragging && ! keyAllowedWhileDragging(k)) return true;

    return keyFilesAndWindows(k) || keyTransport(k) || keyRangeAndLoop(k) || keyClips(k)
        || keyTakes(k) || keySelectedTrack(k) || keyMovePlayhead(k) || keyGridAndView(k);
}

// 画面に届く前に受け取るキー (GlobalKeyMonitor・Mac だけ)。プラグインの画面が前にあっても効かせるため。
// true = ここで使った (画面には渡さない)。文字の入力中は届かない
bool MainComponent::handleGlobalKey(int unicode, int mods)
{
    if (isModalTaskBusy()) return false;   // 書き出し中など。進み具合の窓へ渡す
    const int  key      = (unicode >= 'A' && unicode <= 'Z') ? unicode + ('a' - 'A') : unicode;
    const bool plain    = mods == 0;
    const bool dragging = juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();
    const bool inPlugin = pluginWindows.isActive();
    const bool inDialog = juce::Component::getNumCurrentlyModalComponents() > 0;

    // 後で行う。その時にこの画面が残っているか確かめる (曲を閉じた直後のキー)
    const auto later = [safe = juce::Component::SafePointer<MainComponent>(this)](std::function<void(MainComponent&)> action)
    {
        juce::MessageManager::callAsync([safe, action = std::move(action)]
            { if (safe != nullptr) action(*safe); });
        return true;
    };
    // ドラッグ中に録音を止めると、録音の上書きで掴んでいるクリップが消えることがある
    const bool holdRecording = transport.isRecording() && dragging;

    if (key == ' ')          return holdRecording || later([](auto& m) { m.transport.toggle(); });
    if (key == 's' && plain) return holdRecording || later([](auto& m) { m.transport.stop(); });
    // Cmd+S / Cmd+Shift+S は、普段は keyPressed が受け取る。プラグインの画面では届かないので、ここで受け取る
    if (key == 's' && inPlugin)
    {
        constexpr int cmd = juce::ModifierKeys::commandModifier, shift = juce::ModifierKeys::shiftModifier;
        if (mods == cmd)           return later([](auto& m) { if (! m.isModalTaskBusy()) m.session.save(); });
        if (mods == (cmd | shift)) return later([](auto& m) { if (! m.isModalTaskBusy()) m.session.saveAs(); });
    }
    // プラグインの画面では効かせない (名前などの入力欄で R を打つと録音が始まるため・ユーザー決定 2026-12)
    if (key == 'r' && plain && ! inPlugin && ! inDialog)
        return dragging || later([](auto& m) { m.recording.toggle(); });
    if (key == 'q' && plain && ! inDialog && transport.isRecording())
        return dragging || later([](auto& m) { m.recording.retake(); });
    return false;
}

// Cmd+Z / Cmd+Shift+Z = 元に戻す / やり直し、Cmd+Y = やり直し (Windows 標準・Mac でも受理)
bool MainComponent::keyUndoRedo(const PressedKey& k, bool dragging)
{
    const bool z = k.cmd && k.is('z'), y = k.cmd && ! k.shift && k.is('y');
    if (! z && ! y) return false;
    if (transport.isRecording()) return true;   // 録音中のレーンを作り直すと、録音を止めた時に壊れる
    // ドラッグ中 (クリップ移動/リサイズ等) はタイムラインが掴んだクリップの生ポインタを持つ。
    // その最中に巻き戻すと掴んだクリップが破棄され、続くドラッグ/離した時の記録が解放済みを触る
    if (dragging) return true;
    const bool did = y || k.shift ? undoManager.redo() : undoManager.undo();
    // 構造編集の Undo/Redo はクリップを破棄/再生成するため、タイムラインの選択中
    // 生ポインタ (clip / crossfade) が解放済みを指す可能性がある。実際に巻き戻した
    // ときだけクリアして直後の Delete 等での UAF を防ぐ (対象が無い空打ちでは選択を消さない)。
    if (did) timelineView.clearSelectionsAfterExternalEdit();
    return true;
}

bool MainComponent::keyAllowedWhileDragging(const PressedKey& k) const
{
    return ! transport.isRecording()   // 録音中の停止はクリップの上書き (トリム) で掴んだクリップを消しうる
        && k.plain()
        && (k.code == juce::KeyPress::spaceKey || k.is('s') || k.code == juce::KeyPress::escapeKey);
}

// 環境設定 / 一覧 / 書き出し / 保存 / 開く / 取り込み
bool MainComponent::keyFilesAndWindows(const PressedKey& k)
{
    if (! k.cmd) return false;
    if (k.code == ',' || k.text == ',') { showPreferences(); return true; }   // Mac 標準

    // Cmd+/ または Cmd+? = ショートカット一覧 (チートシート) を表示。
    // macOS は Shift を含めた charactersIgnoringModifiers から keyCode を作るため
    // Cmd+Shift+/ の keyCode は '?' になる ('/' は Cmd+/)。Command 押下時は
    // textCharacter が 0 にされる macOS では textCharacter の判定は Windows/Linux 用の保険。
    if (k.code == '/' || k.code == '?' || k.text == '/' || k.text == '?') { showShortcutsDialog(); return true; }

    if (k.is('e')) { exporter.openDialog(); return true; }
    if (k.is('s')) { if (k.shift) session.saveAs(); else session.save(); return true; }
    if (k.shift) return false;
    if (k.is('o')) { confirmCloseIfDirty([this] { session.openWithPicker(); }); return true; }
    if (k.is('i')) { importer.choose(SongImporter::Kind::Audio); return true; }
    return false;
}

// 再生 / 停止 / 録音 / 先頭へ / メトロノーム
bool MainComponent::keyTransport(const PressedKey& k)
{
    // Option+C (Win: Alt+C) = メトロノーム (CLICK) のオン/オフ
    if (k.alt && ! k.cmd && ! k.shift && k.is('c'))
    {
        const bool on = !toolbar.isMetronomeActive();
        toolbar.setMetronomeActive(on);
        if (toolbar.onMetronomeToggle) toolbar.onMetronomeToggle(on);
        return true;
    }
    // Cmd+Shift+R = 遡及録音を確定（再生中バックグラウンド録音を採用）
    if (k.cmd && k.shift && k.is('r'))
    {
        if (recording.commitRetrospective()) timelineView.clearSelectionsAfterExternalEdit();
        return true;
    }

    if (k.exactly(juce::KeyPress::spaceKey)) { transport.toggle(); return true; }
    if (k.exactly('s'))                      { transport.stop();   return true; }
    if (k.exactly('r'))                      { recording.toggle(); return true; }
    // Q = リテイク: 録音中のみ、今のテイクを破棄して R 押下位置から録り直す。
    // 録音中でなければ消費しない (Q で通常の録音開始はさせない)
    if (k.exactly('q') && transport.isRecording()) { recording.retake(); return true; }

    if (k.exactly(juce::KeyPress::returnKey) || k.exactly('0')
        || k.exactly(juce::KeyPress::numberPad0) || k.exactly(juce::KeyPress::homeKey))
    {
        transport.rewind();
        return true;
    }
    return false;
}

// 範囲選択とループ範囲
bool MainComponent::keyRangeAndLoop(const PressedKey& k)
{
    // Shift+Enter = 0 〜 現在の再生位置 を範囲選択 (ルーラー範囲 / ループとは独立)
    if (k.shift && ! k.cmd && k.code == juce::KeyPress::returnKey)
    {
        timelineView.setSelectionRange(0.0, juce::jmax(0.001, transport.getPosition()), true);
        return true;
    }
    // P = 範囲選択 / 選択クリップ(波形)の範囲を「ルーラー範囲(ループ)」に設定
    if (k.plain() && k.is('p'))
    {
        double s = 0.0, e = 0.0;
        if (timelineView.getRangeForRulerFromSelection(s, e) && e > s)
            transport.setLoop(s, e, transport.getLoop().active);
        return true;
    }
    // L = ループ再生 ON/OFF をトグル (LOOP ボタンと同じ動作)
    if (k.is('l') && ! k.press.getModifiers().isAnyModifierKeyDown())
    {
        transport.setLooping(! transport.getLoop().active);
        return true;
    }
    return false;
}

// 選んでいるクリップの編集
bool MainComponent::keyClips(const PressedKey& k)
{
    if (k.cmd && ! k.shift)
    {
        if (k.is('a')) { timelineView.selectAllClips();         return true; }
        if (k.is('c')) { timelineView.copySelectedClips();      return true; }
        if (k.is('x')) { timelineView.cutSelectedClips();       return true; }
        if (k.is('d')) { timelineView.duplicateSelectedClips(); return true; }
        if (k.is('v'))
        {
            Track* t = selectedTrack();
            if (t != nullptr && (t->isFolderTrack() || t->isAppCaptureTrack()))
                t = nullptr;   // フォルダ/アプリトラックにはクリップを置けない → 既定の貼り付け先解決へ
            timelineView.pasteAtPlayhead(t);
            return true;
        }
    }

    // F = fade-in / fade-out のみ作成、X = crossfade のみ作成 (波形が重なっている場合のみ)
    if (k.plain() && k.is('f')) { timelineView.applyCrossfadeToSelection(TimelineView::FadeOpMode::FadesOnly);     return true; }
    if (k.plain() && k.is('x')) { timelineView.applyCrossfadeToSelection(TimelineView::FadeOpMode::CrossfadeOnly); return true; }

    // Delete / Backspace = 選択クロスフェード / 範囲選択内の波形 / 選択クリップ群を削除
    if (k.exactly(juce::KeyPress::deleteKey) || k.exactly(juce::KeyPress::backspaceKey))
    {
        if (timelineView.hasSelectedCrossfade()) { timelineView.deleteSelectedCrossfade(); return true; }
        // 範囲選択があれば範囲内の波形だけを削除 (クリップ全体削除より優先)。
        // 範囲ドラッグはクリップ自体も選択状態にするため、先に判定しないと
        // 「範囲を選んで Delete」でクリップが丸ごと消えてしまう。
        if (timelineView.hasSelectionRange()) { timelineView.deleteSelectionRange(); return true; }
        // 音声と MIDI の選択をまとめて消す (Cmd+A で両方を選んだ時に MIDI が残っていた)
        if (timelineView.hasSelectedClip() || timelineView.hasSelectedMidiClip())
        {
            timelineView.deleteSelectedAudioAndMidi();
            return true;
        }
        return false;
    }

    // ← → = 選択クリップ群をナッジ (Shift 付きは大きく)
    // KeyPress::operator==(int) は修飾キーがあると false を返すので、keyCode で比べる
    const bool left = k.code == juce::KeyPress::leftKey, right = k.code == juce::KeyPress::rightKey;
    if ((left || right) && ! (k.cmd || k.alt || k.ctrl) && timelineView.hasSelectedClip())
    {
        const double nudge = k.shift ? 0.1 : 0.01;
        timelineView.nudgeSelectedClips(left ? -nudge : nudge);
        return true;
    }
    return false;
}

// テイクの採用と聴き比べ
bool MainComponent::keyTakes(const PressedKey& k)
{
    const bool up = k.code == juce::KeyPress::upKey, down = k.code == juce::KeyPress::downKey;
    // Shift+↑ = フォーカスレーンの選択範囲を録音レーン (Lane 0) にコピペ
    if (up && k.shift)
    {
        if (! timelineView.copySelectionRangeToRecLane()) return false;
        trackHeaderPanel.refresh();
        audioEngine.preparePlayback(trackManager);
        return true;
    }
    // Option+↑ ↓ = 選択範囲のフォーカスレーンを上下に移動 (修飾なしの ↑↓ はトラック選択の移動)
    return (up || down) && k.alt && ! k.cmd && ! k.shift
        && timelineView.hasSelectionRange() && timelineView.moveSelectionFocusLane(up ? -1 : 1);
}

// 選んでいるトラック: 録音待機 / ソロ / ミュート / 入力モニター / TList / 選び直し / 縦幅
bool MainComponent::keySelectedTrack(const PressedKey& k)
{
    if (auto* t = selectedTrack(); t != nullptr && k.shift)
    {
        if (k.is('r'))
        {
            if (t->isFolderTrack() || t->isClickTrack() || t->isAppCaptureTrack())
                return true;   // 録音アーム対象外
            // MIDI トラックは MIDI キーボード接続中のみアーム可 (R ボタンの表示条件と一致。
            // 未接続では入力手段が無いのでボタンも出ない = Shift+R も無効)
            if (t->isMidiTrack() && ! midiKeyboard.isConnected())
                return true;
            t->setRecArmed(!t->isRecArmed());
            trackHeaderPanel.refresh();
            // R ボタンで切り替えた時と同じ後処理 (入力メーターの開始・未保存の印)。
            // これが無いと、キーで録音待機にした時だけ入力メーターが動かなかった
            if (trackHeaderPanel.onTrackChanged) trackHeaderPanel.onTrackChanged();
            // MIDI トラックのアームはライブ MIDI のモニタ対象に即反映 (録音先 = モニタ音源)
            if (t->isMidiTrack()) updateLiveMidiTarget();
            return true;
        }
        if (k.is('s'))
        {
            // テイクレーン (lane > 0) にフォーカスがあればそのレーンの Solo を切替
            if (timelineView.toggleFocusLaneSolo())
            {
                audioEngine.preparePlayback(trackManager);
                return true;
            }
            // ボタン経由と同じく Undo 対応にする (applyTrackEditUndoable が
            // refresh / onTrackChanged / invalidatePlayback まで担う)。キー経由だけ
            // 非対応だと、後続の full-snapshot Undo と状態が食い違う。
            trackEditor.change(t, [t] { t->setSoloed(!t->isSoloed()); });
            return true;
        }
        if (k.is('m')) { trackEditor.change(t, [t] { t->setMuted(!t->isMuted()); }); return true; }
        if (k.is('i'))
        {
            if (! t->isAudioTrack())
                return true;   // 音声入力を持たないトラック (I ボタンも出ない)
            t->setInputMonitor(!t->isInputMonitor());
            trackHeaderPanel.refresh();
            if (trackHeaderPanel.onTrackChanged) trackHeaderPanel.onTrackChanged();
            return true;
        }
        if (k.is('t'))
        {
            // フォルダトラックは TList の代わりに Open/Close をトグルする
            if (t->isFolderTrack()) t->setFolderOpen(!t->isFolderOpen());
            else                    t->setLanesCollapsed(!t->isLanesCollapsed());
            trackHeaderPanel.refresh();
            timelineView.refresh();
            return true;
        }
    }

    // ↑ / ↓ (テンキー 8 / 2 も同じ) = 選択トラックを上 / 下へ移動 (単一選択に集約)。
    // 範囲選択の有無に依らず修飾なしの ↑↓ は常にここ (フォーカスレーン移動は Option+↑↓)。
    const bool up   = k.code == juce::KeyPress::upKey   || k.code == juce::KeyPress::numberPad8;
    const bool down = k.code == juce::KeyPress::downKey || k.code == juce::KeyPress::numberPad2;
    if ((up || down) && ! k.press.getModifiers().isAnyModifierKeyDown())
    {
        selectNextVisibleTrack(up ? -1 : 1);
        return true;
    }
    // [ ] : 選択トラックの縦幅トグル ([ = 最大↔標準 / ] = 最小↔標準)
    if (k.exactly('[')) return toggleSelectedTrackHeight(Track::maxHeight);
    if (k.exactly(']')) return toggleSelectedTrackHeight(Track::minHeight);
    return false;
}

void MainComponent::selectNextVisibleTrack(int dir)
{
    const int count = trackManager.getTrackCount();
    // 未選択: 上=末尾 / 下=先頭 の可視トラックから始める
    int i = selectedTrack() != nullptr ? selectedTrackIndex + dir : (dir < 0 ? count - 1 : 0);
    // 閉じたフォルダ配下 (高さ 0 = 画面に出ていない) は飛ばす
    while (i >= 0 && i < count && trackManager.getTrack(i)->getTotalHeight() <= 0) i += dir;
    if (i < 0 || i >= count) return;
    trackHeaderPanel.setSelectedTrack(i);
    selectedTrackIndex = i;   // 主選択 index (setSelectedTrack は callback を呼ばない)
    timelineView.scrollTrackIntoView(i);   // 画面の外なら見える位置まで縦スクロール
}

// 選択中のトラックの高さを、extreme (最大か最小) と標準とで切り替える。複数選択中は全選択トラックへ
// 同じ高さを適用する (ドラッグ追従と同じ作法)。対象が無ければ false
bool MainComponent::toggleSelectedTrackHeight(int extreme)
{
    // 対象: ヘッダで複数選択されていれば全選択、無ければ主選択トラック単体。
    // 古い選択 (トラック削除後など) で範囲外を触らないよう [0, trackCount) に絞る。
    const auto& sel = trackHeaderPanel.getSelectedTrackIndices();
    std::vector<int> scope;
    for (int i : sel)
        if (i >= 0 && i < trackManager.getTrackCount()) scope.push_back(i);
    if (scope.empty() && selectedTrack() != nullptr) scope.push_back(selectedTrackIndex);
    if (scope.empty()) return false;

    // 目標高さは主選択 (無ければ先頭) の現在高さで決め、全対象を同じ高さへ揃える。
    const int ref = selectedTrack() != nullptr && sel.count(selectedTrackIndex) ? selectedTrackIndex : scope.front();
    const int cur = trackManager.getTrack(ref)->getMainHeight();
    const bool already = extreme == Track::maxHeight ? cur >= extreme : cur <= extreme;
    for (int i : scope) trackManager.getTrack(i)->setCustomHeight(already ? Track::defaultHeight : extreme);
    // ドラッグリサイズと同じ全更新 (markDirty + ヘッダ/タイムライン再レイアウト)
    if (trackHeaderPanel.onTrackChanged) trackHeaderPanel.onTrackChanged();
    return true;
}

// 再生位置の移動: 小節 / マーカー / スクラブ
bool MainComponent::keyMovePlayhead(const PressedKey& k)
{
    if (k.cmd || k.alt) return false;

    const bool n = k.is('n'), b = k.is('b');
    if (n || b)
    {
        const double cur = audioEngine.getCurrentPositionSeconds();
        double t = cur;
        if (k.shift)   // 次 / 前のマーカーへ
        {
            if (n ? timelineView.jumpToNextMarker(cur, t) : timelineView.jumpToPrevMarker(cur, t)) transport.seek(t);
            return true;
        }
        // 1 小節 進む / 戻る。ルーラーが描く小節線 (barAtTime / barStartSecs = テンポ/拍子の変化も反映) へ揃える
        auto& ruler = timelineView.getRuler();
        const int    bar   = ruler.barAtTime(cur);   // cur を含む 1-based 小節
        const double start = ruler.barStartSecs(bar);
        if (n)                                t = ruler.barStartSecs(bar + 1);
        else if (std::abs(cur - start) < 1e-3) t = ruler.barStartSecs(juce::jmax(1, bar - 1));   // 小節頭にいる → 前の小節
        else                                  t = start;                                        // 小節の途中 → 今の小節の頭
        transport.seek(t);
        return true;
    }

    // ; (JIS では「+」キーの位置) / + : 再生バーを進む、 − : 戻る。
    //   実際の移動は onVBlank の連続スクラブ (updatePlayheadScrub) がキー押下を毎フレーム
    //   見て、押下時間に応じた可変速で滑らかに動かす。ここではキーを消費して既定動作
    //   (ビープ/文字入力) を抑えるだけ。テンキー +/− も拾う。
    return k.text == ';' || k.text == '+' || k.text == '-'
        || k.code == juce::KeyPress::numberPadAdd || k.code == juce::KeyPress::numberPadSubtract;
}

// GRID の切り替えと全体表示
bool MainComponent::keyGridAndView(const PressedKey& k)
{
    if (! k.shift) return false;
    // Shift+0〜9: グリッド (Snap) モードを切替 (0=Off, 1=1/1, 2=1/2, ..., 9=1/16 三連)
    if (const int digit = GridKeys::digitOfShiftedKey(k.code); digit >= 0 && ! k.cmd && ! k.alt && ! k.ctrl)
    {
        if (toolbar.onSnapModeSelected) toolbar.onSnapModeSelected(digit);
        return true;
    }
    // Shift+F = 全体フィット（末尾 + 2 小節がビューに収まる）
    if (k.is('f')) { timelineView.zoomToFitAll(); return true; }
    return false;
}
