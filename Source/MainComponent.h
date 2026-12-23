// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "UI/ModalTaskGuard.h"
#include "ARA/AraHost.h"
#include <JuceHeader.h>
#include "Audio/AudioEngine.h"
#include "Audio/DeviceWatchdog.h"
#include "Audio/StreamMirrorOutput.h"
#include "Audio/AppTrackCaptures.h"
#include "Audio/AudioFileImporter.h"
#include "Audio/AudioDeviceSettings.h"
#include "VST/PluginManager.h"
#include "VST/PluginGuard.h"
#include "Mac/GlobalKeyMonitor.h"
#include "Tracks/TrackManager.h"
#include "Recording/RecordingManager.h"
#include "Edit/EditActions.h"
#include "Edit/MusicState.h"
#include "Project/ProjectManager.h"
#include "Project/AppPreferences.h"
#include "Export/ExportDialog.h"
#include "UI/Toolbar.h"
#include "UI/TrackHeaderPanel.h"
#include "UI/TimelineView.h"
#include "UI/MasterPanel.h"
#include "UI/PlayheadSmoother.h"
#include "UI/StatusBar.h"
#include "UI/FloatingWindows.h"
#include "AppSettings.h"

class MainComponent : public juce::Component,
                      public  juce::DragAndDropContainer,    // FX チップ D&D の親
                      public  juce::MenuBarModel,
                      public  juce::ApplicationCommandTarget,  // プラグインエディタ越しでもショートカットを効かせる
                      private juce::Timer,
                      public  juce::KeyListener,
                      public  juce::ChangeListener   // AudioThumbnail のロード進捗通知用
{
public:
    MainComponent();
    ~MainComponent() override;

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu   getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
    void              menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

    // ChangeListener (AudioThumbnail からのロード進捗通知)
    void changeListenerCallback(juce::ChangeBroadcaster* src) override;

    // 起動画面に戻すなど、ホストウィンドウへ通知するコールバック
    std::function<void()> onCloseProject;
    std::function<void()> onNewProject;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;
    bool keyPressed(const juce::KeyPress& key) override
    {
        return keyPressed(key, this);
    }

    // ApplicationCommandTarget
    enum CommandIDs
    {
        cmdPlayPause   = 0x6001,
        cmdStop        = 0x6002,
        cmdRecord      = 0x6003,
        cmdExport      = 0x6004,
        cmdSave        = 0x6005,
        cmdOpen        = 0x6006,
    };
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands(juce::Array<juce::CommandID>& commands) override;
    void getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& info) override;
    bool perform(const InvocationInfo& info) override;

    juce::ApplicationCommandManager& getCommandManager() { return commandManager; }

    // 起動画面から呼ぶ：新規プロジェクトを生成し、現在のセッションを置き換える
    bool createNewProject(const juce::File& projectFile, double sampleRate, int bitDepth);
    // 起動画面から呼ぶ：既存プロジェクトを読み込み、現在のセッションを置き換える
    bool openExistingProject(const juce::File& projectFile);

    // ウィンドウ × ボタン等から呼ぶ: 未保存変更があれば確認ダイアログを出し、
    // Save / Don't Save の後に onProceed を呼ぶ。Cancel なら何もしない。
    void confirmCloseIfDirty(std::function<void()> onProceed);
    // 書き出し・取り込み・変換などの進捗ウィンドウのモーダル中 (操作/終了を止める判定)
    bool isModalTaskBusy() const { return exportInProgress || ModalTaskGuard::active(); }
    // 確認ダイアログ等のモーダルが開いているか。macOS のメニューバーと Cmd+Q はモーダル中も
    // 届くため、その間にプロジェクトを閉じる/入れ替えると、ダイアログの応答 (this を使う) が
    // 破棄済みの画面に触れる。メニュー操作と終了はモーダルが閉じるまで受け付けない
    static bool isAnyModalOpen()
    {
        if (auto* mcm = juce::ModalComponentManager::getInstanceWithoutCreating())
            return mcm->getNumModalComponents() > 0;
        return false;
    }

private:
    static constexpr int toolbarHeight    { 56 };
    static constexpr int statusBarHeight  { 22 };
    static constexpr int trackHeaderWidth { 240 };
    static constexpr int masterPanelWidth { 155 };

    void timerCallback() override;

    // 入力モニター/Rec アーム/モニターリバーブ量をまとめてオーディオエンジンへ反映する。
    void syncInputMonitorStateToEngine();
    // CLICK トラックの Vol/Pan/Mute/Sound/Accent/Rate をメトロノームへ反映し、CLICK ボタンの点灯も
    // 同期する。CLICK トラックが無ければ何もしない (CLICK ボタンでの独立トグルを尊重する)。
    // 追加 / 変更 / 削除 / プロジェクト読込の各所から呼ぶ。
    void syncClickTrackToEngine();
    // 開いているメトロノーム設定ダイアログへ現在値を反映する更新関数 (ダイアログ生成時に設定)。
    // CLICK トラックのフェーダー変更がダイアログにも追従するための経路。引数は
    // (線形ボリューム, パン, 音色 index, アクセント)。SafePointer 越しなので閉じていれば no-op。
    std::function<void(float, float, int, bool)> metronomeDlgPull;
    // ── 再生と位置 (MainComponent_Transport.cpp) ──
    void togglePlay();
    void stopTransport();
    void haltPlayback();          // 録音や位置はそのままで、再生だけを止める
    void rewindToStart();
    void seekTo(double seconds);  // 位置を動かす時は必ずこれ (エンジン・表示・遡及録音をそろえる)
    void showPlayhead(double seconds);
    void showTime(double seconds);
    void restartRetrospectiveAt(double t);
    void followEdits();
    void followAra();
    void showLevels();
    void followPlayback();
    int  scrubKeyDirection() const;

    // ── 録音 (MainComponent_Recording.cpp) ──
    void toggleRecord();
    void startRecording();
    void stopRecording(bool takesOnly = false);   // takesOnly = テイクだけに残す (Q で録り直す前のテイク)
    void retakeRecording();
    void commitRetrospective();
    void promptRecordingSetup();
    Track* findEmptyRecordTrack();
    std::vector<Track*> armedTracks() const;
    bool   warnAboutMissingInputs(const std::vector<Track*>& armed);
    double leadInStart(double recordFrom) const;
    void   warnAboutRecordingFiles(bool recordingAudio);
    void   checkAudioHealth();
    void   reportRecordingProblems(bool recordedAudio);
    struct LaneBefore { Track* track; int laneIdx; std::vector<ClipState> clips; };
    std::vector<LaneBefore> lanesBeforeRecording() const;
    void pushRecordingUndo(const std::vector<LaneBefore>& before, bool joinMidi);
    void pushLaneUndo(Lane* lane, std::vector<ClipState> before);
    std::vector<Track*> recordingInto;         // 録音中のトラック (MIDI は含まない)
    bool lastRecordingWasLoop { false };

    void showAudioSettings();
    void showImportDialog();
    void showImportMidiDialog();
    // ツールバーの IMPORT ボタン用: オーディオ / MIDI を 1 つのピッカーで選び拡張子で振り分ける
    void showImportAnyDialog();
    // 選択済みオーディオファイルを変換 (進捗付き) してプロジェクト先頭へ配置する (Cmd+I / IMPORT 共用)
    void placeImportedAudioFiles(const juce::Array<juce::File>& audioFiles);
    // D&D 用: ファイルとドロップ位置を指定して MIDI 取り込みダイアログを表示
    void importMidiFromFile(const juce::File& midiFile, double dropTimeOverride);
    void showPreferences();
    struct PreferencesPage;   // 環境設定の中身 (MainComponent_Preferences.cpp)
    void showExportDialog();
    // 書き出し本体 (ジョブ構築 → モーダル ExportTask → 完了処理)。showExportDialog の onExport
    // ラムダから委譲する。ラムダ内でやると exitModalState 後の runThread (入れ子モーダル) 中に
    // onExport クロージャ (ExportDialog 所有) が破棄され captured this が dangling になるため、
    // this を明示レシーバに取れるメンバ関数へ分離している。
    ExportDialog::Context makeExportContext();
    void runExport(const ExportEngine::Options& chosenIn);
    void showExportDone(const ExportEngine::Options& chosen, const juce::File& lastWritten, int count);
    void showMidiExportDialog();   // MIDI (SMF) を書き出す。設定でメニュー表示を ON にした時のみ使用
    void showPluginManager();
    void showAboutDialog();
    void showShortcutsDialog();
    void showDocumentation();      // 同梱の使い方ドキュメント (HTML) を既定ブラウザで開く
    // 現在言語の同梱ヘルプ HTML を探す (無ければ ja へ、それも無ければ存在しない File)。
    // showDocumentation と環境設定の「配信ソフト連携の手順」リンクが共用する
    juce::File findBundledHelpFile() const;
    // 同梱ヘルプを anchor (#セクション) 付きで既定ブラウザで開く。anchor 空はヘルプ先頭。
    // OS のオープン機構 (LaunchServices/ShellExecute) は file:// URL のフラグメントを保持しない
    // ことがあるため、meta refresh の踏み台 HTML を temp に書いてブラウザ自身に遷移させる
    void openBundledHelp(const juce::String& anchor);

    // ── INS のプラグイン (MainComponent_Plugins.cpp)。トラックは番号で渡し、-1 はマスター ──
    std::function<PluginChain*()> makeChainResolver(Track* track);     // nullptr はマスター。使う時に探し直す
    std::function<PluginChain*()> chainResolverAt(int trackIdx);
    void performPluginEdit(juce::UndoableAction*);
    // 今の機器の設定でプラグインを作る。作れなければ nullptr (理由は error)
    std::unique_ptr<juce::AudioPluginInstance> createPlugin(const juce::PluginDescription&, juce::String& error,
                                                            const juce::MemoryBlock* state = nullptr);
    void placePlugin(const std::function<PluginChain*()>& chain, int slot, std::unique_ptr<juce::AudioPluginInstance>, bool bypassed = false);
    void choosePluginFor(int trackIdx, int slot);                      // 一覧のメニューから選んで挿す
    void removePlugin(int trackIdx, int slot);
    void swapPlugins(int trackIdx, int a, int b);
    void togglePluginBypassUndoable(int trackIdx, int slot);
    void handlePluginDropAcrossTracks(int srcTrack, int srcSlot, int dstTrack, int dstSlot, bool copy);
    void openPluginEditor(int trackIdx, int slot);
    PluginEditorWindow* openPluginWindow(juce::AudioPluginInstance&);
    void warnAboutPluginWindow(const juce::AudioPluginInstance&);
    void closePluginEditorFor(juce::AudioPluginInstance*);
    bool isPluginEditorWindowActive() const;                           // 手前の窓がプラグインの画面か
    void onAraRenderersChanged();
    void syncAraNow();
    void openAraEditor(Track*, AudioClip*);
    juce::OwnedArray<PluginEditorWindow> pluginEditorWindows;

    // ── ピアノロール (MainComponent_PianoRoll.cpp) ──
    void forEachPianoRoll(const std::function<void(PianoRollEditor&, MidiClip&)>&);
    void openPianoRollFor(MidiClip* clip, Track* track);
    void closePianoRollFor(const MidiClip* clip);
    void reloadPianoRollFor(const MidiClip* clip);
    void midiNotesEdited();
    double nextMidiClipStart(const MidiClip* clip) const;
    void propagatePlayheadToPianoRolls(double seconds);
    void applyMidiPagingToOpenEditors();
    juce::OwnedArray<PianoRollWindow> pianoRollWindows;

    // 歌詞パッド (歌詞は曲ごと、窓の位置や文字の大きさはアプリ全体の設定)
    void openLyricsWindow();
    void toggleLyricsWindow();
    void closeLyricsWindow();
    std::unique_ptr<LyricsWindow> lyricsWindow;

    // ファイル > 使われていない音声ファイルを整理: どのクリップも使わない Audio フォルダのファイルを
    // 確認の上で OS のゴミ箱へ移す (Undo の履歴は消す = 戻したクリップの音声が無くならないように)
    void cleanUpUnusedAudio();
    // ショートカット一覧は非モーダルの窓で保持し、ステータスバー再クリックでトグルできる
    std::unique_ptr<juce::DialogWindow> shortcutsWindow;

    // 開いているオーディオ設定画面 (audioEngine のデバイスを参照するため先に閉じる)
    juce::Component::SafePointer<juce::DialogWindow> audioSettingsWindow;
    // 開いているプラグイン管理画面 (スキャン中のスレッドが pluginManager を使うため先に閉じる)
    juce::Component::SafePointer<juce::DialogWindow> pluginManagerWindow;
    bool shuttingDown = false;

    DeviceWatchdog deviceWatchdog;

    // テイクレーンの採用中ハイライト (appPrefs.highlightUsedTakes) をタイムラインへ反映
    void applyUsedTakeHighlightFromPrefs()
    {
        timelineView.setHighlightUsedTakes(appPrefs.highlightUsedTakes);
    }
    // appPrefs.showTooltips に応じて TooltipWindow を生成 / 破棄する (OFF で説明を出さない)
    void applyTooltipVisibility();

    // メイン画面の組み立て。コンストラクタからこの順に 1 回ずつ呼ぶ (MainComponent_Setup.cpp)
    void prepareProjectFolders();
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
    void installKeyHandling();
    void installMenuBar();

    // テンポまわりの小さな設定画面 (MainComponent_TempoDialogs.cpp)
    void showMetronomeSettings();
    void showTempoDialog(double clickedTime);
    void showMeterDialog(int clickedBar);
    // appPrefs.streamMirror* に応じて配信ミラー出力を開始 / 停止する (起動時と環境設定変更時)。
    // showErrors = 開始失敗時にダイアログで知らせるか (環境設定からの操作では true)
    void applyStreamMirrorFromPrefs(bool showErrors);
    AppTrackCaptures appTrackCaptures;   // アプリケーショントラックの取り込み


    // ── MIDI キーボード (MainComponent_MidiKeyboard.cpp) ──
    void applyMidiInputFromPrefs(bool showErrors);
    void midiDevicesChanged();
    Track* trackForKeyboard(PianoRollEditor*& stepInput);   // 弾いた音を鳴らすトラック
    void updateLiveMidiTarget();
    void captureMidi(const juce::MidiMessage&);             // MIDI のスレッドから
    void dispatchStepInputNote(const juce::MidiMessage&);
    struct MidiKeyboardCallback : juce::MidiInputCallback
    {
        MainComponent* owner { nullptr };
        juce::Component::SafePointer<MainComponent> ownerSafe;   // 画面のスレッドで作っておく (写すのはどのスレッドでもよい)
        void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage&) override;
    };
    MidiKeyboardCallback midiKeyboardCallback;
    std::unique_ptr<juce::MidiInput> midiKeyboardInput;          // つながっている間だけ
    juce::MidiDeviceListConnection midiDeviceListConnection;     // 抜き差しの知らせ
    std::atomic<bool> stepInputWanted { false };                 // ステップ入力中か (MIDI のスレッドが読む)

    // ── MIDI 録音 (MIDI キーボード → Rec アーム済み MIDI トラックへクリップ配置) ──
    // キャプチャは MIDI スレッド (MidiKeyboardCallback) がタイムライン秒のタイムスタンプ
    // (エンジン位置 − 出力レイテンシ = 演奏者が聞こえた音に合わせた位置) を付けて積む。
    // 停止時に finalizeMidiRecording が小節単位の MIDI クリップとして配置する
    // (テイクレーンは作らない。重なった既存クリップは置換 = 音声のパンチインと同じ作法)
    std::atomic<bool> midiCaptureActive { false };
    juce::CriticalSection midiCaptureLock;         // MIDI スレッド / message スレッド間
    std::vector<juce::MidiMessage> capturedMidi;   // タイムスタンプ = タイムライン秒
    double midiCaptureStartPos { 0.0 };            // R 押下位置 (リテイクの戻り先)
    std::vector<Track*> midiCaptureTracks;          // 録音開始時に Rec アームされていた MIDI トラック (配置先)
    bool beginMidiCapture(double recStart);        // アーム済み MIDI トラックが無ければ false
    // discard=true はテイクを捨てる (Q リテイク)。配置は Rec アーム済みの全 MIDI トラックへ
    bool finalizeMidiRecording(double stopPos, bool discard);
    // ── オーディオインポート ──
    // 変換本体 (ファイル I/O のみ・UI/trackManager に触れない)。バックグラウンドスレッドから
    // 呼ばれる。onProgress は 0..1 の進捗を報告し false で中断する。
    juce::File doImportConversion(const juce::File& src,
                                  const std::function<bool(double)>& onProgress);

    // 取り込んだファイルの配置 (Undo 対象)。placeImportedItem を並べた後に finishImportPlacement
    struct ImportedItem;
    void placeImportedItem(const ImportedItem& it, Track* target, double startSecs);
    void finishImportPlacement();

    // 複数ファイルをまとめて変換した結果 (UI スレッドでクリップ化する)。
    struct ImportedItem
    {
        juce::String name;       // トラック名に使う元ファイル名 (拡張子なし)
        juce::File   file;       // Audio/ 内の変換後ファイル
        double       dur    { 0.0 };
        bool         stereo { false };
        bool         hasVol { false };   // ラウドネス測定で track vol を決めたか
        float        volDb  { 0.0f };
    };
    // sources を順に変換 (リサンプル / メタ除去 / コピー + 尺・ch + ラウドネス測定)。
    // report(overall 0..1, label) は進捗報告で false を返すと中断する。ファイル I/O のみで
    // UI / trackManager のミューテーションはしないため、バックグラウンドスレッドから呼べる。
    std::vector<ImportedItem> convertImportSources(
        const juce::Array<juce::File>& sources,
        const std::function<bool(double, const juce::String&)>& report);
    // 進捗ウィンドウ「インポート中…」付きで sources をまとめて変換する (合計が小さければ窓を出さない)。
    // メッセージスレッドから呼ぶこと (モーダル窓を出すため)。
    std::vector<ImportedItem> convertImportSourcesWithProgress(const juce::Array<juce::File>& sources);
    // ドラッグ&ドロップ経路: 変換 → dropTime / targetTrackIdx に従ってクリップ配置 +
    // ラウドネス適用 + リフレッシュ。複数ドロップも 1 つの進捗ウィンドウにまとまる。
    void importAudioFilesAtDrop(const juce::Array<juce::File>& sources,
                                double dropTime, int targetTrackIdx);
    // クリップを全トラックより下の空き領域へドロップした時: 新規トラックを作って移す。
    // TrackAdd + ClipDelete + ClipAdd を 1 トランザクションに積み Cmd+Z 1 回で戻す。
    void moveClipToNewTrack(const ClipState& p, bool stereo,
                            Lane* srcLane, AudioClip* srcClip);
    // ファイル単体のラウドネスを測定し、target に合わせる track vol(dB) を outVolDb に返す。
    // 測定不能なら false (autoNormalizeOnImport の判定は呼び出し側)。
    // onProgress (0..1) が false を返すと中断して false を返す。
    bool computeLoudnessTargetVol(const juce::File& file, double fileOffset,
                                  double duration, float& outVolDb,
                                  const std::function<bool(double)>& onProgress = {});

    // AudioThumbnail はバックグラウンドで非同期に読み込まれるため、
    // 録音停止直後 / プロジェクト読み込み直後の repaint では波形が空状態になる。
    // 各クリップの波形キャッシュを破棄しつつ、複数回遅延 repaint して
    // 読み込み完了を反映させる。
    void scheduleWaveformRefresh();

    // 波形 (AudioThumbnail) のロード残数を数えてステータスバーに進捗表示する。
    // 全クリップがロード完了したら「完了」メッセージを出す。
    void updateWaveformLoadingStatus();
    bool waveformWasLoading { false };

    // appSettings.projectSampleRate をオーディオデバイスに適用
    // （プロジェクト作成 / 読み込み時に呼び、デバイスをプロジェクトに追従させる）
    void applyProjectSampleRateToDevice();

    // プロジェクト内の音声ファイルのレートを調べる (クリップごと・欠損/読めないものは 0)。
    // fileRatesOut にはファイルパス → レートを入れる
    std::vector<double> scanProjectAudioRates(std::map<juce::String, double>* fileRatesOut = nullptr);
    // 音声ファイルと機器のレートが合わなければ警告し、ユーザーが選んだ時だけ変換する。
    // 音声ファイルは勝手に変換しない (依頼されたレートの素材を作る用途があるため)
    void checkAudioSampleRateMismatch();
    void convertProjectAudioToSampleRate(double targetSr);
    void openOsSoundSettings();   // Windows: サウンド (mmsys.cpl) / Mac: Audio MIDI 設定
    bool   srMismatchPromptOpen { false };
    double srMismatchDismissedFor { 0.0 };   // 「変換しない」を選んだ機器レート (読み込みでリセット)
    // ステータスバーのサンプリングレート表示 (機器のレート + 音声ファイルとのずれ) を更新する
    void updateSampleRateStatus();
    std::map<juce::String, double> fileRateCache;   // 音声ファイルのパス → レート (読めたものだけ)
    int srStatusTick { 0 };


    // ツールバーの GRID 表示を appSettings.snapMode に同期する (ラベル + 点灯)。
    // プロジェクト読込後にも呼ぶ (スナップは効くのに表示が Off のままになるのを防ぐ)
    void syncSnapLabelToSettings();

    // ── トラック (MainComponent_Tracks.cpp) ──
    void refreshViews();          // トラック欄とタイムラインを出し直す
    void refreshTracks();         // TrackManager からの知らせ
    void tracksEdited();          // 画面・再生・未保存の印をまとめて更新する
    void tracksAddedOrRemoved();
    bool playLanesChanged();
    bool trackStillExists(const Track*) const;
    void selectTracks(const std::vector<Track*>&);
    int  newTrackInsertAfter() const;
    void finishAddingTrack(Track*);
    void addAudioTrack(bool stereo, bool atBottom);
    void addMidiTrack();
    void addFolderTrack();
    void addAppCaptureTrack();
    void addClickTrack();
    void duplicateTrack(int sourceTrackIdx, bool includeTakeLanes = true);
    void copyPlugins(PluginChain& from, PluginChain& to);
    void releaseTrack(Track*);
    void pushTrackAddUndo(Track*, bool newTransaction = true);
    void deleteTracks(const std::vector<int>& indices);
    std::function<void()> afterMovingTracks(std::vector<Track*> moved);
    void pushTrackReorderUndo(std::vector<Track*> before, std::vector<Track*> after, std::vector<Track*> moved);
    void pushTrackFolderDropUndo(std::vector<Track*> before, std::vector<Track*> after, std::vector<Track*> moved,
                                 const std::vector<std::pair<Track*, Track*>>& parentsBefore, Track* newParent);
    void moveTracksToFolder(const std::vector<int>& indices, int folderIdx);
    void applyTrackEditUndoable(Track*, const std::function<void()>& change, bool newTransaction = true);
    void applyToggleToSelectedTracks(int clickedIdx, bool value, bool solo);

    // ── テンポ・拍子・マーカーの Undo (MainComponent_TempoDialogs.cpp) ──
    MusicState captureMusicState() const;
    void applyMusicState(const MusicState&);
    void pushMusicUndo(const MusicState& before);   // 今の状態と違う時だけ積む
    void pushMusicUndo(const MusicState& before, const MusicState& after, bool newTransaction = true);
    void editMusic(const std::function<void(MusicState&)>& change);   // 変えて、反映して、Undo に積む
    void setSongBpm(double newBpm);
    void pushMusicUndoFromLists(const TimelineRuler::EditLists& before, const TimelineRuler::EditLists& after);

    // プロジェクト管理
    void saveProject();        // 既存パスがあればそこへ、無ければ saveAs
    void saveProjectAs(std::function<void(bool savedOk)> onDone = {});  // 完了コールバック付き
    void openProject();        // ファイルチョーザでファイルを選択
    // announce=true のときだけ保存成功をステータスバーに表示する (明示保存のみ。
    // クラッシュ復旧・新規作成の内部保存では false にして誤った通知を出さない)
    bool saveProjectTo(const juce::File& f, bool announce = true);
    ProjectManager::State projectState(std::vector<Marker>& markers, double& pixelsPerBeat);
    bool writeProject(const juce::File& f);   // 曲のファイルだけを書く
    void closeProject();
    void showLoadedProject(const std::vector<Marker>& markers, double pixelsPerBeat);
    void applyRecordingFormat();
    // 未保存変更の追跡
    void markProjectDirty()  { projectDirty = true; }
    // 録音中にテンポ/拍子を変えようとした時の案内 (録音中は変えない・ユーザー決定 2026-12)
    void showTempoLockedMessage() { statusBar.setMessage(tr(u8"録音中はテンポと拍子を変更できません"), 3000); }
    // ピアノロールで編集した (再生中は 20Hz の定期処理でまとめて再生用のデータを作り直す。
    // ノートのドラッグごとに作り直すと重いため)
    bool midiEditedSincePlay { false };
    void clearProjectDirty() { projectDirty = false; }

    // 自動保存
    void   performAutoSave();
    void   restartAutoSaveTimer();
    void   offerAutoSaveRecoveryIfNeeded(const juce::File& projectFile);
    // 世代バックアップ: 命名/列挙/間引き/復旧判定は BackupManager (Source/Project/BackupManager.h)
    // に集約 (オーディオ/GUI 非依存・単体テスト可能)。ここはフォルダ文脈を渡す薄いラッパのみ。
    juce::File   getBackupDir() const;     // <project>/Backup を作成して返す ({}=不可)
    juce::String backupBaseName() const;   // 保存済み=名前(拡張子なし) / 未保存(Untitled)=空
    struct AutoSaveTickTimer : public juce::Timer
    {
        std::function<void()> tick;
        void timerCallback() override { if (tick) tick(); }
    };
    std::unique_ptr<AutoSaveTickTimer> autoSaveTimer;

    bool loadProjectFrom(const juce::File& f, bool isRecovery = false);
    juce::File currentProjectFile;
    juce::File untitledProjectDir;  // 未保存時の仮プロジェクトフォルダ
    // 仮フォルダに残す価値のあるファイルが無いか (波形キャッシュと .DS_Store 以外のファイルが 1 つも無い)
    static bool isUnusedUntitledFolder(const juce::File& dir)
    {
        const auto cache = dir.getChildFile("Cache");
        for (const auto& f : dir.findChildFiles(juce::File::findFiles, true, "*"))
            if (f.getFileName() != ".DS_Store" && ! f.isAChildOf(cache)) return false;
        return true;
    }

    // ── プラグインの遅延復元 (プロジェクトを開く体感短縮) ──
    // loadProjectFrom は VST3 の実生成を ProjectManager::load で行わずここへ積み、UI 表示後に
    // メッセージスレッドで 1 件ずつ生成する。保存/書き出しの前には flush で残りを同期確定し、
    // 「プラグインの欠けたチェーンを保存してしまう」データ損失を構造的に防ぐ。
    std::vector<ProjectManager::DeferredPlugin> pendingPluginRestores;
    int  pendingPluginRestoreTotal { 0 };   // 進捗表示用 (開始時の総数)
    // 開いたプロジェクトで読み込めなかったプラグイン ({トラック名 (空 = マスター), プラグイン名})。
    // 遅延復元が全部終わった時点でまとめて案内する (保存データは各チェーンが預かって書き戻す)
    std::vector<std::pair<juce::String, juce::String>> missingPluginsAtLoad;
    void showMissingPluginsIfAny();
    void reportPluginTroubles();
    int  seenPluginTroubles { PluginGuard::changes.load() };
    // 遅延復元の insertPluginAt が発火する onChainChanged → (callAsync) → onTrackChanged 経由の
    // markProjectDirty を抑止するカウンタ。開いた直後のプロジェクトが「未保存の変更あり」に
    // ならないようにする (対の decrement は callAsync で FIFO 順にチップ再構築より後に走る)
    int  chainRestoreQuiet { 0 };
    int  pluginsBeingMade { 0 };    // プラグインを作っている最中 (その間も画面は動くことがある)
    int  projectGeneration { 0 };   // 曲を切り替えるたびに進む (時間のかかる処理の途中で切り替わったことを知る)
    // トラックの並び・再生レーン (テイクのソロ) が変わったかを見るための控え (Track*, レーン)
    std::vector<std::pair<const Track*, int>> lastPlayLanes;
    // 主選択 index の付け直し用に、前回のトラックの並びを控える (比較にだけ使う)
    std::vector<const Track*> lastTrackOrder;
    void applyPendingPluginRestore(const ProjectManager::DeferredPlugin& d);
    void startPendingPluginRestores();       // 読み込み完了後に非同期復元を開始
    void schedulePluginRestore(int delayMs);
    bool restoreNextPlugin();
    void finishPluginRestores();
    void flushPendingPluginRestores();       // 残り全件を同期で確定 (保存/書き出し前)

    // プロジェクトフォルダ取得（未保存なら untitled、保存済みなら current の親）
    juce::File getProjectFolder() const;
    juce::File getProjectAudioFolder() const;
    juce::File getProjectCacheFolder() const;
    juce::File getProjectExportFolder() const;
    // 音声を新しいフォルダへ写す。写せなかったファイルの名前を返す (元の場所のファイルを使い続ける)
    juce::StringArray migrateAudioToProjectFolder(const juce::File& newProjectFile);
    bool usesAudioOutside(const juce::File& folder);
    juce::Array<juce::File> audioFilesInUse();
    void moveToTrash(const juce::Array<juce::File>& files);

    std::unique_ptr<juce::FileChooser> fileChooser;

    AudioEngine       audioEngine;
    // 配信ミラー出力 (最終ミックスを別デバイスへ複製)。audioEngine より後に宣言 = 先に破棄。
    // dtor 本体が streamMirror.stop(audioEngine) → audioEngine.shutdown() の順で明示的に止める。
    StreamMirrorOutput streamMirror;
    TrackManager      trackManager  { audioEngine.getFormatManager() };
    RecordingManager  recordingMgr  { audioEngine, trackManager,
                                      audioEngine.getFormatManager() };
    AudioFileImporter fileImporter  { audioEngine.getFormatManager() };
    std::unique_ptr<AudioDeviceSettings::AutoSaver> deviceAutoSaver;
    PluginManager     pluginManager;
    // ARA (Melodyne 等) のクリップ単位の適用。pluginManager / trackManager より後に宣言 = 先に破棄
    AraHost           araHost { pluginManager, trackManager };
    int               araAnalysisTick { 0 };   // 解析中表示の更新間隔 (timerCallback)
    juce::ApplicationCommandManager commandManager;
    std::unique_ptr<GlobalKeyMonitor> globalKeyMonitor;

   #if ! JUCE_MAC
    // Windows / Linux ではウィンドウ内に MenuBarComponent を表示する
    // (macOS は setMacMainMenu で OS のグローバルメニューバーに統合される)
    std::unique_ptr<juce::MenuBarComponent> menuBar;
   #endif

    TransportBar     toolbar;
    TrackHeaderPanel trackHeaderPanel { trackManager };
    TimelineView     timelineView     { trackManager };
    MasterPanel      masterPanel;
    StatusBar        statusBar;
    // ホバー時のツールチップ表示 (INS トグル等のアイコンボタンの説明)。
    // これを 1 つ置くだけでアプリ全体の setTooltip が機能する。appPrefs.showTooltips が
    // OFF のときは生成しない (= 説明を出さない)。applyTooltipVisibility() で生成/破棄を切替。
    std::unique_ptr<juce::TooltipWindow> tooltipWindow;

    bool        isPlaying         { false };
    bool        isRecording       { false };
    double      bpm               { 120.0 };
    double      playPosition      { 0.0 };
    double      playStartPos      { 0.0 };
    int         selectedTrackIndex { -1 };
    Track*      selectedTrack() { return trackManager.getTrack(selectedTrackIndex); }   // 無ければ nullptr

    // ── キーボードショートカット (MainComponent_Keys.cpp)。自分のキーなら処理して true ──
    struct PressedKey;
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
    AppSettings appSettings;
    // アプリ全体設定 (プロジェクト非依存)。MIDI 書き出しメニューの表示可否などを保持
    AppPreferences appPrefs { AppPreferences::load() };
    juce::UndoManager undoManager;
    bool projectDirty { false };   // 未保存変更があるかどうか
    // 書き出し (ExportTask::runThread のモーダル) 実行中フラグ。モーダル中もメッセージループは
    // 回るため、GlobalKeyMonitor (NSEvent ローカルモニタ) の Space/R や macOS メインメニューの
    // ショートカットが素通りして transport / Undo / プロジェクト遷移を叩ける。書き出しスレッドと
    // 同一チェーンの並行処理 (書き出し破損) やトラック破棄 (bouncedChains の生ポインタ UAF) に
    // なるため、このフラグでキー/メニュー経路を全て無視する (進捗ウィンドウのキャンセルは
    // モーダル側の操作なので影響しない)
    bool exportInProgress { false };
    double loopStartSecs { 0.0 };
    double loopEndSecs   { 0.0 };
    bool   loopActive    { false };
    // 最後にエンジンへ渡したループ (ルーラー範囲) 。保存される設定なので、変わった時だけ未保存にする
    double loopRefStart { 0.0 }, loopRefEnd { 0.0 };
    bool   loopRefActive { false };
    void   applyLoopRange()
    {
        audioEngine.setLoopRange(loopStartSecs, loopEndSecs, loopActive);
        if (loopStartSecs != loopRefStart || loopEndSecs != loopRefEnd || loopActive != loopRefActive)
            markProjectDirty();
        loopRefStart = loopStartSecs; loopRefEnd = loopEndSecs; loopRefActive = loopActive;
    }
    int    lastLoopWrapCount { 0 };

    // アイドル時にメーター計算をスキップするためのカウンタ (猶予 tick を数える)
    int    idleMeterTicks { 0 };

    PlayheadSmoother playheadSmoother;
    juce::VBlankAttachment vblankAttachment;
    void   onVBlank (double timestampSec);  // ディスプレイ垂直同期に合わせた再生バー更新

    // 再生バーの連続スクラブ ( ; = 進む / − = 戻る、停止中・押している間 等速でヌルヌル)。
    // onVBlank がキー状態を毎フレーム poll し、一定速度で動かす。
    void   updatePlayheadScrub (double timestampSec);
    int    scrubDir         { 0 };       // -1 / 0 / +1
    double lastScrubWallSec { 0.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
