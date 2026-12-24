// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PluginRestorer.h"
#include "ProjectPlugins.h"
#include "../Audio/AudioEngine.h"
#include "../CallLater.h"
#include "../Localisation.h"
#include "../UI/Notice.h"
#include "../VST/PluginChain.h"

// ── 曲を開く時 ──────────────────────────────────────────────────────

void PluginRestorer::forgetAll()
{
    ++generation;
    waiting.clear();
}

void PluginRestorer::fillIn(ProjectManager::State& state)
{
    missing.clear();
    state.missingPlugins  = &missing;
    state.deferredPlugins = &waiting;
    if (engine.getSampleRate() > 0) state.pluginSampleRate = engine.getSampleRate();
}

void PluginRestorer::start()
{
    total = (int) waiting.size();
    if (total == 0) showMissing();
    else            makeNextLater(100);   // 最初の描画より先に重い処理を始めない
}

void PluginRestorer::finishNow()
{
    if (waiting.empty()) return;
    while (! waiting.empty())
        if (! makeNext()) return;
    finished();
}

// ── 1 つずつ作る ────────────────────────────────────────────────────

// d.track は消えていることがあるので、まだ並びにあるか (番地が同じか) だけを見る
PluginChain* PluginRestorer::chainFor(const Waiting& d) const
{
    if (d.track == nullptr) return &engine.getMasterChain();
    return tracks.indexOf(d.track) >= 0 ? &d.track->getPluginChain() : nullptr;
}

// 枠の作り直しは後から届くので、それが済むまで
void PluginRestorer::keepQuietUntilRebuilt()
{
    juce::MessageManager::callAsync([safe = juce::WeakReference<PluginRestorer>(this)] { if (safe != nullptr) --safe->quiet; });
}

void PluginRestorer::make(const Waiting& d)
{
    auto* chain = chainFor(d);
    if (chain == nullptr || d.xml == nullptr) return;

    // 保存データを先に枠へ預け、作れたら置き換える。作れなければそのまま残る (保存する時に書き戻す)。
    // プラグインは作っている間に自分の案内画面 (認証など) を出すことがあり、その間も自動保存や曲の切り替えが動く。
    // 先に預けておけば、その途中で保存しても抜けない
    ++quiet;
    const juce::WeakReference<PluginRestorer> safe(this);
    // 待っている間にその枠へ別のプラグインが来ていたら、置き換えずに次の空きへ入れる
    const int  slot    = chain->firstFreeSlotFrom(d.slotIndex);
    const auto started = generation;
    chain->setMissingPlugin(slot, *d.xml);

    ++making;
    auto plugin = ProjectPlugins::create(plugins, d.id, d.name, d.stateB64, engine.getSampleRate() > 0 ? engine.getSampleRate() : 48000.0, 512);
    if (safe == nullptr) return;
    --making;
    // 作っている間に、別の曲へ移った / トラックが消えた / その枠を使われた → 入れない
    const bool wanted = started == generation && chainFor(d) != nullptr && chain->getMissingPlugin(slot) != nullptr;
    if (wanted && plugin != nullptr) chain->put(slot, { std::move(plugin), d.bypassed, d.stateB64 });
    else if (wanted)                 missing.push_back({ d.track != nullptr ? d.track->getName() : juce::String(), d.name });
    keepQuietUntilRebuilt();
}

bool PluginRestorer::makeNext()
{
    const auto started = generation;
    const juce::WeakReference<PluginRestorer> safe(this);
    const auto next = std::move(waiting.front());   // 先に取り出す (作っている間にもう一度ここへ来ても、二重に作らない)
    waiting.erase(waiting.begin());
    make(next);
    return safe != nullptr && started == generation;
}

// 少し待ってから次を作る (描画や操作に息継ぎさせる)
void PluginRestorer::makeNextLater(int delayMs)
{
    // 進み具合の文は次の更新で上書きする。重いプラグインを作っている間も消えないよう長めに出す
    if (onStatus) onStatus(tr(u8"プラグインを読み込み中… ") + juce::String(total - (int) waiting.size()) + "/" + juce::String(total), 10000);
    callLater(delayMs, [safe = juce::WeakReference<PluginRestorer>(this), started = generation]
    {
        // 空 = 保存などで先に作り終えた
        if (safe == nullptr || started != safe->generation || safe->waiting.empty() || ! safe->makeNext()) return;
        if (safe->waiting.empty()) safe->finished();
        else                       safe->makeNextLater(15);
    });
}

void PluginRestorer::finished()
{
    if (onStatus)   onStatus(tr(u8"プラグインの読み込みが完了しました"), 3000);
    if (onFinished) onFinished();
    showMissing();
}

// ── 案内 ────────────────────────────────────────────────────────────

void PluginRestorer::showMissing()
{
    if (missing.empty() || making > 0) return;   // 作っている途中なら、それが終わった時にまとめて 1 回
    juce::StringArray names;
    for (auto& [owner, name] : std::exchange(missing, {}))
        names.add((owner.isEmpty() ? tr(u8"マスター") : owner) + ": " + name);
    Notice::warn(tr(u8"読み込めなかったプラグイン"),
        tr(u8"以下のプラグインを読み込めませんでした (インストールされていない・認証が切れている等)。\n"
        u8"この間は音に掛かりませんが、設定はプロジェクトに残しています。"
        u8"プラグインを使える状態にしてから開き直すと元に戻ります。\n\n")
        + Notice::list(names));   // 待たずに戻る (保存の途中からも呼ばれる)
}

bool PluginRestorer::reportTroubles(const std::function<juce::StringArray()>& araFailures)
{
    const int changes = PluginGuard::changes.load(std::memory_order_acquire);
    if (changes == seenTroubles || making > 0 || ! waiting.empty()) return false;   // 曲を開いている途中なら、終わってから
    seenTroubles = changes;

    juce::StringArray audio, state;
    bool stopped = false;
    const auto look = [&](PluginChain& chain, const juce::String& owner)
    {
        const auto f = chain.takeFailures();
        for (auto& n : f.audio) audio.add(owner + ": " + n);
        for (auto& n : f.state) state.add(owner + ": " + n);
        if (! f.changed) return;
        stopped = true;
        // 枠の表示を直す。プラグイン側の都合なので、未保存の変更には数えない
        ++quiet;
        if (chain.onChainChanged) chain.onChainChanged();
        keepQuietUntilRebuilt();
    };
    look(engine.getMasterChain(), tr(u8"マスター"));
    for (auto* t : tracks.getTracks()) look(t->getPluginChain(), t->getName());
    const auto ara = araFailures();

    juce::StringArray parts;
    const auto add = [&](const juce::String& text, const juce::StringArray& names)
    {
        if (! names.isEmpty()) parts.add(text + "\n" + Notice::list(names));
    };
    add(tr(u8"音の処理中にエラーを起こしたため、次のプラグインを止めました。止めている間は音に掛かりませんが、設定は残しています。"
           u8"バイパスを入れて切るか、曲を開き直すと、もう一度試します。書き出し中だった場合は、書き出し直してください。"), audio);
    add(tr(u8"次のプラグインは、今の設定を受け取れませんでした。曲のファイルには、最後に受け取れた設定を入れています。"), state);
    add(tr(u8"次の ARA プラグインは、音の処理中にエラーを起こしたため止めました。このプラグインで編集した波形は鳴りません。"
           u8"曲を保存してから開き直してください。"), ara);
    if (! parts.isEmpty()) Notice::warn(tr(u8"プラグインでエラーが起きました"), parts.joinIntoString("\n\n"));
    return stopped;
}
