# テストと開発用のプログラム。どれもコンソールで動く。

# JUCE のうち音だけを使う部分と、画面・機器・プラグインまで使う部分
set(_juce_small juce::juce_audio_basics juce::juce_audio_formats juce::juce_core juce::juce_events)
set(_juce_full  ${_juce_small}
    juce::juce_audio_devices juce::juce_audio_processors juce::juce_audio_utils juce::juce_data_structures
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra)

# utawave_console(名前 [SMALL] SOURCES ... [DEFS ...])
# 本体と同じ設定でコンソールのプログラムを 1 つ作る。SMALL = プラグイン・画面・MP3 を使わないもの
function(utawave_console name)
    cmake_parse_arguments(arg "SMALL" "" "SOURCES;DEFS" ${ARGN})
    juce_add_console_app(${name} PRODUCT_NAME "${name}")
    juce_generate_juce_header(${name})
    target_sources(${name} PRIVATE ${arg_SOURCES})
    target_include_directories(${name} SYSTEM PRIVATE Source/ThirdParty/r8brain)
    target_compile_definitions(${name} PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_APPLICATION_NAME_STRING="${name}"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
        ${arg_DEFS})
    utawave_msvc_source_options(${name})
    if(arg_SMALL)
        target_link_libraries(${name} PRIVATE ${_juce_small} juce::juce_recommended_config_flags)
    else()
        target_compile_definitions(${name} PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0)
        target_link_libraries(${name} PRIVATE ${_juce_full} juce::juce_recommended_config_flags lame_static UtawaveTranslations)
    endif()
endfunction()

# ── 単体テスト ── (実行の仕方は Tests/ExportEngineTests.cpp の main)
utawave_console(UtawaveTests
    SOURCES
        Tests/AdServiceTests.cpp
        Tests/AppPreferencesTests.cpp
        Tests/AppSettingsTests.cpp
        Tests/AppStorageTests.cpp
        Tests/AraTests.cpp
        Tests/AudioClipTests.cpp
        Tests/AudioEngineTests.cpp
        Tests/AudioFileImporterTests.cpp
        Tests/AudioHealthTests.cpp
        Tests/AudioWorkerPoolTests.cpp
        Tests/BackupManagerTests.cpp
        Tests/BpmDetectorTests.cpp
        Tests/BuiltInEffectsTests.cpp
        Tests/ClipInsertGeometryTests.cpp
        Tests/ClipStretchMathTests.cpp
        Tests/CrashReporterTests.cpp
        Tests/DeviceChangeTests.cpp
        Tests/EditActionsTests.cpp
        Tests/EditUnitTests.cpp
        Tests/EffectEditorTests.cpp
        Tests/EnginePartsTests.cpp
        Tests/EngineSessionTests.cpp
        Tests/EngineUnitTests.cpp
        Tests/ExportDialogTests.cpp
        Tests/ExportEngineTests.cpp
        Tests/FileStreamVoiceTests.cpp
        Tests/GridSnapMathTests.cpp
        Tests/InternalSynthTests.cpp
        Tests/LegacyProjectTests.cpp
        Tests/LocalisationTests.cpp
        Tests/LufsMeterTests.cpp
        Tests/MeterDrawTests.cpp
        Tests/MidiClipCarveTests.cpp
        Tests/MidiClipTests.cpp
        Tests/MidiIoTests.cpp
        Tests/MidiTimelineTests.cpp
        Tests/PianoRollEditTests.cpp
        Tests/PianoRollLaneTests.cpp
        Tests/PianoRollScreenTests.cpp
        Tests/PianoRollTraceTests.cpp
        Tests/PitchEngineTests.cpp
        Tests/PlaybackExportTests.cpp
        Tests/PlayheadSmootherTests.cpp
        Tests/PluginActionsTests.cpp
        Tests/PluginChainTests.cpp
        Tests/ProjectFileTests.cpp
        Tests/ProjectManagerTests.cpp
        Tests/RealPluginStateTests.cpp
        Tests/RecordingStopTests.cpp
        Tests/RecordingTests.cpp
        Tests/RenderGoldenTests.cpp
        Tests/RulerRangeMathTests.cpp
        Tests/SampleRateCheckTests.cpp
        Tests/SilenceDetectorTests.cpp
        Tests/StreamMirrorDeviceTests.cpp
        Tests/StreamMirrorTests.cpp
        Tests/TextDecodeTests.cpp
        Tests/ThreadRaceTests.cpp
        Tests/TimelineClipToolsTests.cpp
        Tests/TimelineDragTests.cpp
        Tests/TimelineDrawTests.cpp
        Tests/TimelineEditTests.cpp
        Tests/TimelineMouseTests.cpp
        Tests/ToolbarTests.cpp
        Tests/TrackHeaderTests.cpp
        Tests/TrackManagerTests.cpp
        Tests/UnusedAudioFilesTests.cpp
        Tests/UpdateCheckerTests.cpp
        Tests/VocalCoreTests.cpp
        Tests/WaveformImageBudgetTests.cpp
        $<$<PLATFORM_ID:Darwin>:Tests/TestWindows.mm>
        $<$<PLATFORM_ID:Windows>:Tests/TestWindows_win.cpp>
        $<$<PLATFORM_ID:Windows>:Tests/PluginScreenTests_win.cpp>
        $<$<PLATFORM_ID:Windows>:Source/Mac/GlobalKeyMonitor_win.cpp>
        $<$<PLATFORM_ID:Windows>:Source/UI/ToolWindowOrder_win.cpp>
        Source/Audio/vocalcore/VocalCore.cpp
        ${UTAWAVE_CORE_SOURCES} ${UTAWAVE_TIMELINE_SOURCES} ${UTAWAVE_PANEL_SOURCES} ${UTAWAVE_SONG_SOURCES}
    DEFS
        ${UTAWAVE_ARA_DEFS}
        UTAWAVE_RACE_POINTS=1   # Source/RacePoint.h (配布するアプリには付けない)
        UTAWAVE_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests"   # 基準のファイル Tests/golden/ を探す場所
)

# ── 画面を通したテスト ──
# 本物のメイン画面を組み立てて、新規作成 → 録音 → 保存 → 開く などの一連の流れを動かす。
# 起動処理 Main.cpp と、機器を開く AudioDeviceSettings.cpp だけ除く (機器は仮のもの Tests/Flow/FlowDevice.cpp)。
# 使い方は Tests/Flow/FlowMain.cpp の冒頭
set(_flow_sources ${UTAWAVE_APP_SOURCES})
list(REMOVE_ITEM _flow_sources Source/Main.cpp Source/Audio/AudioDeviceSettings.cpp)
utawave_console(UtawaveFlowTests
    SOURCES
        Tests/Flow/AraFlowTests.cpp
        Tests/Flow/AudioFilesTests.cpp
        Tests/Flow/ContextMenuTests.cpp
        Tests/Flow/DragDropTests.cpp
        Tests/Flow/ExportFlowTests.cpp
        Tests/Flow/FlowDevice.cpp
        Tests/Flow/FlowMain.cpp
        Tests/Flow/FlowTests.cpp
        Tests/Flow/KeyboardFlowTests.cpp
        Tests/Flow/KeyMatrixTests.cpp
        Tests/Flow/PluginLoadTests.cpp
        Tests/Flow/PokeTests.cpp
        Tests/Flow/PreferencesTests.cpp
        Tests/Flow/RealPluginTests.cpp
        Tests/Flow/ScreenTraceTests.cpp
        Tests/Flow/SessionTests.cpp
        Tests/Flow/ShortcutTests.cpp
        Tests/Flow/SmallWindowTests.cpp
        Tests/Flow/SoakTests.cpp
        Tests/Flow/StartupTests.cpp
        Tests/Flow/StoreShots.cpp
        Tests/Flow/TempoDialogTests.cpp
        $<$<PLATFORM_ID:Darwin>:Tests/TestWindows.mm>
        $<$<PLATFORM_ID:Windows>:Tests/TestWindows_win.cpp>
        ${_flow_sources}
    DEFS
        ${UTAWAVE_ARA_DEFS}
        UTAWAVE_RACE_POINTS=1
        UTAWAVE_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests"
        $<$<PLATFORM_ID:Darwin>:JUCE_COREGRAPHICS_RENDER_WITH_MULTIPLE_PAINT_CALLS=1>
        # 起動画面のテストで公式サイトへ通信しないように、つながらない番地にする
        UTAWAVE_VERSION_URL="http://127.0.0.1:9/version.json"
        UTAWAVE_AD_FEED_URL="http://127.0.0.1:9/feed.json"
)

# ── キー変更を単独で試す ── UtawavePitchTool <audiofile> <semitones> [outDir]
utawave_console(UtawavePitchTool SMALL
    SOURCES Tests/PitchToolMain.cpp Source/Audio/PitchEngine.cpp Source/Audio/pitchcore/PitchShiftEngine.cpp)

# ── 歌声のピッチ編集の試作 ── 使い方は Tests/VocalToolMain.cpp の冒頭
utawave_console(UtawaveVocalTool SMALL
    SOURCES Tests/VocalToolMain.cpp Source/Audio/vocalcore/VocalCore.cpp)

# ── 処理時間の計測 ── 数字を見る時は Release でビルドする。使い方は Tests/BenchMain.cpp の冒頭
utawave_console(UtawaveBench
    SOURCES Tests/BenchMain.cpp ${UTAWAVE_CORE_SOURCES} ${UTAWAVE_TIMELINE_SOURCES})

# ── ファジング ──
# 外から入るデータ (.uta / 音声 / MIDI / エフェクトの設定 / ネットワークの応答) を、壊した入力で叩く。
# メモリの検査 (UTAWAVE_SANITIZE) と組み合わせて使う。使い方は Tests/Fuzz/FuzzMain.cpp の冒頭。
# UTAWAVE_FUZZ_ENGINE=libfuzzer は Apple の clang では使えない (Homebrew の llvm などで)
option(UTAWAVE_BUILD_FUZZ "Build UtawaveFuzz (fuzzing driver)" OFF)
set(UTAWAVE_FUZZ_ENGINE "builtin" CACHE STRING "Fuzzing engine: builtin / libfuzzer")
if(UTAWAVE_BUILD_FUZZ)
    utawave_console(UtawaveFuzz
        SOURCES Tests/Fuzz/FuzzMain.cpp Tests/Fuzz/FuzzTargets.cpp ${UTAWAVE_CORE_SOURCES}
        DEFS
            ${UTAWAVE_ARA_DEFS}
            # 壊れた入力では JUCE の jassert / DBG が大量に出て、1 つの入力に 10 秒以上かかることがある。
            # NDEBUG だけでは JUCE_DEBUG が残るので、ログを書くマクロも空にする
            NDEBUG=1
            "JUCE_LOG_CURRENT_ASSERTION=")
    if(NOT MSVC)
        target_compile_options(UtawaveFuzz PRIVATE -O1)   # Debug でも実用的な速さで回す
    endif()
    if(UTAWAVE_FUZZ_ENGINE STREQUAL "libfuzzer")
        target_compile_definitions(UtawaveFuzz PRIVATE UTAWAVE_LIBFUZZER=1)
        target_compile_options(UtawaveFuzz PRIVATE -fsanitize=fuzzer)
        target_link_options(UtawaveFuzz PRIVATE -fsanitize=fuzzer)
    endif()
endif()
