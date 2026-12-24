// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "InsertEditor.h"
#include "../Audio/AudioEngine.h"
#include "../Localisation.h"
#include "../Project/ProjectPlugins.h"
#include "../Tracks/TrackManager.h"
#include "../VST/PluginManager.h"

using namespace EditActions;

// ── どの INS か ─────────────────────────────────────────────────────

InsertEditor::Chain InsertEditor::chainOf(Track* track)
{
    return [this, track]() -> PluginChain*
    {
        if (track == nullptr) return &engine.getMasterChain();
        return tracks.indexOf(track) >= 0 ? &track->getPluginChain() : nullptr;
    };
}

InsertEditor::Chain InsertEditor::chainAt(int trackIndex)
{
    auto* track = tracks.getTrack(trackIndex);
    if (trackIndex >= 0 && track == nullptr) return [] { return (PluginChain*) nullptr; };
    return chainOf(track);
}

// ── 編集 ────────────────────────────────────────────────────────────

void InsertEditor::perform(juce::UndoableAction* action)
{
    undo.beginNewTransaction();
    undo.perform(action);
}

InsertEditor::Instance InsertEditor::create(const juce::PluginDescription& description, juce::String& error, const juce::MemoryBlock* state)
{
    return plugins.createInstance(description, engine.getSampleRate() > 0 ? engine.getSampleRate() : 48000.0, 512, error, state);
}

void InsertEditor::place(const Chain& chain, int slot, Instance plugin, bool bypassed)
{
    perform(new PluginSlotAction(chain, slot, std::move(plugin), onEdited, onLeaving, bypassed));
}

void InsertEditor::remove(const Chain& chain, int slot)
{
    if (auto* c = chain(); c != nullptr && (c->getPlugin(slot) != nullptr || c->getMissingPlugin(slot) != nullptr))
        place(chain, slot, nullptr);
}

void InsertEditor::swap(const Chain& chain, int a, int b)
{
    finishLoading();
    if (chain() != nullptr) perform(new PluginSwapAction(chain, a, b, onEdited));
}

void InsertEditor::toggleBypass(const Chain& chain, int slot)
{
    if (chain() == nullptr) return;
    const bool before = chain()->isBypassed(slot);
    perform(new PluginBypassAction(chain, slot, before, ! before, [this]
    {
        onEdited();
        engine.invalidatePlayback();   // 遅れのあるプラグインなら、ほかのトラックとのそろえ方が変わる
    }));
}

void InsertEditor::move(const Chain& from, int fromSlot, const Chain& to, int toSlot)
{
    finishLoading();
    if (from() != nullptr && to() != nullptr && from()->getPlugin(fromSlot) != nullptr)
        perform(new PluginMoveAction(from, fromSlot, to, toSlot, onEdited, onLeaving));
}

juce::String InsertEditor::copy(const Chain& from, int fromSlot, const Chain& to, int toSlot)
{
    finishLoading();
    auto* plugin = from() != nullptr && to() != nullptr ? from()->getPlugin(fromSlot) : nullptr;
    if (plugin == nullptr) return {};
    juce::MemoryBlock state;
    state.fromBase64Encoding(from()->readState(fromSlot));
    juce::String error;
    auto made = create(plugin->getPluginDescription(), error, &state);
    if (made == nullptr) return error.isNotEmpty() ? error : tr(u8"エフェクトを複製できませんでした");
    place(to, toSlot, std::move(made), from()->isBypassed(fromSlot));
    return {};
}

void InsertEditor::copyAll(PluginChain& from, PluginChain& to)
{
    for (int slot = 0; slot < from.getNumPlugins(); ++slot)
    {
        auto* plugin = from.getPlugin(slot);
        if (plugin == nullptr) continue;
        const auto saved = from.readState(slot);
        juce::MemoryBlock state;
        state.fromBase64Encoding(saved);
        juce::String error;
        if (auto made = create(plugin->getPluginDescription(), error, &state))
            to.put(slot, { std::move(made), from.isBypassed(slot), saved });
        else if (auto xml = ProjectPlugins::toXml(from, slot))
            to.setMissingPlugin(slot, *xml);   // 作れなければ設定だけ引き継ぐ (枠に ⚠ が付く)。黙って消さない
    }
    to.copyMissingPluginsFrom(from);
}
