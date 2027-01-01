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

project(Utawave VERSION 1.2.0)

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
include(cmake/PatchJuce.cmake)
utawave_patch_juce_ara("${JUCE_SOURCE_DIR}")
if(WIN32)
    utawave_patch_juce("${JUCE_SOURCE_DIR}")
endif()

include(cmake/Ara.cmake)
include(cmake/Sources.cmake)

juce_add_gui_app(Utawave
    PRODUCT_NAME                    "Utawave"
    COMPANY_NAME                    "Utawave"
    BUNDLE_ID                       "com.utawave.app"
    VERSION                         "${PROJECT_VERSION}"
    ICON_BIG                        "${CMAKE_CURRENT_SOURCE_DIR}/Icon/icon_1024.png"
    ICON_SMALL                      "${CMAKE_CURRENT_SOURCE_DIR}/Icon/icon_256.png"
    MICROPHONE_PERMISSION_ENABLED   TRUE
    MICROPHONE_PERMISSION_TEXT      "Utawave は音声の録音にマイクへのアクセスを必要とします。 / Utawave needs microphone access for audio recording."
    PLIST_TO_MERGE                  "<plist version=\"1.0\"><dict><key>NSHumanReadableCopyright</key><string>Copyright (C) 2025-2026 Utawave</string></dict></plist>"
)

juce_generate_juce_header(Utawave)

target_sources(Utawave PRIVATE ${UTAWAVE_APP_SOURCES})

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
function(utawave_msvc_source_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /wd4819)
        target_compile_definitions(${target} PRIVATE NOMINMAX=1 _USE_MATH_DEFINES=1)
    endif()
endfunction()
utawave_msvc_source_options(Utawave)
if(MSVC)
    # Release でも PDB を生成する (クラッシュログの「モジュール名 + RVA」を関数/行へオフライン
    # 解決するため)。Utawave.pdb は配布 zip に入れず、リリースごとに手元へ保管する
    # (手順は Docs/CRASH_REPORT_SETUP.md / RELEASE.md)。/OPT:REF /OPT:ICF は /DEBUG が
    # 無効化するリンカ最適化を Release 相当に戻す指定。
    target_compile_options(Utawave PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(Utawave PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
elseif(APPLE)
    # Mac も同じ: 関数名と行番号は dSYM へ分け、配布する実行ファイルからは外す (release-build.yml)。出来上がる命令は変わらない
    target_compile_options(Utawave PRIVATE $<$<CONFIG:Release>:-gline-tables-only>)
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

include(cmake/Lame.cmake)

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
    UtawaveTranslations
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

option(UTAWAVE_BUILD_TESTS "Build the tests and the developer tools" ON)
if(UTAWAVE_BUILD_TESTS)
    include(cmake/Tests.cmake)
endif()
