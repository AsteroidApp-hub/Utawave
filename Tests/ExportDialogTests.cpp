// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 書き出しダイアログのユニットテスト (画面に載せずに作り、ボタンの onClick を直接呼ぶ)
//   ・トラック書き出し側で外したチェックが、2 ミックスの対象に影響しない

#include <JuceHeader.h>
#include "../Source/Export/ExportDialog.h"
#include "../Source/Export/ExportFileNames.h"
#include "../Source/Export/ExportJobs.h"
#include "../Source/Localisation.h"

namespace
{

class ExportDialogTests : public juce::UnitTest
{
public:
    ExportDialogTests() : juce::UnitTest("Export dialog") {}

    template <typename T>
    static T* findButton(juce::Component& root, const juce::String& text)
    {
        for (auto* c : root.getChildren())
        {
            if (auto* b = dynamic_cast<T*>(c); b != nullptr && b->getButtonText() == text) return b;
            if (auto* b = findButton<T>(*c, text)) return b;
        }
        return nullptr;
    }

    void runTest() override
    {
        beginTest("tracks unticked for stems stay in the 2-mix");
        ExportDialog::Context ctx;
        ctx.defaultBaseName = "mix";
        ctx.defaultFolder   = juce::File::getSpecialLocation(juce::File::tempDirectory);
        ctx.projectEndSec   = 4.0;
        for (int i : { 0, 2, 3 })
        {
            ExportDialog::TrackInfo t;
            t.index = i;
            t.name  = "Track-" + juce::String(i);
            ctx.tracks.push_back(t);
        }
        ExportDialog dlg(ctx);
        std::vector<int> got;
        int calls = 0;
        dlg.onExport = [&](const ExportEngine::Options& o) { got = o.selectedTrackIndices; ++calls; };

        auto* tick   = findButton<juce::ToggleButton>(dlg, "Track-2");
        auto* mix    = findButton<juce::TextButton>(dlg, tr(u8"ミックスダウン"));
        auto* stems  = findButton<juce::TextButton>(dlg, tr(u8"トラック書き出し"));
        auto* go     = dynamic_cast<juce::TextButton*>(dlg.findChildWithID("export"));
        expect(tick != nullptr && mix != nullptr && stems != nullptr && go != nullptr, "buttons exist");
        if (tick == nullptr || mix == nullptr || stems == nullptr || go == nullptr) return;

        stems->setToggleState(true, juce::sendNotificationSync);
        tick->setToggleState(false, juce::dontSendNotification);
        go->onClick();
        expect(got == std::vector<int> { 0, 3 }, "stems use the ticks");

        mix->setToggleState(true, juce::sendNotificationSync);
        go->onClick();
        expect(got == std::vector<int> { 0, 2, 3 }, "2-mix uses every track");
        expectEquals(calls, 2);
        testLayout();
        testTrackList();
        testAiffDepth();
        testFileNames();
        testJobs();
    }

    void testLayout()
    {
        beginTest("Studio: mode changes the right column and the estimate follows the output");
        ExportDialog::Context ctx;
        ctx.defaultBaseName = "Midnight Wave";
        ctx.defaultFolder = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Music/Utawave/Exports");
        ctx.projectEndSec = 192;
        ctx.projectEndBar = 96;
        ctx.projectBits = 24;
        ctx.barToSec = [](int bar) { return (bar - 1) * 2.0; };
        for (const auto* name : { "Lead Vocal", "Harmony L", "Harmony R", "Chorus", "Piano", "Guitar", "Bass", "Drums" })
        {
            const int i = (int) ctx.tracks.size();
            ctx.tracks.push_back({ i, name, juce::Colour::fromHSV((float) i / 8, 0.5f, 1.0f, 1.0f), i >= 5 });
        }
        ExportDialog dlg(ctx);
        auto* summary = dynamic_cast<juce::Label*>(dlg.findChildWithID("summary"));
        auto* go = dynamic_cast<juce::TextButton*>(dlg.findChildWithID("export"));
        auto* stems = findButton<juce::TextButton>(dlg, tr(u8"トラック書き出し"));
        auto* bars = findButton<juce::TextButton>(dlg, tr(u8"小節範囲"));
        auto* mp3 = findButton<juce::TextButton>(dlg, "MP3");
        ExportTrackList* list = nullptr;
        for (auto* child : dlg.getChildren())
            if (auto* l = dynamic_cast<ExportTrackList*>(child)) list = l;
        expect(summary && go && stems && bars && mp3 && list);
        if (! summary || ! go || ! stems || ! bars || ! mp3 || ! list) return;
        const auto snapshot = [&](const juce::String& name)
        {
            const auto image = dlg.createComponentSnapshot(dlg.getLocalBounds());
            expect(image.isValid());
            if (auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_EXPORT_SNAPSHOTS", {}); dir.isNotEmpty())
            {
                juce::FileOutputStream stream(juce::File(dir).getChildFile(name + ".png"));
                expect(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk()
                       && juce::PNGImageFormat().writeImageToStream(image, stream));
            }
        };
        expect(! list->isVisible() && stems->getX() > dlg.getWidth() / 2);
        expect(summary->getText().contains("03:12") && summary->getText().contains("55.3 MB"));
        snapshot("mix");
        stems->setToggleState(true, juce::sendNotificationSync);
        expect(list->isVisible() && list->getY() > stems->getBottom());
        expect(summary->getText().contains("304.1 MB") && go->getButtonText().contains("8"));
        snapshot("tracks");
        list->tickAll(false);
        expect(! go->isEnabled());
        list->tickAll(true);
        list->getRow(0).stereo.setToggleState(true, juce::sendNotificationSync);
        expect(go->isEnabled() && summary->getText().contains("331.8 MB"));
        mp3->setToggleState(true, juce::sendNotificationSync);
        expect(summary->getText().contains("36.9 MB"));
        bars->setToggleState(true, juce::sendNotificationSync);
        dlg.setSize(720, 530);
        for (auto* c : dlg.getChildren())
            if (c->isVisible()) expect(! c->getBounds().isEmpty() && dlg.getLocalBounds().contains(c->getBounds()));
        snapshot("compact");
        auto* endBar = dynamic_cast<juce::TextEditor*>(dlg.findChildWithID("endBar"));
        expect(endBar != nullptr);
        if (endBar != nullptr)
        {
            endBar->setText("0", false);
            endBar->onTextChange();
            expect(! go->isEnabled());
            endBar->setText("8", false);
            endBar->onTextChange();
            expect(go->isEnabled() && summary->getText().contains("00:16"));
        }
    }

    // トラックの一覧: チェックをなぞる・すべて選択・トラックごとの設定
    void testTrackList()
    {
        beginTest("track list: sweeping over the ticks changes every row passed");
        std::vector<ExportTrackList::TrackInfo> tracks;
        for (int i = 0; i < 6; ++i)
        {
            ExportTrackList::TrackInfo t;
            t.index = 10 + i;
            t.name  = "T" + juce::String(i);
            t.isStereoByDefault = i == 5;
            tracks.push_back(t);
        }
        ExportTrackList list(tracks);
        list.setSize(500, 6 * 30 + 18);
        int changes = 0;
        list.onTicksChanged = [&] { ++changes; };
        const auto ticks = [&]
        {
            juce::String s;
            for (int i = 0; i < list.getNumRows(); ++i) s << (list.getRow(i).tick.getToggleState() ? "x" : "-");
            return s;
        };
        // 行 from のチェックボックスを押し、行 to の高さまで 1 回で動かす
        const auto event = [&](int from, int to)
        {
            auto& tick = list.getRow(from).tick;
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { 20.0f, 10.0f + 30.0f * (float) (to - from) },
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                    &tick, &tick, now, { 20.0f, 10.0f }, now, 1, from != to);
        };
        const auto sweep = [&](int from, std::initializer_list<int> stops)
        {
            list.mouseDown(event(from, from));
            for (int to : stops) list.mouseDrag(event(from, to));
            list.mouseUp(event(from, from));
        };
        expect(list.isAllTicked());
        sweep(1, {});          expectEquals(ticks(), juce::String("x-xxxx"), "a click changes one row");
        expect(! list.isAllTicked() && changes == 1);
        sweep(1, {});          expectEquals(ticks(), juce::String("xxxxxx"));
        sweep(1, { 4 });       expectEquals(ticks(), juce::String("x----x"), "rows skipped by a quick move are changed too");
        sweep(3, { 2, 20 });   expectEquals(ticks(), juce::String("x-xxxx"), "past the end stops at the last row");
        list.mouseDrag(event(0, 5)); expectEquals(ticks(), juce::String("x-xxxx"), "nothing after the button is released");

        beginTest("track list: each track keeps its own choices");
        list.tickAll(false);
        ExportEngine::Options none;
        list.writeTo(none);
        expect(ticks() == "------" && none.selectedTrackIndices.empty());
        list.tickAll(true);
        expect(list.isAllTicked());
        list.getRow(0).tick.setToggleState(false, juce::dontSendNotification);
        list.getRow(1).stereo.setToggleState(true, juce::sendNotificationSync);
        list.getRow(2).post  .setToggleState(true, juce::sendNotificationSync);
        ExportEngine::Options o;
        list.writeTo(o);
        expect(o.selectedTrackIndices == std::vector<int> { 11, 12, 13, 14, 15 });
        expect(o.trackChannelsMap == std::map<int, int>  { { 11, 2 }, { 12, 1 }, { 13, 1 }, { 14, 1 }, { 15, 2 } }, "mono unless the track is stereo or was changed");
        expect(o.trackPreFaderMap == std::map<int, bool> { { 11, true }, { 12, false }, { 13, true }, { 14, true }, { 15, true } }, "Pre unless changed");
    }

    // 画面で選んだ内容 → 作るファイルの一覧
    void testJobs()
    {
        beginTest("jobs: typed names become usable file names");
        const auto name = [](const char* typed) { return ExportJobs::mixFileName(juce::String::fromUTF8(typed), "Song"); };
        for (auto* n : { "mix", "mix.wav", " mix.MP3 ", "mix.aiff", "mix .wav" }) expectEquals(name(n), juce::String("mix"), n);
        for (auto* n : { "", "  ", "/", ".wav" })                                  expectEquals(name(n), juce::String("Song"), n);
        expectEquals(name("A/B:C"), juce::String("ABC"));
        expectEquals(name("mix.v2"), juce::String("mix.v2"), "only audio extensions are removed");

        beginTest("jobs: which tracks go into the 2-mix, and when the click is heard");
        juce::AudioFormatManager fmt;
        TrackManager tm(fmt);
        auto* a = tm.addTrack("A"); auto* b = tm.addTrack("B"); auto* c = tm.addTrack("C");
        auto* folder = tm.addFolderTrack();
        b->setFolderParent(folder); tm.normalizeFolderContiguity();
        ExportEngine::Options o;
        o.file = juce::File::getSpecialLocation(juce::File::tempDirectory);
        for (auto* t : { a, b, c }) o.selectedTrackIndices.push_back(tm.indexOf(t));
        const auto mixed = [&]
        {
            ExportFileNames names(false);
            juce::String s;
            for (auto& j : ExportJobs::forMix(tm, o, names, "Song"))
                for (int ti : j.opts.selectedTrackIndices) s << tm.getTrack(ti)->getName();
            return s;
        };
        expectEquals(mixed(), juce::String("ABC"));
        a->setMuted(true);      expectEquals(mixed(), juce::String("BC"));
        folder->setMuted(true); expectEquals(mixed(), juce::String("C"), "a muted folder silences its tracks");
        c->setMuted(true);      expectEquals(mixed(), juce::String(), "nothing left: no job (an empty list would mean every track)");
        a->setMuted(false); c->setMuted(false); a->setSoloed(true);
        expectEquals(mixed(), juce::String("AC"), "solo is ignored");

        a->setSoloed(false);
        expect(! ExportJobs::isClickHeard(tm), "no click track");
        auto* click = tm.addClickTrack();
        expect(ExportJobs::isClickHeard(tm));
        c->setSoloed(true);     expect(! ExportJobs::isClickHeard(tm), "another track is soloed");
        click->setSoloed(true); expect(ExportJobs::isClickHeard(tm));
        click->setMuted(true);  expect(! ExportJobs::isClickHeard(tm));

        beginTest("jobs: stems keep each track's own choices, muted or not");
        o.format = ExportEngine::Format::MP3; o.numChannels = 2;
        o.selectedTrackIndices = { tm.indexOf(b), 99, tm.indexOf(click), tm.indexOf(c) };
        o.trackChannelsMap[tm.indexOf(b)] = 1; o.trackPreFaderMap[tm.indexOf(b)] = true;
        c->setName("b"); c->setMuted(true);
        ExportFileNames names(false);
        const auto jobs = ExportJobs::forTracks(tm, o, names);
        expectEquals((int) jobs.size(), 2, "no job for a missing track or the click");
        if (jobs.size() != 2) return;
        expect(jobs[0].opts.numChannels == 1 && jobs[0].opts.preFader && ! jobs[0].opts.stems);
        expect(jobs[1].opts.numChannels == 2 && ! jobs[1].opts.preFader);
        expect(jobs[1].opts.selectedTrackIndices == std::vector<int> { tm.indexOf(c) });
        expectEquals(jobs[0].opts.file.getFileName(), juce::String("B.mp3"));
        expectEquals(jobs[1].opts.file.getFileName(), juce::String("b (2).mp3"), "names that differ only in case");
    }

    // 同じ名前のトラックを何度書き出しても、すべて別のファイルになる
    void testFileNames()
    {
        beginTest("file names: tracks with the same name never share a file");
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("UtawaveExportNames", "");
        dir.createDirectory();
        juce::StringArray all;
        for (int pass = 0; pass < 4; ++pass)
        {
            ExportFileNames names(true);
            for (const char* n : { "A", "a", "A (2)", "B", "A" })
            {
                const auto f = names.pick(dir, n, ".wav");
                expect(! f.exists(), "would overwrite " + f.getFileName());
                expect(! all.contains(f.getFileName(), true), "used twice: " + f.getFileName());
                all.add(f.getFileName());
            }
            for (int i = all.size() - 5; i < all.size(); ++i) dir.getChildFile(all[i]).replaceWithText("x");
        }
        expect(all[0] == "A.wav" && all[1] == "a (2).wav" && all[2] == "A (3).wav", all.joinIntoString(" "));

        // 上書きする設定でも、曲で使っている音声と、同じ回の別のトラックは上書きしない
        ExportFileNames over(false);
        over.protect(dir.getChildFile("B.wav"));
        expect(over.pick(dir, "A", ".wav").getFileName() == "A.wav");
        expect(over.pick(dir, "A", ".wav").getFileName() == "A (2).wav");
        expect(over.pick(dir, "b", ".wav").getFileName() == "b (2).wav");
        dir.deleteRecursively();
    }

    // AIFF は 32bit float で書けない → 24bit に切り替わり、WAV に戻すと 32bit に戻る
    void testAiffDepth()
    {
        beginTest("AIFF: 32 bit float is not offered, WAV gets it back");
        ExportDialog::Context ctx;
        ctx.defaultFolder = juce::File::getSpecialLocation(juce::File::tempDirectory);
        ctx.projectEndSec = 4.0;
        ctx.projectBits   = 32;
        ExportDialog::TrackInfo t; t.index = 0; t.name = "A";
        ctx.tracks.push_back(t);
        ExportDialog dlg(ctx);
        ExportEngine::Options got;
        dlg.onExport = [&] (const ExportEngine::Options& o) { got = o; };
        auto* go = dynamic_cast<juce::TextButton*>(dlg.findChildWithID("export"));
        auto* wav = findButton<juce::TextButton>(dlg, "WAV");
        auto* aiff = findButton<juce::TextButton>(dlg, "AIFF");
        juce::ComboBox* depth = nullptr;
        std::function<void(juce::Component&)> visit = [&] (juce::Component& c)
        {
            for (auto* k : c.getChildren())
            {
                if (auto* b = dynamic_cast<juce::ComboBox*>(k))
                {
                    if (b->indexOfItemId(24) >= 0 && b->indexOfItemId(32) >= 0) depth = b;
                }
                visit(*k);
            }
        };
        visit(dlg);
        expect(go != nullptr && wav != nullptr && aiff != nullptr && depth != nullptr, "controls exist");
        if (go == nullptr || wav == nullptr || aiff == nullptr || depth == nullptr) return;

        go->onClick();
        expectEquals(got.bitDepth, 32);
        aiff->setToggleState(true, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 24);
        expect(got.dither, "dither is on again for 24 bit");
        expect(! depth->isItemEnabled(32), "32 cannot be picked for AIFF");
        wav->setToggleState(true, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 32);
        expect(! got.dither, "no dither for float");
        aiff->setToggleState(true, juce::sendNotificationSync);
        depth->setSelectedId(16, juce::sendNotificationSync);   // 自分で選んだ値は戻さない
        wav->setToggleState(true, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 16);
    }
};

static ExportDialogTests exportDialogTests;

} // namespace
