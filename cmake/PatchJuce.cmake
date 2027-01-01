# JUCE 9.0.7 をビルド前に直す。Windows だけに当てるもの (utawave_patch_juce) と、どの OS にも当てるもの (utawave_patch_juce_ara) がある。
#
# ── Windows だけ ──
# 描画 (Direct2D) の不具合。
#
# 画像用のグラフィックメモリを確保できない (メモリ不足 / グラフィックドライバの再起動) と、
# JUCE は空のビットマップを持ったまま描画へ進み、null 参照で落ちる (クラッシュ報告 id176 / id178 他)。
#   - 1 枚でも確保できなければ「画像なし」として扱う (JUCE の呼び出し側はこの場合の処理を持っている)
#   - 画像なしの状態を覚え込まず、次に描く時に確保し直す (一時的な失敗なら表示が戻る)
#
# あわせて、補助プロセス (プラグイン検索) との接続が切れた知らせを、画面のスレッドを通さずその場で届ける。
# JUCE の元の作りでは、検索のスレッドが接続を片付けている最中に画面のスレッドが同じ接続を触ることがある
# (TSan で検出)。受け取る側 (PluginScannerProcess.cpp) はどのスレッドから呼ばれてもよい作りになっている。
#
# ── どの OS にも ── (Source/ARA が使うので、当てないとビルドできない)
# ARA (Melodyne) の入口が残っている間は、プラグインの DLL を片付けない。JUCE は最後のプラグインを消した時に
# DLL の後始末 (ExitDll) まで済ませ、その後で入口を返すので、曲を閉じる時やアプリを終える時に落ちる (Windows の Melodyne 4 で確認)。
#
# また、ARA の修正を「別の修正の複製」から作れるようにする (Melodyne 4 は、これでしか修正を写せない)。
#
# 行の追加・置き換えだけなので何度実行しても同じ結果になる (CI の JUCE キャッシュにもそのまま使える)。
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

    _utawave_patch_line("${juce_dir}/modules/juce_events/interprocess/juce_ConnectedChildProcess.cpp"
        "{ triggerAsyncUpdate(); }" "{ /* Utawave */ pingFailed(); }")

    message(STATUS "JUCE: Direct2D と補助プロセスの修正を適用 (cmake/PatchJuce.cmake)")
endfunction()

function(utawave_patch_juce_ara juce_dir)
    set(a "return getARAFactory (module.getPluginFactory().get(), module.getName());")
    _utawave_patch_line("${juce_dir}/modules/juce_audio_processors_headless/format_types/juce_VST3PluginFormatImpl.h" "${a}"
        "/* Utawave */ auto f = getARAFactory (module.getPluginFactory().get(), module.getName()); if (f == nullptr) return f; auto* p = f.get(); return { p, [f, module] (const ARA::ARAFactory*) mutable { f.reset(); } };")

    set(a "auto& getAudioSource() const { return source; }")
    _utawave_patch_line("${juce_dir}/modules/juce_audio_processors_headless/format_types/juce_ARAHosting.h" "${a}"
        "${a} /* Utawave */ AudioModification (ARA::Host::DocumentController& dc, Ptr cloned, AudioSource& s) : ManagedARAHandle (dc, cloned), source (s) {}")

    message(STATUS "JUCE: ARA の修正を適用 (cmake/PatchJuce.cmake)")
endfunction()
