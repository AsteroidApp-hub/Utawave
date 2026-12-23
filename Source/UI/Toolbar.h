// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "ToolbarIcons.h"

class TransportBar : public juce::Component
{
public:
    TransportBar();

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;

    std::function<void()>     onPlay;
    std::function<void()>     onStop;
    std::function<void()>     onRecord;
    std::function<void()>     onRewind;
    std::function<void()>     onAudioSettings;
    std::function<void()>     onPreferences;   // 歯車ボタン
    std::function<void()>     onImport;        // 読み込み (オーディオ / MIDI を拡張子で判別)
    std::function<void()>     onExport;        // 書き出し
    std::function<void(int)>    onSnapModeSelected;
    std::function<void(bool)>   onLoopToggle;
    std::function<void(int)>    onCountInChanged;   // 0/1/2/4 小節
    std::function<void(double)> onPreRollChanged;   // 0/1/2/3 秒
    std::function<void(int)>    onToolModeChanged;  // 0=Click, 1=Selection, 2=Both
    std::function<void(double)> onBpmChanged;
    std::function<void(bool)>   onMetronomeToggle;
    std::function<void()>       onMetronomeSettings;  // 右クリック等で設定パネルを開く

    void setToolMode(int mode);  // ボタンの点灯状態を更新

    void setSnapLabel(const juce::String& label, bool active);
    void setLoopActive(bool v);
    void setMetronomeActive(bool v);
    bool isMetronomeActive() const;
    void setCountInBars(int bars);    // ボタンのラベル更新
    void setPreRollSecs(double secs); // ボタンのラベル更新

    void setPlaying(bool isPlaying);
    void setPauseStyle(bool stopKeepsPosition);
    void setRecording(bool isRecording);
    void setBpm(double bpm);
    void setTimePosition(double seconds, int bars, int beats);

private:
    static juce::String bpmText(double bpm);   // 単位なしのテンポ表示
    void updatePlayButton();

    void add(juce::TextButton& b, const juce::String& text, const juce::String& tooltip, std::function<void()> click);
    void addTransport();
    void addTempoAndAudio();
    void addFileButtons();
    void addTools();
    void addGrid();
    void addRecordingLeadIn();
    void addDisplays();
    void openTapTempo();

    // ボタンより先に作り、後で片付ける
    using Transport = ToolbarIcons::TransportLook;
    using Switch    = ToolbarIcons::SwitchLook;
    Transport rewindLook { Transport::Icon::rewind }, stopLook { Transport::Icon::stop },
              playLook   { Transport::Icon::play },   recordLook { Transport::Icon::record };
    Switch    loopLook      { Switch::Icon::loop,  juce::Colour(0xff5a8aaa) },
              clickToolLook { Switch::Icon::arrow, juce::Colour(0xff44aa88) },
              linkToolLook  { Switch::Icon::chain, juce::Colour(0xff7a5aa5) },
              rangeToolLook { Switch::Icon::beam,  juce::Colour(0xff5a8aaa) };
    ToolbarIcons::SmallTextLook smallTextLook;

    juce::TextButton rewindBtn;
    juce::TextButton stopBtn;
    juce::TextButton playBtn;
    juce::TextButton recBtn;
    juce::TextButton tapTempoBtn;
    juce::TextButton metronomeBtn;
    juce::TextButton audioSettingsBtn;
    juce::TextButton prefsBtn;
    juce::TextButton importBtn;
    juce::TextButton exportBtn;
    juce::TextButton snapBtn;
    juce::TextButton loopBtn;
    juce::TextButton clickToolBtn;
    juce::TextButton linkToolBtn;
    juce::TextButton rangeToolBtn;
    juce::TextButton countInBtn;
    juce::TextButton preRollBtn;

    juce::Label bpmLabel;
    juce::Label barsBeatLabel;
    juce::Label timeLabel;

    double currentBpm    { 120.0 };
    bool   playing       { false };
    bool   recording     { false };
    bool   pauseStyle    { false };
    int    transportRight  { 0 };
    int    bpmBlockRight   { 0 };
    int    audioBlockWidth { 64 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TransportBar)
};
