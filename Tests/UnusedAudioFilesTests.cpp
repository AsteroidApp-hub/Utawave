// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 使われていない音声ファイルの判定 (UnusedAudioFiles::find) のテスト。

#include <JuceHeader.h>
#include "../Source/Project/UnusedAudioFiles.h"

namespace
{
class UnusedAudioFilesTests : public juce::UnitTest
{
public:
    UnusedAudioFilesTests() : juce::UnitTest("UnusedAudioFiles (clean up unused audio)") {}

    void runTest() override
    {
        const juce::File dir("/tmp/UtawaveUnusedTest/Audio");
        auto f = [&](const char* name) { return dir.getChildFile(name); };
        auto names = [](const juce::Array<juce::File>& a)
        {
            juce::StringArray s;
            for (auto& x : a) s.add(x.getFileName());
            s.sort(false);
            return s.joinIntoString(",");
        };

        beginTest("files used by clips are kept, others are listed");
        {
            juce::Array<juce::File> cand { f("a.wav"), f("b.wav"), f("c.wav") };
            expectEquals(names(UnusedAudioFiles::find(cand, { f("a.wav"), f("c.wav") })), juce::String("b.wav"));
            expectEquals(names(UnusedAudioFiles::find(cand, {})), juce::String("a.wav,b.wav,c.wav"), "nothing used -> all listed");
        }

        beginTest("non-audio files are never listed");
        {
            juce::Array<juce::File> cand { f("notes.txt"), f("x.wav.tmp"), f(".DS_Store"), f("y.WAV") };
            expectEquals(names(UnusedAudioFiles::find(cand, {})), juce::String("y.WAV"), "only audio extensions");
        }

        beginTest("the original of a key-changed file in use is kept");
        {
            juce::Array<juce::File> cand { f("vox.wav"), f("vox_pitch+2.wav"), f("vox_pitch-3.wav"), f("oke.mp3"), f("oke_pitch+1.wav") };
            // vox の +2 を使っている → 元の vox.wav は残す。-3 は使っていないので整理対象
            expectEquals(names(UnusedAudioFiles::find(cand, { f("vox_pitch+2.wav") })),
                         juce::String("oke.mp3,oke_pitch+1.wav,vox_pitch-3.wav"));
            // 元の拡張子が違っても (mp3 → _pitch は wav) 元ファイルとして残す
            expectEquals(names(UnusedAudioFiles::find(cand, { f("oke_pitch+1.wav") })),
                         juce::String("vox.wav,vox_pitch+2.wav,vox_pitch-3.wav"));
        }

        beginTest("names that only look like _pitch are not treated as key changes");
        {
            juce::Array<juce::File> cand { f("song.wav"), f("song_pitchy.wav") };
            expectEquals(names(UnusedAudioFiles::find(cand, { f("song_pitchy.wav") })), juce::String("song.wav"),
                         "_pitchy is not a key-change suffix");
            expect(UnusedAudioFiles::pitchBaseStem("vox_pitch+12") == "vox", "base of +12");
            expect(UnusedAudioFiles::pitchBaseStem("vox_pitch") == "", "no number -> not a key change");
        }

        beginTest("a file referenced with different letter case is kept (Mac / Windows)");
        if (! juce::File::areFileNamesCaseSensitive())
        {
            juce::Array<juce::File> cand { f("Vocal.wav"), f("Oke.wav"), f("Oke_pitch+2.wav") };
            expectEquals(names(UnusedAudioFiles::find(cand, { f("vocal.WAV"), f("OKE_pitch+2.wav") })),
                         juce::String(), "case-only differences are the same file");
        }

        beginTest("a file referenced by another spelling of the same file is kept (file identity)");
        {
            auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("UtawaveUnusedIdTest");
            tmp.deleteRecursively();
            tmp.createDirectory();
            auto real = tmp.getChildFile("take.wav");
            real.replaceWithText("x");
            // 同じファイルを別の書き方 (シンボリックリンク経由) で指す。作れない環境 (権限の無い Windows) は飛ばす
            auto other = tmp.getChildFile("link.wav");
            if (real.createSymbolicLink(other, true))
            {
                expectEquals(names(UnusedAudioFiles::find({ real }, { other })), juce::String(),
                             "same file identity -> kept");
            }
            tmp.deleteRecursively();
        }
    }
};

static UnusedAudioFilesTests unusedAudioFilesTests;
}
