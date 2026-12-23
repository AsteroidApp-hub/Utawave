// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲を開いた後のプラグインの読み込みと、使えなかったプラグインの案内。
// VST3 を作るのはプラグインごとに数百 ms〜数秒かかるため、曲を開く時は pendingPluginRestores へ積むだけにし、
// 画面が出た後にメッセージスレッドで 1 つずつ作る。保存/書き出しの前には flushPendingPluginRestores() で
// 残りを作り終える (欠けたまま保存すると、そのプラグインが曲から消える)。内蔵エフェクトは開いた時点で復元済み

#include "MainComponent.h"
#include "CallLater.h"
#include "UI/Notice.h"
#include "Localisation.h"
#include "Project/ProjectPlugins.h"
#include "VST/PluginChain.h"

void MainComponent::applyPendingPluginRestore(const ProjectManager::DeferredPlugin& d)
{
    // 挿入先チェーンを解決。トラックが復元前に削除されていたら安全にスキップする
    // (d.track は生ポインタだが、参照せずポインタ一致だけを見るので dangling でも安全)
    PluginChain* chain = nullptr;
    if (d.track == nullptr)                 chain = &audioEngine.getMasterChain();
    else if (trackStillExists(d.track))     chain = &d.track->getPluginChain();
    if (chain == nullptr || d.xml == nullptr) return;

    // 保存データを先にスロットへ預け、作れたら置き換える。作れなければそのまま残る (保存時に書き戻す)。
    // プラグインは作成中に自分の案内画面 (認証など) を出すことがあり、その間も自動保存や曲の切り替えが動く。
    // 先に預けておけば、その途中で保存しても抜けない
    ++chainRestoreQuiet;   // 開いた直後の状態なので未保存の変更扱いにしない (対の減算は、枠の作り直しの後に届く)
    juce::Component::SafePointer<MainComponent> safe(this);
    const auto endQuiet = [safe] { juce::MessageManager::callAsync([safe] { if (safe != nullptr) --safe->chainRestoreQuiet; }); };
    // 復元を待つ間にそのスロットへ別のプラグインが来ていたら、置き換えずに次の空きへ入れる
    const int  slot       = chain->firstFreeSlotFrom(d.slotIndex);
    const auto generation = projectGeneration;
    chain->setMissingPlugin(slot, *d.xml);

    const double sr = audioEngine.getSampleRate() > 0 ? audioEngine.getSampleRate() : 48000.0;
    ++pluginsBeingMade;
    auto instance = ProjectPlugins::create(pluginManager, d.id, d.name, d.stateB64, sr, 512);
    if (safe == nullptr) return;
    --pluginsBeingMade;
    // 作っている間に、別の曲へ移った / トラックが消えた / その枠を使われた → 入れない
    const bool stillWanted = generation == projectGeneration && (d.track == nullptr || trackStillExists(d.track))
                             && chain->getMissingPlugin(slot) != nullptr;
    if (stillWanted && instance != nullptr)
    {
        chain->put(slot, { std::move(instance), d.bypassed, d.stateB64 });
    }
    else if (stillWanted)
        missingPluginsAtLoad.push_back({ d.track != nullptr ? d.track->getName() : juce::String(), d.name });
    endQuiet();
}

// 次の 1 つを作る。作っている間に別の曲へ移ったら false
bool MainComponent::restoreNextPlugin()
{
    const auto generation = projectGeneration;
    const juce::Component::SafePointer<MainComponent> safe(this);
    const auto next = std::move(pendingPluginRestores.front());   // 先に取り出す (作っている間にもう一度ここへ来ても二重に作らない)
    pendingPluginRestores.erase(pendingPluginRestores.begin());
    applyPendingPluginRestore(next);
    return safe != nullptr && generation == projectGeneration;
}

void MainComponent::finishPluginRestores()
{
    statusBar.setMessage(tr(u8"プラグインの読み込みが完了しました"), 3000);
    audioEngine.invalidatePlayback();   // 遅れの補正を、読み込んだプラグインで作り直す
    showMissingPluginsIfAny();
}

// 少し待ってから次を作る (描画や操作に息継ぎさせる)
void MainComponent::schedulePluginRestore(int delayMs)
{
    // 進み具合の文は次の更新で上書きする。重いプラグインを作っている間も消えないよう長めに出す
    const int done = pendingPluginRestoreTotal - (int) pendingPluginRestores.size();
    statusBar.setMessage(tr(u8"プラグインを読み込み中… ") + juce::String(done) + "/" + juce::String(pendingPluginRestoreTotal), 10000);
    callLater(delayMs, [safe = juce::Component::SafePointer<MainComponent>(this), generation = projectGeneration]
    {
        // 空 = 保存などで先に作り終えた
        if (safe == nullptr || generation != safe->projectGeneration || safe->pendingPluginRestores.empty() || ! safe->restoreNextPlugin()) return;
        if (safe->pendingPluginRestores.empty()) safe->finishPluginRestores();
        else                                     safe->schedulePluginRestore(15);
    });
}

void MainComponent::startPendingPluginRestores()
{
    pendingPluginRestoreTotal = (int) pendingPluginRestores.size();
    if (pendingPluginRestoreTotal == 0) showMissingPluginsIfAny();
    else                                schedulePluginRestore(100);   // 最初の描画より先に重い処理を始めない
}

void MainComponent::flushPendingPluginRestores()
{
    if (pendingPluginRestores.empty()) return;
    while (! pendingPluginRestores.empty())
        if (! restoreNextPlugin()) return;
    finishPluginRestores();
}

void MainComponent::showMissingPluginsIfAny()
{
    if (missingPluginsAtLoad.empty() || pluginsBeingMade > 0) return;   // 作っている途中なら、それが終わった時にまとめて 1 回
    juce::StringArray names;
    for (auto& [owner, name] : std::exchange(missingPluginsAtLoad, {}))
        names.add((owner.isEmpty() ? tr(u8"マスター") : owner) + ": " + name);
    Notice::warn(tr(u8"読み込めなかったプラグイン"),
        tr(u8"以下のプラグインを読み込めませんでした (インストールされていない・認証が切れている等)。\n"
        u8"この間は音に掛かりませんが、設定はプロジェクトに残しています。"
        u8"プラグインを使える状態にしてから開き直すと元に戻ります。\n\n")
        + Notice::list(names));   // 待たずに戻る (保存の途中からも呼ばれる)
}

// エラーを起こしたプラグインを利用者に知らせる (timerCallback から。どのスレッドで起きても、ここで拾う)
void MainComponent::reportPluginTroubles()
{
    const int changes = PluginGuard::changes.load(std::memory_order_acquire);
    // 書き出し中 (書き出しスレッドがプラグインを使っている) と曲を開いている途中は、終わってからまとめて
    if (changes == seenPluginTroubles || isModalTaskBusy() || isRecording || pluginsBeingMade > 0 || ! pendingPluginRestores.empty()) return;
    seenPluginTroubles = changes;

    juce::StringArray audio, state;
    bool changed = false;
    const auto look = [&](PluginChain& chain, const juce::String& owner)
    {
        const auto f = chain.takeFailures();
        for (auto& n : f.audio) audio.add(owner + ": " + n);
        for (auto& n : f.state) state.add(owner + ": " + n);
        if (! f.changed) return;
        changed = true;
        // 枠の表示を直す。プラグイン側の都合なので、未保存の変更には数えない
        ++chainRestoreQuiet;
        if (chain.onChainChanged) chain.onChainChanged();
        juce::Component::SafePointer<MainComponent> safe(this);
        juce::MessageManager::callAsync([safe] { if (safe != nullptr) --safe->chainRestoreQuiet; });
    };
    look(audioEngine.getMasterChain(), tr(u8"マスター"));
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
        if (auto* t = trackManager.getTrack(i)) look(t->getPluginChain(), t->getName());
    const auto ara = araHost.takeFailedPlugins();
    if (changed) audioEngine.invalidatePlayback();   // 止めた分の遅れを除いて、遅れの補正を作り直す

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
    if (parts.isEmpty()) return;
    Notice::warn(tr(u8"プラグインでエラーが起きました"), parts.joinIntoString("\n\n"));
}
