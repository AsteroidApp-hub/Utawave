# ソースの一覧。どのファイルも 1 つの組にだけ書く (新しい .cpp はここに 1 行足す)。
# 名前で自動的に集めない: 作業フォルダに置いた書きかけや、同期ソフトが作る「競合コピー」まで入ってしまうため。

# テスト・計測・ファジングでも使う部分 (計算・保存・書き出し・内蔵エフェクト・ピアノロール)
set(UTAWAVE_CORE_SOURCES
    Source/Localisation.cpp
    Source/ARA/AraDocument.cpp
    Source/ARA/AraDocument_Archive.cpp
    Source/ARA/AraDocument_Render.cpp
    Source/ARA/AraHost.cpp
    Source/Audio/AppAudioMix.cpp
    Source/Audio/AudioDeviceSettings.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/AudioEngine_Export.cpp
    Source/Audio/AudioEngine_Playback.cpp
    Source/Audio/AudioFileImporter.cpp
    Source/Audio/AudioImport.cpp
    Source/Audio/AudioWorkerPool.cpp
    Source/Audio/EngineMeters.cpp
    Source/Audio/FileStreamVoice.cpp
    Source/Audio/InputMonitor.cpp
    Source/Audio/LiveMidi.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/PitchEngine.cpp
    Source/Audio/PlaybackBuilder.cpp
    Source/Audio/PlaybackSnapshot.cpp
    Source/Audio/RateConversion.cpp
    Source/Audio/RawWav.cpp
    Source/Audio/RecordingFeed.cpp
    Source/Audio/builtin/BuiltInCompressor.cpp
    Source/Audio/builtin/BuiltInDeEsser.cpp
    Source/Audio/builtin/BuiltInDelay.cpp
    Source/Audio/builtin/BuiltInEQ.cpp
    Source/Audio/builtin/BuiltInFactory.cpp
    Source/Audio/builtin/BuiltInGate.cpp
    Source/Audio/builtin/BuiltInKeroVoice.cpp
    Source/Audio/builtin/BuiltInMaximizer.cpp
    Source/Audio/builtin/BuiltInReverb.cpp
    Source/Audio/pitchcore/PitchShiftEngine.cpp
    Source/Edit/ClipClipboard.cpp
    Source/Edit/ClipCommands.cpp
    Source/Edit/ClipEditor.cpp
    Source/Edit/ClipSelection.cpp
    Source/Edit/ControlEvents.cpp
    Source/Edit/FadeCommands.cpp
    Source/Edit/MidiClipCommands.cpp
    Source/Edit/MidiGrid.cpp
    Source/Edit/NoteEditor.cpp
    Source/Edit/RangeSelection.cpp
    Source/Edit/StepInput.cpp
    Source/Edit/TakeCommands.cpp
    Source/Export/ExportEngine.cpp
    Source/Export/Mp3EncoderWriter.cpp
    Source/MIDI/InternalSynth.cpp
    Source/MIDI/MidiExporter.cpp
    Source/MIDI/MidiImporter.cpp
    Source/Project/AdService.cpp
    Source/Project/AppPreferences.cpp
    Source/Project/BackupManager.cpp
    Source/Project/CrashReporter.cpp
    Source/Project/ProjectManager.cpp
    Source/Project/ProjectPlugins.cpp
    Source/Project/RecentProjects.cpp
    Source/Project/TextDecode.cpp
    Source/Project/UpdateChecker.cpp
    Source/Project/WindowState.cpp
    Source/Recording/RecordingManager.cpp
    Source/Tracks/AudioClip.cpp
    Source/Tracks/Track.cpp
    Source/Tracks/TrackManager.cpp
    Source/UI/BuiltInCompressorEditor.cpp
    Source/UI/BuiltInDeEsserEditor.cpp
    Source/UI/BuiltInDelayEditor.cpp
    Source/UI/BuiltInEQEditor.cpp
    Source/UI/BuiltInGateEditor.cpp
    Source/UI/BuiltInKeroVoiceEditor.cpp
    Source/UI/BuiltInMaximizerEditor.cpp
    Source/UI/BuiltInReverbEditor.cpp
    Source/UI/EffectEditor.cpp
    Source/UI/EffectGraph.cpp
    Source/UI/PianoRollEditor.cpp
    Source/UI/PianoRollEditor_Input.cpp
    Source/UI/PianoRollGestures_Lane.cpp
    Source/UI/PianoRollGestures_Notes.cpp
    Source/UI/PianoRollGestures_View.cpp
    Source/UI/PianoRollLayout.cpp
    Source/UI/PianoRollPainter.cpp
    Source/UI/PianoRollScene.cpp
    Source/UI/PianoRollToolbar.cpp
    Source/VST/PluginChain.cpp
    Source/VST/PluginManager.cpp
    Source/VST/PluginScannerProcess.cpp
)

# タイムライン (テストは合成したマウス操作で動かす・計測ツールは描画を測る)
set(UTAWAVE_TIMELINE_SOURCES
    Source/UI/ClipAraTools.cpp
    Source/UI/ClipAudioTools.cpp
    Source/UI/ClipGrips.cpp
    Source/UI/ClipPainter.cpp
    Source/UI/ClipStretchTools.cpp
    Source/UI/ClipWave.cpp
    Source/UI/InlineNameEditor.cpp
    Source/UI/LanePainter.cpp
    Source/UI/TimelineGestures_Clips.cpp
    Source/UI/TimelineGestures_Midi.cpp
    Source/UI/TimelineGestures_Range.cpp
    Source/UI/TimelineLayout.cpp
    Source/UI/TimelinePainter.cpp
    Source/UI/TimelineRuler.cpp
    Source/UI/TimelineRuler_Mouse.cpp
    Source/UI/TimelineScene.cpp
    Source/UI/TimelineView.cpp
    Source/UI/TimelineView_ContextMenu.cpp
    Source/UI/TimelineView_Mouse.cpp
    Source/UI/TimelineView_Names.cpp
    Source/UI/TimelineView_Zoom.cpp
)

# 単体テストで 1 つずつ動かす画面と機器
set(UTAWAVE_PANEL_SOURCES
    $<$<NOT:$<PLATFORM_ID:Windows>>:Source/Audio/AppAudioCapture_stub.cpp>
    $<$<PLATFORM_ID:Windows>:Source/Audio/AppAudioCapture_win.cpp>
    Source/Audio/StreamMirrorOutput.cpp
    Source/Export/ExportDialog.cpp
    Source/Export/ExportTrackList.cpp
    Source/UI/InsertRack.cpp
    Source/UI/MasterPanel.cpp
    Source/UI/TapTempoDialog.cpp
    Source/UI/Toolbar.cpp
    Source/UI/TrackHeaderPanel.cpp
    Source/UI/TrackHeaderPanel_Reorder.cpp
    Source/UI/TrackHeaderView.cpp
    Source/UI/TrackHeaderView_Draw.cpp
    Source/UI/TrackHeaderView_Interaction.cpp
)

# 開いている曲を扱う部品 (再生・録音・編集・曲のファイル・取り込み・書き出し)。メイン画面がつなぐ
set(UTAWAVE_SONG_SOURCES
    Source/Audio/SongSampleRate.cpp
    Source/Audio/TrackSettingsSync.cpp
    Source/Audio/Transport.cpp
    Source/Edit/InsertEditor.cpp
    Source/Edit/MusicEditor.cpp
    Source/Edit/TrackEditor.cpp
    Source/Export/SongExporter.cpp
    Source/MIDI/MidiImportDialog.cpp
    Source/MIDI/MidiKeyboard.cpp
    Source/Project/PluginRestorer.cpp
    Source/Project/ProjectFolders.cpp
    Source/Project/ProjectSession.cpp
    Source/Project/SongAudioFiles.cpp
    Source/Project/SongImporter.cpp
    Source/Recording/RecordingSession.cpp
    Source/Tracks/WaveformLoading.cpp
)

# アプリ本体だけ (画面を通したテスト UtawaveFlowTests は、Main.cpp 以外をすべて使う)
set(UTAWAVE_MAIN_SOURCES
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/MainComponent_Commands.cpp
    Source/MainComponent_Keys.cpp
    Source/MainComponent_Preferences.cpp
    Source/MainComponent_Setup.cpp
    Source/MainComponent_Updates.cpp
    Source/MainComponent_Windows.cpp
    Source/Audio/AppTrackCaptures.cpp
    $<$<PLATFORM_ID:Darwin>:Source/Mac/AppNap.mm>
    $<$<NOT:$<PLATFORM_ID:Darwin>>:Source/Mac/AppNap_stub.cpp>
    $<$<PLATFORM_ID:Darwin>:Source/Mac/GlobalKeyMonitor.mm>
    $<$<NOT:$<PLATFORM_ID:Darwin>>:Source/Mac/GlobalKeyMonitor_stub.cpp>
    Source/UI/AdPanel.cpp
    Source/UI/FloatingWindows.cpp
    $<$<PLATFORM_ID:Darwin>:Source/UI/ToolWindowOrder_mac.mm>
    $<$<NOT:$<PLATFORM_ID:Darwin>>:Source/UI/ToolWindowOrder_win.cpp>
    Source/UI/HelpGuide.cpp
    Source/UI/LyricsPad.cpp
    Source/UI/PianoRollWindows.cpp
    Source/UI/PluginManagerDialog.cpp
    Source/UI/PluginWindows.cpp
    Source/UI/PreferencesView.cpp
    Source/UI/ShortcutsWindow.cpp
    Source/UI/StartupComponent.cpp
    Source/UI/StatusBar.cpp
    Source/UI/TempoDialogs.cpp
)

set(UTAWAVE_APP_SOURCES
    ${UTAWAVE_CORE_SOURCES} ${UTAWAVE_TIMELINE_SOURCES} ${UTAWAVE_PANEL_SOURCES}
    ${UTAWAVE_SONG_SOURCES} ${UTAWAVE_MAIN_SOURCES})

# ── 翻訳 ── 文字のファイルのまま直し、アプリに埋め込む (使うのは Source/Localisation.cpp)
set(_translations ja en zh-Hans zh-Hant ko)
list(TRANSFORM _translations REPLACE "(.+)" "${CMAKE_CURRENT_SOURCE_DIR}/Source/Translations/\\1.txt")
juce_add_binary_data(UtawaveTranslations
    HEADER_NAME TranslationData.h
    NAMESPACE   TranslationData
    SOURCES     ${_translations})
