// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの土台: 部品の組み立て / 画面の位置と時刻・音の高さの換算 / クリップとの読み書き / 追従 / ステップ入力。
// マウスは _Mouse、キーと編集は _Edit、下の欄は _Lane、描画は _Draw

#include "PianoRollEditor.h"
#include "../CallLater.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "UtawaveLookAndFeel.h"
#include <cmath>

// ── 組み立て ────────────────────────────────────────────────────────────
PianoRollEditor::PianoRollEditor(MidiClip& clipRef, double projectBpm, double initialFocusTimeSec)
    : clip(clipRef)
{
    timing.initialBpm = projectBpm;
    setWantsKeyboardFocus(true);
    rebuildNotesFromClip();
    buildGridBox();
    buildFollowAndPen();
    buildStepInput();
    buildLaneButton();
    hScrollBar.setAutoHide(false);
    hScrollBar.addListener(this);
    addAndMakeVisible(hScrollBar);
    showInitialPlace(initialFocusTimeSec);
}

using LengthChoices = std::initializer_list<std::pair<SnapMode, juce::String>>;

// 音の長さを選ぶ箱 (GRID / STEP)。項目の番号 = SnapMode + 1。三連の前に区切りを入れる
static void setupLengthBox(juce::ComboBox& box, LengthChoices choices, SnapMode chosen)
{
    for (const auto& [mode, name] : choices)
    {
        if (mode == SnapMode::QuarterT) box.addSeparator();
        box.addItem(name, (int) mode + 1);
    }
    box.setSelectedId((int) chosen + 1, juce::dontSendNotification);
    box.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff2a2d31));
    box.setColour(juce::ComboBox::textColourId,       juce::Colours::white);
    box.setColour(juce::ComboBox::arrowColourId,      juce::Colours::white);
    box.setColour(juce::ComboBox::outlineColourId,    juce::Colour(0xff555555));
    box.setWantsKeyboardFocus(false);
}

// 絵の付いた切り替えボタン。絵は 1×1 の正方形の中に描く (文字だと Windows で潰れて読みにくい)
static void setupToolButton(juce::DrawableButton& b, const juce::Path& icon, const juce::String& tooltip)
{
    b.setClickingTogglesState(true);
    b.setColour(juce::TextButton::buttonColourId,   juce::Colour(0xff2a2d31));
    b.setColour(juce::TextButton::buttonOnColourId, AppColours::accent);
    b.setColour(juce::TextButton::textColourOffId,  juce::Colours::white);
    b.setColour(juce::TextButton::textColourOnId,   juce::Colours::white);
    b.setWantsKeyboardFocus(false);
    juce::DrawablePath picture;
    picture.setPath(icon);
    picture.setFill(juce::Colours::white);
    b.setImages(&picture);
    b.setTooltip(tooltip);
}

void PianoRollEditor::buildGridBox()
{
    setupLengthBox(snapBox, { { SnapMode::Off,          tr(u8"GRID: Off") },
                              { SnapMode::Bar,          tr(u8"GRID: 1/1") },
                              { SnapMode::Half,         tr(u8"GRID: 1/2") },
                              { SnapMode::Quarter,      tr(u8"GRID: 1/4") },
                              { SnapMode::Eighth,       tr(u8"GRID: 1/8") },
                              { SnapMode::Sixteenth,    tr(u8"GRID: 1/16") },
                              { SnapMode::ThirtySecond, tr(u8"GRID: 1/32") },
                              { SnapMode::QuarterT,     tr(u8"GRID: 1/4 三連") },
                              { SnapMode::EighthT,      tr(u8"GRID: 1/8 三連") },
                              { SnapMode::SixteenthT,   tr(u8"GRID: 1/16 三連") } }, snapMode);
    snapBox.onChange = [this] { setSnapMode((SnapMode) (snapBox.getSelectedId() - 1)); };
    addAndMakeVisible(snapBox);
}

void PianoRollEditor::buildFollowAndPen()
{
    juce::Path follow;   // 再生バーの縦線と、それを追う矢印
    follow.addRectangle(0.22f, 0.18f, 0.11f, 0.64f);
    follow.addRectangle(0.42f, 0.42f, 0.28f, 0.16f);
    follow.addTriangle(0.62f, 0.26f,  0.62f, 0.74f,  0.86f, 0.50f);
    setupToolButton(followBtn, follow,
        tr(u8"再生バーに追従して自動スクロールします (手動で横スクロールすると一時停止し、再生バーが戻ると再開)") + " (F)");
    followBtn.setToggleState(pagingEnabled, juce::dontSendNotification);
    followBtn.onClick = [this]
    {
        pagingEnabled   = followBtn.getToggleState();
        followSuspended = false;
        if (onFollowToggled) onFollowToggled(pagingEnabled);
    };
    addAndMakeVisible(followBtn);

    juce::Path pen;      // 鉛筆の軸と先
    pen.addQuadrilateral(0.30f, 0.60f,  0.64f, 0.26f,  0.76f, 0.38f,  0.42f, 0.72f);
    pen.addTriangle(0.20f, 0.82f,  0.26f, 0.64f,  0.38f, 0.76f);
    setupToolButton(penBtn, pen, platformShortcutText(
        tr(u8"ペンツール: 空きエリアのクリックでノートを作成し、そのままドラッグで長さを調整 (Cmd を押している間は一時的にペンになります / ペンに関係なく Option+クリックでノート分割)")) + " (D)");
    penBtn.onClick = [this] { penMode = penBtn.getToggleState(); };
    addAndMakeVisible(penBtn);
}

// ボタンは MIDI キーボードをつないでいる間だけ (setMidiInputAvailable)、長さの箱はステップ入力の間だけ見せる
void PianoRollEditor::buildStepInput()
{
    juce::Path stairs;   // 左下から上がる階段
    stairs.addRectangle(0.16f, 0.62f, 0.22f, 0.22f);
    stairs.addRectangle(0.40f, 0.40f, 0.22f, 0.44f);
    stairs.addRectangle(0.64f, 0.18f, 0.22f, 0.66f);
    setupToolButton(stepBtn, stairs,
        tr(u8"ステップ入力: MIDIキーボードを弾くと、カーソル位置へ選んだ長さのノートを順に置きます (←/→ でカーソル移動・同時に押した鍵は和音)") + " (I)");
    stepBtn.onClick = [this] { stepModeChanged(); };
    addChildComponent(stepBtn);

    setupLengthBox(stepLenBox, { { SnapMode::Bar,          tr(u8"STEP: 1/1") },
                                 { SnapMode::Half,         tr(u8"STEP: 1/2") },
                                 { SnapMode::Quarter,      tr(u8"STEP: 1/4") },
                                 { SnapMode::Eighth,       tr(u8"STEP: 1/8") },
                                 { SnapMode::Sixteenth,    tr(u8"STEP: 1/16") },
                                 { SnapMode::ThirtySecond, tr(u8"STEP: 1/32") },
                                 { SnapMode::QuarterT,     tr(u8"STEP: 1/4 三連") },
                                 { SnapMode::EighthT,      tr(u8"STEP: 1/8 三連") },
                                 { SnapMode::SixteenthT,   tr(u8"STEP: 1/16 三連") } }, stepLenMode);
    stepLenBox.setTooltip(tr(u8"ステップ入力で置くノートの長さ"));
    stepLenBox.onChange = [this]
    {
        stepLenMode    = (SnapMode) (stepLenBox.getSelectedId() - 1);
        stepLenUserSet = true;
    };
    addChildComponent(stepLenBox);
}

void PianoRollEditor::buildLaneButton()
{
    laneBtn.setColour(juce::TextButton::buttonColourId,  juce::Colour(0xff2a2d31));
    laneBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    laneBtn.setWantsKeyboardFocus(false);
    laneBtn.setTooltip(platformShortcutText(
        tr(u8"下のレーンに表示する情報を選択します (Velocity 以外: Cmd+ドラッグで描画 (ペンツール中は Cmd 不要)・ドラッグで範囲選択して Delete で削除・Option+ドラッグで消去・ダブルクリックで数値入力)")));
    laneBtn.onClick = [this] { showLaneMenu(); };
    addAndMakeVisible(laneBtn);
    selectCtrlLane(CtrlLane::Velocity);   // ボタンの文字を入れる
}

// 開いた時に見せる所: 縦は今あるノートの真ん中 (無ければ C5)、横は渡された時刻 (再生バーの位置など)
void PianoRollEditor::showInitialPlace(double timeSec)
{
    int lowest = 127, highest = 0;
    for (const auto& n : notes) { lowest = juce::jmin(lowest, n.pitch); highest = juce::jmax(highest, n.pitch); }
    const int middle = notes.empty() ? 72 : (lowest + highest) / 2;
    scrollY = juce::jmax(0, pitchToY(middle) + scrollY - 200);
    if (timeSec < 0.0) return;
    scrollX     = juce::jmax(0, (int) (timeSec * pixelsPerSec) - 80);
    playheadSec = timeSec;
}

// ステップ入力のボタンを押した時
void PianoRollEditor::stepModeChanged()
{
    stepMode = stepBtn.getToggleState();
    stepHeldKeys.clear();
    if (stepMode)
    {
        // 長さを一度も選んでいなければ、今の GRID と同じ長さから始める
        if (! stepLenUserSet && gridOn())
        {
            stepLenMode = snapMode;
            stepLenBox.setSelectedId((int) stepLenMode + 1, juce::dontSendNotification);
        }
        // カーソルは再生バーの位置から。吸着でクリップの外へ出ると 1 つも置けないので、吸着の後にも範囲に収める
        const double from = playheadSec > -1e6 ? juce::jlimit(0.0, clipEndSec(), playheadSec) : 0.0;
        stepPosSec = juce::jlimit(0.0, clipEndSec(), snapTimeSecs(from));
    }
    stepLenBox.setVisible(stepMode);
    resized();
    repaint();
}

double PianoRollEditor::clipEndSec() const
{
    const double len = clip.getDuration();
    return len > 0.0 ? len : 1.0e9;
}

// ── クリップの中身とのやり取り ──────────────────────────────────────────
// 選択は、編集のたびに (Undo の確定 → 読み直しで) 消えないように、中身が同じノートへ付け直す。
// 強さは 7 ビットに丸められて元の値と変わるので、比べない
void PianoRollEditor::rebuildNotesFromClip()
{
    std::vector<Note> wasSelected;
    for (int idx : selected)
        if (idx < (int) notes.size()) wasSelected.push_back(notes[(size_t) idx]);

    // 番号で覚えているものはすべて無効になる
    selected.clear();
    dragOrigNotes.clear();
    velocityIdx = createdNoteIdx = ctrlPointIdx = -1;
    ctrlValueEditor.reset();
    notes.clear();
    ctrlMsgs.clear();
    hiddenNoteMsgs.clear();

    const auto& seq = clip.getSequence();
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        const auto& msg = seq.getEventPointer(i)->message;
        if (msg.isNoteOff()) continue;
        if (! msg.isNoteOn()) { ctrlMsgs.push_back(msg); continue; }
        const auto*  off   = seq.getEventPointer(seq.getIndexOfMatchingKeyUp(i));   // 無ければ nullptr
        const double start = msg.getTimeStamp();
        if (start < 0.0 || start >= clip.getDuration())
        {
            hiddenNoteMsgs.push_back(msg);
            if (off != nullptr) hiddenNoteMsgs.push_back(off->message);
            continue;
        }
        Note n;
        n.pitch    = msg.getNoteNumber();
        n.velocity = msg.getFloatVelocity();
        n.startSec = start;
        if (off != nullptr) n.durationSec = juce::jmax(kMinNoteSec, off->message.getTimeStamp() - start);
        notes.push_back(n);

        const auto same = std::find_if(wasSelected.begin(), wasSelected.end(), [&n](const Note& s)
        {
            return s.pitch == n.pitch && std::abs(s.startSec - n.startSec) < 1.0e-6 && std::abs(s.durationSec - n.durationSec) < 1.0e-6;
        });
        if (same == wasSelected.end()) continue;
        selected.insert((int) notes.size() - 1);
        wasSelected.erase(same);
    }
}

void PianoRollEditor::setTooltipsEnabled(bool enabled)
{
    // ピアノロールは独立ウィンドウ (別ピア) のため専用の TooltipWindow を持つ
    // (メイン画面の TooltipWindow は同一ピアのコンポーネントにしかチップを出さない)。
    if (enabled)
    {
        if (tooltipWin == nullptr)
        {
            // LnF は TooltipWindow より長生きする必要があるため関数ローカル static
            // (MainComponent::applyTooltipVisibility と同じ作法)
            static UtawaveLookAndFeel tooltipLnF;
            tooltipWin = std::make_unique<juce::TooltipWindow>(this);
            tooltipWin->setLookAndFeel(&tooltipLnF);
        }
    }
    else
    {
        tooltipWin.reset();
    }
}

void PianoRollEditor::setPagingEnabled(bool v)
{
    pagingEnabled   = v;
    followSuspended = false;
    followBtn.setToggleState(v, juce::dontSendNotification);
}

void PianoRollEditor::noteManualHScroll()
{
    // 手動横スクロールで再生バーがビュー外に出たらページングを一時停止する
    // (これが無いと、再生中に別の場所を見ようとスクロールした瞬間に引き戻される)。
    // ビュー内へ戻した / 再生バーが追いついたら setPlayheadPosition が自動再開する。
    if (playheadSec > -1e6)
    {
        const int phX = timeToX(juce::jmax(0.0, playheadSec));
        followSuspended = (phX < keyboardW || phX > getWidth());
    }
}

void PianoRollEditor::setPlayheadPosition(double secs)
{
    const double prev = playheadSec;
    playheadSec = secs;

    // 自動ページング: 再生バーがビュー右端を越えた (または左端より前へ戻った) ら、
    // 次のページが見えるよう横スクロールを飛ばす。設定 ON のときだけ。
    // (手動シーク = ルーラークリックはビュー内の位置なので発火しない)
    if (secs >= 0.0 && getWidth() > keyboardW)
    {
        const int phX = timeToX(secs);
        const bool inView = (phX >= keyboardW && phX <= getWidth());
        if (inView)
            followSuspended = false;  // 再生バーがビューへ戻ったら追従を再開
        if (pagingEnabled && !followSuspended && !inView)
        {
            // 再生バーをグリッド左端の少し右に置く (続き = 次ページの先頭が見える)
            const int leftMargin = 24;
            const int newScroll = juce::jmax(0,
                (int) std::round(secs * pixelsPerSec) - leftMargin);
            if (newScroll != scrollX)
            {
                scrollX = newScroll;
                updateScrollBarRange();   // hScrollBar の現在位置も同期
                repaint();
                return;
            }
        }
    }

    // 描画位置 (負値はクリップ左端にクランプ) の差分のみ repaint
    auto drawX = [this](double s) {
        return juce::jmax(keyboardW, timeToX(juce::jmax(0.0, s)));
    };
    // 未設定 (-1e9) からの遷移時は全体 repaint で確実に描画
    if (prev < -1e6 || secs < -1e6)
    {
        repaint();
        return;
    }
    const int x1 = drawX(prev) - 2;
    const int x2 = drawX(secs) + 3;
    repaint(juce::jmin(x1, x2), 0,
            std::abs(x2 - x1) + 4, getHeight());
}

PianoRollEditor::~PianoRollEditor()
{
    // 試聴中に窓が閉じられると、音を止める予約 (SafePointer) も鍵盤の mouseUp も届かず、
    // その音が鳴りっぱなしになる。ここで止めておく
    if (onPreviewNote)
    {
        if (previewActiveNote >= 0) onPreviewNote(previewActiveNote, 0.0f, false);
        if (auditionPitch >= 0 && auditionPitch != previewActiveNote)
            onPreviewNote(auditionPitch, 0.0f, false);
    }
}

// ── 座標変換 ──────────────────────────────────────────────────────────────
int PianoRollEditor::pitchToY(int pitch) const
{
    // 高い音 = 上。 maxPitch (127) を y=0 に。
    return (maxPitch - pitch) * pitchHeight - scrollY + topH();
}

int PianoRollEditor::yToPitch(int y) const
{
    const int p = maxPitch - (y - topH() + scrollY) / pitchHeight;
    return juce::jlimit(minPitch, maxPitch, p);
}

int PianoRollEditor::timeToX(double secs) const
{
    return keyboardW + (int)(secs * pixelsPerSec) - scrollX;
}

double PianoRollEditor::xToTime(int x) const
{
    return (double)(x - keyboardW + scrollX) / juce::jmax(1e-9, pixelsPerSec);
}

void PianoRollEditor::writeNotesToClip()
{
    // MIDI チャンネルはクリップ設定に従う (ドラム用 ch10 等を保持するため)。
    // JUCE の MidiMessage は 1-based を取るので 0..15 → 1..16 に変換。
    const int ch = juce::jlimit(1, 16, clip.getChannel() + 1);

    // notes は分割で末尾に断片を足すため時刻順とは限らない。並べ替えと、続いた同じ高さの音の
    // 終わりの調整は MidiNotes::writeTo が行う (これをしないと後ろの音が長さ 0 になって消える)
    std::vector<juce::MidiMessage> events;
    events.reserve(notes.size() * 2 + ctrlMsgs.size() + hiddenNoteMsgs.size());
    for (const auto& n : notes)
    {
        events.push_back(juce::MidiMessage::noteOn (ch, n.pitch, n.velocity).withTimeStamp(n.startSec));
        events.push_back(juce::MidiMessage::noteOff(ch, n.pitch).withTimeStamp(n.startSec + n.durationSec));
    }
    // ノート以外のイベント (CC / ピッチベンド等・下部レーンで編集) と、隠れているノートも書き戻す
    events.insert(events.end(), ctrlMsgs.begin(), ctrlMsgs.end());
    events.insert(events.end(), hiddenNoteMsgs.begin(), hiddenNoteMsgs.end());
    MidiNotes::writeTo(clip.getSequence(), std::move(events));
    if (onChanged) onChanged();
}

// ── プレビュー ────────────────────────────────────────────────────────────
void PianoRollEditor::firePreview(int note, float velocity, double durationSec)
{
    if (!onPreviewNote) return;
    if (previewActiveNote >= 0 && previewActiveNote != note)
    {
        onPreviewNote(previewActiveNote, 0.0f, false);
        previewActiveNote = -1;
    }
    onPreviewNote(note, juce::jlimit(0.05f, 1.0f, velocity), true);
    previewActiveNote = note;
    const int ms = juce::jlimit(50, 5000, (int)(durationSec * 1000.0));
    juce::Component::SafePointer<PianoRollEditor> safe(this);
    callLater(ms, [safe, note]
    {
        auto* self = safe.getComponent();
        if (!self || !self->onPreviewNote) return;
        if (self->previewActiveNote != note) return;
        self->onPreviewNote(note, 0.0f, false);
        self->previewActiveNote = -1;
    });
}

void PianoRollEditor::resized()
{
    // ツールバー段 (ルーラーの上) の右寄せ: GRID ComboBox、その左に ペン (アイコン) /
    // 追従 (アイコン) / ステップ (アイコン)。ステップ入力 ON の間はさらに左へ STEP 長 ComboBox。
    // 小節番号バーとは段を分けているので、機能が増えても番号と重ならない
    const int ty = 3;
    const int th = toolbarH - 6;
    snapBox.setBounds(getWidth() - 130, ty, 124, th);
    penBtn.setBounds(snapBox.getX() - 4 - 28, ty, 28, th);
    followBtn.setBounds(penBtn.getX() - 4 - 28, ty, 28, th);
    stepBtn.setBounds(followBtn.getX() - 4 - 28, ty, 28, th);
    stepLenBox.setBounds(stepBtn.getX() - 4 - 110, ty, 110, th);
    // 窓を縮めた時は下のレーンも縮め、広げたら戻す (境目が画面の外へ出ると、つかんで直せなくなる)
    fitVelocityArea();
    // 下部レーンの種類選択 (Velocity 領域の左上・velocityH に追従)
    layoutLaneBox();
    // 底部に横スクロールバー (Velocity 領域の下)
    hScrollBar.setBounds(keyboardW, laneBottom(),
                          juce::jmax(0, getWidth() - keyboardW), kScrollBarH);
    updateScrollBarRange();
}

double PianoRollEditor::contentSeconds() const
{
    // 表示すべき総時間 = クリップとノートの末尾 + 余裕 (最低 30 秒)
    double endSec = juce::jmax(30.0, clip.getDuration());
    for (auto& n : notes)
        endSec = juce::jmax(endSec, n.startSec + n.durationSec);
    return endSec + 4.0;
}

int PianoRollEditor::maxScrollX() const
{
    return juce::jmax(0, (int) std::ceil(contentSeconds() * pixelsPerSec) - juce::jmax(1, getWidth() - keyboardW));
}

void PianoRollEditor::updateScrollBarRange()
{
    const double totalPx  = contentSeconds() * pixelsPerSec;
    const double viewPx   = juce::jmax(1, getWidth() - keyboardW);
    hScrollBar.setRangeLimits(0.0, juce::jmax(viewPx, totalPx));
    hScrollBar.setCurrentRange((double) scrollX, viewPx, juce::dontSendNotification);
}

void PianoRollEditor::scrollBarMoved(juce::ScrollBar*, double newRangeStart)
{
    int newX = juce::jmax(0, (int) std::round(newRangeStart));
    if (newX != scrollX)
    {
        scrollX = newX;
        noteManualHScroll();  // 手動スクロール → 追従の一時停止判定
        repaint();
    }
}

void PianoRollEditor::setTiming(const AppSettings& project)
{
    auto sameBpm   = [](const BpmChange& a, const BpmChange& b)     { return a.timeSec == b.timeSec && a.bpm == b.bpm; };
    auto sameMeter = [](const MeterChange& a, const MeterChange& b) { return a.barIndex == b.barIndex && a.numerator == b.numerator; };
    const auto& p = project;
    if (p.initialBpm == timing.initialBpm && p.meterNumerator == timing.meterNumerator
        && std::equal(p.bpmChanges.begin(), p.bpmChanges.end(), timing.bpmChanges.begin(), timing.bpmChanges.end(), sameBpm)
        && std::equal(p.meterChanges.begin(), p.meterChanges.end(), timing.meterChanges.begin(), timing.meterChanges.end(), sameMeter))
        return;
    timing.initialBpm     = p.initialBpm;
    timing.meterNumerator = p.meterNumerator;
    timing.bpmChanges     = p.bpmChanges;
    timing.meterChanges   = p.meterChanges;
    repaint();
}

double PianoRollEditor::snapTimeSecs(double secs) const
{
    if (! gridOn()) return secs;
    const double at = clip.getStartPosition();
    const double t  = GridSnapMath::snapToGrid(at + secs, snapMode, timing.initialBpm, timing.bpmChanges,
                                               timing.meterNumerator, timing.meterChanges) - at;
    // グリッドの途中から始まるクリップで、先頭より前の線へは吸着しない。先頭の足し引きの端数も消す
    return secs >= 0.0 && t < 1.0e-9 ? 0.0 : t;
}

double PianoRollEditor::nextGridLine(double secs) const
{
    const double at = clip.getStartPosition();
    double found = secs + 0.01;
    GridSnapMath::forEachLine(at + secs + 1.0e-6, snapMode, timing, [&](double t, GridSnapMath::Line, bool onGrid, int)
    {
        if (onGrid) found = t - at;
        return ! onGrid;
    });
    return found;
}

double PianoRollEditor::beatsBetween(double a, double b) const
{
    const double at = clip.getStartPosition();
    return timing.beatsAtTime(at + b) - timing.beatsAtTime(at + a);
}

double PianoRollEditor::moveByBeats(double secs, double beats) const
{
    const double at = clip.getStartPosition();
    if (beats >= 0.0)
        return TempoMap::advance(at + secs, beats, timing.initialBpm, timing.bpmChanges) - at;
    return TempoMap::advance(0.0, juce::jmax(0.0, timing.beatsAtTime(at + secs) + beats),
                             timing.initialBpm, timing.bpmChanges) - at;
}

double PianoRollEditor::stepBeats(SnapMode mode, double secs) const
{
    if (mode != SnapMode::Bar) return GridSnapMath::gridBeats(mode);
    int bar = 1, beat = 1, num = 4, den = 4;
    timing.barAndBeatAtTime(clip.getStartPosition() + secs, bar, beat);
    timing.getMeterAtBar(bar, num, den);
    return juce::jmax(1, num);
}

// ── ステップ入力 ─────────────────────────────────────────────────────────
void PianoRollEditor::setMidiInputAvailable(bool v)
{
    midiInputAvailable = v;
    // キーボードを開き直すと、押さえていた鍵の note-off は届かない (全ての鍵を離すまで
    // カーソルが進まなくなるので、押さえている扱いを捨てる)
    stepHeldKeys.clear();
    stepBtn.setVisible(v);
    if (!v && stepMode)
    {
        // 切断されたら入力手段が無いのでステップ入力も解除する (カーソル表示も消す)
        stepMode = false;
        stepBtn.setToggleState(false, juce::dontSendNotification);
        stepHeldKeys.clear();
        repaint();
    }
    stepLenBox.setVisible(v && stepMode);
}

void PianoRollEditor::moveStepCursor(double newPos)
{
    const double clipLen = clip.getDuration();
    stepPosSec = juce::jmax(0.0, newPos);
    if (clipLen > 0.0) stepPosSec = juce::jmin(stepPosSec, clipLen);
    // カーソルがビュー外へ出たら追いかける (置いた続きが常に見える)
    const int x = timeToX(stepPosSec);
    if (x < keyboardW || x > getWidth() - 40)
    {
        scrollX = juce::jmax(0, (int) std::round(stepPosSec * pixelsPerSec) - 80);
        updateScrollBarRange();
    }
    repaint();
}

// MIDI キーボードのノートを受けてカーソル位置へノートを置く (MainComponent から message
// thread で呼ばれる)。同時に押した鍵は同じ開始位置 (stepChordPos) に和音として置き、
// 全ての鍵が離れた時点でカーソルを 1 ステップ進める (一般的な DAW のステップ入力と同じ)。
void PianoRollEditor::handleStepInputMidi(int note, float velocity, bool isOn)
{
    if (!stepMode) return;
    if (!isOn)
    {
        // 対応する note-on を受けていない迷子 note-off (S トグル前から押していた鍵等) では
        // 進めない — 空集合のまま advance すると stale な stepChordPos へカーソルが飛ぶ
        if (stepHeldKeys.erase(note) > 0 && stepHeldKeys.empty())
            moveStepCursor(moveByBeats(stepChordPos, stepBeats(stepLenMode, stepChordPos)));
        return;
    }

    if (stepHeldKeys.empty())
    {
        stepChordPos = stepPosSec;
        selected.clear();   // 新しいステップ = 新しい和音の選択に切り替える
    }
    stepHeldKeys.insert(note);

    snapshotForUndo();
    // クリップ末尾に着いたら、複製/貼り付けと同じくクリップを次の小節境界まで延ばして置き続ける
    // (旧実装は末尾で何も言わずに捨てていた。ダブルクリックで作る 1 小節のクリップだと
    //  2 小節目以降のメロディが入力できなかった)
    const double len = moveByBeats(stepChordPos, stepBeats(stepLenMode, stepChordPos)) - stepChordPos;
    extendClipToFit(stepChordPos + len);
    const double newClipLen = clip.getDuration();
    if (stepChordPos >= newClipLen - 0.01)
        return;   // 後ろのクリップの頭まで来た (そこから先へは延ばさない)
    Note n;
    n.pitch       = juce::jlimit(0, 127, note);
    n.velocity    = juce::jlimit(0.05f, 1.0f, velocity);
    n.startSec    = stepChordPos;
    n.durationSec = juce::jmax(kMinNoteSec, (newClipLen > 0.0) ? juce::jmin(len, newClipLen - stepChordPos) : len);
    notes.push_back(n);
    selected.insert((int) notes.size() - 1);
    writeNotesToClip();
    repaint();
}
