# JUCE 9.0.7 の Windows 描画 (Direct2D) の不具合をビルド前に直す。
#
# 画像用のグラフィックメモリを確保できない (メモリ不足 / グラフィックドライバの再起動) と、
# JUCE は空のビットマップを持ったまま描画へ進み、null 参照で落ちる (クラッシュ報告 id176 / id178 他)。
#   - 1 枚でも確保できなければ「画像なし」として扱う (JUCE の呼び出し側はこの場合の処理を持っている)
#   - 画像なしの状態を覚え込まず、次に描く時に確保し直す (一時的な失敗なら表示が戻る)
#
# 行の追加だけなので何度実行しても同じ結果になる (CI の JUCE キャッシュにもそのまま使える)。
# JUCE を更新して目印の行が無くなると configure で止まる。JUCE 側で直っていればこのファイルごと消す。
function(_utawave_patch_line file anchor replacement)
    file(READ "${file}" text)
    string(FIND "${text}" "${replacement}" already)
    if(NOT already EQUAL -1)
        return()
    endif()
    string(FIND "${text}" "${anchor}" first)
    string(FIND "${text}" "${anchor}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "JUCE の修正を当てられません (cmake/PatchJuce.cmake を見直してください): ${file}\n  ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${replacement}" text "${text}")
    file(WRITE "${file}" "${text}")
endfunction()

function(utawave_patch_juce juce_dir)
    set(dir "${juce_dir}/modules/juce_graphics/native")

    set(a "Span<const Page> getPagesWithoutSync() const;")
    _utawave_patch_line("${dir}/juce_Direct2DImage_windows.h" "${a}"
        "${a} /* Utawave */ bool isEmpty() const { return pages.empty(); }")

    set(src "${dir}/juce_Direct2DImage_windows.cpp")

    set(a "jassert (bitmap != nullptr);")
    _utawave_patch_line("${src}" "${a}"
        "/* Utawave */ if (bitmap == nullptr) return {};")

    set(a "const auto iter = pagesForDevice.find (device);")
    _utawave_patch_line("${src}" "${a}"
        "auto iter = pagesForDevice.find (device); /* Utawave */ if (iter != pagesForDevice.end() && iter->second.isEmpty()) { pagesForDevice.erase (iter); iter = pagesForDevice.end(); }")

    set(a "const auto result = readFromDirect2DBitmap (context, pages.getPagesWithoutSync().front().bitmap, backingData);")
    _utawave_patch_line("${src}" "${a}"
        "/* Utawave */ if (pages.isEmpty()) return false; ${a}")

    message(STATUS "JUCE: Direct2D の修正を適用 (cmake/PatchJuce.cmake)")
endfunction()
