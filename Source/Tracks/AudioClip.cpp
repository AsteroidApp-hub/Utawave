// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AudioClip.h"
#include <map>
#include <mutex>

namespace
{
    // (キャッシュ, ファイルのパス) → 共有中の波形。持ち主はクリップ (shared_ptr) で、ここは弱参照のみ
    std::mutex thumbRegistryLock;
    std::map<std::pair<const void*, juce::String>, std::weak_ptr<juce::AudioThumbnail>> thumbRegistry;
    // 本体のキャッシュ → 波形作成を分ける補助キャッシュ (ThumbnailShardCache)
    std::map<const void*, std::vector<juce::AudioThumbnailCache*>> shardRegistry;
    unsigned nextShard = 0;
}

void AudioClip::registerThumbnailShards(juce::AudioThumbnailCache& mainCache,
                                        std::vector<juce::AudioThumbnailCache*> shards)
{
    std::lock_guard<std::mutex> lk(thumbRegistryLock);
    shardRegistry[(const void*) &mainCache] = std::move(shards);
}

void AudioClip::unregisterThumbnailShards(juce::AudioThumbnailCache& mainCache)
{
    std::lock_guard<std::mutex> lk(thumbRegistryLock);
    shardRegistry.erase((const void*) &mainCache);
}

std::shared_ptr<juce::AudioThumbnail> AudioClip::acquireThumbnail(const juce::File& f)
{
    const auto key  = std::make_pair((const void*) thumbCache, f.getFullPathName());
    const auto hash = contentHashForFile(f);
    juce::AudioThumbnailCache* bindTo = thumbCache;
    {
        std::lock_guard<std::mutex> lk(thumbRegistryLock);
        auto it = thumbRegistry.find(key);
        if (it != thumbRegistry.end())
            if (auto sp = it->second.lock(); sp != nullptr && sp->getHashCode() == hash)
                return sp;
        // 新しい波形は補助キャッシュへ順番に振り分けて並行に作る
        if (auto sh = shardRegistry.find((const void*) thumbCache); sh != shardRegistry.end() && ! sh->second.empty())
            bindTo = sh->second[(nextShard++) % sh->second.size()];
    }
    // 64 サンプル/サムネイルサンプル (~1.3ms @ 48kHz)。512 の 8 倍精度で
    // クロスフェードや短い無音も視覚的に正確に描ける。
    auto sp = std::make_shared<juce::AudioThumbnail>(64, *formatManager, *bindTo);
    sp->setSource(new ContentHashedFileSource(f));

    std::lock_guard<std::mutex> lk(thumbRegistryLock);
    // 使われなくなった登録を掃除 (登録数が増えたときだけ)
    if (thumbRegistry.size() > 256)
        for (auto it = thumbRegistry.begin(); it != thumbRegistry.end();)
            it = it->second.expired() ? thumbRegistry.erase(it) : std::next(it);
    thumbRegistry[key] = sp;
    return sp;
}

AudioClip::AudioClip(const juce::File& f, double startPos, double dur,
                     juce::AudioFormatManager& fmtMgr,
                     juce::AudioThumbnailCache& cache)
    : formatManager(&fmtMgr),
      file(f), startPosition(startPos), duration(dur),
      name(f.getFileNameWithoutExtension()),
      thumbCache(&cache)
{
    setDuration(dur);   // 既定のフェード (10 ms) も短いクリップの長さに収める (後で収め直すと、元に戻した時だけ形が変わる)
    thumbnail = acquireThumbnail(file);
}
