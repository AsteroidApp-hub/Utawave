// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 本物の VST3 プラグインで、つまみの値が設定の保存と読み込みで残るかを見る (手元だけ。CI では何もしない)。
//   UTAWAVE_REAL_PLUGIN_LIST=一覧の xml / UTAWAVE_REAL_PLUGIN=プラグインの名前
// 画面を通すテスト (Tests/Flow/RealPluginTests.cpp) はホームフォルダを差し替えるので、認証の要る
// プラグインは体験版の動きになる。こちらは普段の環境のまま、画面を出さずに読み込みと処理だけを行う

#include <JuceHeader.h>
#include "../Source/VST/PluginChain.h"

class RealPluginStateTests : public juce::UnitTest
{
public:
    RealPluginStateTests() : juce::UnitTest("Real plugin state", "Utawave") {}

    void runTest() override
    {
        beginTest("a knob is kept by save and load");
        const auto listFile = juce::SystemStats::getEnvironmentVariable("UTAWAVE_REAL_PLUGIN_LIST", {});
        const auto name     = juce::SystemStats::getEnvironmentVariable("UTAWAVE_REAL_PLUGIN", {});
        expect(true);
        if (listFile.isEmpty()) return;
        juce::KnownPluginList list;
        if (const auto xml = juce::parseXML(juce::File(listFile))) list.recreateFromXml(*xml);
        for (const auto& d : list.getTypes()) if (d.name == name) { use(d); return; }
        expect(false, "no such plugin");
    }

private:
    juce::AudioPluginFormatManager formats;
    std::unique_ptr<juce::AudioPluginInstance> make(const juce::PluginDescription& d)
    {
        if (formats.getNumFormats() == 0) juce::addDefaultFormatsToManager(formats);
        juce::String e;
        return formats.createPluginInstance(d, 48000.0, 512, e);
    }
    static void wait() { juce::MessageManager::getInstance()->runDispatchLoopUntil(150); }

    void use(const juce::PluginDescription& d)
    {
        auto first = make(d), second = make(d);
        if (first == nullptr || second == nullptr) { std::cout << "STATE|" << d.name << "|not created" << std::endl; return; }
        PluginChain a, b;
        a.prepareToPlay(48000.0, 512); b.prepareToPlay(48000.0, 512);
        a.insertPluginAt(0, std::move(first)); b.insertPluginAt(0, std::move(second));
        auto& p = *a.getPlugin(0); auto& q = *b.getPlugin(0);
        // 大きめの音を通した時の出力の大きさ。つまみの値がプラグインの中まで届いたかを音で見る
        auto level = [](PluginChain& c)
        {
            juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer m; juce::Random r(1); double sum = 0.0;
            for (int i = 0; i < 60; ++i)
            {
                for (int ch = 0; ch < 2; ++ch) for (int n = 0; n < 512; ++n) buf.setSample(ch, n, r.nextFloat() * 0.6f - 0.3f);
                c.processBlock(buf, m);
                if (i >= 30) sum += buf.getRMSLevel(0, 0, 512);
            }
            return sum / 30.0;
        };
        auto run = [](PluginChain& c) { juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer m; for (int i = 0; i < 8; ++i) { buf.clear(); c.processBlock(buf, m); } wait(); };
        run(a); run(b);

        juce::AudioProcessorParameter* k = nullptr;
        for (auto* x : p.getParameters())
            if (x->isAutomatable() && ! x->isBoolean() && ! x->getName(60).containsIgnoreCase("bypass") && ! x->getName(60).startsWith("MIDI CC")) { k = x; break; }
        if (k == nullptr) { std::cout << "STATE|" << d.name << "|no knob" << std::endl; return; }
        const int i = k->getParameterIndex();
        const bool big = k->getValue() > 0.5f, few = k->getNumSteps() < 5;
        const float start = k->getValue();
        const double soundStart = level(a);
        k->setValueNotifyingHost(big ? (few ? 0.0f : 0.25f) : (few ? 1.0f : 0.75f));
        const float set = k->getValue();

        auto reload = [&]
        {
            const auto state = a.readState(0);
            juce::MemoryBlock m; m.fromBase64Encoding(state);
            q.setStateInformation(m.getData(), (int) m.getSize());
            return q.getParameters()[i]->getValue();
        };
        const float unprocessed = reload();   // 音の処理を 1 度も通さずに保存した時
        run(a);
        const float processed = reload();
        run(b);
        const double soundSet = level(a), soundLoaded = level(b);
        juce::MemoryBlock ma, mb; p.getStateInformation(ma); q.getStateInformation(mb);
        std::cout << "STATE|" << d.name << "|" << k->getName(24) << "|start " << start << " set " << set << "|before processing " << unprocessed
                  << "|after processing " << processed << "|now " << k->getValue() << " / " << q.getParameters()[i]->getValue()
                  << "|" << "sound start " << soundStart << " set " << soundSet << " loaded " << soundLoaded << "|bytes " << ma.getSize() << (ma == mb ? " same" : " differ") << "|" << (std::abs(set - unprocessed) < 0.03f ? "ok" : "LOST") << " " << (std::abs(set - processed) < 0.03f ? "ok" : "LOST") << std::endl;
    }
};
static RealPluginStateTests realPluginStateTests;
