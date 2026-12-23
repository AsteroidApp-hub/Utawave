// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PluginChain.h"
#include "../Audio/builtin/BuiltInEffect.h"
#include <cmath>

// プラグイン出力の修復 (kMaxPluginSample 超 / NaN / Inf を含むブロックのみ呼ばれる)。
// NaN は 0 へ、有限の過大値は ±limit へクランプする。audio thread から呼ばれるため確保無し。
static void repairPluginBlock(float* d, int n, float limit) noexcept
{
    for (int i = 0; i < n; ++i)
    {
        const float v = d[i];
        d[i] = std::isfinite(v) ? juce::jlimit(-limit, limit, v) : 0.0f;
    }
}

// 不正サンプルの検出。NaN はあらゆる比較が false になるため !(abs(v) <= limit) で確実に拾う
// (SIMD の min/max は NaN を取りこぼすことがあり findMinAndMax では検出に使えない)。
static bool pluginBlockNeedsRepair(const float* d, int n, float limit) noexcept
{
    bool bad = false;
    for (int i = 0; i < n; ++i)
        bad |= !(std::abs(d[i]) <= limit);
    return bad;
}

PluginChain::PluginChain() = default;

PluginChain::~PluginChain()
{
    cancelPendingUpdate();
    {
        const juce::ScopedLock sl(chainLock);
        for (auto* s : slots)
            if (s && s->plugin)
                s->plugin->removeListener(this);
    }
    releaseResources();
}

// 1 つ分の準備。createPluginInstance の中で既に準備されていることがあるので、先に解放してから
// 準備し直す (Nectar 4 等で必須)。サイドチェイン等の余分なバスは切ってから 2ch に固定する
// (切らないと、メイン以外のバッファを期待して落ちるプラグインがある。bx_console 等)
static bool preparePlugin(juce::AudioPluginInstance& p, double sampleRate, int blockSize, bool alsoPrepare)
{
    PluginGuard::call([&] { p.releaseResources(); });
    return PluginGuard::call([&]
    {
        p.disableNonMainBuses();
        p.setPlayConfigDetails(2, 2, sampleRate, blockSize);
        if (alsoPrepare) p.prepareToPlay(sampleRate, blockSize);
    });
}

void PluginChain::setTrouble(Slot& s, Slot::Trouble t) noexcept
{
    if (s.trouble == t) return;
    s.trouble = t;
    PluginGuard::changes.fetch_add(1, std::memory_order_release);
}

std::unique_ptr<PluginChain::Slot> PluginChain::makeSlot(std::unique_ptr<juce::AudioPluginInstance> plugin)
{
    auto slot = std::make_unique<Slot>();
    const auto [psr, pbs] = getPrepared();
    const bool ready = psr > 0.0 && pbs > 0;
    if (! preparePlugin(*plugin, ready ? psr : 48000.0, ready ? pbs : 512, ready))
        setTrouble(*slot, Slot::Trouble::prepare);
    plugin->addListener(this);   // レイテンシ変更 (latencyChanged) を購読
    if (auto* b = dynamic_cast<BuiltInEffect*>(plugin.get())) slot->seenEdits = b->getEditCount();
    slot->plugin = std::move(plugin);
    return slot;
}

void PluginChain::addPlugin(std::unique_ptr<juce::AudioPluginInstance> plugin)
{
    if (plugin == nullptr) return;
    const LatencyWatch latencyWatch(*this);
    auto slot = makeSlot(std::move(plugin));
    {
        const juce::ScopedLock sl(chainLock);
        slots.add(slot.release());
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (onChainChanged) onChainChanged();
}

void PluginChain::insertPluginAt(int slotIdx, std::unique_ptr<juce::AudioPluginInstance> plugin)
{
    if (plugin == nullptr || slotIdx < 0 || slotIdx >= kMaxSlots) return;
    const LatencyWatch latencyWatch(*this);
    missingPlugins.erase(slotIdx);   // 読み込めなかったプラグインの位置へ挿したら、それと置き換える

    auto slot = makeSlot(std::move(plugin));
    std::unique_ptr<Slot> replaced;
    {
        const juce::ScopedLock sl(chainLock);
        // slotIdx までの隙間を空スロットで埋める
        while (slots.size() <= slotIdx)
            slots.add(new Slot());
        replaced.reset(slots.removeAndReturn(slotIdx));
        slots.insert(slotIdx, slot.release());
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (replaced != nullptr && replaced->plugin != nullptr)
    {
        replaced->plugin->removeListener(this);
        PluginGuard::call([&] { replaced->plugin->releaseResources(); });
    }
    if (onChainChanged) onChainChanged();
}

PluginChain::Held PluginChain::take(int index)
{
    Held h;
    h.bypassed = isBypassed(index);
    if (index >= 0 && index < slots.size()) h.lastState = slots[index]->lastState;
    h.plugin = extractPlugin(index);
    return h;
}

void PluginChain::put(int slotIdx, Held held)
{
    if (held.plugin == nullptr) return;
    insertPluginAt(slotIdx, std::move(held.plugin));
    rememberState(slotIdx, held.lastState);
    if (! held.bypassed) return;
    setBypassed(slotIdx, true);
    if (onChainChanged) onChainChanged();   // 挿した時の知らせはバイパスの前なので、表示をもう一度合わせる
}

bool PluginChain::isFailed(int index) const
{
    const juce::ScopedLock sl(chainLock);
    return index >= 0 && index < slots.size() && slots[index]->trouble != Slot::Trouble::none;
}

PluginChain::Failures PluginChain::takeFailures()
{
    Failures out;
    const juce::ScopedLock sl(chainLock);
    for (auto* s : slots)
    {
        if (s->plugin == nullptr) continue;
        const bool bad = s->trouble != Slot::Trouble::none;
        if (bad != s->seenTrouble) { s->seenTrouble = bad; out.changed = true; }
        if (bad && ! s->audioTold)             out.audio.add(s->plugin->getName());
        if (s->stateFailed && ! s->stateTold)  out.state.add(s->plugin->getName());
        s->audioTold = bad;
        s->stateTold = s->stateFailed;
    }
    return out;
}

juce::String PluginChain::readState(int index)
{
    if (index < 0 || index >= slots.size() || slots[index]->plugin == nullptr) return {};
    auto* plugin = slots[index]->plugin.get();
    juce::MemoryBlock block;
    const bool ok = PluginGuard::call([&] { plugin->getStateInformation(block); });

    // 設定を出している途中で自分の画面を出すプラグインがあり、その間に枠が変わることがある
    Slot* slot = nullptr;
    for (auto* s : slots) if (s->plugin.get() == plugin) slot = s;
    const auto state = ok && block.getSize() > 0 ? block.toBase64Encoding() : juce::String();
    if (slot == nullptr) return state;
    if (slot->stateFailed == ok)
    {
        slot->stateFailed = ! ok;
        PluginGuard::changes.fetch_add(1, std::memory_order_release);
    }
    if (ok)
    {
        slot->lastState = state;
        slot->stateTold = false;
    }
    return slot->lastState;
}

void PluginChain::rememberState(int index, const juce::String& base64)
{
    if (index >= 0 && index < slots.size()) slots[index]->lastState = base64;
}

bool PluginChain::consumeUserEdits()
{
    bool edited = userGesture.exchange(false, std::memory_order_relaxed);
    for (auto* s : slots)   // スロットの構成を変えるのも message thread なのでロック不要
        if (s != nullptr)
            if (auto* b = dynamic_cast<BuiltInEffect*>(s->plugin.get()))
                if (const auto n = b->getEditCount(); n != s->seenEdits)
                {
                    s->seenEdits = n;
                    edited = true;
                }
    return edited;
}

void PluginChain::removePlugin(int index)
{
    const LatencyWatch latencyWatch(*this);
    std::unique_ptr<juce::AudioPluginInstance> removedPlugin;
    {
        const juce::ScopedLock sl(chainLock);
        if (index < 0 || index >= slots.size()) return;
        removedPlugin = std::move(slots[index]->plugin);
        slots.set(index, new Slot());
        // 末尾の空スロットを掃除
        while (slots.size() > 0
               && (slots.getLast()->plugin == nullptr))
            slots.removeLast();
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (removedPlugin)
    {
        removedPlugin->removeListener(this);
        PluginGuard::call([&] { removedPlugin->releaseResources(); });
    }
    if (onChainChanged) onChainChanged();
}

void PluginChain::removeAll()
{
    // removePlugin は詰めずにその枠を空けるだけなので、「先頭を消す」の繰り返しでは終わらない
    for (int i = getNumPlugins(); --i >= 0;) removePlugin(i);
    clearMissingPlugins();
}

std::unique_ptr<juce::AudioPluginInstance> PluginChain::extractPlugin(int index)
{
    const LatencyWatch latencyWatch(*this);
    std::unique_ptr<juce::AudioPluginInstance> taken;
    {
        const juce::ScopedLock sl(chainLock);
        if (index < 0 || index >= slots.size()) return nullptr;
        taken = std::move(slots[index]->plugin);
        slots.set(index, new Slot());
        while (slots.size() > 0
               && (slots.getLast()->plugin == nullptr))
            slots.removeLast();
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (taken)
    {
        taken->removeListener(this);   // 移動先チェーンが自分のリスナーを付け直す
        PluginGuard::call([&] { taken->releaseResources(); });
    }
    if (onChainChanged) onChainChanged();
    return taken;
}

void PluginChain::swapSlots(int a, int b)
{
    {
        const juce::ScopedLock sl(chainLock);
        if (a == b) return;
        // 必要なら index まで slots を伸ばす
        const int maxIdx = juce::jmax(a, b);
        while (slots.size() <= maxIdx)
            slots.add(new Slot());
        slots.swap(a, b);
        // 読み込めなかったプラグインも一緒に入れ替える (チップの D&D で位置を変えられるように)
        auto ma = missingPlugins.find(a), mb = missingPlugins.find(b);
        std::unique_ptr<juce::XmlElement> xa = ma != missingPlugins.end() ? std::move(ma->second) : nullptr;
        std::unique_ptr<juce::XmlElement> xb = mb != missingPlugins.end() ? std::move(mb->second) : nullptr;
        missingPlugins.erase(a);
        missingPlugins.erase(b);
        if (xa) missingPlugins[b] = std::move(xa);
        if (xb) missingPlugins[a] = std::move(xb);
        while (slots.size() > 0
               && (slots.getLast()->plugin == nullptr))
            slots.removeLast();
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (onChainChanged) onChainChanged();
}

void PluginChain::movePlugin(int from, int to)
{
    {
        const juce::ScopedLock sl(chainLock);
        if (from < 0 || from >= slots.size()) return;
        to = juce::jlimit(0, slots.size() - 1, to);
        slots.move(from, to);
        activePluginCount.store(slots.size(), std::memory_order_release);
    }
    if (onChainChanged) onChainChanged();
}

void PluginChain::setMissingPlugin(int slotIdx, const juce::XmlElement& pluginXml)
{
    if (slotIdx < 0 || slotIdx >= kMaxSlots) return;
    if (getPlugin(slotIdx) != nullptr) return;   // 既にプラグインがあるスロットには置かない
    missingPlugins[slotIdx] = std::make_unique<juce::XmlElement>(pluginXml);
    if (onChainChanged) onChainChanged();
}

const juce::XmlElement* PluginChain::getMissingPlugin(int slotIdx) const
{
    auto it = missingPlugins.find(slotIdx);
    return it != missingPlugins.end() ? it->second.get() : nullptr;
}

std::vector<int> PluginChain::getMissingPluginSlots() const
{
    std::vector<int> out;
    for (auto& [slot, xml] : missingPlugins)
        if (xml != nullptr) out.push_back(slot);
    return out;
}

void PluginChain::removeMissingPlugin(int slotIdx)
{
    if (missingPlugins.erase(slotIdx) > 0 && onChainChanged) onChainChanged();
}

std::unique_ptr<juce::XmlElement> PluginChain::takeMissingPlugin(int slotIdx)
{
    auto it = missingPlugins.find(slotIdx);
    if (it == missingPlugins.end()) return nullptr;
    auto xml = std::move(it->second);
    missingPlugins.erase(it);
    if (onChainChanged) onChainChanged();
    return xml;
}

void PluginChain::clearMissingPlugins()
{
    if (missingPlugins.empty()) return;
    missingPlugins.clear();
    if (onChainChanged) onChainChanged();
}

void PluginChain::copyMissingPluginsFrom(const PluginChain& other)
{
    for (int slot : other.getMissingPluginSlots())
        if (auto* x = other.getMissingPlugin(slot))
            setMissingPlugin(slot, *x);
}

int PluginChain::firstFreeSlotFrom(int slotIdx) const
{
    int s = juce::jmax(0, slotIdx);
    while (getPlugin(s) != nullptr || getMissingPlugin(s) != nullptr) ++s;
    return s;
}

int PluginChain::getNumPlugins() const
{
    const juce::ScopedLock sl(chainLock);
    return slots.size();
}

juce::AudioPluginInstance* PluginChain::getPlugin(int index) const
{
    const juce::ScopedLock sl(chainLock);
    if (index < 0 || index >= slots.size()) return nullptr;
    return slots[index]->plugin.get();
}

// chainLock 保持下で呼ぶ 1 プラグインの prepare シーケンス (prepareToPlay / setOfflineRenderMode 共用)。
void PluginChain::prepareSlot(Slot* s, double sampleRate, int blockSize)
{
    if (s == nullptr || s->plugin == nullptr || s->trouble == Slot::Trouble::process) return;
    setTrouble(*s, preparePlugin(*s->plugin, sampleRate, blockSize, true) ? Slot::Trouble::none : Slot::Trouble::prepare);
}

void PluginChain::prepareToPlay(double sampleRate, int blockSize)
{
    setPrepared(sampleRate, blockSize);
    const juce::ScopedLock sl(chainLock);
    for (auto* s : slots)
        prepareSlot(s, sampleRate, blockSize);
}

void PluginChain::releaseResources()
{
    const juce::ScopedLock sl(chainLock);
    for (auto* s : slots)
        if (s && s->plugin)
            PluginGuard::call([s] { s->plugin->releaseResources(); });
    // prepared 済みフラグを落とす。これをしないと releaseResources 後も isPreparedFor が
    // stale な true を返し、次の processBlock が未 prepare のプラグインを叩いてクラッシュしうる。
    setPrepared(0.0, 0);
}

void PluginChain::setOfflineRenderMode(bool offline, double sampleRate, int blockSize)
{
    if (sampleRate <= 0.0 || blockSize <= 0) return;
    const juce::ScopedLock sl(chainLock);
    if (slots.isEmpty()) return;
    setPrepared(sampleRate, blockSize);
    for (auto* s : slots)
    {
        if (s == nullptr || s->plugin == nullptr) continue;
        PluginGuard::call([&] { s->plugin->setNonRealtime(offline); });   // prepareToPlay より前に設定する (契約)
        prepareSlot(s, sampleRate, blockSize);
    }
}

void PluginChain::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
                               juce::AudioPlayHead* playHead)
{
    const juce::ScopedLock sl(chainLock);
    if (slots.isEmpty()) return;

    for (auto* s : slots)
    {
        if (s == nullptr || ! s->usable() || s->bypassed) continue;

        // 再生位置情報を供給する。setPlayHead はポインタ代入のみ (audio thread から安全)。
        // 毎ブロック設定するのは再生中にプラグインが追加されても確実に行き渡らせるため。
        s->plugin->setPlayHead(playHead);

        // プラグインが要求するチャンネル数を確認 (disableNonMainBuses + setPlayConfigDetails で
        // 通常は 2ch だが、念のため安全策として最大値で確保)
        const int needed = juce::jmax(2, s->plugin->getTotalNumInputChannels(),
                                          s->plugin->getTotalNumOutputChannels());
        if (buffer.getNumChannels() < needed)
        {
            // ※ audio thread での setSize はアロケーションが起きうる。
            //   通常 needed == 2 で発生しない想定だが、保険として残す。
            const int oldCh = buffer.getNumChannels();
            buffer.setSize(needed, buffer.getNumSamples(), true, false, true);
            for (int c = oldCh; c < needed; ++c)
                buffer.clear(c, 0, buffer.getNumSamples());
        }
        if (! PluginGuard::call([&] { s->plugin->processBlock(buffer, midi); }))
        {
            // 途中まで書かれた音は使わない。次のブロックからは、このプラグインを飛ばす
            buffer.clear();
            setTrouble(*s, Slot::Trouble::process);
            continue;
        }

        // 出力ガード: プラグインが内部再構成中 (UI のモード切替等) に吐く未初期化バッファ由来の
        // 巨大値 / NaN / Inf を修復し、爆音の出力直行と後段の状態汚染を防ぐ。正常時は検出のみ。
        const int n = buffer.getNumSamples();
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            float* d = buffer.getWritePointer(ch);
            if (pluginBlockNeedsRepair(d, n, kMaxPluginSample))
                repairPluginBlock(d, n, kMaxPluginSample);
        }
    }
}

void PluginChain::setBypassed(int index, bool bypassed)
{
    const juce::ScopedLock sl(chainLock);
    if (index < 0 || index >= slots.size()) return;
    auto& s = *slots[index];
    // エラーで止めたものは、バイパスを入れて切るともう一度試す
    if (s.bypassed && ! bypassed && s.trouble == Slot::Trouble::process)
    {
        setTrouble(s, Slot::Trouble::none);
        s.audioTold = false;   // 試してまただめなら、もう一度知らせる
        if (const auto [sr, bs] = getPrepared(); sr > 0.0 && bs > 0) prepareSlot(&s, sr, bs);
    }
    s.bypassed = bypassed;
}

bool PluginChain::isBypassed(int index) const
{
    const juce::ScopedLock sl(chainLock);
    if (index < 0 || index >= slots.size()) return false;
    return slots[index]->bypassed;
}

int PluginChain::getTotalLatencySamples() const
{
    const juce::ScopedLock sl(chainLock);
    int total = 0;
    for (auto* s : slots)
        if (s && s->usable() && ! s->bypassed)
            total += s->plugin->getLatencySamples();
    return total;
}
