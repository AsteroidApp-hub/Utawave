// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 1 クリップの音 (修正済み) を WAV に書く。そのクリップだけを受け持つ使い捨てのプラグインで描くので、
// 隣のクリップの音が混ざらず、再生中のプラグインにも触れない

#include "AraDocument.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "../Audio/SoundFileWriter.h"
#include "../Localisation.h"
#include "../Tracks/AudioClip.h"

namespace
{
// 「再生中・この位置」とだけ答える (ARA は、再生の位置で何を鳴らすかを決める)
class RenderPosition final : public juce::AudioPlayHead
{
public:
    explicit RenderPosition(double sr) : sampleRate(sr) {}
    juce::int64 sample { 0 };

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setTimeInSamples(sample);
        p.setTimeInSeconds((double) sample / sampleRate);
        p.setIsPlaying(true);
        return p;
    }

private:
    const double sampleRate;
};

enum class Outcome { done, pluginFailed, writeFailed };

// 準備のできたプラグインから、曲の from サンプル目から total サンプルぶんを書く
Outcome renderTo(SoundFileWriter& out, int outChannels, juce::AudioPluginInstance& plugin, double sampleRate, int blockSize,
                 juce::int64 from, juce::int64 total)
{
    const int latency  = juce::jmax(0, plugin.getLatencySamples());
    const int channels = juce::jmax(2, plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels());
    RenderPosition position(sampleRate);
    plugin.setPlayHead(&position);
    const juce::ScopeGuard forget { [&] { plugin.setPlayHead(nullptr); } };

    juce::AudioBuffer<float> buffer(channels, blockSize);
    juce::MidiBuffer noMidi;
    for (juce::int64 done = -latency; done < total;)   // 遅れの分だけ前から描いて、頭を揃える
    {
        const int n = (int) juce::jmin<juce::int64>(blockSize, total - done);
        juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), channels, n);
        block.clear();
        position.sample = from + done;
        if (! PluginGuard::call([&] { plugin.processBlock(block, noMidi); })) return Outcome::pluginFailed;

        const int skip = (int) juce::jlimit<juce::int64>(0, n, -done);
        for (int ch = 0; ch < outChannels; ++ch) PluginGuard::repair(block.getWritePointer(ch), n);
        if (skip < n && ! out.write(juce::AudioBuffer<float>(block.getArrayOfWritePointers(), outChannels, skip, n - skip)))
            return Outcome::writeFailed;
        done += n;
    }
    return out.finish() ? Outcome::done : Outcome::writeFailed;
}
}

bool AraDocument::hasClip(Track* t, AudioClip* c) const
{
    const auto it = tracks.find(t);
    return it != tracks.end() && it->second->regions.count(c) != 0;
}

bool AraDocument::isAnalysisPending(Track* t, AudioClip* c)
{
    controller().notifyModelUpdates();
    return isAnalysing(*tracks.at(t)->regions.at(c)->mod->source);
}

bool AraDocument::render(Track* t, AudioClip* c, juce::AudioPluginInstance& plugin, const juce::File& file,
                         double sampleRate, int blockSize, juce::String& error)
{
    auto& region = *tracks.at(t)->regions.at(c);

    // 1 つ目はこちらが扱える役割のすべて (ARA の決まり)、2 つ目がこのプラグインに頼む役割
    const auto known = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
    auto ext = dc->bindDocumentToPluginInstance(plugin, known, ARA::kARAPlaybackRendererRole);
    if (! ext.isValid())
    {
        error = tr(u8"ARA の初期化に失敗しました: ") + desc.name;
        return false;
    }
    auto player = ext.getPlaybackRendererInterface();
    { const juce::ARAEditGuard g(controller()); player.add(*region.region); }

    auto outcome = Outcome::pluginFailed;
    if (PluginGuard::call([&]
        {
            plugin.setNonRealtime(true);
            plugin.setRateAndBufferSizeDetails(sampleRate, blockSize);
            plugin.prepareToPlay(sampleRate, blockSize);
        }))
    {
        const int  channels = region.mod->source->channels == 1 ? 1 : 2;
        const auto samples  = [&](double secs) { return (juce::int64) std::llround(secs * sampleRate); };
        file.getParentDirectory().createDirectory();
        SoundFileWriter out(file, { sampleRate, channels });
        outcome = ! out.isOpen() || samples(c->getDuration()) <= 0
                    ? Outcome::writeFailed
                    : renderTo(out, channels, plugin, sampleRate, blockSize, samples(c->getStartPosition()), samples(c->getDuration()));
    }
    PluginGuard::call([&] { plugin.releaseResources(); });
    { const juce::ARAEditGuard g(controller()); player.remove(*region.region); }

    if (outcome == Outcome::pluginFailed)
        error = tr(u8"プラグイン内部でエラーが発生しました") + ": " + desc.name;
    else if (outcome == Outcome::writeFailed)
        error = tr(u8"音声ファイルを書き出せませんでした。ディスクの空き容量を確認してください。");
    return outcome == Outcome::done;
}
#endif
