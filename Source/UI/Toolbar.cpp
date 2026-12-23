// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "Toolbar.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "ActionMenu.h"
#include "TapTempoDialog.h"

// ── 組み立て ────────────────────────────────────────────────────────
TransportBar::TransportBar()
{
    addTransport();
    addTempoAndAudio();
    addFileButtons();
    addTools();
    addGrid();
    addRecordingLeadIn();
    addDisplays();
    setToolMode(2);   // 両方 (リンク)
    updatePlayButton();
}

// キーボードのフォーカスは取らない (取ると、押した後のショートカットがボタンに吸われる)
void TransportBar::add(juce::TextButton& b, const juce::String& text, const juce::String& tooltip, std::function<void()> click)
{
    b.setButtonText(text);
    b.setTooltip(tooltip);
    b.setWantsKeyboardFocus(false);
    b.onClick = std::move(click);
    addAndMakeVisible(b);
}

namespace
{
void colour(juce::TextButton& b, juce::Colour back, juce::Colour text)
{
    b.setColour(juce::TextButton::buttonColourId,   back);
    b.setColour(juce::TextButton::buttonOnColourId, back.brighter(0.2f));
    b.setColour(juce::TextButton::textColourOffId,  text);
    b.setColour(juce::TextButton::textColourOnId,   text);
}

const juce::Colour kBlue { 0xff5a8aaa };

// 使っている間だけ色が付くボタン
void colourWhenOn(juce::TextButton& b, juce::Colour on)
{
    colour(b, AppColours::buttonBg, AppColours::textDim);
    b.setColour(juce::TextButton::buttonOnColourId, on);
    b.setColour(juce::TextButton::textColourOnId,   juce::Colours::white);
}
}

void TransportBar::addTransport()
{
    colour(rewindBtn, AppColours::buttonBg,  AppColours::text);
    colour(stopBtn,   AppColours::buttonBg,  AppColours::text);
    colour(playBtn,   AppColours::playGreen, juce::Colours::white);
    colour(recBtn,    AppColours::recRed,    juce::Colours::white);
    rewindBtn.setLookAndFeel(&rewindLook);
    stopBtn  .setLookAndFeel(&stopLook);
    playBtn  .setLookAndFeel(&playLook);
    recBtn   .setLookAndFeel(&recordLook);
    add(rewindBtn, {}, tr(u8"先頭に戻る"),              [this] { callCopied(onRewind); });
    add(stopBtn,   {}, tr(u8"停止 (S)"),                [this] { callCopied(onStop); });
    add(playBtn,   {}, {},                              [this] { callCopied(onPlay); });   // 説明は updatePlayButton が付ける
    add(recBtn,    {}, tr(u8"録音開始 / 停止 (R)"),     [this] { callCopied(onRecord); });
}

void TransportBar::addTempoAndAudio()
{
    colour(tapTempoBtn, AppColours::buttonBg, AppColours::textDim);
    add(tapTempoBtn, "TAP", tr(u8"クリックでタップ計測ウィンドウを開く（TAP ボタン連打で計測）"), [this] { openTapTempo(); });

    colourWhenOn(metronomeBtn, juce::Colour(0xff44aa88));
    metronomeBtn.setClickingTogglesState(true);
    metronomeBtn.addMouseListener(this, false);   // 右クリックで設定を開く (mouseDown)
    add(metronomeBtn, "CLICK", platformShortcutText(tr(u8"メトロノームのオン/オフ（Option+C・右クリックで音色・音量を設定）")),
        [this] { callCopied(onMetronomeToggle, metronomeBtn.getToggleState()); });

    colour(audioSettingsBtn, AppColours::buttonBg, AppColours::text);
    add(audioSettingsBtn, "AUDIO", tr(u8"マイクやスピーカーなどオーディオ機器の設定です。音が出ない・録音できないときはここで入力と出力を選びます"),
        [this] { callCopied(onAudioSettings); });

    loopBtn.setLookAndFeel(&loopLook);
    loopBtn.setClickingTogglesState(true);
    add(loopBtn, {}, tr(u8"ループ再生のオン/オフ"), [this] { callCopied(onLoopToggle, loopBtn.getToggleState()); });
}

void TransportBar::addFileButtons()
{
    for (auto* b : { &prefsBtn, &importBtn, &exportBtn }) colour(*b, AppColours::buttonBg, AppColours::text);
    add(prefsBtn,  "SETTING", platformShortcutText(tr(u8"アプリ全体の設定です。録音・保存・表示などの動作を細かく変更できます (Cmd+,)")),
        [this] { callCopied(onPreferences); });
    add(importBtn, "IMPORT",  platformShortcutText(tr(u8"オーディオ / MIDI ファイルを読み込みます (Cmd+I)")),
        [this] { callCopied(onImport); });
    add(exportBtn, "EXPORT",  platformShortcutText(tr(u8"ファイルの書き出しのウィンドウを表示します (Cmd+E)")),
        [this] { callCopied(onExport); });
}

void TransportBar::addTools()
{
    clickToolBtn.setLookAndFeel(&clickToolLook);
    linkToolBtn .setLookAndFeel(&linkToolLook);
    rangeToolBtn.setLookAndFeel(&rangeToolLook);
    add(clickToolBtn, {}, tr(u8"クリック/移動ツールのみ"),                           [this] { callCopied(onToolModeChanged, 0); });
    add(linkToolBtn,  {}, tr(u8"リンク: 両方のツールを併用（スマートツール）"),     [this] { callCopied(onToolModeChanged, 2); });
    add(rangeToolBtn, {}, tr(u8"範囲選択ツールのみ"),                                [this] { callCopied(onToolModeChanged, 1); });
}

void TransportBar::addGrid()
{
    colourWhenOn(snapBtn, kBlue);
    add(snapBtn, "GRID: Off", platformShortcutText(tr(
        u8"クリップの移動・リサイズや範囲選択をグリッド線に吸着します（クリックで間隔を選択・リサイズ中は Cmd で一時解除）")), [this]
    {
        // SnapMode の並び
        const juce::String names[] { "Off", tr(u8"1/1    小節"), tr(u8"1/2    二分音符"), tr(u8"1/4    四分音符"), tr(u8"1/8    八分音符"),
                                     tr(u8"1/16   十六分音符"), tr(u8"1/32   三十二分音符"),
                                     tr(u8"1/4 T  四分三連"), tr(u8"1/8 T  八分三連"), tr(u8"1/16 T 十六分三連") };
        ActionMenu m;
        for (int i = 0; i < (int) std::size(names); ++i)
        {
            if (i == 1 || i == 7) m.separator();
            m.add(names[i], [this, i] { callCopied(onSnapModeSelected, i); });
        }
        m.showUnder(snapBtn, snapBtn);
    });
}

// 録音に入る前に、手前から再生する長さ (カウントインとプリロールは、どちらか片方だけ)
void TransportBar::addRecordingLeadIn()
{
    const auto choices = [](juce::TextButton& under, std::initializer_list<std::pair<juce::String, std::function<void()>>> items)
    {
        ActionMenu m;
        for (auto& [text, action] : items) { m.add(text, action); if (&text == &items.begin()->first) m.separator(); }
        m.showUnder(under, under);
    };
    for (auto* b : { &countInBtn, &preRollBtn })
    {
        colourWhenOn(*b, kBlue);
        b->setLookAndFeel(&smallTextLook);
    }
    add(countInBtn, "C-IN: Off", tr(u8"録音ボタンを押すと、指定した小節数ぶん手前から再生してから録音に入ります。プリロールとは同時に使えません"), [this, choices]
    {
        const auto bars = [this](int n) { return [this, n] { callCopied(onCountInChanged, n); }; };
        choices(countInBtn, { { tr(u8"なし"), bars(0) }, { tr(u8"1 小節"), bars(1) }, { tr(u8"2 小節"), bars(2) }, { tr(u8"4 小節"), bars(4) } });
    });
    add(preRollBtn, "PRE: Off", tr(u8"録音ボタンを押すと、指定した秒数ぶん手前から再生してから録音に入ります。カウントインとは同時に使えません"), [this, choices]
    {
        const auto secs = [this](double s) { return [this, s] { callCopied(onPreRollChanged, s); }; };
        choices(preRollBtn, { { tr(u8"なし"), secs(0.0) }, { tr(u8"1 秒"), secs(1.0) }, { tr(u8"2 秒"), secs(2.0) }, { tr(u8"3 秒"), secs(3.0) } });
    });
}

void TransportBar::addDisplays()
{
    const auto addLabel = [this](juce::Label& l, const juce::String& text, float size, juce::Colour textColour)
    {
        l.setText(text, juce::dontSendNotification);
        l.setFont(juce::FontOptions(size));
        l.setColour(juce::Label::textColourId, textColour);
        l.setJustificationType(juce::Justification::centred);
        l.setWantsKeyboardFocus(false);
        addAndMakeVisible(l);
    };
    addLabel(bpmLabel,      "120.0 BPM",   11.5f, AppColours::text);
    addLabel(barsBeatLabel, "1 | 1 | 000", 14.0f, AppColours::textBright);
    addLabel(timeLabel,     "00:00:000",   11.5f, AppColours::text);

    bpmLabel.setTooltip(tr(u8"テンポ。ダブルクリックで数値を入力 / TAP ボタンで実測"));
    bpmLabel.setEditable(false, true, false);
    bpmLabel.setColour(juce::Label::backgroundWhenEditingColourId, juce::Colours::black.withAlpha(0.7f));
    bpmLabel.setColour(juce::Label::textWhenEditingColourId,       juce::Colours::white);
    bpmLabel.onEditorShow = [this]   // 単位を外して全部選ぶ (そのまま上書きできるように)
    {
        if (auto* editor = bpmLabel.getCurrentTextEditor())
        {
            editor->setText(bpmText(currentBpm), false);
            editor->selectAll();
        }
    };
    bpmLabel.onTextChange = [this]
    {
        const auto   text  = bpmLabel.getText().replace("BPM", "").trim();
        const double typed = text.getDoubleValue();
        // 開いただけで確定した時は変えない (119.666 が表示の 119.67 に置き換わらないように)
        const bool changed = text != bpmText(currentBpm) && typed >= 20.0 && typed <= 999.0;
        setBpm(changed ? typed : currentBpm);   // 表示を整える
        if (changed) callCopied(onBpmChanged, typed);
    };
}

void TransportBar::openTapTempo()
{
    auto* dialog = new TapTempoDialog(currentBpm);
    dialog->onApply = [safe = juce::Component::SafePointer<TransportBar>(this)](double tapped)
    {
        if (safe == nullptr) return;
        // 表示 (小数 1 桁) と実際の値をそろえる (119.63 を 119.6 と表示して違う値で鳴らさない)
        const double bpm = std::round(tapped * 10.0) / 10.0;
        safe->setBpm(bpm);
        callCopied(safe->onBpmChanged, bpm);
    };

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(dialog);
    opts.dialogTitle                  = tr(u8"タップでテンポを検出");
    opts.dialogBackgroundColour       = juce::Colour(0xff2a2a2a);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar            = true;
    opts.resizable                    = false;
    opts.launchAsync();
}

void TransportBar::mouseDown(const juce::MouseEvent& e)
{
    if (e.eventComponent == &metronomeBtn && e.mods.isRightButtonDown()) callCopied(onMetronomeSettings);
}

void TransportBar::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::headerBg);

    // bottom border
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, (float)getHeight() - 1.0f,
               (float)getWidth(), (float)getHeight() - 1.0f, 1.0f);

    // section separators
    auto sep = [&](int x)
    {
        g.setColour(AppColours::separator);
        g.drawLine((float)x, 10.0f, (float)x, (float)getHeight() - 10.0f, 1.0f);
    };

    // after transport | after bpm+tap+click | before AUDIO
    sep(transportRight + 10);
    sep(bpmBlockRight + 10);
    sep(getWidth() - audioBlockWidth - 10);
}

void TransportBar::resized()
{
    const int h   = 28;
    const int bw  = 52;
    const int y   = (getHeight() - h) / 2;
    const int pad = 4;

    // ── Right: IMPORT + EXPORT | AUDIO + SETTING (固定右端) ──
    const int settingW  = 64;
    const int ioW       = 62;   // IMPORT / EXPORT 幅
    const int ioGap     = 14;   // IO グループと AUDIO グループの区切り
    const int audioLeft = getWidth() - bw - settingW - 14;
    const int exportLeft = audioLeft  - ioGap - ioW;
    const int importLeft = exportLeft - pad   - ioW;
    importBtn       .setBounds(importLeft, y, ioW, h);
    exportBtn       .setBounds(exportLeft, y, ioW, h);
    audioSettingsBtn.setBounds(audioLeft,  y, bw, h);
    prefsBtn        .setBounds(getWidth() - settingW - 8, y, settingW, h);
    // 区切り線 (paint の sep) は IMPORT の左に来るよう右ブロック幅を更新
    audioBlockWidth = getWidth() - importLeft + 6;

    // ── Left: 2x2 ブロック: Bar|Beat | BPM  /  Time | TAP(小) ──
    const int colW     = 100;
    const int bpmW2    = 90;
    const int innerGap = 8;
    const int blockW   = colW + innerGap + bpmW2;
    const int lineH    = h / 2;      // 14 px/line
    const int blockTop = (getHeight() - h) / 2;

    int x = 8;
    barsBeatLabel.setBounds(x,                       blockTop,         colW,  lineH);
    timeLabel    .setBounds(x,                       blockTop + lineH, colW,  lineH);
    bpmLabel     .setBounds(x + colW + innerGap,     blockTop,         bpmW2, lineH);
    // BPM の下に TAP と CLICK を横並びで小さく配置
    {
        const int colX  = x + colW + innerGap;
        const int btnW  = (bpmW2 - 4) / 2;  // 2 ボタンで bpmW2 幅を分け合う
        tapTempoBtn .setBounds(colX,              blockTop + lineH, btnW, lineH);
        metronomeBtn.setBounds(colX + btnW + 4,   blockTop + lineH, btnW, lineH);
    }
    x += blockW + 16;

    // ── Transport: Rewind/Stop/Play/Rec/Loop ──
    const int tBw = 32;
    const int tH  = 32;
    const int tY  = (getHeight() - tH) / 2;
    const int loopW = tBw;
    rewindBtn.setBounds(x, tY, tBw, tH);   x += tBw + pad;
    stopBtn  .setBounds(x, tY, tBw, tH);   x += tBw + pad;
    playBtn  .setBounds(x, tY, tBw, tH);   x += tBw + pad;
    recBtn   .setBounds(x, tY, tBw, tH);   x += tBw + pad;
    loopBtn  .setBounds(x, tY, loopW, tH); x += loopW;
    transportRight = x;
    x += 10;

    // ── C-IN / PRE 縦積み (トランスポートの右隣、録音制御グループ) ──
    const int stackW = 96;
    const int halfH  = (h - 2) / 2;
    countInBtn.setBounds(x, y,             stackW, halfH);
    preRollBtn.setBounds(x, y + halfH + 2, stackW, halfH);
    x += stackW + 12;

    // ── Middle: 各種トグル + GRID (TAP/CLICK は BPM 下へ移動済み) ──
    clickToolBtn.setBounds(x, y, 30, h);    x += 30;
    linkToolBtn.setBounds (x, y, 24, h);    x += 24;
    rangeToolBtn.setBounds(x, y, 30, h);    x += 30 + 4;
    snapBtn.setBounds     (x, y, 78, h);
    bpmBlockRight = x + 78;
}

void TransportBar::setLoopActive(bool v)
{
    loopBtn.setToggleState(v, juce::dontSendNotification);
}

void TransportBar::setMetronomeActive(bool v)
{
    metronomeBtn.setToggleState(v, juce::dontSendNotification);
}

bool TransportBar::isMetronomeActive() const
{
    return metronomeBtn.getToggleState();
}

void TransportBar::setCountInBars(int bars)
{
    juce::String value = (bars <= 0) ? "Off"
                                     : (juce::String(bars) + (bars == 1 ? " bar" : " bars"));
    countInBtn.setButtonText("C-IN: " + value);
    countInBtn.setToggleState(bars > 0, juce::dontSendNotification);
}

void TransportBar::setPreRollSecs(double secs)
{
    juce::String value = (secs < 0.5) ? "Off"
                                       : (juce::String((int)std::round(secs)) + " s");
    preRollBtn.setButtonText("PRE: " + value);
    preRollBtn.setToggleState(secs >= 0.5, juce::dontSendNotification);
}

void TransportBar::setToolMode(int mode)
{
    // mode: 0=Click, 1=Selection, 2=Both（リンク）
    bool click  = (mode == 0 || mode == 2);
    bool range  = (mode == 1 || mode == 2);
    bool linked = (mode == 2);
    clickToolBtn.setToggleState(click,  juce::dontSendNotification);
    rangeToolBtn.setToggleState(range,  juce::dontSendNotification);
    linkToolBtn.setToggleState (linked, juce::dontSendNotification);
}

void TransportBar::setSnapLabel(const juce::String& label, bool active)
{
    snapBtn.setButtonText("GRID: " + label);
    snapBtn.setToggleState(active, juce::dontSendNotification);
}

void TransportBar::setPlaying(bool p)
{
    playing = p;
    updatePlayButton();
}

void TransportBar::setPauseStyle(bool stopKeepsPosition)
{
    if (pauseStyle == stopKeepsPosition) return;
    pauseStyle = stopKeepsPosition;
    updatePlayButton();
}

void TransportBar::updatePlayButton()
{
    playLook.icon = playing && pauseStyle ? ToolbarIcons::TransportLook::Icon::pause : ToolbarIcons::TransportLook::Icon::play;
    playLook.lit  = playing;
    playBtn.setColour(juce::TextButton::buttonColourId,
                      playing ? AppColours::playGreen.brighter(0.3f) : AppColours::playGreen);
    playBtn.setTooltip(! playing  ? tr(u8"再生 (Space)")
                     : pauseStyle ? tr(u8"一時停止 (Space)")
                                  : tr(u8"停止して再生開始位置へ戻る (Space)"));
    playBtn.repaint();
}

void TransportBar::setRecording(bool r)
{
    recording = r;
    recBtn.setColour(juce::TextButton::buttonColourId,
                     r ? AppColours::recRed.brighter(0.4f) : AppColours::recRed);
    repaint();
}

void TransportBar::setBpm(double bpm)
{
    currentBpm = bpm;
    bpmLabel.setText(bpmText(bpm) + " BPM", juce::dontSendNotification);
}

// 整数なら "120"、端数があれば小数 2 桁まで ("120.5" / "119.67")
juce::String TransportBar::bpmText(double bpm)
{
    auto s = juce::String(bpm, 2);
    return s.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}

void TransportBar::setTimePosition(double seconds, int bars, int beats)
{
    int mins = (int)seconds / 60;
    int secs = (int)seconds % 60;
    int ms   = (int)((seconds - (int)seconds) * 1000.0);

    barsBeatLabel.setText(juce::String(bars) + " | " + juce::String(beats) + " | 000",
                          juce::dontSendNotification);
    timeLabel.setText(juce::String::formatted("%02d:%02d:%03d", mins, secs, ms),
                      juce::dontSendNotification);
}
