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
