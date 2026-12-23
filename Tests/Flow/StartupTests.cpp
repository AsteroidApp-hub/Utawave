// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 起動画面のテスト。本物の起動画面で、新規作成 → 曲の画面 → 次の起動 の流れと、使えない名前・保存先・
// 消えたファイルなどの扱いを確かめる。通信はしない (更新の確認と広告の取得先を、CMake でつながらない番地にしている)

#include "FlowCommon.h"
#include "../../Source/UI/StartupComponent.h"

namespace peek
{
    template <typename Tag, typename Tag::type Member>
    struct ExposeStartup { friend typename Tag::type access(Tag) { return Member; } };
   #define STARTUP_EXPOSE(name, ...) \
    struct su_##name##Tag { using type = __VA_ARGS__; friend type access(su_##name##Tag); }; \
    template struct ExposeStartup<su_##name##Tag, &StartupComponent::name>;
    STARTUP_EXPOSE(nameEditor,       juce::TextEditor StartupComponent::*)
    STARTUP_EXPOSE(locationEditor,   juce::TextEditor StartupComponent::*)
    STARTUP_EXPOSE(sampleRateBox,    juce::ComboBox StartupComponent::*)
    STARTUP_EXPOSE(bitDepthBox,      juce::ComboBox StartupComponent::*)
    STARTUP_EXPOSE(createBtn,        juce::TextButton StartupComponent::*)
    STARTUP_EXPOSE(openBtn,          juce::TextButton StartupComponent::*)
    STARTUP_EXPOSE(browseLocBtn,     juce::TextButton StartupComponent::*)
    STARTUP_EXPOSE(defaultLocBtn,    ResetIconButton StartupComponent::*)
    STARTUP_EXPOSE(deviceChangeBtn,  juce::TextButton StartupComponent::*)
    STARTUP_EXPOSE(deviceSummaryLabel, juce::Label StartupComponent::*)
    STARTUP_EXPOSE(recents,          juce::Array<juce::File> StartupComponent::*)
    STARTUP_EXPOSE(recentsList,      juce::ListBox StartupComponent::*)
    STARTUP_EXPOSE(updateBanner,     juce::HyperlinkButton StartupComponent::*)
    STARTUP_EXPOSE(showUpdateBanner, void (StartupComponent::*)(const UpdateInfo&))
    STARTUP_EXPOSE(changeListenerCallback, void (StartupComponent::*)(juce::ChangeBroadcaster*))
    STARTUP_EXPOSE(deviceDialog,     juce::Component::SafePointer<juce::DialogWindow> StartupComponent::*)
    STARTUP_EXPOSE(fileChooser,      std::unique_ptr<juce::FileChooser> StartupComponent::*)
    STARTUP_EXPOSE(tooltipWindow,    std::unique_ptr<juce::TooltipWindow> StartupComponent::*)
}
#define SU(s, name) ((*(s).screen).*access(peek::su_##name##Tag{}))

namespace
{
// 起動画面 1 つ。本物と同じく、曲が選ばれたらその場で起動画面を片付ける (押したボタンごと消える)
struct Start
{
    std::unique_ptr<StartupComponent> screen;
    juce::File chosen; double sampleRate {}; int bits {}; bool isNew {}; int times {};

    explicit Start(bool ads = false) : screen(std::make_unique<StartupComponent>(ads))
    {
        // self で受けるのは、片付けた後に関数自身の中身を読むと、どの OS のメモリ検査でも見つかるようにするため
        // (this だと clang は先に読み終えるので、Windows でだけ落ちる)
        screen->onProjectChosen = [self = this](const juce::File& f, double sr, int b, bool n)
        {
            const auto file = f;
            self->screen.reset();
            self->chosen = file; self->sampleRate = sr; self->bits = b; self->isNew = n; ++self->times;
        };
        pump(20);
    }
    ~Start() { screen.reset(); pump(20); }

    void name(const juce::String& t)     { SU(*this, nameEditor).setText(t); }
    void location(const juce::String& t) { SU(*this, locationEditor).setText(t); }
    void create()                        { SU(*this, createBtn).triggerClick(); pump(60); }
    juce::String device()                { return SU(*this, deviceSummaryLabel).getText(); }
    juce::StringArray recents()
    {
        juce::StringArray out;
        for (auto& f : SU(*this, recents)) out.add(f.getFileNameWithoutExtension());
        return out;
    }
    void doubleClick(int row)
    {
        const auto now = juce::Time::getCurrentTime();
        auto* list = &SU(*this, recentsList);
        const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), {}, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                 juce::MouseInputSource::defaultPressure, 0, 0, 0, 0, list, list, now, {}, now, 2, false);
        screen->listBoxItemDoubleClicked(row, e);
        pump(30);
    }
};
juce::String j(const char* t) { return juce::String::fromUTF8(t); }
}

class StartupTests : public FlowTest
{
public:
    StartupTests() : FlowTest("startup screen") {}

    void runTest() override
    {
        testFirstLaunch();
        testCreateAndComeBack();
        testNames();
        testLocations();
        testRecents();
        testDevice();
        testLook();
    }

private:
    static juce::File defaultLocation() { return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Utawave"); }
    static void forget() { AppPreferences().save(); RecentProjects::clear(); }

    void testFirstLaunch()
    {
        beginTest("first launch: sensible values are already filled in");
        forget();
        Start s;
        expectEquals(SU(s, nameEditor).getText(), juce::String("Untitled"));
        expectEquals(SU(s, locationEditor).getText(), defaultLocation().getFullPathName());
        expect(defaultLocation().isDirectory());
        expectEquals(SU(s, sampleRateBox).getNumItems(), 2, "only what this device can do");
        expectEquals(SU(s, sampleRateBox).getSelectedId(), 48000, "the rate the device runs at");
        expectEquals(SU(s, bitDepthBox).getSelectedId(), 32);
        expect(s.device().isNotEmpty(), "the device is shown");
        expect(s.recents().isEmpty());
        expect(! SU(s, updateBanner).isVisible());
        expect(SU(s, tooltipWindow) != nullptr);
    }

    void testCreateAndComeBack()
    {
        beginTest("create a song, record, save, start again: everything is remembered");
        forget();
        const auto folder = root.getChildFile("Songs");
        juce::File song;
        {
            Start s;
            s.name(j(u8"はじめての歌"));
            s.location(folder.getFullPathName());   // まだ無いフォルダ
            SU(s, sampleRateBox).setSelectedId(44100, juce::sendNotificationSync);
            SU(s, bitDepthBox).setSelectedId(24, juce::sendNotificationSync);
            s.create();
            expectEquals(s.times, 1);
            song = s.chosen;
            expectEquals(song.getFullPathName(), folder.getChildFile(j(u8"はじめての歌")).getChildFile(j(u8"はじめての歌.uta")).getFullPathName());
            expect(s.isNew && s.sampleRate == 44100.0 && s.bits == 24);
            expect(song.getSiblingFile("Audio").isDirectory() && song.getSiblingFile("Cache").isDirectory());

            App app;
            expect(app.mc.createNewProject(s.chosen, s.sampleRate, s.bits));
            expectEquals(app.settings().projectSampleRate, 44100.0);
            expectEquals(app.settings().projectBitDepth, 24);
            auto* t = app.addTrack(); app.arm(t); app.record(0.3);
            const auto f = fileOf(mainClip(t));
            juce::AudioFormatManager fmt; fmt.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
            expect(r != nullptr && r->sampleRate == 44100.0 && r->bitsPerSample == 24, "recorded in the chosen format");
            app.pressSave();
        }
        {
            Start s;
            expectEquals(s.recents().joinIntoString("/"), j(u8"はじめての歌"));
            expectEquals(SU(s, sampleRateBox).getSelectedId(), 44100, "the last rate");
            expectEquals(SU(s, bitDepthBox).getSelectedId(), 24, "the last bit depth");
            expectEquals(SU(s, locationEditor).getText(), folder.getFullPathName(), "the last folder");
            expectEquals(SU(s, nameEditor).getText(), juce::String("Untitled"));
            s.doubleClick(0);
            expect(s.times == 1 && ! s.isNew && s.chosen == song);
            App app;
            expect(app.mc.openExistingProject(s.chosen));
            expectEquals(clipCount(app.tracks().getTrack(0), 0), 1);
        }
        beginTest("the default button brings the folder back, also for the next launch");
        { Start s; SU(s, defaultLocBtn).triggerClick(); pump(30); expectEquals(SU(s, locationEditor).getText(), defaultLocation().getFullPathName()); }
        { Start s; expectEquals(SU(s, locationEditor).getText(), defaultLocation().getFullPathName()); }
    }

    void testNames()
    {
        beginTest("names: unusable characters are left out, an empty name gets one");
        forget();
        const auto folder = root.getChildFile("Names");
        struct { juce::String typed, made; } cases[] = {
            { "My/Song:1", "MySong1" }, { "  spaces  ", "spaces" }, { "..", "Untitled" }, { ".hidden.", "hidden" }, { "   ", "Untitled 2" },
            { j(u8"夜に「歌」★"), j(u8"夜に「歌」★") }, { "v1.2", "v1.2" }, { "a.uta", "a.uta" } };
        for (auto& c : cases)
        {
            if (c.made == "Untitled 2") folder.getChildFile("Untitled").deleteRecursively();
            Start s;
            s.name(c.typed); s.location(folder.getFullPathName());
            s.create();
            const auto want = c.made == "Untitled 2" ? juce::String("Untitled") : c.made;
            expect(s.times == 1, "created: " + c.typed);
            expectEquals(s.chosen.getFileName(), want + ".uta");
            expectEquals(s.chosen.getParentDirectory().getParentDirectory().getFullPathName(), folder.getFullPathName(), "inside the chosen folder");
        }
        beginTest("a very long name still works");
        {
            Start s; s.location(folder.getFullPathName()); s.name(juce::String::repeatedString(j(u8"あ"), 300)); s.create();
            expect(s.times == 1);
            App app;
            expect(app.mc.createNewProject(s.chosen, 48000.0, 32) && s.chosen.existsAsFile(), "the song file can be written");
            auto* t = app.addTrack(); t->setName(juce::String::repeatedString("long ", 60));
            app.arm(t); app.record(0.2); app.pressSave();
            expect(clipCount(t, 0) == 1 && fileOf(mainClip(t)).existsAsFile(), "and recorded into");
            // Windows は 260 文字まで。保存先が 45 文字 (C:\\Users\\…\\Documents\\Utawave) でも、いちばん長い名前が収まること
            const auto base = folder.getFullPathName().length();
            for (auto& made : s.chosen.getParentDirectory().findChildFiles(juce::File::findFilesAndDirectories, true))
                expect(made.getFullPathName().length() - base + 45 < 260, "too long: " + made.getFileName());
        }

        beginTest("the same name twice: says so, the first song is untouched");
        const auto first = folder.getChildFile("Twice/Twice.uta");
        first.create(); first.replaceWithText("mine");
        Start s;
        s.location(folder.getFullPathName()); s.name("Twice");
        answering({ { u8"既存のプロジェクト", "OK" } }, [&] { s.create(); });
        expect(s.times == 0 && first.loadFileAsString() == "mine");
        beginTest("a file is in the way");
        folder.getChildFile("Plain").replaceWithText("x"); s.name("Plain");
        answering({ { u8"作成できません", "OK" } }, [&] { s.create(); });
        expect(s.times == 0 && folder.getChildFile("Plain").existsAsFile());
        beginTest("after those messages a good name still works");
        s.name("Good"); s.create(); expect(s.times == 1);
    }

    void testLocations()
    {
        beginTest("a folder that cannot be used: says so and creates nothing");
        forget();
        const auto blocked = root.getChildFile("blocked"); blocked.replaceWithText("a file, not a folder");
        Start s;
        for (auto text : { juce::String("Songs"), juce::String(), juce::String("../x"), blocked.getChildFile("in").getFullPathName() })
        {
            s.location(text);
            answering({ { u8"保存先エラー", "OK" } }, [&] { s.create(); });
            expect(s.times == 0);
        }
       #if JUCE_MAC
        const auto locked = root.getChildFile("locked"); locked.createDirectory();
        ::chmod(locked.getFullPathName().toRawUTF8(), 0555);
        s.location(locked.getFullPathName());
        answering({ { u8"保存先エラー", "OK" } }, [&] { s.create(); });
        expect(s.times == 0 && locked.getNumberOfChildFiles(juce::File::findFilesAndDirectories) == 0);
        ::chmod(locked.getFullPathName().toRawUTF8(), 0755);
       #endif
        expect(AppPreferences::load().lastProjectLocation.isEmpty(), "a bad folder is not remembered");

        beginTest("the remembered folder is gone (an unplugged drive): still starts");
        auto p = AppPreferences(); p.lastProjectLocation = blocked.getChildFile("gone").getFullPathName(); p.save();
        { Start again; again.name("Later"); answering({ { u8"保存先エラー", "OK" } }, [&] { again.create(); }); expect(again.times == 0); }
        p.lastProjectLocation = "relative/folder"; p.save();
        { Start again; expect(juce::File::isAbsolutePath(SU(again, locationEditor).getText()), "never a relative folder"); }
        forget();
    }

    void testRecents()
    {
        beginTest("recent songs: newest first, a missing song leaves the list");
        forget();
        juce::Array<juce::File> songs;
        for (auto* n : { "one", "two", "three" }) { auto f = projectPath(n); f.create(); songs.add(f); RecentProjects::add(f); }
        Start s;
        expectEquals(s.recents().joinIntoString("/"), juce::String("three/two/one"));
        songs[1].deleteFile();
        s.doubleClick(1);
        expect(s.times == 0, "nothing is opened");
        expectEquals(s.recents().joinIntoString("/"), juce::String("three/one"));
        s.doubleClick(7); s.doubleClick(-1);
        expect(s.times == 0);
        s.doubleClick(0);
        expect(s.times == 1 && s.chosen == songs[2] && ! s.isNew);
       #if JUCE_MAC   // OS の選ぶ画面は、出る前に取りやめる
        beginTest("the two buttons that ask for a file or folder");
        Start again;
        for (auto* b : { &SU(again, openBtn), &SU(again, browseLocBtn) })
        {
            b->onClick();
            expect(SU(again, fileChooser) != nullptr);
            SU(again, fileChooser).reset(); pump(30);
        }
       #endif
        forget();
    }

    void testDevice()
    {
        beginTest("sample rate: the last one, or what the device runs at when it cannot do that");
        forget();
        auto p = AppPreferences(); p.lastProjectSampleRate = 44100.0; p.save();
        { Start s; expectEquals(SU(s, sampleRateBox).getSelectedId(), 44100); }
        p.lastProjectSampleRate = 192000.0; p.lastProjectBitDepth = 20; p.save();   // 別の機器で使っていた値・知らない値
        {
            Start s;
            expectEquals(SU(s, sampleRateBox).getSelectedId(), 48000, "the device's own rate");
            expectEquals(SU(s, bitDepthBox).getSelectedId(), 32);
            beginTest("a rate picked by hand survives a device change");
            SU(s, sampleRateBox).setSelectedId(44100, juce::sendNotificationSync);
            ((*s.screen).*access(peek::su_changeListenerCallbackTag{}))(nullptr);
            expectEquals(SU(s, sampleRateBox).getSelectedId(), 44100);
        }
        forget();

        beginTest("the device window: closes together with the startup screen");
        Start s;
        SU(s, deviceChangeBtn).triggerClick(); pump(80);
        juce::Component::SafePointer<juce::DialogWindow> window = SU(s, deviceDialog).getComponent();
        expect(window != nullptr && window->isVisible());
        s.screen.reset(); pump(60);
        expect(window == nullptr);
    }

    void testLook()
    {
        beginTest("new version: a link at the top right, only as wide as its text");
        forget();
        for (bool ads : { false, true })
        {
            Start s(ads);
            expectEquals(s.screen->getWidth(), ads ? StartupComponent::kWidthWithAds : StartupComponent::kWidthNoAds);
            UpdateInfo info; info.version = "9.9.9"; info.tag = "v9.9.9"; info.pageUrl = "https://example.invalid/";
            ((*s.screen).*access(peek::su_showUpdateBannerTag{}))(info);
            auto& link = SU(s, updateBanner);
            expect(link.isVisible() && link.getButtonText().contains("v9.9.9"));
            expect(link.getWidth() < 260 && link.getRight() == s.screen->getWidth() - 28, "right aligned");

            beginTest(ads ? "everything fits inside the window (with the ad column)" : "everything fits inside the window");
            RecentProjects::add([this] { auto f = projectPath("shown"); f.create(); return f; }());
            for (auto* c : s.screen->getChildren())
                if (c->isVisible() && dynamic_cast<juce::TooltipWindow*>(c) == nullptr)
                    expect(! c->getBounds().isEmpty() && s.screen->getLocalBounds().contains(c->getBounds()), "outside: " + c->getBounds().toString());
            for (auto* a : s.screen->getChildren())
                for (auto* b : s.screen->getChildren())
                    if (a < b && a->isVisible() && b->isVisible() && a != &link && b != &link)
                        expect(! a->getBounds().intersects(b->getBounds()), "overlap: " + a->getBounds().toString() + " / " + b->getBounds().toString());
            const auto img = s.screen->createComponentSnapshot(s.screen->getLocalBounds());
            expect(img.isValid(), "drawn");
            if (const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_STARTUP_IMAGE", {}); dir.isNotEmpty())
            {
                juce::FileOutputStream os(juce::File(dir).getChildFile(ads ? "startup_ads.png" : "startup.png"));
                if (os.openedOk()) { os.setPosition(0); os.truncate(); juce::PNGImageFormat().writeImageToStream(img, os); }
            }
        }
        beginTest("tooltips switched off");
        auto p = AppPreferences(); p.showTooltips = false; p.save();
        { Start s; expect(SU(s, tooltipWindow) == nullptr); }
        forget();
    }
};
static StartupTests startupTests;
