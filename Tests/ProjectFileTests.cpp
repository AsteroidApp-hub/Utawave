// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲のファイル (.uta) の項目を 1 つずつ確かめるテスト。
//   ・書き出される属性を全部たどり、1 つずつ値を変えて開き直す → 変えた値がそのまま書き戻る
//     (保存だけして読んでいない項目・別の項目へ入れてしまう間違いを、項目の一覧を持たずに見つける)
//   ・でたらめに壊したファイルを開いて保存する → 必ず開けて、もう一度開いて保存しても同じになる
// 読み書きの処理を整理する時は UTAWAVE_PROJECT_TRACE=ファイル を付けて前後で実行し、2 つのファイルを比べる
// (壊したファイルを読んだ結果まで 1 文字も変わっていないことを確かめられる)。
// UTAWAVE_PROJECT_SEEDS=開始,個数 で壊し方の種を変えられる。

#include <JuceHeader.h>
#include <cmath>
#include "../Source/Project/ProjectManager.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/AppSettings.h"
#include "../Source/VST/PluginChain.h"
#include "../Source/Audio/builtin/BuiltInFactory.h"

namespace
{
// 全種類の要素が入った曲。値は「1 減らす / 半分にする」変え方でも範囲に収まるものにしてある
const char* const kFullSong = R"xml(
<UtawaveProject version="1.0">
  <Transport bpm="130.5" initialBpm="122.5" playheadSecs="3.5">
    <BpmChanges><BpmChange timeSec="2.5" bpm="90.5"/><BpmChange timeSec="9.5" bpm="140.5"/></BpmChanges>
  </Transport>
  <View pixelsPerBeat="64.5"/>
  <Meter numerator="6" denominator="8"><MeterChanges><MeterChange barIndex="4" numerator="5" denominator="4"/></MeterChanges></Meter>
  <Loop active="1" startSecs="1.5" endSecs="7.5"/>
  <Markers><Marker time="4.5" name="A" colour="#ff112233"/></Markers>
  <Settings countInBars="2" preRollSecs="2.5" crossfadeDuration="0.05" snapMode="3" toolMode="1" resampleOutputBits="24"
            projectSampleRate="44100.0" projectBitDepth="24" masterGainDb="-3.5" autoSaveIntervalMinutes="10" maxBackups="30"
            vuReferenceLevel="-20.5" loudnessTargetLufs="-14.5"/>
  <Lyrics>la la</Lyrics>
  <Tracks>
    <Track name="Folder" colour="#ff101112" volume="-1.5" isFolderTrack="1" folderOpen="0"><Lanes><Lane/></Lanes></Track>
    <Track name="Vocal" colour="#ff202122" volume="-6.5" pan="-0.5" reverbSend="0.25" inputChannel="2" customHeight="120" customLaneHeight="60"
           folderParent="0" araUid="uid-1">
      <Plugins>
        <Plugin slotIndex="0" id="@EQ@" format="Utawave" bypassed="1"/>
        <Plugin slotIndex="2" id="VST3-Gone-1" name="Gone" manufacturer="Someone" format="VST3" bypassed="1" state="3.abc"/>
      </Plugins>
      <Lanes>
        <Lane muted="1">
          <Clip file="Audio/a.wav" startPosition="1.25" duration="4.5" fileOffset="0.75" gain="0.5" name="verse" colour="#ff303132" customColour="1"
                fadeIn="0.2" fadeOut="0.3" fadeInCurve="2" fadeOutCurve="3" araPlugin="ara.plugin" araBypass="1">
            <Stretch ratio="1.5" source="Audio/src.wav" srcStart="0.5" semitones="3"/>
            <GainPoints><Point time="0.5" dB="-3.5"/><Point time="2.5" dB="1.5"/></GainPoints>
          </Clip>
        </Lane>
        <Lane soloed="1"><Clip file="Audio/b.wav" startPosition="0.5" duration="2.5"/></Lane>
      </Lanes>
    </Track>
    <Track name="Keys" isMidiTrack="1" synthWaveform="2" octaveShift="2" semitoneTranspose="3">
      <MidiClips>
        <MidiClip startPosition="2.5" duration="4.5" name="riff" colour="#ff404142" channel="9">
          <Ev t="0.25" d="3.jweW"/><Ev t="1.5" d="3.fvOD"/><Ev t="3.5" d="3.v.PP"/>
        </MidiClip>
      </MidiClips>
      <Lanes><Lane/></Lanes>
    </Track>
    <Track name="CLICK" isClickTrack="1" clickSound="2" clickRate="2" clickAccent="0"><Lanes><Lane/></Lanes></Track>
    <Track name="App" isAppTrack="1" appCaptureExe="browser.exe"><Lanes><Lane/></Lanes></Track>
  </Tracks>
  <Master><Plugins><Plugin slotIndex="1" id="@EQ@" format="Utawave"/><Plugin slotIndex="3" id="VST3-Lost-2" name="Lost" format="VST3"/></Plugins></Master>
</UtawaveProject>)xml";

class ProjectFileTests : public juce::UnitTest
{
public:
    ProjectFileTests() : juce::UnitTest("ProjectFile (every item of a song file)") {}

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("UtawaveProjectFile_" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        dir.createDirectory();
        testEveryAttribute();
        testNothingLeftFromTheSongBefore();
        testPluginWithoutPlace();
        testDamagedFiles();
        dir.deleteRecursively();
    }

private:
    juce::File dir;

    static std::unique_ptr<juce::XmlElement> fullSong()
    {
        const auto id = BuiltInFactory::create("utawave.eq")->getPluginDescription().createIdentifierString();
        return juce::parseXML(juce::String::fromUTF8(kFullSong).replace("@EQ@", id));
    }

    // 1 曲を開いて、別の名前で保存する
    struct Opened
    {
        bool loaded = false, saved = false;
        std::unique_ptr<juce::XmlElement> xml;
        juce::String text, notes;      // notes = 見つからない音声・プラグイン、後で読み込むプラグイン
    };
    Opened openAndSave(const juce::XmlElement& song, bool deferPlugins = false)
    {
        const auto in = dir.getChildFile("in.uta"), out = dir.getChildFile("out.uta");
        song.writeTo(in);
        out.deleteFile();

        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        AppSettings settings;
        PluginChain master;
        std::vector<Marker> markers;
        double bpm = 0, loopStart = 0, loopEnd = 0, playhead = 0, zoom = 0;
        bool loop = false;
        std::vector<juce::String> missingFiles;
        std::vector<std::pair<juce::String, juce::String>> missingPlugins;
        std::vector<ProjectManager::DeferredPlugin> later;

        ProjectManager::State s;
        s.trackManager = &tm; s.appSettings = &settings; s.markers = &markers; s.masterChain = &master;
        s.bpm = &bpm; s.loopStartSecs = &loopStart; s.loopEndSecs = &loopEnd; s.loopActive = &loop;
        s.playheadSecs = &playhead; s.pixelsPerBeat = &zoom;
        s.missingFiles = &missingFiles; s.missingPlugins = &missingPlugins;
        if (deferPlugins) s.deferredPlugins = &later;

        Opened r;
        r.loaded = ProjectManager::load(in, s);
        r.saved  = ProjectManager::save(out, s);
        r.xml    = juce::parseXML(out);
        r.text   = out.loadFileAsString().replace(dir.getFullPathName(), "<dir>").replace("\r\n", "\n");
        for (auto& f : missingFiles)            r.notes << "missing file " << f << "\n";
        for (auto& [owner, name] : missingPlugins) r.notes << "missing plugin " << owner << " / " << name << "\n";
        for (auto& d : later)                   r.notes << "later " << tm.indexOf(d.track) << " " << d.id << " " << d.name << " slot " << d.slotIndex << " " << (int) d.bypassed << " " << d.stateB64 << "\n";
        return r;
    }

    // 要素の場所 = 根からの子の番号の並び
    using Place = std::vector<int>;
    static juce::XmlElement* at(juce::XmlElement& root, const Place& place)
    {
        auto* e = &root;
        for (int i : place) { if (e == nullptr) return nullptr; e = e->getChildElement(i); }
        return e;
    }
    static void collect(juce::XmlElement& e, Place& here, std::vector<Place>& all)
    {
        all.push_back(here);
        for (int i = 0; i < e.getNumChildElements(); ++i)
        {
            if (e.getChildElement(i)->isTextElement()) continue;
            here.push_back(i);
            collect(*e.getChildElement(i), here, all);
            here.pop_back();
        }
    }
    static std::vector<Place> places(juce::XmlElement& root)
    {
        std::vector<Place> all;
        Place here;
        collect(root, here, all);
        return all;
    }

    static bool isNumber(const juce::String& v) { return v.isNotEmpty() && v.containsOnly("0123456789.-e") && v.containsAnyOf("0123456789"); }

    // その項目として正しい、今とは違う値
    static juce::String anotherValue(const juce::String& name, const juce::String& v)
    {
        if (name == "projectBitDepth")         return "16";
        if (v == "0" || v == "1")              return v == "0" ? "1" : "0";
        if (v.startsWithChar('#'))             return "#ff" + juce::String(v[3] == '7' ? "8" : "7") + v.substring(4);
        if (isNumber(v) && v.containsChar('.')) return juce::String(v.getDoubleValue() == 0.0 ? 0.25 : v.getDoubleValue() * 0.5);
        if (isNumber(v))                       return juce::String(v.getIntValue() - 1);
        return v + "x";
    }

    void testEveryAttribute()
    {
        beginTest("every attribute that is saved is also read back");
        const auto source = fullSong();
        expect(source != nullptr, "setup: song XML");
        if (source == nullptr) return;
        auto first = openAndSave(*source);
        expect(first.loaded && first.saved && first.xml != nullptr, "setup: open and save");
        if (first.xml == nullptr) return;

        juce::StringArray kinds;
        for (auto& place : places(*first.xml))
        {
            const auto* e = at(*first.xml, place);
            const auto tag = e->getTagName();
            for (int i = 0; i < e->getNumAttributes(); ++i)
            {
                const auto name = e->getAttributeName(i), value = e->getAttributeValue(i);
                // 作り直される値 (版・プラグインの名前や中身) と、変えると曲として成り立たない値は除く
                if (tag == "UtawaveProject" || name == "folderParent" || (tag == "Ev" && name == "d")) continue;
                if (tag == "Plugin" && name != "bypassed") continue;
                if (name == "isClickTrack" && value == "0") continue;       // CLICK は 1 本だけ
                if (name.startsWith("click") && ! e->getBoolAttribute("isClickTrack")) continue;       // CLICK だけの値
                if (tag == "Clip" && name == "colour" && ! e->getBoolAttribute("customColour")) continue; // トラックの色に従う

                juce::XmlElement changed(*first.xml);
                const auto want = anotherValue(name, value);
                at(changed, place)->setAttribute(name, want);
                auto again = openAndSave(changed);
                const auto* back = again.xml != nullptr ? at(*again.xml, place) : nullptr;
                const auto got = back != nullptr ? back->getStringAttribute(name, "(none)") : juce::String("(no element)");
                const bool same = got == want || (name == "araBypass" && want == "0" && got == "(none)")
                                  || (isNumber(got) && isNumber(want) && std::abs(got.getDoubleValue() - want.getDoubleValue()) < 1.0e-6);
                expect(same, tag + "." + name + ": wrote " + want + ", came back as " + got);
                kinds.addIfNotAlreadyThere(tag + "." + name);
            }
        }
        expect(kinds.size() > 95, "setup: enough kinds of items, " + juce::String(kinds.size()));

        beginTest("every element that is saved is also read back");
        // 何も変えなければ、もう一度保存しても 1 文字も変わらない
        expectEquals(openAndSave(*first.xml).text, first.text, "saving again writes the same file");
        // 所属フォルダ・歌詞・スロットの位置
        expectEquals(at(*first.xml, { 6 })->getTagName(), juce::String("Lyrics"));
        expectEquals(at(*first.xml, { 6 })->getAllSubText(), juce::String("la la"));
        expectEquals(first.xml->getChildByName("Tracks")->getChildElement(1)->getIntAttribute("folderParent", -1), 0);
        juce::StringArray slots;
        for (auto& place : places(*first.xml))
            if (auto* e = at(*first.xml, place); e->hasTagName("Plugin")) slots.add(e->getStringAttribute("slotIndex") + " " + e->getStringAttribute("format"));
        expectEquals(slots.joinIntoString(", "), juce::String("2 VST3, 0 Utawave, 3 VST3, 1 Utawave"));
    }

    // 記録が丸ごと無いファイルを開いても、直前に開いていた曲の値が残らない
    void testNothingLeftFromTheSongBefore()
    {
        beginTest("a song without some elements: nothing is left from the song that was open before");
        const auto file = dir.getChildFile("bare.uta");
        juce::XmlElement("UtawaveProject").writeTo(file);

        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        AppSettings set;
        set.initialBpm = 90.0; set.bpmChanges = { { 3.0, 70.0 } };
        set.meterNumerator = 3; set.meterChanges = { { 4, 5, 4 } };
        set.countInBars = 2; set.masterGainDb = -9.0f; set.lyrics = "old";
        std::vector<Marker> markers(2);
        double bpm = 90.0, playhead = 12.0, zoom = 400.0, loopStart = 1.0, loopEnd = 2.0;
        bool loop = true;
        ProjectManager::State s;
        s.trackManager = &tm; s.appSettings = &set; s.markers = &markers; s.bpm = &bpm; s.playheadSecs = &playhead; s.pixelsPerBeat = &zoom;
        s.loopStartSecs = &loopStart; s.loopEndSecs = &loopEnd; s.loopActive = &loop;
        expect(ProjectManager::load(file, s), "opens");
        expectEquals(set.initialBpm, 120.0); expectEquals(bpm, 120.0); expectEquals(playhead, 0.0); expectEquals(zoom, 80.0);
        expect(set.bpmChanges.empty() && set.meterChanges.empty() && markers.empty(), "no changes or markers");
        expectEquals(set.meterNumerator, 4); expectEquals(set.countInBars, 0); expectEquals(set.masterGainDb, 0.0f);
        expect(set.lyrics.empty() && ! loop && loopEnd == 0.0, "no lyrics or loop");
    }

    // 位置の書かれていないプラグインは、後で読み込む分の位置も避けて末尾へ置く
    void testPluginWithoutPlace()
    {
        beginTest("a plug-in without a slot number goes after the ones that are loaded later");
        auto song = fullSong();
        auto* list = song->getChildByName("Master")->getChildByName("Plugins");
        auto* effect = list->getChildElement(0);
        effect->removeAttribute("slotIndex");
        list->removeChildElement(effect, false);
        list->addChildElement(effect);           // VST3 (位置 3) → 内蔵 (位置なし) の順
        for (const bool later : { false, true })
        {
            const auto r = openAndSave(*song, later);
            const auto* back = r.xml->getChildByName("Master")->getChildByName("Plugins")->getChildByAttribute("format", "Utawave");
            expect(back != nullptr && back->getIntAttribute("slotIndex") == 4, later ? "loaded later" : "loaded at once");
        }
    }

    void damage(juce::XmlElement& song, juce::Random& r)
    {
        const juce::StringArray odd { "nan", "inf", "-inf", "-1", "0", "1", "2", "63", "64", "1e308", "-1e308", "99999999999", "-99999999999", "2147483647", "-2147483648",
                                      "", "abc", "0.001", "0.5", "-0.5", "1000", "123.456", "/", "C:\\a\\b.wav", "..", "#", "#zz", "ffffff", "true", " 5 " };
        for (int n = 1 + r.nextInt(6); --n >= 0;)
        {
            auto all = places(song);
            all.erase(all.begin());
            if (all.empty()) return;
            const auto place = all[(size_t) r.nextInt((int) all.size())];
            auto* e = at(song, place);
            auto parentPlace = place; parentPlace.pop_back();
            auto* parent = at(song, parentPlace);
            switch (r.nextInt(8))
            {
                case 0:  parent->removeChildElement(e, true); break;
                case 1:  parent->addChildElement(new juce::XmlElement(*e)); break;
                case 2:  if (e->getNumAttributes() > 0) e->removeAttribute(e->getAttributeName(r.nextInt(e->getNumAttributes()))); break;
                default: if (e->getNumAttributes() > 0) e->setAttribute(e->getAttributeName(r.nextInt(e->getNumAttributes())), odd[r.nextInt(odd.size())]); break;
            }
        }
    }

    void testDamagedFiles()
    {
        beginTest("damaged files: always open, and settle into a file that no longer changes");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_PROJECT_SEEDS", "1,150"), ",", "");
        const auto traceTo = juce::SystemStats::getEnvironmentVariable("UTAWAVE_PROJECT_TRACE", {});
        juce::String trace;
        const auto source = fullSong();
        const auto whole = openAndSave(*source).xml;
        if (whole == nullptr) { expect(false, "setup"); return; }
        for (int i = 0; i < seeds[1].getIntValue(); ++i)
        {
            const int seed = seeds[0].getIntValue() + i;
            const auto what = "seed " + juce::String(seed) + ": ";
            juce::Random r((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull));
            juce::XmlElement song(*whole);
            damage(song, r);
            auto a = openAndSave(song, seed % 3 == 0);
            expect(a.loaded && a.saved && a.xml != nullptr, what + "opens and saves");
            if (a.xml == nullptr) continue;
            if (traceTo.isNotEmpty()) trace << "== " << seed << "\n" << a.notes << a.text;
            for (auto& place : places(*a.xml))
            {
                const auto* e = at(*a.xml, place);
                for (int k = 0; k < e->getNumAttributes(); ++k)
                {
                    const auto v = e->getAttributeValue(k);
                    const auto n = e->getAttributeName(k);
                    if (n != "name" && n != "file" && n != "source" && n != "id" && ! e->hasTagName("Plugin"))
                        expect(v != "nan" && v != "inf" && v != "-inf", what + e->getTagName() + "." + n + " = " + v);
                }
            }
            if (seed % 3 == 0) continue;      // 後で読み込む分は、この時点の曲には入っていない
            const auto b = openAndSave(*a.xml);
            if (b.text != a.text)
            {
                const auto x = juce::StringArray::fromLines(a.text), y = juce::StringArray::fromLines(b.text);
                for (int l = 0; l < juce::jmax(x.size(), y.size()); ++l)
                    if (! sameLine(x[l], y[l])) { expect(false, what + "saving again differs\n  1st " + x[l] + "\n  2nd " + y[l]); break; }
            }
        }
        if (traceTo.isNotEmpty()) juce::File(traceTo).replaceWithText(trace, false, false, "\n");
    }

    // 数字を文字にして読み戻すと最後の 1 桁が変わることがある。それは同じとみなす
    static bool sameLine(const juce::String& a, const juce::String& b)
    {
        if (a == b) return true;
        const auto x = juce::StringArray::fromTokens(a, "\"", ""), y = juce::StringArray::fromTokens(b, "\"", "");
        if (x.size() != y.size()) return false;
        for (int i = 0; i < x.size(); ++i)
            if (x[i] != y[i] && ! (isNumber(x[i]) && isNumber(y[i])
                                   && std::abs(x[i].getDoubleValue() - y[i].getDoubleValue()) <= 1.0e-12 * juce::jmax(1.0, std::abs(x[i].getDoubleValue()))))
                return false;
        return true;
    }
};

ProjectFileTests projectFileTests;
}
