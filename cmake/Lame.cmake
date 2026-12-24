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
