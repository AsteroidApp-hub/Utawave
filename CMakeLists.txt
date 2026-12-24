cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version" FORCE)

# ── macOS: Universal (Intel + Apple Silicon) バイナリ ──
# 既定はビルドマシンのアーキのみ (ローカル開発を速く保つ)。配布ビルド (CI) は
# -DUTAWAVE_MAC_UNIVERSAL=ON を渡して arm64 + x86_64 の Universal 2 バイナリを生成する。
# アーキ固有コードは無く依存 (JUCE / LAME / r8brain / PitchCore) も両対応なので、
# arm64 ランナー上から x86_64 をクロスコンパイルできる。CMAKE_OSX_ARCHITECTURES は
# Apple 以外のジェネレータでは無視されるため素の set で安全。project() より前に確定させる。
option(UTAWAVE_MAC_UNIVERSAL "Build a Universal (arm64 + x86_64) macOS binary" OFF)
if(UTAWAVE_MAC_UNIVERSAL)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS build architectures" FORCE)
endif()

project(Utawave VERSION 1.1.0)

if(UTAWAVE_MAC_UNIVERSAL)
    message(STATUS "Utawave: macOS Universal binary (arm64 + x86_64)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── Sanitizer (テスト/検証ビルド専用・配布ビルドでは使わない) ──
# 例: -DUTAWAVE_SANITIZE=address,undefined (ASan + UBSan) / -DUTAWAVE_SANITIZE=thread (TSan)。
# JUCE / LAME を含む全ターゲットに掛けるため、ターゲット生成 (JUCE の add_subdirectory) より前に置く。
# MSVC は address のみ対応。CI (.github/workflows/tests.yml) が UtawaveTests をこれで回す。
set(UTAWAVE_SANITIZE "" CACHE STRING "Sanitizers for test builds: address / undefined / thread (comma-separated)")
if(UTAWAVE_SANITIZE)
    message(STATUS "Utawave: sanitizer build (${UTAWAVE_SANITIZE})")
    if(MSVC)
        if(NOT UTAWAVE_SANITIZE STREQUAL "address")
            message(FATAL_ERROR "MSVC supports only UTAWAVE_SANITIZE=address")
        endif()
        add_compile_options(/fsanitize=address /Zi)
        # MSVC の ASan は /RTC (Debug 既定) と併用できない
        foreach(_cfgvar CMAKE_CXX_FLAGS_DEBUG CMAKE_C_FLAGS_DEBUG)
            string(REGEX REPLACE "/RTC[1scu]*" "" ${_cfgvar} "${${_cfgvar}}")
        endforeach()
    else()
        add_compile_options(-fsanitize=${UTAWAVE_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
        if(UTAWAVE_SANITIZE MATCHES "undefined")
            # 同梱の外部ライブラリ (r8brain / LAME / JUCE のコーデック) は UBSan の対象外にする
            add_compile_options("-fsanitize-ignorelist=${CMAKE_CURRENT_SOURCE_DIR}/cmake/sanitizer-ignorelist.txt")
        endif()
        add_link_options(-fsanitize=${UTAWAVE_SANITIZE})
    endif()
endif()

# ── Microsoft Store (MSIX) 版 (既定 OFF) ──
# .github/workflows/msstore.yml だけが ON にする。zip / Setup.exe の配布ビルドには影響しない。
#   - 更新通知を出さない (Store の製品は Store 経由でだけ更新する決まり)
#   - 同梱ヘルプを一時フォルダへ写してから開く (パッケージの中のファイルはブラウザから読めないことがある)
#   - VC++ ランタイムを exe に組み込む。パッケージに DLL を同梱すると、読み込んだ VST もその DLL を
#     使うことになり、より新しいランタイムを必要とする VST が落ちるため
# 詳細は Docs/MICROSOFT_STORE_SETUP.md。JUCE / LAME を含む全ターゲットに効かせるためここに置く。
option(UTAWAVE_MS_STORE "Build for the Microsoft Store (MSIX)" OFF)
if(UTAWAVE_MS_STORE)
    if(NOT MSVC)
        message(FATAL_ERROR "UTAWAVE_MS_STORE は Windows (MSVC) 専用です")
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    message(STATUS "Utawave: Microsoft Store build")
endif()

# ── メモリ安全のための実行時チェック (配布ビルドにも掛ける) ──
# macOS: libc++ のハードニング (fast)。vector[] / string_view / span 等の範囲外アクセスを、メモリを
#   壊す前にその場でトラップで止める (黙って壊れて後で別の場所で落ちるのを防ぐ)。性能影響はごく小さい。
#   トラップは arm64 で SIGTRAP / x86_64 で SIGILL になり、CrashReporter がどちらもログに残す。
#   JUCE / LAME を含む全ターゲットに掛けるため JUCE の add_subdirectory より前に置く。
# Windows: Control Flow Guard (/guard:cf)。壊れた関数ポインタ/vtable 経由の不正な間接呼び出しを止める。
#   MSVC の ASan とは併用しない (検証ビルドは ASan 側で見る)。
if(APPLE)
    add_compile_definitions(_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
elseif(MSVC AND NOT UTAWAVE_SANITIZE)
    add_compile_options(/guard:cf)
    add_link_options(/guard:cf)
endif()

# ── JUCE 9 ──
# 公開リポジトリには JUCE を含めない。ローカルに JUCE/ があればそれを使い (オフライン/高速)、
# 無ければ FetchContent で固定バージョンを取得する (CI / 新規 clone はこちら)。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    message(STATUS "JUCE: ローカルの JUCE/ を使用")
    add_subdirectory(JUCE)
else()
    message(STATUS "JUCE: ローカルに無いため FetchContent で取得 (9.0.7)")
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        9.0.7 # 9 系最新パッチ。厳密一致が必要ならこの tag を SHA に置換し GIT_SHALLOW を外す
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(JUCE)
endif()
if(WIN32)
    include(cmake/PatchJuce.cmake)
    utawave_patch_juce("${JUCE_SOURCE_DIR}")
endif()

# ── ARA (Melodyne 等の ARA 対応プラグインをクリップ単位で使う・feature/ara-hosting) ──
# ARA SDK (Celemony・Apache-2.0 = AGPL v3 と両立) はリポジトリに含めず FetchContent で取得する。
# 手元の SDK を使う場合は -DUTAWAVE_ARA_SDK_PATH=/path/to/ARA_SDK。OFF で ARA 無しビルド。
option(UTAWAVE_ARA "Enable ARA plug-in extension hosting" ON)
set(UTAWAVE_ARA_SDK_PATH "" CACHE PATH "Local ARA_SDK directory (empty = fetch releases/2.3.0)")
set(UTAWAVE_ARA_DEFS "")
if(UTAWAVE_ARA)
    if(UTAWAVE_ARA_SDK_PATH)
        set(_ara_sdk_dir "${UTAWAVE_ARA_SDK_PATH}")
    else()
        include(FetchContent)
        FetchContent_Declare(
            ARA_SDK
            GIT_REPOSITORY https://github.com/Celemony/ARA_SDK.git
            GIT_TAG        releases/2.3.0 # JUCE docs/ARA.md の指定版
            GIT_SHALLOW    TRUE
            GIT_SUBMODULES_RECURSE TRUE
            # SDK 同梱の CMake (サンプル等) は取り込まず、ヘッダとソースだけ使う
            SOURCE_SUBDIR  utawave-no-cmake
        )
        FetchContent_MakeAvailable(ARA_SDK)
        set(_ara_sdk_dir "${ara_sdk_SOURCE_DIR}")
    endif()
    if(NOT EXISTS "${_ara_sdk_dir}/ARA_API/ARAInterface.h")
        message(FATAL_ERROR "ARA SDK が不完全です (${_ara_sdk_dir})。-DUTAWAVE_ARA=OFF で ARA 無しビルド可")
    endif()
    juce_set_ara_sdk_path("${_ara_sdk_dir}")
    set(UTAWAVE_ARA_DEFS JUCE_PLUGINHOST_ARA=1 UTAWAVE_ARA_ENABLED=1)
    message(STATUS "ARA: 有効 (${_ara_sdk_dir})")
else()
    message(STATUS "ARA: 無効")
endif()

juce_add_gui_app(Utawave
    PRODUCT_NAME                    "Utawave"
    COMPANY_NAME                    "Utawave"
    BUNDLE_ID                       "com.utawave.app"
    VERSION                         "1.1.0"
    ICON_BIG                        "${CMAKE_CURRENT_SOURCE_DIR}/Icon/icon_1024.png"
    ICON_SMALL                      "${CMAKE_CURRENT_SOURCE_DIR}/Icon/icon_256.png"
    MICROPHONE_PERMISSION_ENABLED   TRUE
    MICROPHONE_PERMISSION_TEXT      "Utawave は音声の録音にマイクへのアクセスを必要とします。 / Utawave needs microphone access for audio recording."
    PLIST_TO_MERGE                  "<plist version=\"1.0\"><dict><key>NSHumanReadableCopyright</key><string>Copyright (C) 2025-2026 Utawave</string></dict></plist>"
)

juce_generate_juce_header(Utawave)

target_sources(Utawave PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/MainComponent_Commands.cpp
    Source/MainComponent_Keys.cpp
    Source/MainComponent_Export.cpp
    Source/MainComponent_Plugins.cpp
    Source/MainComponent_Project.cpp
    Source/MainComponent_AudioFiles.cpp
    Source/MainComponent_PluginRestore.cpp
    Source/MainComponent_SampleRate.cpp
    Source/MainComponent_Import.cpp
    Source/MainComponent_Setup.cpp
    Source/MainComponent_Transport.cpp
    Source/MainComponent_Recording.cpp
    Source/MainComponent_Tracks.cpp
    Source/MainComponent_PianoRoll.cpp
    Source/MainComponent_MidiKeyboard.cpp
    Source/UI/FloatingWindows.cpp
    Source/MainComponent_TempoDialogs.cpp
    Source/MainComponent_Preferences.cpp
    Source/UI/ShortcutsWindow.cpp
    Source/UI/HelpGuide.cpp
    Source/Localisation.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/AudioEngine_Export.cpp
    Source/Audio/AudioEngine_Prepare.cpp
    Source/Audio/AudioEngine_Playback.cpp
    Source/Audio/AudioFileImporter.cpp
    Source/Audio/RawWav.cpp
    Source/Audio/RateConversion.cpp
    Source/Audio/AudioImport.cpp
    Source/Audio/AudioDeviceSettings.cpp
    Source/Audio/FileStreamVoice.cpp
    Source/Audio/AudioWorkerPool.cpp
    Source/Audio/StreamMirrorOutput.cpp
    Source/Audio/AppTrackCaptures.cpp
    $<$<PLATFORM_ID:Windows>:Source/Audio/AppAudioCapture_win.cpp>
    $<$<NOT:$<PLATFORM_ID:Windows>>:Source/Audio/AppAudioCapture_stub.cpp>
    Source/Audio/PitchEngine.cpp
    Source/Audio/pitchcore/PitchShiftEngine.cpp
    Source/Audio/builtin/BuiltInEQ.cpp
    Source/Audio/builtin/BuiltInCompressor.cpp
    Source/Audio/builtin/BuiltInDeEsser.cpp
    Source/Audio/builtin/BuiltInGate.cpp
    Source/Audio/builtin/BuiltInMaximizer.cpp
    Source/Audio/builtin/BuiltInDelay.cpp
    Source/Audio/builtin/BuiltInReverb.cpp
    Source/Audio/builtin/BuiltInKeroVoice.cpp
    Source/Audio/builtin/BuiltInFactory.cpp
    Source/Tracks/AudioClip.cpp
    Source/Tracks/Track.cpp
    Source/Tracks/TrackManager.cpp
    Source/Recording/RecordingManager.cpp
    Source/Project/ProjectManager.cpp
    Source/Project/ProjectPlugins.cpp
    Source/Project/BackupManager.cpp
    Source/Project/RecentProjects.cpp
    Source/Project/WindowState.cpp
    Source/Project/AppPreferences.cpp
    Source/Project/CrashReporter.cpp
    Source/Project/AdService.cpp
    Source/Project/UpdateChecker.cpp
    Source/Project/TextDecode.cpp
    Source/Export/ExportEngine.cpp
    Source/Export/ExportDialog.cpp
    Source/Export/ExportTrackList.cpp
    Source/Export/Mp3EncoderWriter.cpp
    Source/VST/PluginManager.cpp
    Source/VST/PluginScannerProcess.cpp
    Source/VST/PluginChain.cpp
    Source/ARA/AraHost.cpp
    Source/ARA/AraDocument.cpp
    Source/ARA/AraDocument_Archive.cpp
    Source/ARA/AraDocument_Render.cpp
    Source/MIDI/MidiImporter.cpp
    Source/MIDI/MidiExporter.cpp
    Source/MIDI/MidiImportDialog.cpp
    Source/MIDI/InternalSynth.cpp
    $<$<PLATFORM_ID:Darwin>:Source/Mac/GlobalKeyMonitor.mm>
    $<$<NOT:$<PLATFORM_ID:Darwin>>:Source/Mac/GlobalKeyMonitor_stub.cpp>
    $<$<PLATFORM_ID:Darwin>:Source/Mac/AppNap.mm>
    $<$<NOT:$<PLATFORM_ID:Darwin>>:Source/Mac/AppNap_stub.cpp>
    Source/UI/PluginManagerDialog.cpp
    Source/UI/StartupComponent.cpp
    Source/UI/AdPanel.cpp
    Source/UI/Toolbar.cpp
    Source/UI/TapTempoDialog.cpp
    Source/UI/TrackHeaderPanel.cpp
    Source/UI/TrackHeaderPanel_Reorder.cpp
    Source/UI/InsertRack.cpp
    Source/UI/TrackHeaderView.cpp
    Source/UI/TrackHeaderView_Draw.cpp
    Source/UI/TrackHeaderView_Interaction.cpp
    Source/UI/TimelineView.cpp
    Source/UI/TimelineView_Drawing.cpp
    Source/UI/TimelineView_DrawClip.cpp
    Source/UI/TimelineView_Mouse.cpp
    Source/UI/TimelineView_MousePress.cpp
    Source/UI/TimelineView_MouseDrag.cpp
    Source/UI/TimelineView_MouseRelease.cpp
    Source/UI/TimelineView_MouseMidi.cpp
    Source/UI/TimelineView_ContextMenu.cpp
    Source/UI/TimelineView_Ara.cpp
    Source/UI/TimelineRuler.cpp
    Source/UI/TimelineRuler_Mouse.cpp
    Source/UI/TimelineView_MidiEdit.cpp
    Source/UI/TimelineView_ClipEdits.cpp
    Source/UI/TimelineView_Clipboard.cpp
    Source/UI/TimelineView_Edit.cpp
    Source/UI/TimelineView_Selection.cpp
    Source/UI/TimelineView_Zoom.cpp
    Source/UI/TimelineView_EditOps.cpp
    Source/UI/TimelineView_Takes.cpp
    Source/UI/TimelineView_Fades.cpp
    Source/UI/TimelineView_Markers.cpp
    Source/UI/TimelineView_Stretch.cpp
    Source/UI/MasterPanel.cpp
    Source/UI/PianoRollEditor.cpp
    Source/UI/PianoRollEditor_Mouse.cpp
    Source/UI/PianoRollEditor_Edit.cpp
    Source/UI/PianoRollEditor_Lane.cpp
    Source/UI/PianoRollEditor_Draw.cpp
    Source/UI/PreferencesView.cpp
    Source/UI/BuiltInEffectEditor.cpp
    Source/UI/ModernEffectEditor.cpp
    Source/UI/BuiltInEQEditor.cpp
    Source/UI/BuiltInCompressorEditor.cpp
    Source/UI/BuiltInDeEsserEditor.cpp
    Source/UI/BuiltInGateEditor.cpp
    Source/UI/BuiltInMaximizerEditor.cpp
    Source/UI/BuiltInDelayEditor.cpp
    Source/UI/BuiltInReverbEditor.cpp
    Source/UI/BuiltInKeroVoiceEditor.cpp
    Source/UI/StatusBar.cpp
)

target_include_directories(Utawave SYSTEM PRIVATE
    Source/ThirdParty/r8brain
)

target_compile_definitions(Utawave PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MICROPHONE_PERMISSION_ENABLED=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    # プラグインホスティング: VST3 のみ (AU は非対応)
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=0
    ${UTAWAVE_ARA_DEFS}
    # macOS で Metal レイヤレンダラを使う。既定の CoreGraphics 非同期レイヤ描画だと、AppKit が
    # ディスプレイリンク同期で CA トランザクションをフラッシュする際に CA::Transaction::commit が
    # メッセージスレッドで描画完了を待ち (DispatchGroup cond_wait)、トラック数/ズームに比例して
    # 再生バー等の UI が周期的に数百 ms 固まる (調査で確定した根本原因)。Metal は GPU ネイティブに
    # 合成するためこの待ちが消え、メモリ使用量も削減される (実機で表示不具合・スリープ/Spaces
    # 復帰も問題なしを確認済み)。macOS 専用フラグなので Darwin のみで有効化する。
    $<$<PLATFORM_ID:Darwin>:JUCE_COREGRAPHICS_RENDER_WITH_MULTIPLE_PAINT_CALLS=1>
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Utawave,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Utawave,JUCE_VERSION>"
)

# ── 起動画面の広告枠 (任意・既定 OFF) ──
# 公開ソースの既定はオフ (起動画面は従来どおり 2 列・通信なし)。公式配布ビルドだけが
# 配布ビルド時に以下を渡して 3 列の広告枠を有効化し、本番フィード URL を埋め込む:
#   cmake -DUTAWAVE_ADS_ENABLED=ON -DUTAWAVE_AD_FEED_URL="https://.../feed.json" ...
# 実効表示は (UTAWAVE_ADS_ENABLED && AppPreferences::showAds)。URL 未指定時はソースの既定値。
#
# 開発時に見た目を確認するには -DUTAWAVE_ADS_DEBUG=ON を渡す。広告枠を有効化し、サーバー無しで
# 組み込みのサンプル広告 (複数件・画像つき) を表示する (通信しない)。
option(UTAWAVE_ADS_ENABLED "Enable the startup-screen ad panel (official builds only)" OFF)
option(UTAWAVE_ADS_DEBUG   "Show built-in sample ads for development (implies ads enabled, no server)" OFF)
set(UTAWAVE_AD_FEED_URL "" CACHE STRING "Ad feed JSON URL embedded at build time (official builds set this)")
if(UTAWAVE_ADS_ENABLED OR UTAWAVE_ADS_DEBUG)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_ADS_ENABLED=1)
endif()
if(UTAWAVE_ADS_DEBUG)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_ADS_DEBUG=1)
    message(STATUS "Utawave: startup ad panel ENABLED (debug sample mode / no server)")
elseif(UTAWAVE_ADS_ENABLED)
    message(STATUS "Utawave: startup ad panel ENABLED")
else()
    message(STATUS "Utawave: startup ad panel disabled (default / public source)")
endif()
if(UTAWAVE_AD_FEED_URL)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_AD_FEED_URL="${UTAWAVE_AD_FEED_URL}")
    message(STATUS "Utawave: ad feed URL = ${UTAWAVE_AD_FEED_URL}")
endif()

# ── 起動画面のアップデート通知 (公式サイトの version JSON) ──
# 公式ビルドは配布サイトの version JSON / ダウンロードページ URL をビルド時に埋め込む:
#   cmake -DUTAWAVE_VERSION_URL="https://.../version.json" \
#         -DUTAWAVE_DOWNLOAD_PAGE_URL="https://.../download" ...
# 未指定時はソースのプレースホルダ (サーバー未稼働なら取得失敗 → 通知を出さない)。
# JSON 仕様は Docs/UPDATE_SETUP.md を参照。
set(UTAWAVE_VERSION_URL "" CACHE STRING "Update-check version JSON URL embedded at build time (official builds set this)")
set(UTAWAVE_DOWNLOAD_PAGE_URL "" CACHE STRING "Fallback download page URL when the version JSON has no url field")
if(UTAWAVE_VERSION_URL)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_VERSION_URL="${UTAWAVE_VERSION_URL}")
    message(STATUS "Utawave: version check URL = ${UTAWAVE_VERSION_URL}")
endif()
if(UTAWAVE_DOWNLOAD_PAGE_URL)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_DOWNLOAD_PAGE_URL="${UTAWAVE_DOWNLOAD_PAGE_URL}")
    message(STATUS "Utawave: download page URL = ${UTAWAVE_DOWNLOAD_PAGE_URL}")
endif()

# ── クラッシュレポート送信先 (任意・公式ビルドのみ) ──
# 指定すると、起動時にクラッシュログを検出した際「送信してもよいか」の同意ダイアログを出し、
# 同意時のみ JSON を POST する。未指定 (公開ソースの既定) は送信機能ごと無効で、
# ローカルのログ確認のみになる。詳細は Source/Project/CrashReporter.h。
set(UTAWAVE_CRASH_REPORT_URL "" CACHE STRING "Crash report POST endpoint embedded at build time (official builds set this)")
if(UTAWAVE_CRASH_REPORT_URL)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_CRASH_REPORT_URL="${UTAWAVE_CRASH_REPORT_URL}")
    message(STATUS "Utawave: crash report URL = ${UTAWAVE_CRASH_REPORT_URL}")
endif()

if(UTAWAVE_MS_STORE)
    target_compile_definitions(Utawave PRIVATE UTAWAVE_MS_STORE=1)
endif()

# 本体の C++ シンボルを外へ公開しない (macOS)。公開すると、同じライブラリ (r8brain 等) を
# 別の版で持つプラグインの関数呼び出しが本体側の実装に結び付けられ (weak シンボルの統合)、
# データ配置の違いで落ちる (ARA プラグインの解析スレッドで実際に発生・2026-12)。
set_target_properties(Utawave PROPERTIES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    OBJC_VISIBILITY_PRESET hidden
    OBJCXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# MSVC は既定で Shift-JIS としてソースを読むため u8 リテラル等が壊れる。
# /utf-8 でソース・実行ファイル両方を UTF-8 解釈に統一する。
# /wd4819 はコードページ警告を抑制。NOMINMAX は Windows.h の min/max マクロ衝突回避。
if(MSVC)
    target_compile_options(Utawave PRIVATE /utf-8 /wd4819)
    target_compile_definitions(Utawave PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    # Release でも PDB を生成する (クラッシュログの「モジュール名 + RVA」を関数/行へオフライン
    # 解決するため)。Utawave.pdb は配布 zip に入れず、リリースごとに手元へ保管する
    # (手順は Docs/CRASH_REPORT_SETUP.md / RELEASE.md)。/OPT:REF /OPT:ICF は /DEBUG が
    # 無効化するリンカ最適化を Release 相当に戻す指定。
    target_compile_options(Utawave PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(Utawave PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
endif()

# ── Windows: ASIO SDK が置かれていれば自動的に ASIO サポートを有効化 ──
# Steinberg ASIO SDK は再配布制限があるため Git には含めず、
# 各自で https://www.steinberg.net/developers/ から取得し
# Source/ThirdParty/asiosdk/ に配置する。
# 配置されていない環境では WASAPI / DirectSound のみが有効になる。
set(ASIO_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/ThirdParty/asiosdk")
if(WIN32)
    if(EXISTS "${ASIO_SDK_DIR}/common/iasiodrv.h")
        message(STATUS "ASIO SDK found at ${ASIO_SDK_DIR} — ASIO サポート有効")
        target_compile_definitions(Utawave PRIVATE JUCE_ASIO=1)
        target_include_directories(Utawave SYSTEM PRIVATE
            "${ASIO_SDK_DIR}/common"
            "${ASIO_SDK_DIR}/host"
            "${ASIO_SDK_DIR}/host/pc"
        )
    else()
        message(STATUS "ASIO SDK not found at ${ASIO_SDK_DIR} — ASIO 無効 (WASAPI/DirectSound のみ)")
    endif()
endif()

# ── 内蔵 LAME (libmp3lame) を静的ライブラリとしてビルド ──
file(GLOB LAME_LIBMP3LAME_SOURCES Source/ThirdParty/lame/libmp3lame/*.c)
file(GLOB LAME_LIBMP3LAME_VECTOR  Source/ThirdParty/lame/libmp3lame/vector/*.c)
file(GLOB LAME_MPGLIB_SOURCES     Source/ThirdParty/lame/mpglib/*.c)
add_library(lame_static STATIC
    ${LAME_LIBMP3LAME_SOURCES}
    ${LAME_LIBMP3LAME_VECTOR}
    ${LAME_MPGLIB_SOURCES}
)
target_include_directories(lame_static PRIVATE
    Source/ThirdParty/lame
    Source/ThirdParty/lame/libmp3lame
    Source/ThirdParty/lame/mpglib
)
target_include_directories(lame_static PUBLIC
    Source/ThirdParty/lame/include
)
target_compile_definitions(lame_static PRIVATE
    HAVE_CONFIG_H=1
    LAME_LIBRARY_BUILD=1
)
if(NOT MSVC)
    target_compile_options(lame_static PRIVATE
        -Wno-everything                # サードパーティの警告は抑制
    )
else()
    target_compile_options(lame_static PRIVATE
        /wd4244 /wd4267 /wd4305 /wd4554 /wd4018 /wd4101 /wd4146 /wd4133 /wd4996
        /wd4819   # コードページ警告 (C4819) 抑制
        /utf-8    # ソースを UTF-8 として解釈
        # 静的ライブラリは /Z7 (オブジェクト埋め込み) でデバッグ情報を持たせ、
        # 本体リンク時の PDB に取り込む (クラッシュログの RVA 解決用)
        $<$<CONFIG:Release>:/Z7>
    )
endif()

target_link_libraries(Utawave PRIVATE
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_core
    juce::juce_data_structures
    juce::juce_events
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    # LTO は無効化 (juce_recommended_lto_flags を外した)。有効だとメモリの少ない環境で
    # LTO リンクがハング/極端に遅くなるため。性能差は配布用途では軽微。
    juce::juce_recommended_warning_flags
    lame_static
)

# ── 使い方ドキュメント (HTML) をアプリに同梱 ──
# ヘルプメニュー「使い方ドキュメント...」が既定ブラウザで開く単一 HTML ファイル。
# macOS: .app/Contents/Resources/help.html に配置 (Xcode の Copy Bundle Resources)。
# Windows: 実行ファイル隣へ POST_BUILD でコピー。
# 言語別ヘルプ (ja=基底 help.html / 英・簡体・繁体・韓国)。HelpGuide が現在の
# 言語のファイルを開き、無ければ help.html へフォールバックする。
set(UTAWAVE_HELP_DOCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Docs/help.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/Docs/help.en.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/Docs/help.zh-Hans.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/Docs/help.zh-Hant.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/Docs/help.ko.html")
target_sources(Utawave PRIVATE ${UTAWAVE_HELP_DOCS})
set_source_files_properties(${UTAWAVE_HELP_DOCS} PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)
if(WIN32)
    foreach(_helpdoc ${UTAWAVE_HELP_DOCS})
        get_filename_component(_helpname "${_helpdoc}" NAME)
        add_custom_command(TARGET Utawave POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_helpdoc}" "$<TARGET_FILE_DIR:Utawave>/${_helpname}"
            VERBATIM)
    endforeach()
endif()

# ── ユニットテスト (コンソールアプリ UtawaveTests) ──
# 書き出し経路 (ExportEngine + AudioEngine + シーン構築) をオーディオデバイス無しで検証する。
# juce::UnitTest / UnitTestRunner ベース。`-DUTAWAVE_BUILD_TESTS=OFF` で無効化可能。
option(UTAWAVE_BUILD_TESTS "Build UtawaveTests unit tests" ON)
if(UTAWAVE_BUILD_TESTS)
    juce_add_console_app(UtawaveTests PRODUCT_NAME "UtawaveTests")
    juce_generate_juce_header(UtawaveTests)

    # テスト/ファザーが共通でリンクする本体コード (GUI 非依存の部分 + テストで駆動する一部 UI)
    set(UTAWAVE_HEADLESS_SOURCES
        Source/UI/PianoRollEditor.cpp
        Source/UI/PianoRollEditor_Mouse.cpp
        Source/UI/PianoRollEditor_Edit.cpp
        Source/UI/PianoRollEditor_Lane.cpp
        Source/UI/PianoRollEditor_Draw.cpp
        Source/Audio/AudioFileImporter.cpp
        Source/Audio/RawWav.cpp
        Source/Audio/RateConversion.cpp
        Source/Audio/AudioImport.cpp
        Source/Audio/FileStreamVoice.cpp
        Source/Audio/AudioWorkerPool.cpp
        Source/Audio/PitchEngine.cpp
        Source/Audio/pitchcore/PitchShiftEngine.cpp
        Source/Audio/builtin/BuiltInEQ.cpp
        Source/Audio/builtin/BuiltInCompressor.cpp
        Source/Audio/builtin/BuiltInDeEsser.cpp
        Source/Audio/builtin/BuiltInGate.cpp
        Source/Audio/builtin/BuiltInMaximizer.cpp
        Source/Audio/builtin/BuiltInDelay.cpp
        Source/Audio/builtin/BuiltInReverb.cpp
        Source/Audio/builtin/BuiltInKeroVoice.cpp
        Source/Audio/builtin/BuiltInFactory.cpp
        Source/UI/BuiltInEffectEditor.cpp
        Source/UI/ModernEffectEditor.cpp
        Source/UI/BuiltInEQEditor.cpp
        Source/UI/BuiltInCompressorEditor.cpp
        Source/UI/BuiltInDeEsserEditor.cpp
        Source/UI/BuiltInGateEditor.cpp
        Source/UI/BuiltInMaximizerEditor.cpp
        Source/UI/BuiltInDelayEditor.cpp
        Source/UI/BuiltInReverbEditor.cpp
        Source/UI/BuiltInKeroVoiceEditor.cpp
        Source/Project/AdService.cpp
        Source/Project/UpdateChecker.cpp
        Source/Project/TextDecode.cpp
        Source/Project/CrashReporter.cpp
        Source/Project/RecentProjects.cpp
        Source/Project/WindowState.cpp
        Source/Project/AppPreferences.cpp
        Source/Project/BackupManager.cpp
        Source/Project/ProjectManager.cpp
        Source/Project/ProjectPlugins.cpp
        Source/VST/PluginManager.cpp
        Source/VST/PluginScannerProcess.cpp
        Source/ARA/AraHost.cpp
        Source/ARA/AraDocument.cpp
        Source/ARA/AraDocument_Archive.cpp
        Source/ARA/AraDocument_Render.cpp
        Source/Export/ExportEngine.cpp
        Source/Export/Mp3EncoderWriter.cpp
        Source/Audio/AudioEngine.cpp
        Source/Audio/AudioEngine_Export.cpp
        Source/Audio/AudioEngine_Prepare.cpp
        Source/Audio/AudioEngine_Playback.cpp
        Source/Audio/AudioDeviceSettings.cpp
        Source/Recording/RecordingManager.cpp
        Source/Tracks/Track.cpp
        Source/Tracks/AudioClip.cpp
        Source/Tracks/TrackManager.cpp
        Source/VST/PluginChain.cpp
        Source/MIDI/InternalSynth.cpp
        Source/MIDI/MidiImporter.cpp
        Source/MIDI/MidiExporter.cpp
        Source/Localisation.cpp
    )

    # 本物の TimelineView (テストは合成したマウス操作で動かす・計測ツールは描画を測る)
    set(UTAWAVE_TIMELINE_SOURCES
        Source/UI/TimelineView.cpp
        Source/UI/TimelineView_Drawing.cpp
        Source/UI/TimelineView_DrawClip.cpp
        Source/UI/TimelineView_Mouse.cpp
        Source/UI/TimelineView_MousePress.cpp
        Source/UI/TimelineView_MouseDrag.cpp
        Source/UI/TimelineView_MouseRelease.cpp
        Source/UI/TimelineView_MouseMidi.cpp
        Source/UI/TimelineView_ContextMenu.cpp
        Source/UI/TimelineView_Ara.cpp
        Source/UI/TimelineRuler.cpp
        Source/UI/TimelineRuler_Mouse.cpp
        Source/UI/TimelineView_MidiEdit.cpp
        Source/UI/TimelineView_ClipEdits.cpp
        Source/UI/TimelineView_Clipboard.cpp
        Source/UI/TimelineView_Edit.cpp
        Source/UI/TimelineView_Selection.cpp
        Source/UI/TimelineView_Zoom.cpp
        Source/UI/TimelineView_EditOps.cpp
        Source/UI/TimelineView_Takes.cpp
        Source/UI/TimelineView_Fades.cpp
        Source/UI/TimelineView_Markers.cpp
        Source/UI/TimelineView_Stretch.cpp
    )

    target_sources(UtawaveTests PRIVATE
        Tests/ExportEngineTests.cpp
        $<$<PLATFORM_ID:Darwin>:Tests/TestWindows.mm>
        Tests/ExportDialogTests.cpp
        Source/Export/ExportDialog.cpp
        Source/Export/ExportTrackList.cpp
        Tests/ToolbarTests.cpp
        Source/UI/Toolbar.cpp
        Source/UI/TapTempoDialog.cpp
        Source/UI/MasterPanel.cpp
        Tests/AudioEngineTests.cpp
        Tests/PlaybackExportTests.cpp
        Tests/EngineSessionTests.cpp
        Tests/EnginePartsTests.cpp
        Tests/MidiIoTests.cpp
        Tests/BackupManagerTests.cpp
        Tests/AudioClipTests.cpp
        Tests/RecordingTests.cpp
        Tests/AppSettingsTests.cpp
        Tests/MidiClipTests.cpp
        Tests/MidiClipCarveTests.cpp
        Tests/SilenceDetectorTests.cpp
        Tests/ClipInsertGeometryTests.cpp
        Tests/RulerRangeMathTests.cpp
        Tests/GridSnapMathTests.cpp
        Tests/PlayheadSmootherTests.cpp
        Tests/SampleRateCheckTests.cpp
        Tests/AudioHealthTests.cpp
        Tests/ClipStretchMathTests.cpp
        Tests/EditActionsTests.cpp
        Tests/PluginActionsTests.cpp
        Tests/PluginChainTests.cpp
        Tests/LufsMeterTests.cpp
        Tests/BpmDetectorTests.cpp
        Tests/ProjectManagerTests.cpp
        Tests/ProjectFileTests.cpp
        Tests/LegacyProjectTests.cpp
        Tests/InternalSynthTests.cpp
        Tests/MeterDrawTests.cpp
        Tests/TrackManagerTests.cpp
        Tests/LocalisationTests.cpp
        Tests/AudioFileImporterTests.cpp
        Tests/AppStorageTests.cpp
        Tests/AppPreferencesTests.cpp
        Tests/AdServiceTests.cpp
        Tests/UpdateCheckerTests.cpp
        Tests/TextDecodeTests.cpp
        Tests/CrashReporterTests.cpp
        Tests/PitchEngineTests.cpp
        Tests/VocalCoreTests.cpp
        Tests/WaveformImageBudgetTests.cpp
        Tests/UnusedAudioFilesTests.cpp
        Source/Audio/vocalcore/VocalCore.cpp
        Tests/BuiltInEffectsTests.cpp
        Tests/FileStreamVoiceTests.cpp
        Tests/AudioWorkerPoolTests.cpp
        Tests/StreamMirrorTests.cpp
        Tests/RealPluginStateTests.cpp
        Tests/StreamMirrorDeviceTests.cpp
        Tests/PianoRollLaneTests.cpp
        Tests/EffectEditorTests.cpp
        Tests/TimelineDragTests.cpp
        Tests/TimelineMouseTests.cpp
        Tests/TimelineDrawTests.cpp
        Tests/TimelineEditTests.cpp
        Tests/MidiTimelineTests.cpp
        Tests/TimelineClipToolsTests.cpp
        Tests/PianoRollEditTests.cpp
        Tests/PianoRollScreenTests.cpp
        Tests/PianoRollTraceTests.cpp
        Tests/RecordingStopTests.cpp
        Tests/ThreadRaceTests.cpp
        ${UTAWAVE_TIMELINE_SOURCES}
        Tests/TrackHeaderTests.cpp
        Source/UI/TrackHeaderPanel.cpp
        Source/UI/TrackHeaderPanel_Reorder.cpp
        Source/UI/InsertRack.cpp
        Source/UI/TrackHeaderView.cpp
        Source/UI/TrackHeaderView_Draw.cpp
        Source/UI/TrackHeaderView_Interaction.cpp
        $<$<PLATFORM_ID:Windows>:Source/Audio/AppAudioCapture_win.cpp>
        $<$<NOT:$<PLATFORM_ID:Windows>>:Source/Audio/AppAudioCapture_stub.cpp>
        Tests/DeviceChangeTests.cpp
        Source/Audio/StreamMirrorOutput.cpp
        Tests/RenderGoldenTests.cpp
        Tests/AraTests.cpp
        ${UTAWAVE_HEADLESS_SOURCES}
    )

    target_include_directories(UtawaveTests SYSTEM PRIVATE
        Source/ThirdParty/r8brain
    )

    # 本体と同じプラグインホスト定義に揃える (共有する JUCE モジュールの構成不一致を防ぐ)。
    target_compile_definitions(UtawaveTests PRIVATE
        UTAWAVE_RACE_POINTS=1   # Source/RacePoint.h (配布するアプリには付けない)
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_AU=0
    ${UTAWAVE_ARA_DEFS}
        JUCE_APPLICATION_NAME_STRING="UtawaveTests"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
        # 書き出し比較テスト (RenderGoldenTests) が基準ファイル Tests/golden/ を探す場所
        UTAWAVE_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests"
    )

    if(MSVC)
        target_compile_options(UtawaveTests PRIVATE /utf-8 /wd4819)
        target_compile_definitions(UtawaveTests PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()

    target_link_libraries(UtawaveTests PRIVATE
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        lame_static
    )

    # ── 画面を通したテスト (UtawaveFlowTests) ──
    # 本物のメイン画面を組み立てて、新規作成 → 録音 → 保存 → 開く 等の一連の流れを動かす。
    # 本体のソース一覧をそのまま使う (起動処理 Main.cpp と、機器を開く AudioDeviceSettings.cpp だけ除き、
    # 機器は仮のもの Tests/Flow/FlowDevice.cpp に差し替える)。使い方は Tests/Flow/FlowMain.cpp 冒頭
    juce_add_console_app(UtawaveFlowTests PRODUCT_NAME "UtawaveFlowTests")
    juce_generate_juce_header(UtawaveFlowTests)
    get_target_property(_flow_app_sources Utawave SOURCES)
    list(FILTER _flow_app_sources INCLUDE REGEX "Source/.*\\.(cpp|mm)")
    list(FILTER _flow_app_sources EXCLUDE REGEX "Source/(Main|Audio/AudioDeviceSettings)\\.cpp")
    target_sources(UtawaveFlowTests PRIVATE
        Tests/Flow/FlowMain.cpp
        $<$<PLATFORM_ID:Darwin>:Tests/TestWindows.mm>
        Tests/Flow/FlowDevice.cpp
        Tests/Flow/FlowTests.cpp
        Tests/Flow/SessionTests.cpp
        Tests/Flow/PokeTests.cpp
        Tests/Flow/ScreenTraceTests.cpp
        Tests/Flow/PreferencesTests.cpp
        Tests/Flow/ShortcutTests.cpp
        Tests/Flow/StartupTests.cpp
        Tests/Flow/TempoDialogTests.cpp
        Tests/Flow/ContextMenuTests.cpp
        Tests/Flow/SmallWindowTests.cpp
        Tests/Flow/AudioFilesTests.cpp
        Tests/Flow/ExportFlowTests.cpp
        Tests/Flow/KeyboardFlowTests.cpp
        Tests/Flow/KeyMatrixTests.cpp
        Tests/Flow/DragDropTests.cpp
        Tests/Flow/PluginLoadTests.cpp
        Tests/Flow/SoakTests.cpp
        Tests/Flow/RealPluginTests.cpp
        Tests/Flow/AraFlowTests.cpp
        ${_flow_app_sources}
    )
    target_include_directories(UtawaveFlowTests SYSTEM PRIVATE Source/ThirdParty/r8brain)
    target_compile_definitions(UtawaveFlowTests PRIVATE
        UTAWAVE_RACE_POINTS=1   # Source/RacePoint.h (配布するアプリには付けない)
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_AU=0
        ${UTAWAVE_ARA_DEFS}
        $<$<PLATFORM_ID:Darwin>:JUCE_COREGRAPHICS_RENDER_WITH_MULTIPLE_PAINT_CALLS=1>
        # 起動画面のテストで公式サイトへ通信しないように、つながらない番地にする
        UTAWAVE_VERSION_URL="http://127.0.0.1:9/version.json"
        UTAWAVE_AD_FEED_URL="http://127.0.0.1:9/feed.json"
        JUCE_APPLICATION_NAME_STRING="UtawaveFlowTests"
        UTAWAVE_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
    )
    if(MSVC)
        target_compile_options(UtawaveFlowTests PRIVATE /utf-8 /wd4819)
        target_compile_definitions(UtawaveFlowTests PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()
    target_link_libraries(UtawaveFlowTests PRIVATE
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        lame_static
    )

    # ── キー変更 CLI ツール (開発用) ──
    # 自社製ピッチシフト (pitchcore) で単発変換する。品質チューニング時の聴き比べ素材
    # 生成と、ライブラリ単体配布時の使用例を兼ねる。
    # 使い方: UtawavePitchTool <audiofile> <semitones> [outDir]
    juce_add_console_app(UtawavePitchTool PRODUCT_NAME "UtawavePitchTool")
    juce_generate_juce_header(UtawavePitchTool)
    target_sources(UtawavePitchTool PRIVATE
        Tests/PitchToolMain.cpp
        Source/Audio/PitchEngine.cpp
        Source/Audio/pitchcore/PitchShiftEngine.cpp
    )
    target_include_directories(UtawavePitchTool SYSTEM PRIVATE
        Source/ThirdParty/r8brain
    )
    target_compile_definitions(UtawavePitchTool PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_APPLICATION_NAME_STRING="UtawavePitchTool"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
    )
    if(MSVC)
        target_compile_options(UtawavePitchTool PRIVATE /utf-8 /wd4819)
        target_compile_definitions(UtawavePitchTool PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()
    target_link_libraries(UtawavePitchTool PRIVATE
        juce::juce_audio_basics
        juce::juce_audio_formats
        juce::juce_core
        juce::juce_events
        juce::juce_recommended_config_flags
    )
    # ── 歌声のピッチ編集 CLI ツール (開発用・ピッチ編集の試作) ──
    # 自社製エンジン vocalcore の解析 (音符一覧) と音程編集の書き出しを単発で行う。
    # 使い方は Tests/VocalToolMain.cpp 冒頭
    juce_add_console_app(UtawaveVocalTool PRODUCT_NAME "UtawaveVocalTool")
    juce_generate_juce_header(UtawaveVocalTool)
    target_sources(UtawaveVocalTool PRIVATE
        Tests/VocalToolMain.cpp
        Source/Audio/vocalcore/VocalCore.cpp
    )
    target_compile_definitions(UtawaveVocalTool PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_APPLICATION_NAME_STRING="UtawaveVocalTool"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
    )
    if(MSVC)
        target_compile_options(UtawaveVocalTool PRIVATE /utf-8 /wd4819)
        target_compile_definitions(UtawaveVocalTool PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()
    target_link_libraries(UtawaveVocalTool PRIVATE
        juce::juce_audio_basics
        juce::juce_audio_formats
        juce::juce_core
        juce::juce_events
        juce::juce_recommended_config_flags
    )

    # ── 処理時間の計測ツール (UtawaveBench・開発用) ──
    # 重いプロジェクトで「開く / 波形 / 保存 / 再生の準備 / 再生 1 ブロックの処理時間 / 書き出し /
    # 取り込み」の時間を、オーディオ機器なしで測る。数字を見るときは Release でビルドすること。
    # 使い方は Tests/BenchMain.cpp 冒頭
    juce_add_console_app(UtawaveBench PRODUCT_NAME "UtawaveBench")
    juce_generate_juce_header(UtawaveBench)
    target_sources(UtawaveBench PRIVATE
        Tests/BenchMain.cpp
        # タイムラインの描画を測るため本物の TimelineView をリンクする
        ${UTAWAVE_TIMELINE_SOURCES}
        ${UTAWAVE_HEADLESS_SOURCES}
    )
    target_include_directories(UtawaveBench SYSTEM PRIVATE Source/ThirdParty/r8brain)
    target_compile_definitions(UtawaveBench PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_AU=0
        JUCE_APPLICATION_NAME_STRING="UtawaveBench"
        JUCE_APPLICATION_VERSION_STRING="0.1.0"
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
    )
    if(MSVC)
        target_compile_options(UtawaveBench PRIVATE /utf-8 /wd4819)
        target_compile_definitions(UtawaveBench PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()
    target_link_libraries(UtawaveBench PRIVATE
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        lame_static
    )

    # ── ファジング (UtawaveFuzz・テスト/検証専用) ──
    # 外部から入るデータ (.uta / 音声ファイル / MIDI / 内蔵エフェクトの状態 / ネットワーク JSON) を
    # 壊した入力で叩く。Sanitizer ビルド (UTAWAVE_SANITIZE) と組み合わせて使う。CI は ASan ジョブで回す。
    # 使い方は Tests/Fuzz/FuzzMain.cpp 冒頭。UTAWAVE_FUZZ_ENGINE=libfuzzer で libFuzzer 版になる
    # (clang の libFuzzer が必要 = Apple clang には無いので Homebrew の llvm 等で)。
    option(UTAWAVE_BUILD_FUZZ "Build UtawaveFuzz (fuzzing driver)" OFF)
    set(UTAWAVE_FUZZ_ENGINE "builtin" CACHE STRING "Fuzzing engine: builtin / libfuzzer")
    if(UTAWAVE_BUILD_FUZZ)
        juce_add_console_app(UtawaveFuzz PRODUCT_NAME "UtawaveFuzz")
        juce_generate_juce_header(UtawaveFuzz)
        target_sources(UtawaveFuzz PRIVATE
            Tests/Fuzz/FuzzMain.cpp
            Tests/Fuzz/FuzzTargets.cpp
            ${UTAWAVE_HEADLESS_SOURCES}
        )
        target_include_directories(UtawaveFuzz SYSTEM PRIVATE Source/ThirdParty/r8brain)
        target_compile_definitions(UtawaveFuzz PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_MODAL_LOOPS_PERMITTED=1
            JUCE_PLUGINHOST_VST3=1
            JUCE_PLUGINHOST_AU=0
    ${UTAWAVE_ARA_DEFS}
            JUCE_APPLICATION_NAME_STRING="UtawaveFuzz"
            JUCE_APPLICATION_VERSION_STRING="0.1.0"
            JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=0
            # 壊れた入力では JUCE の jassert / DBG が大量に出て遅くなるため切る
            # (検出はサニタイザとターゲット内のチェックに任せる)
            NDEBUG=1
            # JUCE は Debug 構成で DEBUG/_DEBUG も定義するため NDEBUG だけでは JUCE_DEBUG が残り、
            # jassert のたびにログを書く。チャンネル数 65535 の壊れた WAV では JUCE のチャンネル
            # 構成ループが数万回ログを出し、1 入力で 10 秒以上かかってタイムアウト扱いになった。
            # ログ出力のマクロを空にして確実に止める
            "JUCE_LOG_CURRENT_ASSERTION="
        )
        if(MSVC)
            target_compile_options(UtawaveFuzz PRIVATE /utf-8 /wd4819)
            target_compile_definitions(UtawaveFuzz PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
        else()
            target_compile_options(UtawaveFuzz PRIVATE -O1)   # Debug でも実用的な速度で回す
        endif()
        if(UTAWAVE_FUZZ_ENGINE STREQUAL "libfuzzer")
            target_compile_definitions(UtawaveFuzz PRIVATE UTAWAVE_LIBFUZZER=1)
            target_compile_options(UtawaveFuzz PRIVATE -fsanitize=fuzzer)
            target_link_options(UtawaveFuzz PRIVATE -fsanitize=fuzzer)
        endif()
        target_link_libraries(UtawaveFuzz PRIVATE
            juce::juce_audio_basics
            juce::juce_audio_devices
            juce::juce_audio_formats
            juce::juce_audio_processors
            juce::juce_audio_utils
            juce::juce_core
            juce::juce_data_structures
            juce::juce_events
            juce::juce_graphics
            juce::juce_gui_basics
            juce::juce_gui_extra
            juce::juce_recommended_config_flags
            lame_static
        )
    endif()
endif()
