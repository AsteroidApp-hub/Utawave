// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの下の欄: 音の強さ (Velocity) と、ピッチベンド / コントロールチェンジの値。
// 音以外のイベントは ctrlMsgs に時刻順で持ち、writeNotesToClip がノートと一緒に書き戻す

#include "PianoRollEditor.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include <limits>
#include <utility>

float PianoRollEditor::velocityFromY(int y) const
{
    return juce::jlimit(kMinVelocity, 1.0f, 1.0f - (float) (y - laneTop()) / (float) juce::jmax(1, laneBottom() - laneTop()));
}

juce::String PianoRollEditor::velocityText(float velocity)
{
    return juce::String((int) std::lround(velocity * 127.0f));
}

int PianoRollEditor::hitTestVelocityBar(juce::Point<int> p) const
{
    if (p.y < laneTop()) return -1;
    for (int i = (int) notes.size() - 1; i >= 0; --i)
    {
        const auto& n = notes[(size_t) i];
        // 描画と同じく、ベロシティバーはノート開始位置 (頭) に固定
        const int barX = timeToX(n.startSec) + 2;
        if (std::abs(p.x - barX) <= 4) return i;
    }
    return -1;
}

const char* PianoRollEditor::laneShortName(CtrlLane lane)
{
    // 左ヘッダセル (幅 ~44px) に収まる短縮名。正式名称はポップアップ / ツールチップで見せる
    switch (lane)
    {
        case CtrlLane::PitchBend:  return "PB";
        case CtrlLane::Modulation: return "Mod";
        case CtrlLane::Expression: return "Exp";
        case CtrlLane::Pan:        return "Pan";
        case CtrlLane::Sustain:    return "Sus";
        case CtrlLane::Velocity:
        default:                   return "Vel";
    }
}

void PianoRollEditor::selectCtrlLane(CtrlLane lane)
{
    ctrlLane = lane;
    laneBtn.setButtonText(juce::String(laneShortName(lane)) + " "
                          + juce::String::fromUTF8(u8"▾"));
    ctrlSelActive = false;       // 範囲選択はレーン単位なので切替で解除
    ctrlValueEditor.reset();     // 数値入力中なら取消
    clearReadout();
    repaint();
}

void PianoRollEditor::showLaneMenu()
{
    juce::PopupMenu m;
    for (auto lane : { CtrlLane::Velocity, CtrlLane::PitchBend, CtrlLane::Modulation, CtrlLane::Expression, CtrlLane::Pan, CtrlLane::Sustain })
        m.addItem((int) lane + 1, laneName(lane), true, ctrlLane == lane);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&laneBtn),
        [safe = juce::Component::SafePointer<PianoRollEditor>(this)](int result)
        {
            if (auto* self = safe.getComponent(); self != nullptr && result > 0)
                self->selectCtrlLane((CtrlLane) (result - 1));
        });
}

bool PianoRollEditor::msgMatchesLane(const juce::MidiMessage& m, CtrlLane lane)
{
    switch (lane)
    {
        case CtrlLane::PitchBend:  return m.isPitchWheel();
        case CtrlLane::Modulation: return m.isController() && m.getControllerNumber() == 1;
        case CtrlLane::Expression: return m.isController() && m.getControllerNumber() == 11;
        case CtrlLane::Pan:        return m.isController() && m.getControllerNumber() == 10;
        case CtrlLane::Sustain:    return m.isController() && m.getControllerNumber() == 64;
        case CtrlLane::Velocity:
        default:                   return false;
    }
}

int PianoRollEditor::laneMessageValue(const juce::MidiMessage& m, CtrlLane lane)
{
    return lane == CtrlLane::PitchBend ? m.getPitchWheelValue() : m.getControllerValue();
}

juce::MidiMessage PianoRollEditor::makeLaneMessage(CtrlLane lane, int value, double t) const
{
    const int ch = juce::jlimit(1, 16, clip.getChannel() + 1);
    juce::MidiMessage m;
    switch (lane)
    {
        case CtrlLane::PitchBend:  m = juce::MidiMessage::pitchWheel(ch, juce::jlimit(0, 16383, value)); break;
        case CtrlLane::Modulation: m = juce::MidiMessage::controllerEvent(ch, 1,  juce::jlimit(0, 127, value)); break;
        case CtrlLane::Expression: m = juce::MidiMessage::controllerEvent(ch, 11, juce::jlimit(0, 127, value)); break;
        case CtrlLane::Pan:        m = juce::MidiMessage::controllerEvent(ch, 10, juce::jlimit(0, 127, value)); break;
        case CtrlLane::Sustain:    m = juce::MidiMessage::controllerEvent(ch, 64, value >= 64 ? 127 : 0); break;
        case CtrlLane::Velocity:
        default: break;
    }
    m.setTimeStamp(t);
    return m;
}

juce::String PianoRollEditor::laneName(CtrlLane lane) const
{
    switch (lane)
    {
        case CtrlLane::PitchBend:  return tr(u8"ピッチベンド");
        case CtrlLane::Modulation: return tr(u8"モジュレーション");
        case CtrlLane::Expression: return tr(u8"エクスプレッション");
        case CtrlLane::Pan:        return tr(u8"パン");
        case CtrlLane::Sustain:    return tr(u8"サスティーン");
        case CtrlLane::Velocity:
        default:                   return "Velocity";
    }
}

juce::String PianoRollEditor::laneValueText(CtrlLane lane, int value)
{
    switch (lane)
    {
        case CtrlLane::PitchBend:
        {
            const int c = value - 8192;   // センター 0 の ± 表示
            return (c > 0 ? "+" : "") + juce::String(c);
        }
        case CtrlLane::Pan:
            if (value == 64) return "C";
            return value < 64 ? "L" + juce::String(64 - value)
                              : "R" + juce::String(value - 64);
        case CtrlLane::Sustain:
            return value >= 64 ? "ON" : "OFF";
        default:
            return juce::String(value);
    }
}

int PianoRollEditor::laneValueFromY(int y, CtrlLane lane) const
{
    const int y0 = laneTop() + 6;
    const int y1 = laneBottom() - 6;   // コンテンツ下端 (スクロールバー帯は除く)
    const float norm = 1.0f - juce::jlimit(0.0f, 1.0f,
        (float)(y - y0) / (float) juce::jmax(1, y1 - y0));
    switch (lane)
    {
        case CtrlLane::PitchBend: return (int) std::lround(norm * 16383.0f);
        case CtrlLane::Sustain:   return norm >= 0.5f ? 127 : 0;
        default:                  return (int) std::lround(norm * 127.0f);
    }
}

int PianoRollEditor::laneValueToY(int value, CtrlLane lane) const
{
    const int y0 = laneTop() + 6;
    const int y1 = laneBottom() - 6;   // laneValueFromY と同じレンジ
    const float maxV = (lane == CtrlLane::PitchBend) ? 16383.0f : 127.0f;
    const float norm = juce::jlimit(0.0f, 1.0f, (float) value / maxV);
    return y1 - (int) std::lround(norm * (float)(y1 - y0));
}

int PianoRollEditor::laneEffectiveValueAt(double t, CtrlLane lane) const
{
    // t 時点の実効値 = 直前 (t 以下) の同レーンイベント。無ければレーンの既定値
    int v = -1;
    for (const auto& m : ctrlMsgs)
    {
        if (m.getTimeStamp() > t) break;   // ctrlMsgs は時刻順
        if (msgMatchesLane(m, lane))
            v = laneMessageValue(m, lane);
    }
    if (v >= 0) return v;
    switch (lane)
    {
        case CtrlLane::PitchBend:  return 8192;   // センター
        case CtrlLane::Expression: return 127;    // 全開 (GM 既定)
        case CtrlLane::Pan:        return 64;     // センター
        default:                   return 0;      // モジュレーション / サスティーン
    }
}

void PianoRollEditor::removeLaneEventsBetween(double t1, double t2, CtrlLane lane)
{
    ctrlMsgs.erase(std::remove_if(ctrlMsgs.begin(), ctrlMsgs.end(),
        [&](const juce::MidiMessage& m)
        {
            const double t = m.getTimeStamp();
            return t >= t1 && t <= t2 && msgMatchesLane(m, lane);
        }), ctrlMsgs.end());
}

int PianoRollEditor::insertLaneEvent(const juce::MidiMessage& m)
{
    // 時刻順を保って挿入 (laneEffectiveValueAt / 描画のステップ線が順序に依存する)
    auto it = std::upper_bound(ctrlMsgs.begin(), ctrlMsgs.end(), m.getTimeStamp(),
        [](double t, const juce::MidiMessage& x) { return t < x.getTimeStamp(); });
    return (int) std::distance(ctrlMsgs.begin(), ctrlMsgs.insert(it, m));
}

// 現在レーンの既存イベント点 (描画と同じ x=時刻 / y=値 の小さな四角) のヒットテスト。
// 最も近い点を返す (-1 = 非ヒット)。素のクリックで掴んで値/時刻をドラッグ調整できる
int PianoRollEditor::hitTestCtrlPoint(juce::Point<int> p) const
{
    int best = -1;
    int bestDist = std::numeric_limits<int>::max();
    for (int i = 0; i < (int) ctrlMsgs.size(); ++i)
    {
        const auto& m = ctrlMsgs[(size_t) i];
        if (!msgMatchesLane(m, ctrlLane)) continue;
        const int x = timeToX(m.getTimeStamp());
        const int y = laneValueToY(laneMessageValue(m, ctrlLane), ctrlLane);
        const int dx = std::abs(p.x - x);
        const int dy = std::abs(p.y - y);
        if (dx > kCtrlPointHitPx || dy > kCtrlPointHitPx) continue;
        const int d = dx * dx + dy * dy;
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return best;
}

void PianoRollEditor::applyCtrlDragPoint(juce::Point<int> pos, bool erase)
{
    const double maxT = lastLaneSec();
    double t = juce::jlimit(0.0, maxT, xToTime(pos.x));
    // GRID オン時は入力位置をグリッドへスナップ (グリッド単位の段付き入力になる)。
    // 消去はスナップしない (掃いた範囲をそのまま消す)。
    // Cmd+Option のフリー描画は GRID を無視して 10ms 間隔の滑らかな入力 (GRID:Off と同じ)
    const bool onGrid = ! ctrlFreeDraw && gridOn();
    if (!erase && onGrid)
        t = juce::jlimit(0.0, maxT, snapTimeSecs(t));
    const int v = laneValueFromY(pos.y, ctrlLane);

    // 掃いた区間の既存イベントを除去してから (erase はここまで)、新しい点を置く。
    // 速いドラッグでも隙間が出ないよう、前回点から線形補間で埋める
    // (間隔 = GRID オンならグリッド単位 / Off なら kCtrlStepSec)
    const bool hasPrev = ctrlDragLastT >= 0.0;
    const double segA = hasPrev ? juce::jmin(ctrlDragLastT, t) : t;
    const double segB = hasPrev ? juce::jmax(ctrlDragLastT, t) : t;
    // 描画では前回置いた点を残す (一緒に消すと、線を引いても最後の 1 点しか残らない)
    const bool keepA = !erase && hasPrev && t > ctrlDragLastT;
    const bool keepB = !erase && hasPrev && t < ctrlDragLastT;
    removeLaneEventsBetween(segA + (keepA ? 1e-6 : -1e-6), segB + (keepB ? -1e-6 : 1e-6), ctrlLane);

    if (!erase)
    {
        // サスティーンは 2 値 (ON/OFF) なので補間しない (掃いた区間を最後の値で埋める)
        if (hasPrev && ctrlLane != CtrlLane::Sustain)
        {
            const double span = ctrlDragLastT == t ? 1.0 : (t - ctrlDragLastT);
            auto next = [this, onGrid](double tt) { return onGrid ? nextGridLine(tt) : tt + kCtrlStepSec; };
            for (double tt = next(segA); tt < segB - 1e-6; tt = next(tt))
            {
                const double frac = juce::jlimit(0.0, 1.0, (tt - ctrlDragLastT) / span);
                const int vv = (int) std::lround(ctrlDragLastV + frac * (v - ctrlDragLastV));
                insertLaneEvent(makeLaneMessage(ctrlLane, vv, tt));
            }
        }
        insertLaneEvent(makeLaneMessage(ctrlLane, v, t));
    }

    ctrlDragLastT = t;
    ctrlDragLastV = v;
    setReadout(erase ? tr(u8"消去") : laneValueText(ctrlLane, v), pos);
}

// レーンの範囲選択内の同レーンイベントを一括削除する (Delete キー)
void PianoRollEditor::deleteCtrlSelection()
{
    if (!ctrlSelActive) return;
    snapshotForUndo();
    removeLaneEventsBetween(ctrlSelT1 - 1e-6, ctrlSelT2 + 1e-6, ctrlLane);
    ctrlSelActive = false;
    writeNotesToClip();
    repaint();
}

// ダブルクリック位置の数値直接入力 (Enter で確定 / Esc・フォーカス喪失で取消)。
// GRID オン時は入力位置をグリッドへスナップする
void PianoRollEditor::beginCtrlValueEdit(juce::Point<int> pos)
{
    const double maxT = lastLaneSec();
    double t = juce::jlimit(0.0, maxT, xToTime(pos.x));
    t = juce::jlimit(0.0, maxT, snapTimeSecs(t));
    ctrlValueEditT = t;

    ctrlValueEditor = std::make_unique<juce::TextEditor>();
    const int w = 64, h = 18;
    const int x = juce::jlimit(keyboardW, juce::jmax(keyboardW, getWidth() - w - 2), pos.x - w / 2);
    const int y = juce::jlimit(laneTop() + 1,
                               juce::jmax(laneTop() + 1,
                                          laneBottom() - h - 1),
                               pos.y - h / 2);
    ctrlValueEditor->setBounds(x, y, w, h);
    ctrlValueEditor->setFont(juce::FontOptions(12.0f));
    ctrlValueEditor->setColour(juce::TextEditor::backgroundColourId, juce::Colours::black.withAlpha(0.85f));
    ctrlValueEditor->setColour(juce::TextEditor::textColourId, juce::Colours::white);
    ctrlValueEditor->setColour(juce::TextEditor::outlineColourId, AppColours::accent);
    ctrlValueEditor->setInputRestrictions(6, "-0123456789");
    ctrlValueEditor->setJustification(juce::Justification::centred);
    // 初期値 = その位置の実効値 (ピッチベンドは ± の符号付き数値で入出力)
    const int eff = laneEffectiveValueAt(t, ctrlLane);
    ctrlValueEditor->setText(juce::String(ctrlLane == CtrlLane::PitchBend ? eff - 8192 : eff),
                             juce::dontSendNotification);
    ctrlValueEditor->selectAll();
    ctrlValueEditor->onReturnKey = [this] { closeCtrlValueEditor(true, true); };
    ctrlValueEditor->onEscapeKey = [this] { closeCtrlValueEditor(false, true); };
    ctrlValueEditor->onFocusLost = [this] { closeCtrlValueEditor(false, false); };
    addAndMakeVisible(*ctrlValueEditor);
    ctrlValueEditor->grabKeyboardFocus();
}

// 入力欄の中から呼ばれる。欄を消すと呼び出し元の関数も一緒に消えるので、ここ (本体側) で片付ける
void PianoRollEditor::closeCtrlValueEditor(bool apply, bool backToRoll)
{
    const auto closing = std::exchange(ctrlValueEditor, nullptr);
    if (closing == nullptr) return;
    if (apply) applyCtrlValueEdit(closing->getText());
    if (backToRoll && isShowing()) grabKeyboardFocus();   // 続けて Cmd+Z 等が効くように
    repaint();
}

void PianoRollEditor::applyCtrlValueEdit(const juce::String& text)
{
    if (text.trim().isEmpty()) return;
    const int raw = juce::jlimit(-100000, 100000, text.getIntValue());   // 桁違いの入力で + 8192 が桁あふれしない
    // ピッチベンドは ±8192 の符号付き入力 → 内部値 0..16383 へ (それ以外は 0..127)
    const int value = (ctrlLane == CtrlLane::PitchBend)
        ? juce::jlimit(0, 16383, raw + 8192)
        : juce::jlimit(0, 127, raw);
    snapshotForUndo();
    // 同時刻の既存イベントを置き換える (二重登録防止)
    removeLaneEventsBetween(ctrlValueEditT - 1e-4, ctrlValueEditT + 1e-4, ctrlLane);
    insertLaneEvent(makeLaneMessage(ctrlLane, value, ctrlValueEditT));
    writeNotesToClip();
}

void PianoRollEditor::setReadout(const juce::String& text, juce::Point<int> pos)
{
    if (ctrlReadout == text && (pos - ctrlReadoutPos).getDistanceFromOrigin() < 2) return;
    ctrlReadout    = text;
    ctrlReadoutPos = pos;
    repaint();
}

void PianoRollEditor::clearReadout()
{
    if (ctrlReadout.isEmpty()) return;
    ctrlReadout.clear();
    repaint();
}

void PianoRollEditor::fitVelocityArea()
{
    // 大きさが決まる前 (高さ 0) は、希望の高さをそのまま持っておく
    const int room = getHeight() > 0 ? juce::jmax(kVelMinH, getHeight() - topH() - kGridMinH) : kVelMaxH;
    velocityH = juce::jlimit(kVelMinH, juce::jmin(kVelMaxH, room), wantedVelocityH);
}

void PianoRollEditor::layoutLaneBox()
{
    // 左ヘッダセル (鍵盤列と同じ幅) の上部に収める
    laneBtn.setBounds(2, laneTop() + 3, keyboardW - 5, 17);
}
