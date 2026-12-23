// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ProjectPlugins.h"
#include "ProjectXml.h"
#include "../VST/PluginChain.h"
#include "../VST/PluginManager.h"
#include "../Audio/builtin/BuiltInFactory.h"

namespace ProjectPlugins
{
namespace
{
    // slotIndex の無い旧ファイル用の位置: 読み込めなかったプラグインの位置も埋まっているとみなす
    // (後続のプラグインが同じ位置へ入って、預かったプラグインを消さないように)
    int endOf(const PluginChain& chain)
    {
        int n = chain.getNumPlugins();
        for (int slot : chain.getMissingPluginSlots()) n = juce::jmax(n, slot + 1);
        return n;
    }

    void restoreState(juce::AudioPluginInstance& plugin, const juce::String& base64)
    {
        juce::MemoryBlock mb;
        if (base64.isNotEmpty() && mb.fromBase64Encoding(base64) && mb.getSize() > 0)
            plugin.setStateInformation(mb.getData(), (int) mb.getSize());
    }
}

bool hasAny(const PluginChain& chain)
{
    return chain.getNumPlugins() > 0 || ! chain.getMissingPluginSlots().empty();
}

std::unique_ptr<juce::XmlElement> toXml(PluginChain& chain, int slot)
{
    auto* plugin = chain.getPlugin(slot);
    if (plugin == nullptr) return nullptr;
    const auto desc = plugin->getPluginDescription();
    auto e = std::make_unique<juce::XmlElement>("Plugin");
    e->setAttribute("slotIndex",    slot);
    e->setAttribute("id",           desc.createIdentifierString());
    e->setAttribute("name",         desc.name);
    e->setAttribute("manufacturer", desc.manufacturerName);
    e->setAttribute("format",       desc.pluginFormatName);
    e->setAttribute("bypassed",     chain.isBypassed(slot) ? 1 : 0);
    juce::MemoryBlock state;
    plugin->getStateInformation(state);
    if (state.getSize() > 0) e->setAttribute("state", state.toBase64Encoding());
    return e;
}

void save(juce::XmlElement& parent, PluginChain& chain)
{
    if (! hasAny(chain)) return;
    auto* list = parent.createNewChildElement("Plugins");

    for (int slot : chain.getMissingPluginSlots())
        if (auto* kept = chain.getMissingPlugin(slot))
        {
            auto* copy = new juce::XmlElement(*kept);
            copy->setAttribute("slotIndex", slot);
            list->addChildElement(copy);
        }

    for (int slot = 0; slot < chain.getNumPlugins(); ++slot)
        if (auto e = toXml(chain, slot)) list->addChildElement(e.release());
}

void load(const juce::XmlElement& parent, PluginChain& chain, Track* track, const ProjectManager::State& s)
{
    int deferredEnd = 0;   // 後で読み込む分が使う位置の終わり
    for (auto* e : ProjectXml::child(parent, "Plugins").getChildWithTagNameIterator("Plugin"))
    {
        const auto id = e->getStringAttribute("id"), name = e->getStringAttribute("name"), state = e->getStringAttribute("state");
        const bool bypassed = ProjectXml::flag(*e, "bypassed");
        // 範囲外 (負・巨大値) の位置は、欠落と同じく末尾に回す
        const int end = juce::jmax(endOf(chain), deferredEnd), wanted = e->getIntAttribute("slotIndex", end);
        const int slot = (wanted >= 0 && wanted < PluginChain::kMaxSlots) ? wanted : end;

        // 内蔵エフェクトは PluginManager が無くても (テスト等) 復元でき、一瞬なので後回しにもしない
        const bool builtIn = BuiltInFactory::isBuiltInFormat(e->getStringAttribute("format"));
        if (! builtIn && s.deferredPlugins != nullptr)
        {
            s.deferredPlugins->push_back({ track, id, name, state, slot, bypassed, std::make_shared<const juce::XmlElement>(*e) });
            deferredEnd = juce::jmax(deferredEnd, slot + 1);
            continue;
        }

        std::unique_ptr<juce::AudioPluginInstance> plugin;
        if (builtIn)
        {
            plugin = BuiltInFactory::createFromIdentifierString(id);   // 新しい版で増えたものは nullptr
            if (plugin != nullptr) restoreState(*plugin, state);
        }
        else if (s.pluginManager != nullptr)
            plugin = create(*s.pluginManager, id, name, state, s.pluginSampleRate, s.pluginBlockSize);

        if (plugin == nullptr)   // 保存データを預かる (保存時にそのまま書き戻す = 設定を失わない)
        {
            DBG("Plugin not available: " << id);
            juce::XmlElement kept(*e);
            kept.setAttribute("slotIndex", slot);
            chain.setMissingPlugin(slot, kept);
            if (s.missingPlugins != nullptr)
                s.missingPlugins->push_back({ track != nullptr ? track->getName() : juce::String(), e->getStringAttribute("name", id) });
            continue;
        }
        chain.insertPluginAt(slot, std::move(plugin));
        if (bypassed) chain.setBypassed(slot, true);
    }
}

std::unique_ptr<juce::AudioPluginInstance> create(PluginManager& plugins, const juce::String& id, const juce::String& name,
                                                  const juce::String& stateB64, double sampleRate, int blockSize)
{
    const auto known = plugins.getKnownPluginListRW().getTypes();
    const juce::PluginDescription* match = nullptr;
    for (const auto& d : known)
        if (d.createIdentifierString() == id) { match = &d; break; }
    if (match == nullptr)
        for (const auto& d : known)
            if (d.name == name) { match = &d; break; }
    if (match == nullptr) return nullptr;

    juce::MemoryBlock state;
    if (stateB64.isNotEmpty()) state.fromBase64Encoding(stateB64);
    juce::String error;
    auto plugin = plugins.createInstance(*match, sampleRate, blockSize, error, &state);
    if (plugin == nullptr) { DBG("Failed to load plugin: " << error); }
    return plugin;
}
}
