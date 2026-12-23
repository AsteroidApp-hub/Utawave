// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// INS のプラグインの追加 / 削除 / 入れ替え / 移動 / バイパス (すべて Undo できる) と、プラグインの画面。
// トラックは番号で受け取り、-1 はマスターを指す

#include "MainComponent.h"
#include "Audio/builtin/BuiltInFactory.h"
#include "Edit/PluginActions.h"
#include "UI/PluginManagerDialog.h"

using namespace EditActions;

// ── どの INS か ─────────────────────────────────────────────────────

// Undo の履歴が使う。トラックは消えていることがあるので、使う時に探し直す (無ければ nullptr)
std::function<PluginChain*()> MainComponent::makeChainResolver(Track* track)
{
    return [this, track]() -> PluginChain*
    {
        if (track == nullptr) return &audioEngine.getMasterChain();
        return trackStillExists(track) ? &track->getPluginChain() : nullptr;
    };
}

// その番号のトラックが無ければ nullptr を返すものになる
std::function<PluginChain*()> MainComponent::chainResolverAt(int trackIdx)
{
    auto* track = trackManager.getTrack(trackIdx);
    if (trackIdx >= 0 && track == nullptr) return [] { return (PluginChain*) nullptr; };
    return makeChainResolver(track);
}

void MainComponent::performPluginEdit(juce::UndoableAction* action)
{
    undoManager.beginNewTransaction();
    undoManager.perform(action);
}

// ── 追加 ────────────────────────────────────────────────────────────

std::unique_ptr<juce::AudioPluginInstance> MainComponent::createPlugin(const juce::PluginDescription& description, juce::String& error,
                                                                       const juce::MemoryBlock* state)
{
    const double sampleRate = audioEngine.getSampleRate() > 0 ? audioEngine.getSampleRate() : 48000.0;
    return pluginManager.createInstance(description, sampleRate, 512, error, state);
}

// slot が負なら末尾へ。すでに何かあれば置き換える。instance = nullptr は取り除く
void MainComponent::placePlugin(const ChainResolver& chain, int slot, std::unique_ptr<juce::AudioPluginInstance> instance, bool bypassed)
{
    performPluginEdit(new PluginSlotAction(chain, slot, std::move(instance), [this] { markProjectDirty(); },
                                           [this](juce::AudioPluginInstance* p) { closePluginEditorFor(p); }, bypassed));
}

void MainComponent::choosePluginFor(int trackIdx, int slot)
{
    const auto chain = chainResolverAt(trackIdx);
    if (chain() == nullptr) return;
    flushPendingPluginRestores();   // まだ読み込んでいないプラグインの枠を、空きと見なさない
    // メニューの番号は一覧の並びで決まる。開いている間に検索が進んでも違うものを挿さないよう、一覧を控える
    const auto known = pluginManager.getKnownPluginListRW().getTypes();

    juce::PopupMenu menu, builtIn;
    BuiltInFactory::appendMenu(builtIn);
    menu.addSubMenu("Utawave", builtIn);
    menu.addSeparator();
    juce::KnownPluginList::addToMenu(menu, known, juce::KnownPluginList::sortByManufacturer);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<MainComponent>(this), chain, slot, known](int chosen)
    {
        if (chosen <= 0 || safe == nullptr) return;
        auto instance = BuiltInFactory::createFromMenuId(chosen);
        if (instance == nullptr)
        {
            const int index = juce::KnownPluginList::getIndexChosenByMenu(known, chosen);
            if (index < 0) return;
            juce::String error;
            instance = safe->createPlugin(known[index], error);
            if (instance == nullptr) { Notice::warn(tr(u8"プラグインの読込に失敗"), error); return; }
        }
        auto* target = chain();   // メニューを開いている間に、トラックが消えていることがある
        if (target == nullptr) return;
        auto& plugin = *instance;
        safe->placePlugin(chain, slot >= 0 ? slot : target->getNumPlugins(), std::move(instance));
        safe->openPluginWindow(plugin);
    });
}

// ── 取り除く / 入れ替える / 移す ────────────────────────────────────

void MainComponent::removePlugin(int trackIdx, int slot)
{
    const auto chain = chainResolverAt(trackIdx);
    if (auto* c = chain(); c != nullptr && (c->getPlugin(slot) != nullptr || c->getMissingPlugin(slot) != nullptr))
        placePlugin(chain, slot, nullptr);
}

void MainComponent::swapPlugins(int trackIdx, int a, int b)
{
    flushPendingPluginRestores();
    const auto chain = chainResolverAt(trackIdx);
    if (chain() != nullptr) performPluginEdit(new PluginSwapAction(chain, a, b, [this] { markProjectDirty(); }));
}

void MainComponent::togglePluginBypassUndoable(int trackIdx, int slot)
{
    const auto chain = chainResolverAt(trackIdx);
    if (chain() == nullptr) return;
    const bool before = chain()->isBypassed(slot);
    performPluginEdit(new PluginBypassAction(chain, slot, before, !before, [this]
    {
        markProjectDirty();
        audioEngine.invalidatePlayback();   // 遅れのあるプラグインなら、ほかのトラックとのそろえ方が変わる
    }));
}

// 別のトラックへドラッグした時。copy なら、同じものを作って設定を読ませる
void MainComponent::handlePluginDropAcrossTracks(int srcTrack, int srcSlot, int dstTrack, int dstSlot, bool copy)
{
    flushPendingPluginRestores();
    const auto from = chainResolverAt(srcTrack), to = chainResolverAt(dstTrack);
    if (from() == nullptr || to() == nullptr) return;
    auto* plugin = from()->getPlugin(srcSlot);
    if (plugin == nullptr) return;

    if (!copy)
    {
        performPluginEdit(new PluginMoveAction(from, srcSlot, to, dstSlot, [this] { markProjectDirty(); },
                                               [this](juce::AudioPluginInstance* p) { closePluginEditorFor(p); }));
        return;
    }
    juce::MemoryBlock state;
    state.fromBase64Encoding(from()->readState(srcSlot));
    juce::String error;
    auto made = createPlugin(plugin->getPluginDescription(), error, &state);
    if (made == nullptr)
    {
        Notice::warn(tr(u8"プラグインのコピーに失敗"), error.isNotEmpty() ? error : tr(u8"エフェクトを複製できませんでした"));
        return;
    }
    placePlugin(to, dstSlot, std::move(made), from()->isBypassed(srcSlot));
}

// ── プラグインの画面 ────────────────────────────────────────────────

void MainComponent::openPluginEditor(int trackIdx, int slot)
{
    if (auto* chain = chainResolverAt(trackIdx)())
        if (auto* plugin = chain->getPlugin(slot)) openPluginWindow(*plugin);
}

// すでに開いていれば手前に出す。開けなければ案内を出して nullptr
PluginEditorWindow* MainComponent::openPluginWindow(juce::AudioPluginInstance& plugin)
{
    for (auto* w : pluginEditorWindows)
        if (w->getPlugin() == &plugin) { w->toFront(true); return w; }

    // 画面を作る時や表示した時に、例外を投げるプラグインがある。受け止めないとアプリごと終わる
    PluginEditorWindow* window = nullptr;
    try
    {
        window = pluginEditorWindows.add(new PluginEditorWindow(plugin));
        window->onClose = [this, window] { pluginEditorWindows.removeObject(window); };
        window->setVisible(true);
    }
    catch (...)
    {
        pluginEditorWindows.removeObject(window);
        warnAboutPluginWindow(plugin);
        return nullptr;
    }

    // プラグインの画面のどこを押した後でも、Space などが効くようにする
    auto* keys = commandManager.getKeyMappings();
    window->addKeyListener(keys);
    std::function<void(juce::Component&)> listen = [&](juce::Component& c)
    {
        c.addKeyListener(keys);
        for (auto* child : c.getChildren()) listen(*child);
    };
    if (auto* content = window->getContentComponent())
    {
        content->setWantsKeyboardFocus(true);
        listen(*content);
    }
    return window;
}

void MainComponent::warnAboutPluginWindow(const juce::AudioPluginInstance& plugin)
{
    const auto description = plugin.getPluginDescription();
    auto name = description.name.isNotEmpty() ? description.name : plugin.getName();
    if (description.manufacturerName.isNotEmpty()) name << " (" << description.manufacturerName << ")";
    Notice::warn(tr(u8"プラグインの画面を開けませんでした"),
        tr(u8"「%1」の画面を開く途中で、プラグイン内部でエラーが発生しました。\n"
           u8"アプリが終了しないように画面を開く処理を中止しました。\n\n"
           u8"このプラグインの音の処理はそのまま有効です (Utawave の他の機能もそのまま使えます)。\n\n"
           u8"解決しない場合は次をお試しください:\n"
           u8"・プラグインをメーカーの最新版に更新する\n"
           u8"・同じ症状をプラグインのメーカーに問い合わせる").replace("%1", name));
}

void MainComponent::closePluginEditorFor(juce::AudioPluginInstance* plugin)
{
    for (int i = pluginEditorWindows.size(); --i >= 0;)
        if (pluginEditorWindows[i]->getPlugin() == plugin) pluginEditorWindows.remove(i);
}

bool MainComponent::isPluginEditorWindowActive() const
{
    auto* active = juce::TopLevelWindow::getActiveTopLevelWindow();
    return active != nullptr && std::any_of(pluginEditorWindows.begin(), pluginEditorWindows.end(), [=](auto* w) { return w == active; });
}

void MainComponent::showPluginManager()
{
    auto* dlg = new PluginManagerDialog(pluginManager);
    dlg->setSize(800, 540);

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(dlg);
    opts.dialogTitle                  = tr(u8"プラグイン管理");
    opts.dialogBackgroundColour       = juce::Colour(0xff181a1e);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar            = true;
    opts.resizable                    = true;
    pluginManagerWindow = opts.launchAsync();
}

// ── Melodyne など (ARA) ─────────────────────────────────────────────

// 再生役が付いたり外れたりした後。止まっていてもすぐ作り直す (止まっている間も、プラグインへ位置を伝えるため)
void MainComponent::onAraRenderersChanged()
{
    audioEngine.invalidatePlayback();
    if (!isPlaying && !isRecording) audioEngine.preparePlayback(trackManager);
}

void MainComponent::syncAraNow()
{
    if (araHost.sync(appSettings, audioEngine.getSampleRate(), audioEngine.getBufferSize())) onAraRenderersChanged();
}

// 前に閉じた時の位置と大きさで開く (どのトラックでも共通)
void MainComponent::openAraEditor(Track* track, AudioClip* clip)
{
    syncAraNow();   // 適用した直後は、まだ用意されていないことがある
    auto* plugin = araHost.getEditorInstance(track);
    if (plugin == nullptr) return;
    closePluginEditorFor(plugin);
    if (auto* window = openPluginWindow(*plugin))
    {
        window->placeAt(appPrefs.araEditorWindowState);
        window->onWillDestroy = [this](PluginEditorWindow& closing)
        {
            appPrefs.araEditorWindowState = closing.getWindowStateAsString();
            appPrefs.save();
        };
    }
    araHost.selectForEditor(track, clip);
}
