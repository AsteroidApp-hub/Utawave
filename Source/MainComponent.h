// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "AppSettings.h"
#include "ARA/AraHost.h"
#include "Audio/AppTrackCaptures.h"
#include "Audio/AudioDeviceSettings.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioFileImporter.h"
#include "Audio/SongSampleRate.h"
#include "Audio/StreamMirrorOutput.h"
#include "Audio/Transport.h"
#include "Edit/InsertEditor.h"
#include "Edit/MusicEditor.h"
#include "Edit/TrackEditor.h"
#include "Export/SongExporter.h"
#include "Mac/GlobalKeyMonitor.h"
#include "MIDI/MidiKeyboard.h"
#include "Project/AppPreferences.h"
#include "Project/PluginRestorer.h"
#include "Project/ProjectFolders.h"
#include "Project/ProjectSession.h"
#include "Project/SongAudioFiles.h"
#include "Project/SongImporter.h"
#include "Recording/RecordingManager.h"
#include "Recording/RecordingSession.h"
#include "Tracks/TrackManager.h"
#include "Tracks/WaveformLoading.h"
#include "UI/FilePicker.h"
#include "UI/LyricsPad.h"
#include "UI/MasterPanel.h"
#include "UI/ModalTaskGuard.h"
#include "UI/PianoRollWindows.h"
#include "UI/PluginWindows.h"
#include "UI/StatusBar.h"
#include "UI/TempoDialogs.h"
#include "UI/TimelineView.h"
#include "UI/Toolbar.h"
#include "UI/TrackHeaderPanel.h"
#include "VST/PluginManager.h"

/** メイン画面。曲を扱う部品 (再生・録音・編集・取り込み・保存など) と画面の部品を持ち、つなぐ。
    それぞれの仕事は部品の側にあり、ここには「何が起きたら、どこを直すか」だけを書く。
      MainComponent.cpp      … 配置と、変わった後の画面と再生の更新
      _Setup                 … 部品をつなぐ / 始める / 片付ける
      _Updates               … 定期処理 (メーター・再生バー・弾いた音を鳴らすトラック・ARA)
      _Windows               … プラグイン・ピアノロールなど、別に開く窓
      _Keys / _Commands      … キー / メニュー
      _Preferences           … 環境設定 */
class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,      // INS のプラグインのドラッグの親
                      public juce::MenuBarModel,
                      public juce::ApplicationCommandTarget,  // プラグインの画面でもキーを効かせる
                      public juce::KeyListener,
                      private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    // ── 起動画面とアプリの窓から ──
    std::function<void()> onCloseProject, onNewProject;      // 起動画面に戻る / 新規作成の画面を出す
    bool createNewProject(const juce::File& f, double sampleRate, int bitDepth) { return session.create(f, sampleRate, bitDepth); }
    bool openExistingProject(const juce::File& f)                               { return session.load(f); }
    void confirmCloseIfDirty(std::function<void()> onProceed)                   { session.confirmClose(std::move(onProceed)); }
    // 書き出し・取り込み・変換などの進み具合の窓を出している (操作と終了を止める)。
    // その間もメッセージは回り、macOS のメニューのキーや GlobalKeyMonitor はここへ届く
    bool isModalTaskBusy() const { return ModalTaskGuard::active(); }
    // 確認などの窓が開いている。macOS のメニューと Cmd+Q はその間も届くので、曲を閉じる / 入れ替える操作と
    // 終了は、窓が閉じるまで受け付けない (窓の答えが、もう無い画面に触れる)
    static bool isAnyModalOpen();

    // ── メニューとキー ──
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu   getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
    void              menuItemSelected(int menuItemID, int topLevelMenuIndex) override;
    enum CommandIDs { cmdPlayPause = 0x6001, cmdStop, cmdRecord, cmdExport, cmdSave, cmdOpen };
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands(juce::Array<juce::CommandID>& commands) override;
    void getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& info) override;
    bool perform(const InvocationInfo& info) override;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;
    bool keyPressed(const juce::KeyPress& key) override { return keyPressed(key, this); }

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override { grabKeyboardFocus(); }   // どこを押しても、キーがここへ届くように

private:
    // ── つなぐ (_Setup)。コンストラクタからこの順に 1 回ずつ ──
    void connectTransport();
    void connectRecording();
    void connectEditors();
    void connectSession();
    void connectFiles();
    void connectStatusBar();
    void connectToolbar();
    void connectTrackHeader();
    void connectTimeline();
    void connectMasterPanel();
    void connectRuler();
    void connectAra();
    void startAudioAndMidi();
    void startTimers();
    void scheduleAraRecheck();
    void finishAraRecheck();
    void installKeyHandling();
    void installMenuBar();

    // ── 変わった後の更新 (MainComponent.cpp) ──
    void markProjectDirty()  { session.markDirty(); }
    void showStatus(const juce::String& text, int ms) { statusBar.setMessage(text, ms); }
    void refreshViews();             // トラック欄とタイムラインを出し直す
    void refreshTracks();            // TrackManager からの知らせ
    void tracksEdited();             // 画面・再生・未保存の印をまとめて更新する
    void trackSettingsChanged();     // 音量・パン・ミュート・I / R・INS などが変わった
    void clipsEdited();
    void clipsPlaced();
    void musicChanged(const MusicState&);
    bool playLanesChanged();
    void selectTracks(const std::vector<Track*>&);
    Track* selectedTrack()   { return trackManager.getTrack(selectedTrackIndex); }   // 無ければ nullptr
    void shareSettings();            // 曲の設定を、タイムラインと再生へ渡す
    void showSnapMode();
    void showRulerRows();
    void showMasterSettings();
    void showLoadedSong(const ProjectSession::View&);
    void showTransportState();
    void showPosition(double seconds);
    void showTime(double seconds);
    void syncInputMonitor();
    void syncClickTrack();
    void applyTooltipVisibility();
    void applyStreamMirror(bool showErrors);
    void applyMidiKeyboard(bool showErrors);
    // 曲に保存する設定を変える (変わった時だけ、未保存の変更ありにする)
    template <typename T> void changeSetting(T AppSettings::* setting, T value)
    {
        if (std::exchange(appSettings.*setting, value) != value) markProjectDirty();
    }

    // ── 定期処理 (_Updates) ──
    void timerCallback() override;
    void followEdits();
    void followAra();
    void followPlayback();
    void showLevels();
    int  scrubKeyDirection() const;
    Track* trackForKeyboard();       // 弾いた音を鳴らすトラック
    void updateLiveMidiTarget();
    void playStepInput(const juce::MidiMessage&);
    bool syncAra();                  // 再生役が変わったら true
    juce::File renderAraClip(Track*, AudioClip*, juce::String& error);

    // ── 窓 (_Windows)。トラックは番号で渡し、-1 はマスター ──
    void choosePluginFor(int track, int slot);
    void openPluginEditor(int track, int slot);
    void dropPlugin(int fromTrack, int fromSlot, int toTrack, int toSlot, bool copy);
    void openAraEditor(Track*, AudioClip*);
    void openPianoRollFor(MidiClip*, Track*);
    void pianoRollEdited();
    double nextMidiClipStart(const MidiClip*) const;
    void openMetronomeDialog();
    void showAudioSettings();
    void showPluginManager();
    void showAboutDialog();
    void showShortcutsDialog();
    struct PreferencesPage;          // 環境設定の中身 (_Preferences)
    void showPreferences();

    // ── キー (_Keys)。自分のキーなら処理して true ──
    struct PressedKey;
    bool handleGlobalKey(int unicode, int mods);
    bool keyUndoRedo(const PressedKey&, bool dragging);
    bool keyAllowedWhileDragging(const PressedKey&) const;
    bool keyFilesAndWindows(const PressedKey&);
    bool keyTransport(const PressedKey&);
    bool keyRangeAndLoop(const PressedKey&);
    bool keyClips(const PressedKey&);
    bool keyTakes(const PressedKey&);
    bool keySelectedTrack(const PressedKey&);
    bool keyMovePlayhead(const PressedKey&);
    bool keyGridAndView(const PressedKey&);
    void selectNextVisibleTrack(int dir);
    bool toggleSelectedTrackHeight(int extreme);

    // ── 部品。後ろにあるものほど先に消える ──
    ProjectFolders    folders;                              // 仮フォルダは、音声ファイルを全て閉じた後に片付ける
    WaveformLoading   waveforms    { trackManager };        // 波形が消えるまで、知らせを受け取る先が要る
    AppSettings       appSettings;                          // 曲の設定
    AppPreferences    appPrefs     { AppPreferences::load() };   // アプリ全体の設定

    AudioEngine       audioEngine;
    StreamMirrorOutput streamMirror;                        // 最終ミックスを別の機器へも流す
    TrackManager      trackManager { audioEngine.getFormatManager() };
    RecordingManager  recordingMgr { audioEngine, trackManager, audioEngine.getFormatManager() };
    AudioFileImporter fileImporter { audioEngine.getFormatManager() };
    std::unique_ptr<AudioDeviceSettings::AutoSaver> deviceAutoSaver;
    AppTrackCaptures  appTrackCaptures;                     // アプリケーショントラックの取り込み
    PluginManager     pluginManager;
    AraHost           araHost      { pluginManager, trackManager };
    juce::UndoManager undoManager;
    MidiKeyboard      midiKeyboard { audioEngine };

    Transport         transport    { audioEngine, trackManager, appSettings };
    RecordingSession  recording    { audioEngine, trackManager, recordingMgr, midiKeyboard, transport, appSettings, appPrefs, undoManager };
    InsertEditor      inserts      { trackManager, audioEngine, pluginManager, undoManager };
    TrackEditor       trackEditor  { trackManager, audioEngine, undoManager, inserts };
    MusicEditor       music        { appSettings, undoManager };
    SongSampleRate    sampleRate   { audioEngine, trackManager, appSettings, fileImporter };
    PluginRestorer    restorer     { pluginManager, audioEngine, trackManager };
    SongAudioFiles    audioFiles   { trackManager, audioEngine, folders, undoManager };
    FilePicker        filePicker;
    ProjectSession    session      { { folders, trackManager, audioEngine, appSettings, appPrefs, restorer, audioFiles, araHost, filePicker } };
    SongImporter      importer     { { trackManager, audioEngine, appSettings, folders, fileImporter, trackEditor, music, undoManager, filePicker } };
    SongExporter      exporter     { { audioEngine, trackManager, transport, appSettings, appPrefs, folders, filePicker } };

    // ── 画面 ──
    static constexpr int toolbarHeight { 56 }, statusBarHeight { 22 }, trackHeaderWidth { 240 }, masterPanelWidth { 155 };
    juce::ApplicationCommandManager   commandManager;
    std::unique_ptr<GlobalKeyMonitor> globalKeyMonitor;
   #if ! JUCE_MAC
    std::unique_ptr<juce::MenuBarComponent> menuBar;        // macOS は OS のメニューバーに出る
   #endif
    TransportBar     toolbar;
    TrackHeaderPanel trackHeaderPanel { trackManager };
    TimelineView     timelineView     { trackManager };
    MasterPanel      masterPanel;
    StatusBar        statusBar;
    std::unique_ptr<juce::TooltipWindow> tooltipWindow;     // 説明を出さない設定の間は無い

    PluginWindows    pluginWindows { *commandManager.getKeyMappings(), *this };
    PianoRollWindows pianoRolls    { *this };
    LyricsPad        lyricsPad     { appPrefs, *this };
    MetronomeDialog  metronomeDialog;
    std::unique_ptr<juce::DialogWindow> shortcutsWindow;    // もう一度押すと閉じる
    juce::Component::SafePointer<juce::DialogWindow> audioSettingsWindow, pluginManagerWindow;   // 機器や検索を使うので、先に閉じる
    bool             shuttingDown  { false };

    int  selectedTrackIndex { -1 };                                  // 主選択
    std::vector<const Track*> lastTrackOrder;                        // 主選択の番号を付け直すための控え (比較にだけ使う)
    std::vector<std::pair<const Track*, int>> lastPlayLanes;         // 並びと、鳴らすレーン (テイクのソロ) の控え
    bool pianoRollEditedSincePlay { false };                         // 再生へは定期処理でまとめて反映する (ノートのドラッグごとだと重い)
    int  secondTick { 0 }, araTick { 0 }, idleMeterTicks { 0 };
    juce::VBlankAttachment vblankAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
