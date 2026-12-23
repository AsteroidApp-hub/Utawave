// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "FileStreamVoice.h"
#include "../RacePoint.h"
#include <algorithm>

FileStreamVoice::FileStreamVoice(std::unique_ptr<juce::AudioFormatReader> bgReader,
                                 std::unique_ptr<juce::AudioFormatReader> fallbackReader,
                                 juce::TimeSliceThread& sharedThread,
                                 int capacitySamples,
                                 int lookaheadSamples)
    : bg(std::move(bgReader)),
      fallback(std::move(fallbackReader)),
      thread(sharedThread),
      // 容量は「lookahead + 充填チャンク」を必ず上回らせる (producer が consumer の読む
      // スロットを上書きしない不変条件のため)。下限を kFillChunk の数倍にして、小さい
      // capacitySamples を渡されても下の jlimit が lo>hi にならないようにする。
      capacity(juce::jmax(kFillChunk * 4, capacitySamples)),
      lookahead(juce::jlimit(1 << 10, juce::jmax(1 << 10, capacity - kFillChunk - 1), lookaheadSamples)),
      chans(bg ? juce::jmin(2, (int) bg->numChannels) : 1),
      fileLen(bg ? bg->lengthInSamples : 0)
{
    ring.setSize(chans, capacity);
    ring.clear();
    for (int c = 0; c < chans; ++c)
        ringPtr[c] = ring.getWritePointer(c);   // 以後 ring の AudioBuffer API は触らない
    fillTmp.setSize(chans, kFillChunk);
    thread.addTimeSliceClient(this);
}

FileStreamVoice::~FileStreamVoice()
{
    // bg スレッドがこのインスタンスの useTimeSlice を実行中なら戻るまで待つ (メンバ破棄前のバリア)。
    thread.removeTimeSliceClient(this);
}

void FileStreamVoice::read(juce::AudioBuffer<float>& dest, int destOffset, int num, juce::int64 startSample)
{
    if (num <= 0) return;
    readCalls.fetch_add(1, std::memory_order_relaxed);

    // いま欲しい位置を producer へ通知 (先読みの追従先)。
    wantFrom.store(startSample, std::memory_order_release);

    const int destCh = dest.getNumChannels();
    const int nCopy  = juce::jmin(destCh, chans);

    // 控えの範囲を書き換えている最中なら待たずに、ファイルから直接読む
    if (const juce::SpinLock::ScopedTryLockType sl(windowLock);
        sl.isLocked() && startSample >= residentStart && startSample + num <= residentEnd)
    {
        // ── リングヒット。コピーが終わるまで範囲は動かず、producer が書くのは範囲の外だけ ──
        const int idx   = (int) (startSample % capacity);
        const int first = juce::jmin(num, capacity - idx);
        for (int c = 0; c < nCopy; ++c)
        {
            float* d = dest.getWritePointer(c, destOffset);
            juce::FloatVectorOperations::copy(d, ringPtr[c] + idx, first);
            if (num > first)
                juce::FloatVectorOperations::copy(d + first, ringPtr[c], num - first);
        }
        for (int c = nCopy; c < destCh; ++c)
            dest.clear(c, destOffset, num);   // reader->read と同じく余剰チャンネルは 0
        ringHits.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    // ── ミス (シーク / ループラップ / 未ウォーム): 同期フォールバック (= 従来の挙動・正確) ──
    if (fallback != nullptr)
        fallback->read(&dest, destOffset, num, startSample, true, destCh > 1);
    else
        for (int c = 0; c < destCh; ++c) dest.clear(c, destOffset, num);
}

int FileStreamVoice::useTimeSlice()
{
    const juce::int64 want = wantFrom.load(std::memory_order_acquire);
    if (want < 0 || want >= fileLen) return 20;   // 未開始 / EOF: のんびり

    juce::int64 re = 0;
    {
        // 始まりと終わりは必ず一緒に変える。片方だけ変わった所を読まれると、まだ用意していない場所を
        // 「ある」と思われて違う音が出る。ここを抜けた後は、手放した場所を読んでいる途中の read() も無い
        const juce::SpinLock::ScopedLockType sl(windowLock);
        if (want < residentStart || want > residentEnd) residentEnd = want;   // シーク: 空にして want から読み直す
        residentStart = want;                                                 // 消費済みを捨てる
        re = residentEnd;
    }

    UTAWAVE_RACE_POINT("stream.window");
    const juce::int64 target = std::min<juce::int64>(want + lookahead, fileLen);
    if (re >= target) return 10;                           // 充分先読み済み

    const int chunk = (int) std::min<juce::int64>({ (juce::int64) kFillChunk,
                                                    target - re, fileLen - re });
    if (chunk <= 0) return 10;

    // [re, re+chunk) を bg reader で読み、ring の循環スロットへ散らす。
    bg->read(&fillTmp, 0, chunk, re, true, chans > 1);
    const int idx   = (int) (re % capacity);
    const int first = juce::jmin(chunk, capacity - idx);
    for (int c = 0; c < chans; ++c)
    {
        const float* src = fillTmp.getReadPointer(c);
        juce::FloatVectorOperations::copy(ringPtr[c] + idx, src, first);
        if (chunk > first)
            juce::FloatVectorOperations::copy(ringPtr[c], src + first, chunk - first);
    }
    UTAWAVE_RACE_POINT("stream.filled");
    re += chunk;
    {
        const juce::SpinLock::ScopedLockType sl(windowLock);   // データを書いた後に公開
        residentEnd = re;
    }

    return (re < target) ? 1 : 10;                         // まだ余地があれば即再呼び出し
}
