// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 環境設定の全項目を、本物の画面を操作して確かめる。1 項目ごとに見るのは:
//   ・変えた項目の設定だけが変わる (隣の項目につながっていない)
//   ・すぐに効く (画面・エンジンへ伝わる)
//   ・曲の設定なら「未保存」になり、アプリの設定なら曲は変わらずその場で保存される
//   ・開き直しても、曲を保存して起動し直しても残る / 「デフォルトに戻す」で全部戻る
// 項目を足したら kItems にも足す (足し忘れは「知らない項目がある」で失敗する)。
// 画面の部品は表示されている文字で探すので、画面の作り方を変えてもこのテストは変えなくてよい。
// UTAWAVE_PREFS_IMAGE=フォルダ で、画面全体の画像を残す (見た目を比べる時に使う)。

#ifdef __APPLE__
 #include <CoreMIDI/CoreMIDI.h>   // JUCE より先に読む (Point などの名前が重なるため)
#endif
#include "FlowCommon.h"
#include "../../Source/UI/AudioSettingsPage.h"
#include "../../Source/UI/PianoRollEditor.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/Audio/builtin/BuiltInCompressor.h"
#include <map>

namespace peek
{
    template <typename Tag, typename Tag::type Member>
    struct ExposePref { friend typename Tag::type access(Tag) { return Member; } };

   #define PREF_EXPOSE(Class, name, ...) \
    struct Class##name##Tag { using type = __VA_ARGS__; friend type access(Class##name##Tag); }; \
    template struct ExposePref<Class##name##Tag, &Class::name>;

    PREF_EXPOSE(MainComponent, masterPanel,       MasterPanel MainComponent::*)
    PREF_EXPOSE(MainComponent, tooltipWindow,     std::unique_ptr<juce::TooltipWindow> MainComponent::*)
    PREF_EXPOSE(MainComponent, streamMirror,      StreamMirrorOutput MainComponent::*)
    PREF_EXPOSE(MainComponent, openPianoRollFor,  void (MainComponent::*)(MidiClip*, Track*))
    PREF_EXPOSE(MasterPanel,   vuReferenceLevel,   float MasterPanel::*)
    PREF_EXPOSE(TrackHeaderPanel, vuReferenceLevel,   float TrackHeaderPanel::*)
    PREF_EXPOSE(TrackHeaderPanel, loudnessTargetLufs, float TrackHeaderPanel::*)
    PREF_EXPOSE(TrackHeaderPanel, headerViews,        std::vector<std::unique_ptr<TrackHeaderView>> TrackHeaderPanel::*)
    PREF_EXPOSE(TrackHeaderView,  panSlider,          juce::Slider TrackHeaderView::*)
}
#define PREF_GET(object, Class, name) ((object).*access(peek::Class##name##Tag{}))

namespace
{
juce::String u(const char* s) { return platformShortcutText(juce::String::fromUTF8(s)); }   // 画面の表記 (Windows は Cmd → Ctrl)

template <typename Fn> void eachChild(juce::Component& c, Fn fn)
{
    for (auto* child : c.getChildren()) { fn(*child); eachChild(*child, fn); }
}

// 開いている環境設定の画面
struct PrefsWindow
{
    App& app;
    juce::DialogWindow* window { nullptr };

    static juce::DialogWindow* find()
    {
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            if (auto* d = dynamic_cast<juce::DialogWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)))
                if (d->getName() == u(u8"環境設定")) return d;
        return nullptr;
    }
    explicit PrefsWindow(App& a) : app(a) { open(); }
    ~PrefsWindow() { close(); }

    void open()
    {
        app.press(',', juce::ModifierKeys::commandModifier);
        waitFor([] { return find() != nullptr; });
        window = find();
    }
    void close()
    {
        if (window == nullptr) return;
        if (auto* b = button(u8"閉じる")) b->triggerClick();
        waitFor([] { return find() == nullptr; });
        window = nullptr;
    }
    void reopen() { close(); open(); }   // 部品は作り直されるので、前に取った部品は使えなくなる

    juce::Component& page() { return *window->getContentComponent(); }

    juce::Button* button(const char* text)
    {
        juce::Button* found = nullptr;
        eachChild(page(), [&](juce::Component& c) { if (auto* b = dynamic_cast<juce::Button*>(&c); b != nullptr && b->getButtonText() == u(text)) found = b; });
        return found;
    }

    // 値を持つ部品: 名前 → 部品。チェックは自分の文字、一覧とつまみは同じ行か直前にある見出しの文字を名前にする
    std::vector<std::pair<juce::String, juce::Component*>> controls()
    {
        std::vector<juce::Label*> labels;
        std::vector<std::pair<juce::String, juce::Component*>> out;
        auto inSlider = [](juce::Component& c) { return c.findParentComponentOfClass<juce::Slider>() != nullptr || c.findParentComponentOfClass<juce::ComboBox>() != nullptr; };
        eachChild(page(), [&](juce::Component& c) { if (auto* l = dynamic_cast<juce::Label*>(&c); l != nullptr && ! inSlider(c)) labels.push_back(l); });
        eachChild(page(), [&](juce::Component& c)
        {
            if (! c.isVisible()) return;
            if (auto* t = dynamic_cast<juce::ToggleButton*>(&c)) { out.push_back({ t->getButtonText(), &c }); return; }
            if (dynamic_cast<juce::ComboBox*>(&c) == nullptr && dynamic_cast<juce::Slider*>(&c) == nullptr) return;
            juce::Label* nearest = nullptr;
            for (auto* l : labels)
                if (l->getParentComponent() == c.getParentComponent() && l->getY() <= c.getY() && (nearest == nullptr || l->getY() > nearest->getY())) nearest = l;
            out.push_back({ nearest != nullptr ? nearest->getText() : juce::String("?"), &c });
        });
        return out;
    }
    juce::Component* control(const juce::String& startsWith)
    {
        for (auto& [name, c] : controls()) if (name.startsWith(startsWith)) return c;
        return nullptr;
    }

    // 表示されている値 (画面どうしを比べる)
    juce::StringArray shown()
    {
        juce::StringArray a;
        for (auto& [name, c] : controls())
        {
            juce::String v;
            if (auto* t = dynamic_cast<juce::ToggleButton*>(c))    v = t->getToggleState() ? "on" : "off";
            else if (auto* b = dynamic_cast<juce::ComboBox*>(c))   v = b->getText() + (b->isEnabled() ? "" : " (disabled)");
            else if (auto* s = dynamic_cast<juce::Slider*>(c))     v = s->getTextFromValue(s->getValue());
            a.add(name + " = " + v);
        }
        return a;
    }
};

void toggle(juce::Component* c)
{
    if (auto* t = dynamic_cast<juce::ToggleButton*>(c)) t->setToggleState(! t->getToggleState(), juce::sendNotificationSync);
}

using Keys = std::map<juce::String, juce::String>;

void addAttributes(Keys& k, const juce::XmlElement& e, const juce::String& prefix)
{
    for (int i = 0; i < e.getNumAttributes(); ++i) k[prefix + e.getAttributeName(i)] = e.getAttributeValue(i);
}

// 今の設定の全部。song. = 曲に保存される値 / app. = アプリの設定ファイルに今入っている値
Keys everySetting(App& app, const juce::File& scratch)
{
    Keys k;
    ProjectManager::State s;
    s.trackManager = &app.tracks();
    s.appSettings  = &app.settings();
    ProjectManager::save(scratch, s);
    if (auto xml = juce::parseXML(scratch))
        if (auto* e = xml->getChildByName("Settings")) addAttributes(k, *e, "song.");
    if (auto xml = juce::parseXML(AppPreferences::getStoreFile())) addAttributes(k, *xml, "app.");
    k.erase("app.araRecheckDone");   // 利用者の設定ではなく、起動の少し後に裏で付く印 (途中で変わってよい)
    k["app.language"] = Localisation::displayName(Localisation::getSavedLanguage());
    return k;
}

juce::StringArray changedKeys(const Keys& a, const Keys& b)
{
    juce::StringArray out;
    auto all = a;
    all.insert(b.begin(), b.end());
    for (auto& [name, v] : all)
    {
        const auto x = a.find(name), y = b.find(name);
        if (x == a.end() || y == b.end() || x->second != y->second) out.add(name);
    }
    return out;
}

class PreferencesTests : public FlowTest
{
public:
    PreferencesTests() : FlowTest("preferences") {}

private:
    struct Item
    {
        const char* label;                              // 画面の文字の先頭
        const char* key;                                // 変わるはずの設定 (空白区切り)
        const char* choice;                             // 一覧で選ぶ文字 (チェックは nullptr)
        std::function<bool(App&, bool)> applied;        // すぐに効いたか (true = 変えた後 / false = 戻した後)。無ければ nullptr = 使う時に設定を読む
    };

    static AppSettings&  timelineCopy(App& a)  { return a.timeline().getScene().settings; }
    static bool near(double a, double b)       { return std::abs(a - b) < 1.0e-6; }

    // 停止すると再生開始位置へ戻るか
    static bool returnsToStart(App& a)
    {
        a.seek(0.5);
        a.pressPlay();
        a.waitForPosition(0.7);
        a.pressStop();
        pump(60);
        return std::abs(a.pos() - 0.5) < 0.02;
    }
    static bool fileMenuHas(App& a, const char* text)
    {
        auto menu = a.mc.getMenuForIndex(0, {});
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            if (it.getItem().text == u(text)) return true;
        return false;
    }
    // 入力モニターの返しの音量 (入力の最大は 0.5)
    static float monitorPeak(App& a)
    {
        juce::ignoreUnused(a);
        pump(60);
        FlowDevice::get().takeOutputPeak();
        pump(1600);   // 入力が一回りする (65536 サンプル)
        return FlowDevice::get().takeOutputPeak();
    }
    PianoRollEditor* pianoRoll()
    {
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        {
            PianoRollEditor* found = nullptr;
            eachChild(*juce::TopLevelWindow::getTopLevelWindow(i), [&](juce::Component& c) { if (auto* e = dynamic_cast<PianoRollEditor*>(&c)) found = e; });
            if (found != nullptr) return found;
        }
        return nullptr;
    }
    bool folderPanVisible(App& a)
    {
        for (auto& v : PREF_GET(a.headers(), TrackHeaderPanel, headerViews))
            if (a.tracks().getTrack(v->getTrackIndex())->isFolderTrack())
                return PREF_GET(*v, TrackHeaderView, panSlider).isVisible();
        return false;
    }

    // 画面の全項目 (言語・表示倍率・機器の選択は、下で別に見る)
    std::vector<Item> items()
    {
        return {
            { u8"インポート時のリサンプル出力", "song.resampleOutputBits", "24-bit", nullptr },
            { u8"インポート時に不要なタグ", "song.stripImportedMetadata", nullptr, nullptr },
            { u8"再生バーを選択先頭に追従", "song.playheadFollowsSelection", nullptr, [](App& a, bool on) { return timelineCopy(a).playheadFollowsSelection == on; } },
            { u8"停止時に再生開始位置へ戻る", "song.returnToStartOnStop", nullptr, [](App& a, bool on) { return returnsToStart(a) != on; } },
            { u8"Cmd+スクロール拡大の起点", "song.zoomToMousePosition", nullptr, [](App& a, bool on) { return timelineCopy(a).zoomToMousePosition != on; } },
            { u8"クロスフェードをゼロクロス点", "song.zeroCrossingFade", nullptr, [](App& a, bool on) { return timelineCopy(a).zeroCrossingFade == on; } },
            { u8"MIDI 編集の再生バー", "app.midiPagingEnabled", nullptr, [this](App&, bool on) { return pianoRoll() != nullptr && pianoRoll()->getToolbar().follow.getToggleState() != on; } },
            { u8"ボタンの上にマウスを乗せたとき", "app.showTooltips", nullptr, [](App& a, bool on) { return (PREF_GET(a.mc, MainComponent, tooltipWindow) == nullptr) == on; } },
            { u8"波形の下側の角をドラッグ", "app.enableTimeStretch", nullptr, [](App& a, bool on) { return a.timeline().getScene().timeStretch == on; } },
            { u8"フォルダトラックを追加できる", "app.enableFolderTracks", nullptr, [](App& a, bool on) { return a.headers().folderTracksEnabled() == on; } },
            { u8"Pan・Rev をフォルダトラックに", "app.showFolderPanRev", nullptr, [this](App& a, bool on) { return folderPanVisible(a) != on; } },
            { u8"録音をデバイスのレイテンシ分", "app.recLatencyAutoComp", nullptr, [](App& a, bool on) { return (a.engine().getLatency().getRecordingSecs() < 0.001) == on; } },
            { u8"追加の録音補正", "app.recLatencyManualMs", "-120", [](App& a, bool on) { return (a.engine().getLatency().getRecordingSecs() < -0.08) == on; } },
            { u8"Q (リテイク)", "app.retakeKeepsTake", nullptr, nullptr },
            { u8"テイクリスト上をドラッグ", "app.swipeComping", nullptr, [](App& a, bool on) { return a.timeline().getScene().swipeComping == on; } },
            { u8"テイクリストで採用中", "app.highlightUsedTakes", nullptr, [](App& a, bool on) { return a.timeline().getScene().highlightUsedTakes != on; } },
            { u8"入力モニター中", "app.monitorThroughInserts", nullptr, [](App& a, bool on) { const float p = monitorPeak(a); return on ? p > 0.4f : p > 0.005f && p < 0.05f; } },
            { u8"ディスクストリーミング", "app.diskStreaming", nullptr, [](App& a, bool on) { return a.engine().isDiskStreamingEnabled() != on; } },
            { u8"オーディオをマルチコア", "app.multicoreAudio", nullptr, [](App& a, bool on) { return a.engine().isMulticoreAudioEnabled() != on; } },
            { u8"自動保存", "song.autoSaveIntervalMinutes", u8"15 分", [](App& a, bool on) { return a.session().getAutoSaveInterval() == (on ? 15 : 5) * 60000; } },
            { u8"バックアップを残す数", "song.maxBackups", u8"50 個", nullptr },
            { u8"VU メータ基準レベル", "song.vuReferenceLevel", "-14 dBFS", [](App& a, bool on) { const double want = on ? -14.0 : -18.0;
                return near(PREF_GET(a.headers(), TrackHeaderPanel, vuReferenceLevel), want) && near(PREF_GET(PREF_GET(a.mc, MainComponent, masterPanel), MasterPanel, vuReferenceLevel), want); } },
            { u8"ラウドネス自動調整ターゲット", "song.loudnessTargetLufs", "-28 LUFS", [](App& a, bool on) { const double want = on ? -28.0 : -24.0;
                return near(PREF_GET(a.headers(), TrackHeaderPanel, loudnessTargetLufs), want) && near(timelineCopy(a).loudnessTargetLufs, want); } },
            { u8"インポート時にラウドネス", "song.autoNormalizeOnImport", nullptr, nullptr },
            { u8"ピーク超過時に", "song.exportPeakGuard", nullptr, nullptr },
            { u8"書き出し完了後に", "app.showExportCompleteDialog", nullptr, nullptr },
            { u8"「MIDI を書き出す」", "app.showMidiExportMenu", nullptr, [](App& a, bool on) { return fileMenuHas(a, u8"MIDI を書き出す...") == on; } },
           #if JUCE_WINDOWS
            { u8"アプリケーショントラック", "app.enableAppCaptureTracks", nullptr, [](App& a, bool on) { return a.headers().appTracksEnabled() == on; } },
           #endif
        };
    }
    // items() に無いが、別に確かめている項目
    static bool checkedSeparately(const juce::String& name)
    {
        for (auto* s : { u8"言語", u8"画面の表示倍率", u8"配信ミラー出力", u8"ミラーの出力先", u8"MIDIキーボードを使用", u8"MIDIキーボードのデバイス", u8"起動画面に広告" })
            if (name.startsWith(u(s))) return true;
        return false;
    }

    // 変える。戻す時は false
    void change(juce::Component* c, const Item& it, bool on, juce::String& before)
    {
        if (auto* b = dynamic_cast<juce::ComboBox*>(c))
        {
            if (on) before = b->getText();
            const auto want = on ? u(it.choice) : before;
            for (int i = 0; i < b->getNumItems(); ++i)
                if (b->getItemText(i) == want) { b->setSelectedItemIndex(i, juce::sendNotificationSync); return; }
            expect(false, "no such choice: " + want);
        }
        else if (auto* s = dynamic_cast<juce::Slider*>(c))
        {
            if (on) before = juce::String(s->getValue());
            s->setValue((on ? u(it.choice) : before).getDoubleValue(), juce::sendNotificationSync);
        }
        else toggle(c);
    }

    void compareShown(const juce::StringArray& want, const juce::StringArray& got, const juce::String& when)
    {
        expectEquals(got.size(), want.size(), when);
        for (int i = 0; i < juce::jmin(want.size(), got.size()); ++i)
            expect(want[i] == got[i], when + "\n    want " + want[i] + "\n    got  " + got[i]);
    }

    void saveImage(juce::Component& page, const juce::String& name)
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_PREFS_IMAGE", {});
        if (dir.isEmpty()) return;
        auto file = juce::File(dir).getChildFile(name + ".png");
        file.getParentDirectory().createDirectory();
        juce::FileOutputStream stream(file);
        expect(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk()
               && juce::PNGImageFormat().writeImageToStream(page.createComponentSnapshot(page.getLocalBounds()), stream));
    }

    void checkSections(PrefsWindow& w)
    {
        int count = 0;
        eachChild(w.page(), [&](juce::Component& c)
        {
            if (c.getComponentID() != "category") return;
            auto& button = dynamic_cast<juce::TextButton&>(c);
            button.onClick();
            expect(button.getToggleState());
            int visible = 0;
            for (auto& item : w.controls())
                if (item.second->isShowing()) ++visible;
            expect(visible > 0, button.getButtonText());
            saveImage(w.page(), "category-" + juce::String(++count));
        });
        expect(count >= 7);
        w.button(u8"一般")->onClick();
    }

    void checkAudio(App& app)
    {
        beginTest("sample rate is locked only in the project");
        auto* current = juce::LocalisedStrings::getCurrentMappings();
        auto previous = current ? std::make_unique<juce::LocalisedStrings>(*current) : nullptr;
        const juce::ScopeGuard restore { [&] { juce::LocalisedStrings::setCurrentMappings(previous.release()); } };
        Localisation::install(Localisation::Language::Japanese);
        for (auto mode : { AudioSettingsPage::Mode::startup, AudioSettingsPage::Mode::project })
        {
            AudioSettingsPage page(app.engine().getDeviceManager(), mode);
            pump(30);
            bool found = false;
            eachChild(page, [&](juce::Component& c)
            {
                auto* box = dynamic_cast<juce::ComboBox*>(&c);
                if (box == nullptr || ! box->getText().endsWithIgnoreCase("Hz")) return;
                found = true;
                expect(box->isEnabled() == (mode == AudioSettingsPage::Mode::startup));
            });
            expect(found);
            saveImage(page, mode == AudioSettingsPage::Mode::startup ? "audio-startup" : "audio-project");
            page.setSize(500, 320);
            eachChild(page, [&](juce::Component& c)
            {
                if (auto* selector = dynamic_cast<juce::AudioDeviceSelectorComponent*>(&c))
                    expect(selector->getWidth() <= selector->getParentWidth());
            });
        }
    }

    void runTest() override
    {
        const float scaleBefore = juce::Desktop::getInstance().getGlobalScaleFactor();
        AppPreferences().save();   // 既定から始める (ホームは一時フォルダ)
        Localisation::saveLanguage(Localisation::Language::Japanese);
        const auto scratch = root.getChildFile("settings.uta");
        FlowDevice::get().latencyIn = 480;
        FlowDevice::get().latencyOut = 960;
        const auto file = projectPath("Prefs");

        juce::StringArray changedScreen;
        Keys changedSettings, defaults;
        {
            App app;
            create(app, file);
            addScene(app);
            // 上の編集の知らせが保存の後に遅れて届くことがあるので、落ち着くまで保存し直す
            expect(waitFor([&] { app.saveTo(file); pump(100); return ! app.dirty(); }), "the scene is saved");
            defaults = everySetting(app, scratch);

            checkAudio(app);
            beginTest("every item on the screen is covered by this test");
            juce::StringArray defaultScreen;
            {
                PrefsWindow w(app);
                expect(w.window != nullptr, "the window opens");
                if (w.window == nullptr) return;
                defaultScreen = w.shown();
                checkSections(w);
                for (auto& [name, c] : w.controls())
                {
                    bool known = checkedSeparately(name);
                    for (auto& it : items()) known = known || name.startsWith(u(it.label));
                    expect(known, "unknown item: " + name);
                }
                expect(everySetting(app, scratch) == defaults, "opening the window changes nothing");
                expect(! app.dirty(), "opening the window leaves the song unchanged");
            }

            checkGuideLink(app);
            for (auto& it : items()) checkOne(app, it, scratch, file);
            checkLanguage(app, scratch);
            checkScale(app, scratch);
            checkMirror(app, scratch);
            checkMidiKeyboard(app, scratch);
            expect(waitFor([] { return ! keyboardListed(); }, 5000), "the virtual keyboard is gone");

            beginTest("everything changed: the reopened window shows the same values");
            {
                PrefsWindow w(app);
                juce::String before;
                for (auto& it : items()) change(w.control(u(it.label)), it, true, before);
                select(w, u8"画面の表示倍率", "110%");
                for (auto* label : { u8"配信ミラー出力", u8"MIDIキーボードを使用" })   // 機器は選ばない
                {
                    toggle(w.control(u(label)));
                    juce::PopupMenu::dismissAllActiveMenus();
                    pump(60);
                }
                changedScreen = w.shown();
                saveImage(w.page(), "changed");
                for (int i = 0; i < changedScreen.size(); ++i)
                    expect(changedScreen[i] != defaultScreen[i] || checkedSeparately(changedScreen[i]), "still the default: " + changedScreen[i]);
                w.reopen();
                compareShown(changedScreen, w.shown(), "reopened window");
            }
            changedSettings = everySetting(app, scratch);
            expect(app.saveTo(file), "save");
        }

        beginTest("everything changed: still there after restarting the app and opening the song");
        {
            App app;
            expect(app.mc.openExistingProject(file), "open");
            pump(60);
            expectEquals(changedKeys(changedSettings, everySetting(app, scratch)).joinIntoString(" "), juce::String());
            for (auto& it : items())
                if (it.applied != nullptr && ! needsPianoRoll(it))
                    expect(it.applied(app, true), "not applied after a restart: " + u(it.label));
            PrefsWindow w(app);
            compareShown(changedScreen, w.shown(), "after a restart");

            beginTest("reset: every item goes back to the default, and takes effect");
            answering({ { u8"設定リセット", u8"キャンセル" } }, [&] { w.button(u8"デフォルトに戻す")->triggerClick(); pump(50); });
            compareShown(changedScreen, w.shown(), "cancelled");
            answering({ { u8"設定リセット", u8"リセット" } }, [&] { w.button(u8"デフォルトに戻す")->triggerClick(); pump(50); });
            expectEquals(changedKeys(defaults, everySetting(app, scratch)).joinIntoString(" "), juce::String(), "settings other than the default");
            expect(app.dirty(), "the song has unsaved changes");
            for (auto& it : items())
                if (it.applied != nullptr && ! needsPianoRoll(it))
                    expect(it.applied(app, false), "not applied by the reset: " + u(it.label));
            const auto afterReset = w.shown();
            w.reopen();
            compareShown(w.shown(), afterReset, "after the reset, compared with a reopened window");
        }
        juce::Desktop::getInstance().setGlobalScaleFactor(scaleBefore);
        AppPreferences().save();
    }

    static bool needsPianoRoll(const Item& it) { return juce::String(it.key) == "app.midiPagingEnabled"; }

    // 効き目を見るための曲: 波形・フォルダ・ピアノロールを開いた MIDI・入力モニター中のトラック (INS 入り)
    void addScene(App& app)
    {
        auto* wave = app.addTrack();
        const auto wav = file(app).getParentDirectory().getChildFile("Audio/tone.wav");
        writeTone(wav, 3.0);
        wave->addClip(wav, 0.0, 3.0);
        wave->setMuted(true);
        app.headers().onAddFolderTrack();
        app.headers().onAddMidiTrack();
        for (int i = 0; i < app.tracks().getTrackCount(); ++i)
            if (auto* t = app.tracks().getTrack(i); t->isMidiTrack())
            {
                auto* clip = t->addMidiClip(0.0, 2.0);
                PREF_GET(app.mc, MainComponent, openPianoRollFor)(clip, t);
            }
        auto* mic = app.addTrack();
        mic->setName("Mic");
        auto comp = std::make_unique<BuiltInCompressor>();   // 返しに INS が掛かったかを音量で見る
        comp->setP(BuiltInCompressor::ThresholdDb, -40.0f);
        comp->setP(BuiltInCompressor::Ratio, 10.0f);
        mic->getPluginChain().addPlugin(std::move(comp));
        mic->setInputMonitor(true);
        app.headers().onTrackChanged();
        pump(60);
    }
    static juce::File file(App& app) { return app.projectFile(); }

    void checkOne(App& app, const Item& it, const juce::File& scratch, const juce::File& song)
    {
        beginTest(juce::String(it.key));
        app.saveTo(song);
        PrefsWindow w(app);
        auto* c = w.control(u(it.label));
        expect(c != nullptr, "not on the screen: " + u(it.label));
        if (c == nullptr) return;
        const bool inSong = juce::String(it.key).startsWith("song.");
        const auto start = everySetting(app, scratch);
        juce::String before;
        for (const bool on : { true, false })
        {
            const auto was = everySetting(app, scratch);
            change(c, it, on, before);
            const auto now = everySetting(app, scratch);
            expectEquals(changedKeys(was, now).joinIntoString(" "), juce::String(it.key), on ? "settings changed" : "settings changed back");
            expect(app.dirty() == inSong, inSong ? "the song must be marked unsaved" : "the song must stay saved");
            if (it.applied != nullptr) expect(it.applied(app, on), on ? "takes effect at once" : "goes back at once");
            app.saveTo(song);
        }
        expect(everySetting(app, scratch) == start, "back to where it was");
    }

    void select(PrefsWindow& w, const char* label, const juce::String& text)
    {
        auto* b = dynamic_cast<juce::ComboBox*>(w.control(u(label)));
        expect(b != nullptr, "not on the screen: " + u(label));
        for (int i = 0; b != nullptr && i < b->getNumItems(); ++i)
            if (b->getItemText(i) == text) { b->setSelectedItemIndex(i, juce::sendNotificationSync); return; }
        expect(false, "no such choice: " + text);
    }

    void checkLanguage(App& app, const juce::File& scratch)
    {
        beginTest("language: saved, tells that a restart is needed");
        const auto was = everySetting(app, scratch);
        PrefsWindow w(app);
        for (auto& [text, lang] : std::vector<std::pair<const char*, Localisation::Language>> {
                 { "English", Localisation::Language::English }, { u8"简体中文", Localisation::Language::SimplifiedChinese },
                 { u8"繁體中文", Localisation::Language::TraditionalChinese }, { u8"한국어", Localisation::Language::Korean },
                 { u8"日本語", Localisation::Language::Japanese } })
        {
            answering({ { u8"言語設定", "OK" } }, [&, t = text] { select(w, u8"言語", u(t)); });
            expect(Localisation::getSavedLanguage() == lang, u(text));
            w.reopen();   // 開き直しても選んだ言語が出る
            expect(w.shown()[0].endsWith(u(text)), w.shown()[0]);
        }
        expect(everySetting(app, scratch) == was, "nothing else changed");
    }

    void checkScale(App& app, const juce::File& scratch)
    {
        beginTest("screen scale: applied at once and saved");
        PrefsWindow w(app);
        const auto was = everySetting(app, scratch);
        for (const int percent : { 80, 90, 110, 125, 150, 175, 200, 100 })
        {
            const auto text = percent == 100 ? u(u8"100% (等倍)") : juce::String(percent) + "%";
            select(w, u8"画面の表示倍率", text);
            expectWithinAbsoluteError((double) juce::Desktop::getInstance().getGlobalScaleFactor(), percent / 100.0, 1.0e-6);
            expectWithinAbsoluteError(AppPreferences::load().uiScale, percent / 100.0, 1.0e-6);
            expect(AppPreferences::load().uiScaleUserSet, "chosen by the user from now on");
        }
        const auto changed = changedKeys(was, everySetting(app, scratch));
        for (auto& k : changed) expect(k.startsWith("app.uiScale"), "nothing else changed: " + k);
    }

    // 使い方ドキュメントが無い時に、押しても何も起きないリンクを出さない
    void checkGuideLink(App& app)
    {
        beginTest("streaming guide: the link is shown only when the bundled help exists");
        const auto docs = juce::File::getSpecialLocation(juce::File::currentApplicationFile).getSiblingFile("Docs");
        if (docs.exists()) { logMessage("a Docs folder is already here"); return; }
        PrefsWindow w(app);
        auto shown = [&] { auto* b = w.button(u8"(配信ソフト連携の手順を見る)"); return b != nullptr && b->isVisible(); };
        expect(! shown(), "no help, no link");
        {
            const juce::ScopeGuard tidy { [&] { docs.deleteRecursively(); } };
            expect(docs.createDirectory().wasOk() && docs.getChildFile("help.html").replaceWithText("<html></html>"));
            w.reopen();
            expect(shown(), "help, link");
            w.button(u8"配信")->onClick();
            saveImage(w.page(), "with_help");
        }
        w.reopen();
        expect(! shown());
    }

    // 本物の出力機器は鳴らさない: 機器を選ぶのは OFF の間だけ、ON にするのは何も選んでいない時だけ
    void checkMirror(App& app, const juce::File& scratch)
    {
        beginTest("stream mirror: does not start until a device is chosen; the choice is saved");
        PrefsWindow w(app);
        auto* on  = w.control(u(u8"配信ミラー出力"));
        auto* dev = dynamic_cast<juce::ComboBox*>(w.control(u(u8"ミラーの出力先")));
        expect(on != nullptr && dev != nullptr);
        if (on == nullptr || dev == nullptr) return;
        auto running = [&] { return PREF_GET(app.mc, MainComponent, streamMirror).isRunning(); };
        const auto was = everySetting(app, scratch);
        expect(! dev->isEnabled(), "the device list is disabled while off");
        toggle(on);
        juce::PopupMenu::dismissAllActiveMenus();
        pump(60);
        expect(AppPreferences::load().streamMirrorEnabled && dev->isEnabled() && ! running());
        toggle(on);
        expect(! AppPreferences::load().streamMirrorEnabled && ! dev->isEnabled() && ! running());
        if (dev->getNumItems() > 0)
        {
            const auto name = dev->getItemText(0);
            dev->setSelectedItemIndex(0, juce::sendNotificationSync);
            expectEquals(AppPreferences::load().streamMirrorDevice, name);
            expect(! running(), "choosing a device while off does not start it");
            w.reopen();
            expect(w.shown().joinIntoString("\n").contains(name), "shown when reopened");
            answering({ { u8"設定リセット", u8"リセット" } }, [&] { w.button(u8"デフォルトに戻す")->triggerClick(); pump(50); });
            expect(AppPreferences::load().streamMirrorDevice.isEmpty(), "reset forgets the device");
            expect(! w.shown().joinIntoString("\n").contains(name), "and no longer shows it");
        }
        app.saveTo(file(app));
        const auto changed = changedKeys(was, everySetting(app, scratch));
        for (auto& k : changed) expect(k.startsWith("app.uiScale"), "nothing else changed: " + k);   // 上のリセットで自動へ戻る
    }

    // 同時に動く別のテストの鍵盤と混ざらないように、自分の番号を付ける
    static juce::String keyboardName()
    {
       #if JUCE_MAC
        return "Flow Keyboard " + juce::String((int) getpid());
       #else
        return "Flow Keyboard";
       #endif
    }
    static bool keyboardListed()
    {
        for (auto& d : juce::MidiInput::getAvailableDevices()) if (d.name == keyboardName()) return true;
        return false;
    }

    void checkMidiKeyboard(App& app, const juce::File& scratch)
    {
        beginTest("MIDI keyboard: opens the chosen device, closes when turned off");
       #if JUCE_MAC
        // 仮のキーボード (無い環境では機器なしの動きだけ見る)。JUCE で作ったものは同じアプリの一覧に出ない
        MIDIClientRef client = 0;
        MIDIEndpointRef keyboard = 0;
        if (MIDIClientCreate(CFSTR("Flow"), nullptr, nullptr, &client) == noErr)
        {
            auto* name = keyboardName().toCFString();
            MIDISourceCreate(client, name, &keyboard);
            CFRelease(name);
        }
        const juce::ScopeGuard unplug { [&] { if (client != 0) MIDIClientDispose(client); } };
        waitFor([] { return keyboardListed(); }, 2000);
       #endif
        auto opened = [&] { return app.keyboard().isConnected(); };
        const auto was = everySetting(app, scratch);
        PrefsWindow w(app);
        auto* on  = w.control(u(u8"MIDIキーボードを使用"));
        auto* dev = dynamic_cast<juce::ComboBox*>(w.control(u(u8"MIDIキーボードのデバイス")));
        expect(on != nullptr && dev != nullptr);
        if (on == nullptr || dev == nullptr) return;
        expect(! dev->isEnabled(), "the device list is disabled while off");
        toggle(on);
        juce::PopupMenu::dismissAllActiveMenus();
        settle();   // 1 台だけの時の自動選択は少し後に届く
        expect(AppPreferences::load().midiInputEnabled && dev->isEnabled());
        expect(opened() == (dev->getNumItems() == 1), "opens by itself only when there is exactly one keyboard");
        int index = -1;
        for (int i = 0; i < dev->getNumItems(); ++i) if (dev->getItemText(i) == keyboardName()) index = i;
        if (index >= 0)
        {
            dev->setSelectedItemIndex(index, juce::sendNotificationSync);
            expectEquals(AppPreferences::load().midiInputDevice, keyboardName());
            expect(opened(), "the chosen keyboard is open");
        }
        else logMessage("no virtual MIDI keyboard on this machine");
        toggle(on);
        expect(! AppPreferences::load().midiInputEnabled && ! dev->isEnabled() && ! opened(), "closed");
        app.prefs().midiInputDevice = {};
        app.prefs().save();
        expect(everySetting(app, scratch) == was, "nothing else changed");
    }
};
static PreferencesTests preferencesTests;
} // namespace
