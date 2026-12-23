// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RawWav.h"
#include "SoundFileWriter.h"
#include <cfloat>

namespace
{
bool isTag(const char (&id)[4], const char* tag) { return std::memcmp(id, tag, 4) == 0; }

// 1 サンプル (リトルエンディアン) を ±1 の値にする
float toFloat(const juce::uint8* p, int bytes, bool isFloat)
{
    using Order = juce::ByteOrder;
    if (isFloat)
    {
        double value = 0.0;
        if (bytes == 4) { const auto raw = Order::littleEndianInt(p); float f; std::memcpy(&f, &raw, 4); value = f; }
        else            { const auto raw = Order::littleEndianInt64(p); std::memcpy(&value, &raw, 8); }
        // float に入らない大きさをそのまま変換すると未定義動作になる
        return std::isfinite(value) ? (float) juce::jlimit(-(double) FLT_MAX, (double) FLT_MAX, value) : 0.0f;
    }
    switch (bytes)
    {
        case 1:  return ((float) p[0] - 128.0f) / 128.0f;   // 8bit だけ符号なし
        case 2:  return (float) (juce::int16) Order::littleEndianShort(p) / 32768.0f;
        case 3:  return (float) Order::littleEndian24Bit(p) / 8388608.0f;
        case 4:  return (float) ((double) (juce::int32) Order::littleEndianInt(p) / 2147483648.0);
        default: return (float) ((double) (juce::int64) Order::littleEndianInt64(p) / 9223372036854775808.0);
    }
}
}

RawWav::Header RawWav::readHeader(const juce::File& src)
{
    Header h;
    if (! src.hasFileExtension("wav")) return h;
    const auto in = src.createInputStream();
    char id[4];
    const auto readId = [&] { return in->read(id, 4) == 4; };
    if (in == nullptr || ! readId() || ! isTag(id, "RIFF")) return h;   // 4GB 超の RF64 は長さの置き場所が違うので扱わない
    in->skipNextBytes(4);
    if (! readId() || ! isTag(id, "WAVE")) return h;

    const auto word = [&] { return (int) (juce::uint16) in->readShort(); };
    bool format = false, data = false;
    while (! (format && data) && readId())
    {
        const auto size  = (juce::int64) (juce::uint32) in->readInt();
        const auto start = in->getPosition();
        if (isTag(id, "fmt "))
        {
            h.formatTag  = word();
            h.channels   = word();
            h.sampleRate = (double) (juce::uint32) in->readInt();
            in->skipNextBytes(6);                    // 1 秒 / 1 フレームあたりのバイト数
            h.bits       = word();
            h.isFloat    = h.formatTag == 3;
            if (h.formatTag == 0xFFFE && size >= 40)
            {
                in->skipNextBytes(8);                // 拡張部分の長さ / 有効ビット数 / スピーカーの配置
                h.isFloat = word() == 3;             // 実際の形式
            }
            format = true;
        }
        else if (isTag(id, "data"))
        {
            h.dataOffset    = start;
            h.declaredBytes = size;
            h.bytesToEnd    = juce::jmax((juce::int64) 0, src.getSize() - start);
            data = true;
        }
        const auto next = start + size + (size & 1);   // 偶数の位置にそろえてある
        if (! in->setPosition(next) || in->getPosition() != next) break;
    }
    h.ok = format && data && h.channels > 0 && h.bits > 0 && h.sampleRate > 0.0;
    return h;
}

bool RawWav::rewrite(const juce::File& src, const juce::File& dst, FileJob& job)
{
    const auto h = readHeader(src);
    const int  bytes = (h.bits + 7) / 8;
    const bool known = h.formatTag == 1 || h.formatTag == 3 || h.formatTag == 0xFFFE;
    if (! h.ok || ! known || ! SoundFileWriter::accepts(h.channels, h.sampleRate)
        || ! (h.isFloat ? h.bits == 32 || h.bits == 64 : (bytes <= 4 || h.bits == 64)))
        return job.failUnreadable();
    const auto total = h.frames();
    if (total <= 0) return job.failEmpty();

    const auto in = src.createInputStream();
    if (in == nullptr || ! in->setPosition(h.dataOffset)) return job.failUnreadable();
    const bool toFloatFile = h.isFloat || bytes >= 4;
    SoundFileWriter out(dst, { h.sampleRate, h.channels, toFloatFile ? 32 : bytes * 8, toFloatFile, {} });

    constexpr int block = 16384;
    juce::AudioBuffer<float> audio(h.channels, block);
    std::vector<juce::uint8> raw((size_t) block * (size_t) h.bytesPerFrame());
    for (juce::int64 done = 0; done < total;)
    {
        if (! job.step((double) done / (double) total)) return false;
        const int want = (int) juce::jmin((juce::int64) block, total - done);
        const int got  = in->read(raw.data(), want * h.bytesPerFrame()) / h.bytesPerFrame();
        if (got <= 0) break;
        const auto* p = raw.data();
        for (int i = 0; i < got; ++i)
            for (int ch = 0; ch < h.channels; ++ch, p += bytes)
                audio.setSample(ch, i, toFloat(p, bytes, h.isFloat));
        if (! out.write(audio, 0, got)) return job.failWriting();
        done += got;
    }
    return out.finish() || job.failWriting();
}
