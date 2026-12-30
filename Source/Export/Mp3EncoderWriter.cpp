// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "Mp3EncoderWriter.h"
#include "../Localisation.h"

extern "C" {
#include <lame.h>
}

namespace
{
    // RAII: lame_init / lame_close を必ず対にする。
    // 途中で return / 例外が発生してもハンドルがリークしない。
    struct LameHandle
    {
        lame_global_flags* p { nullptr };
        LameHandle() : p(lame_init()) {}
        ~LameHandle() { if (p) lame_close(p); }
        LameHandle(const LameHandle&) = delete;
        LameHandle& operator=(const LameHandle&) = delete;
        operator lame_global_flags*() const { return p; }
        explicit operator bool() const { return p != nullptr; }
    };
}

bool Mp3EncoderWriter::encodeBuffer(const juce::AudioBuffer<float>& buffer, double sampleRate, int bitrateKbps,
                                    const juce::File& outFile, juce::String* errorOut, std::function<bool(double)> progress)
{
    const auto fail = [errorOut](const juce::String& why) { if (errorOut != nullptr) *errorOut = why; return false; };
    const int total = buffer.getNumSamples();
    if (total <= 0 || buffer.getNumChannels() < 1) return fail(tr(u8"範囲が無効です"));
    const bool   stereo = buffer.getNumChannels() >= 2;
    const float* left   = buffer.getReadPointer(0);
    const float* right  = stereo ? buffer.getReadPointer(1) : left;

    LameHandle lame;
    if (! lame) return fail(tr(u8"書き出しに失敗しました"));
    lame_set_in_samplerate(lame, (int) sampleRate);
    lame_set_num_channels (lame, stereo ? 2 : 1);
    lame_set_brate        (lame, bitrateKbps);
    lame_set_mode         (lame, stereo ? JOINT_STEREO : MONO);
    lame_set_quality      (lame, 2);         // 0 = 最高品質 / 9 = 最低
    lame_set_VBR          (lame, vbr_off);
    lame_set_bWriteVbrTag (lame, 1);         // 固定ビットレートでも、尺とシークが正確になるプレーヤーがある
    if (lame_init_params(lame) < 0) return fail(tr(u8"書き出しに失敗しました"));

    // 全部書けてから置き換える (失敗・中止しても、前からあるファイルはそのまま)
    const juce::TemporaryFile temp(outFile, outFile.getSiblingFile(outFile.getFileName() + ".tmp").getNonexistentSibling(false));
    {
        juce::FileOutputStream out(temp.getFile());
        if (! out.openedOk()) return fail(tr(u8"出力ファイルを開けません"));

        constexpr int block = 1152 * 4;
        std::vector<unsigned char> mp3((size_t) (1.25 * block + 7200));   // LAME が求める大きさ
        bool written = true;
        for (int position = 0; position < total && written; position += block)
        {
            if (progress && ! progress((double) position / total)) return false;
            const int bytes = lame_encode_buffer_ieee_float(lame, left + position, right + position, juce::jmin(block, total - position),
                                                            mp3.data(), (int) mp3.size());
            if (bytes < 0) return fail(tr(u8"書き出しに失敗しました"));
            written = out.write(mp3.data(), (size_t) bytes);
        }
        const int rest = lame_encode_flush(lame, mp3.data(), (int) mp3.size());
        if (rest > 0) written = out.write(mp3.data(), (size_t) rest) && written;

        // 先頭に空けてあった場所へ、長さなどの情報を書く
        std::vector<unsigned char> info(16384);
        const size_t infoSize = lame_get_lametag_frame(lame, info.data(), info.size());
        if (infoSize > 0 && infoSize <= info.size() && out.setPosition(0)) out.write(info.data(), infoSize);
        out.flush();
        if (! written || out.getStatus().failed())   // 最後に溜まっていた分は、ここで初めて書ける
            return fail(tr(u8"出力ファイルへの書き込みに失敗しました (ディスク容量を確認してください)"));
    }
    return temp.overwriteTargetFileWithTemporary()
        || fail(tr(u8"書き出し先のファイルを置き換えられませんでした。ほかのアプリで開いている場合は閉じてから、もう一度書き出してください。"));
}
