// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの編集: キー操作 / 選んだノートへの命令 / 元に戻す

#include "PianoRollEditor.h"
#include "../Localisation.h"
#include "GridKeys.h"
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

// ── キー ────────────────────────────────────────────────────────────────
bool PianoRollEditor::keyPressed(const juce::KeyPress& k)
{
    // Space = 再生 / 停止。別の窓なので、メイン画面のキー操作には届かない (Mac は GlobalKeyMonitor が先に受け取る)
    if (k == juce::KeyPress::spaceKey)
    {
        if (onTogglePlay) onTogglePlay();
        return true;
    }
    // ドラッグ中は編集のキーを受けない (選択やノートが変わると、ドラッグが控えた元の値と食い違う)
    if (dragMode != DragMode::None) return true;

    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
    {
        if (ctrlLane != CtrlLane::Velocity && ctrlSelActive) deleteCtrlSelection();   // 下の欄で範囲を選んでいれば、そちら
        else                                                 deleteSelected();
        return true;
    }
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() && keyWithCommand(k)) return true;
    if (keyArrow(k)) return true;
    if (! mods.isAnyModifierKeyDown()) return keyAlone(k);
    if (mods.isShiftDown() && ! mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown())
        if (const int digit = GridKeys::digitOfShiftedKey(k.getKeyCode()); digit >= 0)
        {
            snapBox.setSelectedId(digit + 1, juce::dontSendNotification);
            setSnapMode((SnapMode) digit);
            return true;
        }
    return false;
}

bool PianoRollEditor::keyWithCommand(const juce::KeyPress& k)
{
    const bool shift = k.getModifiers().isShiftDown();
    switch (k.getKeyCode())
    {
        case 'A': selectAll();         return true;
        case 'C': copySelected();      return true;
        case 'X': cutSelected();       return true;
        case 'V': pasteAtPlayhead();   return true;
        case 'D': duplicateSelected(); return true;
        case 'Z': case 'z': undoOrRedo(shift); return true;
        case 'Y': case 'y': if (shift) return false; undoOrRedo(true); return true;
        default:  return false;
    }
}

// ←→ = 時間 / ↑↓ = 半音 (Shift でオクターブ)。ステップ入力中の ←→ は入力する位置を 1 つ動かす (→ = 休符)
bool PianoRollEditor::keyArrow(const juce::KeyPress& k)
{
    const auto mods  = k.getModifiers();
    const int  code  = k.getKeyCode();
    const bool octave = mods.isShiftDown() && ! mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown();
    if (code == juce::KeyPress::upKey)   { nudgeSelected(0.0, octave ?  12 :  1); return true; }
    if (code == juce::KeyPress::downKey) { nudgeSelected(0.0, octave ? -12 : -1); return true; }
    if (code != juce::KeyPress::leftKey && code != juce::KeyPress::rightKey) return false;

    const bool left = code == juce::KeyPress::leftKey;
    if (! stepMode || mods.isAnyModifierKeyDown()) nudgeSelected(left ? -0.01 : 0.01, 0);
    else if (left) moveStepCursor(moveByBeats(stepPosSec, -stepBeats(stepLenMode, stepPosSec - 0.001)));   // 1/1 は手前の小節の長さ
    else           moveStepCursor(moveByBeats(stepPosSec,  stepBeats(stepLenMode, stepPosSec)));
    return true;
}

// F 追従 / D ペン / I ステップ入力 (ボタンを押したのと同じ) / L レガート / Q クォンタイズ。
// Space・S・R・Q (録音中) は、Mac では GlobalKeyMonitor が先に受け取るので、ここへは届かないことがある
bool PianoRollEditor::keyAlone(const juce::KeyPress& k)
{
    auto toggle = [](juce::Button& b) { b.setToggleState(! b.getToggleState(), juce::sendNotification); };
    switch (juce::CharacterFunctions::toUpperCase((juce::juce_wchar) k.getKeyCode()))
    {
        case 'F': toggle(followBtn);  return true;
        case 'D': toggle(penBtn);     return true;
        case 'I': if (! midiInputAvailable) return false; toggle(stepBtn); return true;
        case 'L': legatoSelected();   return true;
        case 'Q': quantizeSelected(); return true;
        default:  return false;
    }
}

// ── 元に戻す ────────────────────────────────────────────────────────────
// 1 回の編集 = クリップの中身を丸ごと差し替える。窓を閉じて開き直した後でも戻せるように、編集画面は覚えず、
// onReload がその時に開いている画面を探して読み直させる
namespace
{
    class MidiNotesAction : public juce::UndoableAction
    {
    public:
        struct State { juce::MidiMessageSequence events; double duration { 0.0 }; };

        MidiNotesAction(MidiClip& c, std::function<void(MidiClip*)> reload, State b, State a)
            : clip(c), onReload(std::move(reload)), before(std::move(b)), after(std::move(a)) {}

        bool perform() override { return apply(after); }
        bool undo()    override { return apply(before); }

    private:
        bool apply(const State& s)
        {
            if (s.duration > 0.0) clip.setDuration(s.duration);   // 複製などで自動で延ばした長さも戻す
            auto& events = clip.getSequence();
            events.clear();
            events.addSequence(s.events, 0.0);
            events.updateMatchedPairs();
            if (onReload) onReload(&clip);
            return true;
        }

        MidiClip& clip;
        std::function<void(MidiClip*)> onReload;
        State before, after;
    };

    bool sameEvents(const juce::MidiMessageSequence& a, const juce::MidiMessageSequence& b)
    {
        if (a.getNumEvents() != b.getNumEvents()) return false;
        for (int i = 0; i < a.getNumEvents(); ++i)
        {
            const auto& x = a.getEventPointer(i)->message;
            const auto& y = b.getEventPointer(i)->message;
            if (std::abs(x.getTimeStamp() - y.getTimeStamp()) > 1.0e-9 || x.getRawDataSize() != y.getRawDataSize()
                || std::memcmp(x.getRawData(), y.getRawData(), (size_t) x.getRawDataSize()) != 0)
                return false;
        }
        return true;
    }
}

// 編集の前に呼ぶ。続けて行う変更は 1 回分にまとめ、次のメッセージで確定する
void PianoRollEditor::snapshotForUndo()
{
    if (externalUndoManager == nullptr || pendingCommit) return;
    pendingCommit    = true;
    pendingBeforeSeq = clip.getSequence();
    pendingBeforeDur = clip.getDuration();
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<PianoRollEditor>(this)]
    {
        if (auto* self = safe.getComponent()) self->commitPendingUndoAction();
    });
}

void PianoRollEditor::commitPendingUndoAction()
{
    if (! pendingCommit || externalUndoManager == nullptr || gestureActive) return;   // ドラッグ中は mouseUp が呼び直す
    pendingCommit = false;
    const auto before = std::exchange(pendingBeforeSeq, {});
    // 選んだだけで何も変わっていなければ積まない (何も起きない Undo が挟まる)
    if (sameEvents(before, clip.getSequence()) && std::abs(pendingBeforeDur - clip.getDuration()) < 1.0e-9) return;
    externalUndoManager->beginNewTransaction("Edit MIDI notes");
    externalUndoManager->perform(new MidiNotesAction(clip, externalReloadCallback, { before, pendingBeforeDur },
                                                     { clip.getSequence(), clip.getDuration() }));
}

// 履歴はメイン画面と共通。音声の編集が戻ることもあるので、終わったらメイン画面にも知らせる (選択の後始末をする)
void PianoRollEditor::undoOrRedo(bool redo)
{
    if (externalUndoManager == nullptr) return;
    commitPendingUndoAction();
    if (externalUndoAllowed && ! externalUndoAllowed()) return;
    if ((redo ? externalUndoManager->redo() : externalUndoManager->undo()) && externalUndoRedoCallback)
        externalUndoRedoCallback();
}

// ── 選んだノートへの命令 ────────────────────────────────────────────────
// 命令の対象: 選んだノート。1 つも選んでいなければ全部
std::vector<int> PianoRollEditor::targetNotes() const
{
    if (! selected.empty()) return { selected.begin(), selected.end() };
    std::vector<int> all(notes.size());
    std::iota(all.begin(), all.end(), 0);
    return all;
}

// 命令 1 つ分。何も変わらなければ、クリップも Undo の履歴も触らない
void PianoRollEditor::changeNotes(const std::function<void()>& change)
{
    snapshotForUndo();
    const auto before = notes;
    change();
    if (notes == before) { notes = before; return; }   // 計算の端数も残さない
    writeNotesToClip();
    repaint();
}

void PianoRollEditor::eraseNotes(const std::set<int>& indices)
{
    for (auto it = indices.rbegin(); it != indices.rend(); ++it)
        notes.erase(notes.begin() + *it);
    selected.clear();   // 番号が振り直されるので選択は外す
}

int PianoRollEditor::addSelectedNote(const Note& n)
{
    notes.push_back(n);
    const int idx = (int) notes.size() - 1;
    selected.insert(idx);
    return idx;
}

// 長さを決める (クリップの終わりまで・最短 kMinNoteSec)。端数だけの違いなら触らない
void PianoRollEditor::setNoteLength(Note& n, double secs) const
{
    secs = juce::jmax(kMinNoteSec, juce::jmin(secs, clipEndSec() - n.startSec));
    if (std::abs(secs - n.durationSec) >= 1e-9) n.durationSec = secs;
}

void PianoRollEditor::selectAll()
{
    ctrlSelActive = false;   // 直後の Delete が下の欄に効かないように
    selected.clear();
    for (int i = 0; i < (int) notes.size(); ++i) selected.insert(i);
    repaint();
}

void PianoRollEditor::deleteSelected()
{
    if (selected.empty()) return;
    changeNotes([this] { eraseNotes(std::set<int>(selected)); });
}

// その場所に 1 つ作って選ぶ。クリップの外なら作らず -1
int PianoRollEditor::createNoteAt(juce::Point<int> pos)
{
    const double start = snapTimeSecs(juce::jmax(0.0, xToTime(pos.x)));
    if (start >= clipEndSec()) return -1;
    snapshotForUndo();
    Note n;
    n.pitch    = yToPitch(pos.y);
    n.startSec = juce::jmin(start, clipEndSec() - kMinNoteSec);
    setNoteLength(n, gridOn() ? juce::jmax(0.05, moveByBeats(start, stepBeats(snapMode, start)) - start) : defaultNoteDurSec);
    selected.clear();
    return addSelectedNote(n);
}

// クリックした位置ちょうどで 2 つに分ける。グリッドには合わせない (線へずれると、続けて切った時に片方が縮んで見える)
void PianoRollEditor::splitNoteAt(int noteIdx, double secs)
{
    const Note whole = notes[(size_t) noteIdx];
    const double end = whole.startSec + whole.durationSec;
    if (secs <= whole.startSec + kMinNoteSec || secs >= end - kMinNoteSec) return;   // 端に近すぎる
    changeNotes([&]
    {
        notes[(size_t) noteIdx].durationSec = secs - whole.startSec;
        Note right = whole;
        right.startSec    = secs;
        right.durationSec = end - secs;
        selected = { noteIdx };
        addSelectedNote(right);
    });
}

void PianoRollEditor::nudgeSelected(double secs, int semis)
{
    if (selected.empty()) return;
    std::vector<Note> group;
    for (int idx : selected) group.push_back(notes[(size_t) idx]);
    int pitch = semis;
    clampGroupMove(group, secs, pitch);
    if (pitch != semis) pitch = 0;   // 音域の端では動かさない (オクターブ移動が半端な音程にならない)
    changeNotes([&]
    {
        for (int idx : selected)
        {
            notes[(size_t) idx].startSec += secs;
            notes[(size_t) idx].pitch    += pitch;
        }
    });
    if (selected.size() != 1 || semis == 0) return;
    const auto& n = notes[(size_t) *selected.begin()];
    firePreview(n.pitch, n.velocity, juce::jmin(0.4, n.durationSec));
}

// 選んだノートを、次に始まるノート (高さは問わない) の頭まで伸ばす。もう届いているものは縮めない
void PianoRollEditor::legatoSelected()
{
    if (selected.empty()) return;
    changeNotes([this]
    {
        for (int idx : selected)
        {
            auto& n = notes[(size_t) idx];
            double next = std::numeric_limits<double>::max();
            for (const auto& other : notes)
                if (other.startSec > n.startSec + 1.0e-6) next = juce::jmin(next, other.startSec);
            if (next < std::numeric_limits<double>::max()) n.durationSec = juce::jmax(n.durationSec, next - n.startSec);
        }
    });
}

// 始まりをグリッドに合わせる。長さは変えない (クリップの終わりからはみ出す分だけ短くする)
void PianoRollEditor::quantizeSelected()
{
    if (! gridOn() || notes.empty()) return;
    changeNotes([this]
    {
        for (int idx : targetNotes())
        {
            auto& n = notes[(size_t) idx];
            const double start = juce::jlimit(0.0, juce::jmax(0.0, clipEndSec() - kMinNoteSec), snapTimeSecs(n.startSec));
            if (std::abs(start - n.startSec) < 1.0e-9) continue;
            n.startSec = start;
            setNoteLength(n, n.durationSec);
        }
    });
}

// 終わりをグリッドに合わせる。長さが 0 になる時は、始まりの次の線まで伸ばす
void PianoRollEditor::quantizeNoteEnds()
{
    if (! gridOn() || notes.empty()) return;
    changeNotes([this]
    {
        for (int idx : targetNotes())
        {
            auto& n = notes[(size_t) idx];
            double end = snapTimeSecs(n.startSec + n.durationSec);
            if (end <= n.startSec + 1e-9) end = nextGridLine(n.startSec);
            setNoteLength(n, end - n.startSec);
        }
    });
}

// 選んだノートの長さを、いちばん早く始まるノートに揃える
void PianoRollEditor::equalizeLengths()
{
    if (selected.size() < 2) return;
    const int first = *std::min_element(selected.begin(), selected.end(), [this](int a, int b)
                                        { return notes[(size_t) a].startSec < notes[(size_t) b].startSec; });
    changeNotes([&]
    {
        for (int idx : selected)
            if (idx != first) setNoteLength(notes[(size_t) idx], notes[(size_t) first].durationSec);
    });
}

// 同じ高さのノートの重なりを無くす。前のノートは次の頭で切り、丸ごと隠れている (か同じ所で始まる) ものは後ろを消す
void PianoRollEditor::resolveOverlaps()
{
    changeNotes([this]
    {
        std::map<int, std::vector<int>> byPitch;
        for (int idx : targetNotes()) byPitch[notes[(size_t) idx].pitch].push_back(idx);
        std::set<int> hidden;
        for (auto& [pitch, line] : byPitch)
        {
            std::sort(line.begin(), line.end(), [this](int a, int b) { return notes[(size_t) a].startSec < notes[(size_t) b].startSec; });
            Note* front = nullptr;   // 直前に残したノート
            for (int idx : line)
            {
                auto& n = notes[(size_t) idx];
                const double frontEnd = front != nullptr ? front->startSec + front->durationSec : 0.0;
                if (front != nullptr && n.startSec < frontEnd - 1e-9)
                {
                    if (n.startSec + n.durationSec <= frontEnd + 1e-9 || n.startSec <= front->startSec + kMinNoteSec)
                    {
                        hidden.insert(idx);
                        continue;
                    }
                    front->durationSec = juce::jmax(kMinNoteSec, n.startSec - front->startSec);
                }
                front = &n;
            }
        }
        if (! hidden.empty()) eraseNotes(hidden);
    });
}

// ── コピーと貼り付け ────────────────────────────────────────────────────
void PianoRollEditor::copySelected()
{
    if (selected.empty()) return;   // 何も選んでいなければ、前にコピーしたものを残す
    clipboard.clear();
    for (int i : selected) clipboard.push_back(notes[(size_t) i]);
    clipboardMinStart = std::min_element(clipboard.begin(), clipboard.end(), [](const Note& a, const Note& b)
                                         { return a.startSec < b.startSec; })->startSec;
}

void PianoRollEditor::cutSelected()
{
    copySelected();
    deleteSelected();
}

// 再生バーがクリップの中ならそこへ、外なら今あるノートの後ろへ
void PianoRollEditor::pasteAtPlayhead()
{
    if (clipboard.empty()) return;
    double to = playheadSec;
    if (to < 0.0 || to >= clip.getDuration())
    {
        to = 0.0;
        for (const auto& n : notes) to = juce::jmax(to, n.startSec + n.durationSec);
    }
    auto copies = clipboard;
    for (auto& n : copies) n.startSec += to - clipboardMinStart;
    addCopies(copies);
}

// 選んだノートを、選んだ範囲の長さだけ後ろへずらして複製する。グリッドが ON なら長さをグリッドの倍数へ切り上げ、
// 複製が拍に乗るようにする。複製した方を選ぶので、続けて押すと並べていける
void PianoRollEditor::duplicateSelected()
{
    if (selected.empty()) return;
    std::vector<Note> copies;
    double from = std::numeric_limits<double>::max(), to = 0.0;
    for (int idx : selected)
    {
        const auto& n = copies.emplace_back(notes[(size_t) idx]);
        from = juce::jmin(from, n.startSec);
        to   = juce::jmax(to, n.startSec + n.durationSec);
    }
    // ずらす量は拍で数える (途中でテンポが変わる曲でも、複製が拍に乗る)
    double span = beatsBetween(from, to);
    if (span <= 0.0) return;
    if (gridOn())
    {
        const double unit = stepBeats(snapMode, from);
        span = std::ceil(span / unit - 1e-6) * unit;
    }
    for (auto& n : copies)
    {
        const double end = moveByBeats(n.startSec + n.durationSec, span);
        n.startSec    = moveByBeats(n.startSec, span);
        n.durationSec = juce::jmax(kMinNoteSec, end - n.startSec);
    }
    addCopies(copies);
}

// 足して選ぶ。クリップの終わりを越えたらクリップを延ばし、延ばせない所 (次のクリップ) からはみ出す分は短くするか捨てる
void PianoRollEditor::addCopies(const std::vector<Note>& copies)
{
    snapshotForUndo();
    double end = 0.0;
    for (const auto& n : copies) end = juce::jmax(end, n.startSec + n.durationSec);
    extendClipToFit(end);
    const double clipLen = clip.getDuration();
    selected.clear();
    for (auto n : copies)
    {
        if (n.startSec >= clipLen - kMinNoteSec) continue;
        n.durationSec = juce::jmin(n.durationSec, clipLen - n.startSec);
        addSelectedNote(n);
    }
    writeNotesToClip();
    repaint();
}

// 複数ノートをまとめて動かす時の移動量を、全員がクリップの範囲と音域に収まる所で止める。
// 1 音ずつ端で止めると、端に着いた音だけが詰まって和音やリズムの形が崩れる
void PianoRollEditor::clampGroupMove(const std::vector<Note>& origs, double& dt, int& dPitch) const
{
    if (origs.empty()) return;
    double minStart = origs.front().startSec, maxEnd = 0.0;
    int lo = origs.front().pitch, hi = lo;
    for (const auto& o : origs)
    {
        minStart = juce::jmin(minStart, o.startSec);
        maxEnd   = juce::jmax(maxEnd, o.startSec + o.durationSec);
        lo = juce::jmin(lo, o.pitch);
        hi = juce::jmax(hi, o.pitch);
    }
    const double clipLen = clip.getDuration();
    if (clipLen > 0.0) dt = juce::jmin(dt, juce::jmax(0.0, clipLen - maxEnd));
    dt     = juce::jmax(dt, juce::jmin(0.0, -minStart));
    dPitch = juce::jlimit(juce::jmin(0, minPitch - lo), juce::jmax(0, maxPitch - hi), dPitch);
}

// ノートの終端 (クリップ相対秒) がクリップ末尾を越えるなら、クリップを次の小節境界まで延ばす。
// クリップ範囲は常に小節単位の不変条件を守るため、タイムラインの小節線へ切り上げる。undo は MidiNotesAction の beforeDur が戻す
void PianoRollEditor::extendClipToFit(double noteEndSec)
{
    const double clipLen = clip.getDuration();
    if (clipLen <= 0.0 || noteEndSec <= clipLen + 1e-9) return;
    const double absEnd  = clip.getStartPosition() + noteEndSec;
    double newDur = clipLen;
    GridSnapMath::forEachLine(absEnd - 1.0e-6, SnapMode::Bar, timing, [&](double t, GridSnapMath::Line kind, bool, int)
    {
        if (kind != GridSnapMath::Line::Bar) return true;
        newDur = t - clip.getStartPosition();
        return false;
    });
    if (nextClipStartAbs)
        newDur = juce::jmin(newDur, nextClipStartAbs() - clip.getStartPosition());
    newDur = juce::jmax(newDur, clipLen);
    // 右端を縮めて隠してあったノート/コントロールは、延ばした分に入るなら捨てる
    // (残すと、消したつもりの音が複製や貼り付けのはずみで鳴り出す。Undo では元に戻る)
    auto revealed = [clipLen, newDur](const juce::MidiMessage& m)
    { return m.getTimeStamp() >= clipLen && m.getTimeStamp() < newDur; };
    ctrlMsgs.erase(std::remove_if(ctrlMsgs.begin(), ctrlMsgs.end(), revealed), ctrlMsgs.end());
    for (size_t i = 0; i < hiddenNoteMsgs.size();)
    {
        if (! hiddenNoteMsgs[i].isNoteOn() || ! revealed(hiddenNoteMsgs[i])) { ++i; continue; }
        const bool hasOff = i + 1 < hiddenNoteMsgs.size() && hiddenNoteMsgs[i + 1].isNoteOff();   // on の直後が対の off
        hiddenNoteMsgs.erase(hiddenNoteMsgs.begin() + (std::ptrdiff_t) i,
                             hiddenNoteMsgs.begin() + (std::ptrdiff_t) (i + (hasOff ? 2 : 1)));
    }
    clip.setDuration(newDur);
}

// ノート/選択の右クリックメニュー (終端クォンタイズ・長さ揃え・重なり解消などの
// キー割当の無い編集コマンドの入口。既存ショートカットのある操作もヒント付きで並べる)
void PianoRollEditor::showNoteContextMenu()
{
    juce::PopupMenu m;
    m.addItem(1, tr(u8"クォンタイズ (開始位置)") + "  (Q)", gridOn());
    m.addItem(2, tr(u8"終端をグリッドへ"), gridOn());
    m.addItem(3, tr(u8"長さを揃える"), selected.size() >= 2);
    m.addItem(4, tr(u8"重なりを解消"));
    m.addSeparator();
    m.addItem(5, tr(u8"レガート") + "  (L)");
    m.addItem(6, tr(u8"複製") + platformShortcutText("  (Cmd+D)"));
    m.addSeparator();
    m.addItem(7, tr(u8"削除") + "  (Delete)");

    m.showMenuAsync(juce::PopupMenu::Options(),
        [safe = juce::Component::SafePointer<PianoRollEditor>(this)](int result)
        {
            auto* self = safe.getComponent();
            if (self == nullptr) return;
            switch (result)
            {
                case 1: self->quantizeSelected(); break;
                case 2: self->quantizeNoteEnds(); break;
                case 3: self->equalizeLengths(); break;
                case 4: self->resolveOverlaps(); break;
                case 5: self->legatoSelected(); break;
                case 6: self->duplicateSelected(); break;
                case 7: self->deleteSelected(); break;
                default: break;
            }
        });
}

void PianoRollEditor::reloadNotesFromClip()
{
    rebuildNotesFromClip();
    repaint();
    if (onChanged) onChanged();
}
