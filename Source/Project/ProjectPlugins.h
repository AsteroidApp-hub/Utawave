// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ProjectManager.h"

// 曲のファイル (.uta) のプラグインの部分 (トラックとマスターで共通)
namespace ProjectPlugins
{
    // 挿さっているものと、読み込めなくて預かっているものを <Plugins> として書く (1 つも無ければ書かない)
    bool hasAny(const PluginChain& chain);
    void save(juce::XmlElement& parent, PluginChain& chain);
    // 挿さっているもの 1 つ分の <Plugin> (空のスロットは nullptr)
    std::unique_ptr<juce::XmlElement> toXml(PluginChain& chain, int slot);

    // parent の <Plugins> を chain へ戻す。track = マスターなら nullptr。
    // VST3 は s.deferredPlugins があればそこへ積むだけにする。読み込めないものは chain に預ける
    void load(const juce::XmlElement& parent, PluginChain& chain, Track* track, const ProjectManager::State& s);

    // 一覧から探して (ID → 名前の順) 作り、保存されていた設定を戻す。無い / 作れない時は nullptr
    std::unique_ptr<juce::AudioPluginInstance> create(PluginManager& plugins, const juce::String& id, const juce::String& name,
                                                      const juce::String& stateB64, double sampleRate, int blockSize);
}
