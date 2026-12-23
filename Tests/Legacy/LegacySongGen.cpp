// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 過去の版で曲を保存させる道具 (今のビルドには含めない)。
// 使い方は Tests/Legacy/README.md。出力フォルダへ song.uta・contents.txt・sound.txt を書く。
//   LegacySongGen <出力フォルダ>   (LEGACY = 版の番号。v1.0.5 なら 10005)

#include "LegacySong.h"
#include <iostream>
#if LEGACY >= 300
 #include "../../Source/Audio/builtin/BuiltInFactory.h"
 #include "../../Source/Audio/builtin/BuiltInEQ.h"
 #include "../../Source/Audio/builtin/BuiltInCompressor.h"
 #include "../../Source/Audio/builtin/BuiltInReverb.h"
#endif

namespace
{
#if LEGACY >= 300
void insert(PluginChain& chain, int slot, const char* id, std::initializer_list<std::pair<int, float>> values)
{
    auto fx = BuiltInFactory::create(id);
    for (auto& [param, value] : values) fx->setP(param, value);
    chain.insertPluginAt(slot, std::unique_ptr<juce::AudioPluginInstance>(fx.release()));
}
#endif

void addNotes(MidiClip& c, std::initializer_list<std::tuple<int, double, double, int>> notes)
{
    auto& seq = c.getSequence();
    for (auto& [note, on, off, vel] : notes)
    {
        seq.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8) vel), on);
        seq.addEvent(juce::MidiMessage::noteOff(1, note), off);
    }
    seq.updateMatchedPairs();
}

void build(legacy::Song& s, const juce::File& audio)
{
    auto& c = s.settings;
    c.initialBpm = 128.0;            c.meterNumerator = 4;
    c.bpmChanges = { { 0.0, 128.0 }, { 1.7, 96.0 } };      // 拍の途中でテンポが変わる
    c.meterChanges = { { 0, 4, 4 }, { 1, 3, 4 } };
    c.snapMode = SnapMode::EighthT;  c.toolMode = ToolMode::Click;   c.useMarkerColors = false;
    c.zeroCrossingFade = true;       c.showClipGain = true;
    c.resampleOutputBits = 24;       c.projectBitDepth = 24;
    c.playheadFollowsSelection = true; c.returnToStartOnStop = false; c.zoomToMousePosition = false;
    c.countInBars = 2;               c.preRollSecs = 1.0;
    c.autoSaveIntervalMinutes = 15;  c.maxBackups = 50;
    c.vuReferenceLevel = -14.0f;     c.loudnessTargetLufs = -18.0f;
    c.autoNormalizeOnImport = false; c.stripImportedMetadata = false; c.exportPeakGuard = false;
   #if LEGACY >= 505
    c.lyrics = juce::String::fromUTF8(u8"一行目 <A & B>\n二行目\n").toStdString();
   #endif
    s.bpm = 128.0; s.loopStart = 0.5; s.loopEnd = 2.5; s.loop = false; s.head = 1.25; s.zoom = 173.0;
    s.markers = { { 0.5, juce::String::fromUTF8(u8"Aメロ"), juce::Colour(0xffffaa44) }, { 2.0, "Hook & <end>", juce::Colour(0xff44aaff) } };

    auto* oke = s.tm.addTrack("Oke", true);
    oke->setVolume(-6.0f); oke->setPan(0.25f); oke->setColour(juce::Colour(0xff336699));
    auto* o = oke->addClip(audio.getChildFile("oke.wav"), 0.0, 3.8);
    o->setFadeInSecs(0.3); o->setFadeOutSecs(0.8);

    // 声: クロスフェードした 2 つ (音量・GAIN の線・名前・色) + テイク 2 段
    auto* vo = s.tm.addTrack(juce::String::fromUTF8(u8"歌"), false);
    vo->setVolume(-2.0f); vo->setPan(-0.4f); vo->setReverbSend(0.4f); vo->setInputChannel(1);
    vo->setCustomHeight(140); vo->setRecArmed(true); vo->setInputMonitor(true);
    auto* a = vo->addClip(audio.getChildFile("vocal 1.wav"), 0.25, 1.25);
    a->setFadeInSecs(0.05); a->setFadeOutSecs(0.1); a->setName(juce::String::fromUTF8(u8"1番")); a->setColour(juce::Colour(0xffaa3355));
    a->getGainPointsRW() = { { 0.0, 0.0f }, { 0.4, -6.0f }, { 0.9, 2.0f } };
    auto* b = vo->addClip(audio.getChildFile("vocal 2.wav"), 1.4, 1.6);
    b->setFileOffset(0.7); b->setGain(0.6f); b->setFadeInSecs(0.1); b->setFadeOutSecs(0.4);
    b->setFadeOutCurve(FadeCurve::SCurve);
    vo->ensureLane(2);
    vo->getLane(1)->addClip(audio.getChildFile("vocal 1.wav"), 0.25, 1.25, s.fmt, s.tm.getThumbnailCache());
    vo->getLane(2)->addClip(audio.getChildFile("vocal 2.wav"), 1.4, 1.6, s.fmt, s.tm.getThumbnailCache());
    vo->getLane(2)->clips.back()->setFileOffset(0.7);

    auto* ha = s.tm.addTrack("Harmony", false);
    ha->setVolume(-9.0f); ha->setPan(1.0f);
    auto* h = ha->addClip(audio.getChildFile("harmony.wav"), 0.5, 2.0);
    h->setFileOffset(0.25);
   #if LEGACY >= 10100
    // 1.25 倍に伸ばしたクリップ (実際の伸縮結果の代わりに、別の音のファイルを使う)
    auto* st = ha->addClip(audio.getChildFile("harmony_st.wav"), 2.75, 1.0);
    st->setFileOffset(0.5);
    ClipStretch info; info.ratio = 1.25; info.source = audio.getChildFile("harmony.wav"); info.srcStart = 0.25; info.semitones = 2.0;
    st->setStretch(info);
   #endif

    auto* mu = s.tm.addTrack("Muted", false);
    mu->setMuted(true);
    mu->addClip(audio.getChildFile("harmony.wav"), 0.0, 3.0);

    for (int i = 0; i < 2; ++i)
    {
        auto* m = s.tm.addTrack(i == 0 ? "Lead" : "Bass", true);
        m->setMidiTrack(true); m->setSynthEnabled(true); m->setSynthWaveform(i + 1);
        m->setVolume(-10.0f); m->setPan(i == 0 ? 0.3f : -0.3f);
        m->setOctaveShift(i == 0 ? 0 : -1); m->setSemitoneTranspose(i == 0 ? 2 : 0);
        auto* k = m->addMidiClip(i == 0 ? 0.0 : 1.7, 1.8);
        k->setName(i == 0 ? "Guide" : "Low");
        addNotes(*k, { { 60, 0.0, 0.4, 100 }, { 64, 0.5, 0.9, 60 }, { 67, 0.5, 1.2, 127 }, { 60, 1.3, 1.7, 1 } });
        if (i == 0) k->getSequence().addEvent(juce::MidiMessage::pitchWheel(1, 12000), 1.3);
        k->getSequence().addEvent(juce::MidiMessage::controllerEvent(1, 11, 90), 0.5);
    }

    auto* click = s.tm.addClickTrack();
    click->setVolume(-12.0f);

   #if LEGACY >= 300
    insert(vo->getPluginChain(), 0, "utawave.eq", { { BuiltInEQ::HpfHz, 120.0f }, { BuiltInEQ::MidDb, 4.0f }, { BuiltInEQ::AirDb, -3.0f } });
    insert(vo->getPluginChain(), 2, "utawave.comp", { { BuiltInCompressor::ThresholdDb, -20.0f }, { BuiltInCompressor::Ratio, 3.0f } });
    insert(ha->getPluginChain(), 1, "utawave.eq", { { BuiltInEQ::LowDb, 9.0f } });
    ha->getPluginChain().setBypassed(1, true);
    insert(s.engine.getMasterChain(), 0, "utawave.eq", { { BuiltInEQ::AirDb, 2.0f } });
   #endif
   #if LEGACY >= 505
    insert(ha->getPluginChain(), 3, "utawave.delay", {});
    insert(ha->getPluginChain(), 4, "utawave.gate", {});
    insert(s.engine.getMasterChain(), 2, "utawave.maximizer", {});
   #endif
   #if LEGACY >= 10005
    auto* folder = s.tm.addFolderTrack();
    folder->setName("Chorus"); folder->setVolume(-3.0f);
    ha->setFolderParent(folder);
    mu->setFolderParent(folder);
    s.tm.normalizeFolderContiguity();
   #endif
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) return 1;
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::File out(juce::String::fromUTF8(argv[1]));
    out.deleteRecursively();
    legacy::writeSources(out.getChildFile("Audio"));
    legacy::Song s;
    build(s, out.getChildFile("Audio"));
    out.getChildFile("contents.txt").replaceWithText(legacy::contents(s).joinIntoString("\n") + "\n", false, false, "\n");
    if (! ProjectManager::save(out.getChildFile("song" + ProjectManager::fileExtension()), s.state())) return 2;
    // 全体と、トラック 1 本ずつの音 (歌は残響ありも)
    juce::StringArray names { juce::String() }, lines;
    for (int i = 0; i < s.tm.getTrackCount(); ++i)
        if (! s.tm.getTrack(i)->isMuted() && (s.tm.getTrack(i)->isClickTrack() || s.tm.getTrack(i)->isMidiTrack() || s.tm.getTrack(i)->getLane(0)->clips.size() > 0))
            names.add(s.tm.getTrack(i)->getName());
    names.add(juce::String::fromUTF8(u8"歌") + legacy::kReverb);
    for (auto& name : names)
    {
        legacy::Song one;   // 前の再生の残響などが混ざらないよう、毎回組み立て直す
        build(one, out.getChildFile("Audio"));
        lines.add("[" + name + "]");
        lines.addArray(legacy::summary(legacy::playSection(one, name)));
    }
    out.getChildFile("sound.txt").replaceWithText(lines.joinIntoString("\n") + "\n", false, false, "\n");
    std::cout << names.joinIntoString(" / ") << std::endl;
    return 0;
}
