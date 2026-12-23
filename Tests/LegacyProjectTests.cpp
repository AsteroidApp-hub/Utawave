// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 以前の版で保存した曲を今の版で開き、中身と音が変わらないことを確かめる。
// Tests/Legacy/<版>/ のファイルは、その版のコードを実際にビルドして保存させたもの (作り方は Legacy/README.md)。
//   song.uta     … 保存されたプロジェクト
//   contents.txt … 保存した時にアプリが持っていた中身
//   sound.txt    … その版で先頭から再生した音の要約

#include "Legacy/LegacySong.h"

namespace
{
juce::File legacyDir()
{
   #ifdef UTAWAVE_TESTS_DIR
    return juce::File(juce::String::fromUTF8(UTAWAVE_TESTS_DIR)).getChildFile("Legacy");
   #else
    return juce::File::getCurrentWorkingDirectory().getChildFile("Tests/Legacy");
   #endif
}

juce::StringArray linesOf(const juce::File& f)
{
    juce::StringArray a;
    a.addLines(f.loadFileAsString());
    a.removeEmptyStrings();
    return a;
}

class LegacyProjectTests : public juce::UnitTest
{
public:
    LegacyProjectTests() : juce::UnitTest("Legacy projects (songs saved by released versions)") {}

    void runTest() override
    {
        auto versions = legacyDir().findChildFiles(juce::File::findDirectories, false, "v*");
        versions.sort();
        beginTest("fixtures exist");
        expectGreaterOrEqual(versions.size(), 7);
        for (auto& v : versions) openAndCompare(v);
    }

private:
    void compare(const juce::StringArray& want, const juce::StringArray& got, const juce::String& what)
    {
        int shown = 0;
        for (int i = 0; i < juce::jmax(want.size(), got.size()) && shown < 6; ++i)
            if (want[i] != got[i])
            {
                ++shown;
                expect(false, what + " line " + juce::String(i) + "\n    want " + want[i].substring(0, 400) + "\n    got  " + got[i].substring(0, 400));
            }
        expect(shown == 0, what);
    }

    void openAndCompare(const juce::File& from)
    {
        const auto version = from.getFileName();
        beginTest(version + ": contents");
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("UtawaveLegacy_" + version + "_" + juce::Uuid().toString());
        const auto file = from.findChildFiles(juce::File::findFiles, false, "song.*")[0];
        const auto project = dir.getChildFile(file.getFileName());
        legacy::writeSources(dir.getChildFile("Audio"));
        expect(file.copyFileTo(project), "copy");
        {
            legacy::Song s;
            auto st = s.state();
            expect(ProjectManager::load(project, st), "load");
            expect(s.missing.empty(), "audio files are found");
            compare(linesOf(from.getChildFile("contents.txt")), legacy::contents(s), version + " contents");
            newerParts(s, version, dir);

            beginTest(version + ": save again and reopen");
            const auto again = dir.getChildFile("again.uta");
            expect(ProjectManager::save(again, s.state()), "save");
            legacy::Song r;
            auto rs = r.state();
            expect(ProjectManager::load(again, rs), "reload");
            compare(legacy::contents(s), legacy::contents(r), version + " after saving again");
            newerParts(r, version, dir);
        }
        const auto lines = linesOf(from.getChildFile("sound.txt"));
        for (int i = 0; i < lines.size();)
        {
            const auto name = lines[i].substring(1).dropLastCharacters(1);   // legacy::playSection の種類
            juce::StringArray want;
            for (++i; i < lines.size() && ! lines[i].startsWithChar('['); ++i) want.add(lines[i]);
            const bool reverb = name.endsWith(legacy::kReverb);
            if (reverb && version.startsWith("v0.")) continue;   // 送りの効き方は v1.0.0 で変えた
            beginTest(version + ": sound of " + (name.isEmpty() ? juce::String("the whole song") : name));
            legacy::Song s;
            auto st = s.state();
            expect(ProjectManager::load(project, st), "load");
            // 差が残るのは、v1.1.0 より後で直した 1 サンプルのずれと残響の鳴り始め。全体では重なって少し大きくなる
            compareSound(want, legacy::summary(legacy::playSection(s, name)), name.isEmpty() ? 0.01 : reverb ? 0.004 : 0.001);
        }
        dir.deleteRecursively();
    }

    // contents() は一番古い版からある項目だけなので、後から増えたものはここで見る
    void newerParts(legacy::Song& s, const juce::String& version, const juce::File& dir)
    {
        const int v = version.substring(1).removeCharacters(".").getIntValue();   // v1.0.5 → 105
        expectEquals(juce::String::fromUTF8(s.settings.lyrics.c_str()),
                     v >= 55 ? juce::String::fromUTF8(u8"一行目 <A & B>\n二行目\n") : juce::String(), "lyrics");
        Track *folder = nullptr, *harmony = nullptr;
        for (int i = 0; i < s.tm.getTrackCount(); ++i)
        {
            auto* t = s.tm.getTrack(i);
            if (t->isFolderTrack())          folder = t;
            if (t->getName() == "Harmony")   harmony = t;
        }
        expect((folder != nullptr) == (v >= 105), "folder track");
        expect(harmony != nullptr && harmony->getFolderParent() == folder, "the folder's child");
        if (harmony == nullptr) return;
        auto& clips = harmony->getLane(0)->clips;
        expectEquals((int) clips.size(), v >= 110 ? 2 : 1);
        expect(! clips[0]->getStretch().isActive());
        if (clips.size() < 2) return;
        const auto st = clips[1]->getStretch();
        expect(st.source == dir.getChildFile("Audio/harmony.wav"), "stretch source");
        expectWithinAbsoluteError(st.ratio, 1.25, 1.0e-9);
        expectWithinAbsoluteError(st.srcStart, 0.25, 1.0e-9);
        expectWithinAbsoluteError(st.semitones, 2.0, 1.0e-9);
    }

    void compareSound(const juce::StringArray& want, const juce::StringArray& got, double tolerance)
    {
        expectEquals(got.size(), want.size());
        int bad = 0;
        double worst = 0.0;
        juce::String first;
        for (int i = 0; i < juce::jmin(want.size(), got.size()); ++i)
        {
            const auto a = juce::StringArray::fromTokens(want[i], false), b = juce::StringArray::fromTokens(got[i], false);
            double diff = 0.0;
            for (int k = 0; k < 6; ++k)
                diff = juce::jmax(diff, std::abs(a[k].getDoubleValue() - b[k].getDoubleValue()) - 0.002 * std::abs(a[k].getDoubleValue()));
            worst = juce::jmax(worst, diff);
            if (diff > tolerance && ++bad <= 3)
                first << "\n    at " << juce::String(i * 2048 / legacy::kRate, 3) << " s  want " << want[i] << "\n                got  " << got[i];
        }
        expect(bad == 0, juce::String(bad) + " of " + juce::String(want.size()) + " blocks differ, worst " + juce::String(worst, 5) + first);
    }
};
static LegacyProjectTests legacyProjectTests;
} // namespace
