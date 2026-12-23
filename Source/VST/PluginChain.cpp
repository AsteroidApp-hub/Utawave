// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PluginChain.h"
#include "../Audio/builtin/BuiltInEffect.h"
#include "../RacePoint.h"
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

// 入出力を 2ch に合わせる。サイドチェインなどの余分な入力は切る (切らないと、メイン以外のバッファを期待して
// 落ちるプラグインがある。bx_console 等)。音源の 2 番目以降の出力は切らない — 切った出力にも書き込んで
// 落ちる音源がある (HALion Sonic / Groove Agent SE)。広いバッファを渡し、メインの 2ch だけを使う
static void setTwoChannels(juce::AudioPluginInstance& p, double sampleRate, int blockSize)
{
    if (! p.getPluginDescription().isInstrument)
    {
        p.disableNonMainBuses();
        p.setPlayConfigDetails(2, 2, sampleRate, blockSize);
        return;
    }
    auto layout = p.getBusesLayout();
    for (int i = 1; i < layout.inputBuses.size(); ++i) layout.inputBuses.getReference(i) = juce::AudioChannelSet::disabled();
    if (layout != p.getBusesLayout()) p.setBusesLayout(layout);
    for (const bool isInput : { true, false })
        if (p.getBusCount(isInput) > 0 && p.getChannelCountOfBus(isInput, 0) != 2)
            p.setChannelLayoutOfBus(isInput, 0, juce::AudioChannelSet::stereo());
    p.setRateAndBufferSizeDetails(sampleRate, blockSize);
}

// 1 つ分の準備。createPluginInstance の中で既に準備されていることがあるので、先に解放してから
// 準備し直す (Nectar 4 等で必須)
static bool preparePlugin(juce::AudioPluginInstance& p, double sampleRate, int blockSize, bool alsoPrepare)
{
    PluginGuard::call([&] { p.releaseResources(); });
    return PluginGuard::call([&]
    {
        setTwoChannels(p, sampleRate, blockSize);
        if (alsoPrepare) p.prepareToPlay(sampleRate, blockSize);
    });
}

static int channelsNeeded(const juce::AudioProcessor& p)
{
    return juce::jmax(2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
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
    slot->seenKnobs = knobChanges.load();
    if (const int ch = channelsNeeded(*plugin); ch > 2 && ready) slot->wide.setSize(ch, pbs);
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
    if (index >= 0 && index < slots.size())
    {
        h.lastState    = slots[index]->lastState;
        h.knobsWaiting = slots[index]->seenKnobs.load() != knobChanges.load();
    }
    h.plugin = extractPlugin(index);
    return h;
}

void PluginChain::put(int slotIdx, Held held)
{
    if (held.plugin == nullptr) return;
    insertPluginAt(slotIdx, std::move(held.plugin));
    rememberState(slotIdx, held.lastState);
    if (held.knobsWaiting && slotIdx >= 0 && slotIdx < slots.size()) slots[slotIdx]->seenKnobs = knobChanges.load() - 1;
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

// 動かしたつまみの値がプラグインの中まで届くのは、次に音を処理する時。バイパス中や、停止中に音を通さない
// 場所 (マスター・フォルダ・ミュートしたトラック) では届かないまま残り、保存しても古い値になる。
// 届いていない時だけ、無音を 1 ブロック通して届ける
void PluginChain::deliverKnobs(Slot& slot)
{
    auto waiting = [&] { return slot.seenKnobs.load() != knobChanges.load(); };
    // 鳴っている途中なら、次のブロックですぐ届く。余分なブロックを挟むと音が途切れるので少し待つ
    const bool playing = ! slot.bypassed && juce::Time::getMillisecondCounter() - lastProcessed.load() < 200;
    for (int i = 0; playing && i < 10 && waiting(); ++i) juce::Thread::sleep(5);

    const juce::ScopedLock sl(chainLock);
    if (! waiting() || ! slot.usable()) return;
    auto& p = *slot.plugin;
    const auto [sr, bs] = getPrepared();
    const bool ready = sr > 0.0 && bs > 0;
    if (! ready && ! preparePlugin(p, 48000.0, 512, true)) return;
    const auto now = knobChanges.load();
    juce::AudioBuffer<float> silence(channelsNeeded(p), ready ? bs : 512);
    silence.clear();
    juce::MidiBuffer noMidi;
    p.setPlayHead(nullptr);   // 再生位置は音の処理のスレッドが書き換えるので、ここでは読ませない
    processingThread = juce::Thread::getCurrentThreadId();
    if (PluginGuard::call([&] { p.processBlock(silence, noMidi); })) slot.seenKnobs = now;
    processingThread = nullptr;
    if (! ready) PluginGuard::call([&] { p.releaseResources(); });
}

juce::String PluginChain::readState(int index)
{
    if (index < 0 || index >= slots.size() || slots[index]->plugin == nullptr) return {};
    deliverKnobs(*slots[index]);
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
    if (const int ch = channelsNeeded(*s->plugin); ch > 2) s->wide.setSize(ch, blockSize);
}

void PluginChain::prepareToPlay(double sampleRate, int blockSize)
{
    const juce::ScopedLock sl(chainLock);
    setPrepared(0.0, 0);
    UTAWAVE_RACE_POINT("chain.prepare");
    for (auto* s : slots)
        prepareSlot(s, sampleRate, blockSize);
    // 「準備済み」は全部済んでから。音の処理はこの印を見て呼ぶので、先に付けると準備の途中で呼ばれる
    setPrepared(sampleRate, blockSize);
}

void PluginChain::releaseResources()
{
    const juce::ScopedLock sl(chainLock);
    // 先に「準備済み」の印を外す。残すと、次の processBlock が準備の無いプラグインを呼んで落ちることがある
    setPrepared(0.0, 0);
    for (auto* s : slots)
        if (s && s->plugin)
            PluginGuard::call([s] { s->plugin->releaseResources(); });
}

void PluginChain::setOfflineRenderMode(bool offline, double sampleRate, int blockSize)
{
    if (sampleRate <= 0.0 || blockSize <= 0) return;
    const juce::ScopedLock sl(chainLock);
    if (slots.isEmpty()) return;
    setPrepared(0.0, 0);
    for (auto* s : slots)
    {
        if (s == nullptr || s->plugin == nullptr) continue;
        PluginGuard::call([&] { s->plugin->setNonRealtime(offline); });   // prepareToPlay より前に設定する (契約)
        prepareSlot(s, sampleRate, blockSize);
    }
    setPrepared(sampleRate, blockSize);
}

void PluginChain::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
                               juce::AudioPlayHead* playHead)
{
    UTAWAVE_RACE_POINT("chain.process");
    const juce::ScopedLock sl(chainLock);
    // 呼ぶ側が印を見てからここへ来るまでの間に、片付けられていることがある。ロックの中でもう一度見る
    if (slots.isEmpty() || getPrepared().first <= 0.0) return;
    lastProcessed = juce::Time::getMillisecondCounter();

    for (auto* s : slots)
    {
        if (s == nullptr || ! s->usable() || s->bypassed) continue;

        // 再生位置情報を供給する。setPlayHead はポインタ代入のみ (audio thread から安全)。
        // 毎ブロック設定するのは再生中にプラグインが追加されても確実に行き渡らせるため。
        s->plugin->setPlayHead(playHead);

        // 2ch より多く要るもの (出力の多い音源など) には専用の広いバッファを渡し、先頭の 2ch だけを戻す
        const int n = buffer.getNumSamples();
        auto* io = &buffer;
        if (const int needed = channelsNeeded(*s->plugin); needed > buffer.getNumChannels())
        {
            io = &s->wide;
            io->setSize(needed, n, false, false, true);   // 準備の時に確保してあるので、ここでは確保しない
            for (int ch = 0; ch < needed; ++ch)
                if (ch < buffer.getNumChannels()) io->copyFrom(ch, 0, buffer, ch, 0, n);
                else                              io->clear(ch, 0, n);
        }
        const auto knobs = knobChanges.load();
        processingThread = juce::Thread::getCurrentThreadId();
        const bool ok = PluginGuard::call([&] { s->plugin->processBlock(*io, midi); });
        processingThread = nullptr;
        s->seenKnobs = knobs;
        if (! ok)
        {
            // 途中まで書かれた音は使わない。次のブロックからは、このプラグインを飛ばす
            buffer.clear();
            setTrouble(*s, Slot::Trouble::process);
            continue;
        }
        if (io != &buffer)
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) buffer.copyFrom(ch, 0, *io, ch, 0, n);

        // 出力ガード: プラグインが内部再構成中 (UI のモード切替等) に吐く未初期化バッファ由来の
        // 巨大値 / NaN / Inf を修復し、爆音の出力直行と後段の状態汚染を防ぐ。正常時は検出のみ。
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
