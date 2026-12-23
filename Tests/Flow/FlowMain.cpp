// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 画面を通したテスト (UtawaveFlowTests)
//
// 本物のメイン画面 (MainComponent) を組み立て、新規作成 → 録音 → 保存 → 開く のような一連の流れを動かす。
//   UtawaveFlowTests                                 すべて
//   UTAWAVE_TEST_FILTER="recovery" UtawaveFlowTests  名前の一部で絞る
//
// メイン画面は設定 (~/Library/Utawave) と書類フォルダ (~/Documents/Utawave) を読み書きするため、
// 利用者のものに触れないよう、Mac ではホームフォルダを一時フォルダに差し替えて自分を起動し直す。
// Windows は差し替えられないので、使い捨ての環境 (CI) でだけ動かす: UTAWAVE_FLOW_REAL_HOME=1

#include "../TestCrash.h"
#include "../../Source/VST/PluginScannerProcess.h"
#if JUCE_MAC
 #include <mach-o/dyld.h>
 #include <unistd.h>
#endif

namespace
{

struct ConsoleLogger : public juce::Logger
{
    void logMessage(const juce::String& m) override { std::cout << m << std::endl; }
};

#if JUCE_MAC
constexpr const char* kHomeEnv = "UTAWAVE_FLOW_HOME";

// 一時フォルダをホームにして自分を起動し直す (成功すれば戻らない)
int relaunchWithTemporaryHome(char** argv)
{
    const char* tmp = getenv("TMPDIR");
    std::string dir = tmp != nullptr ? tmp : "/tmp";
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    dir += "/UtawaveFlowHome-XXXXXX";
    if (mkdtemp(dir.data()) == nullptr) { std::cerr << "cannot create a temporary home\n"; return 2; }
    setenv(kHomeEnv, dir.c_str(), 1);
    setenv("CFFIXED_USER_HOME", dir.c_str(), 1);   // NSHomeDirectory() の戻り値を変える
    setenv("HOME", dir.c_str(), 1);
    char path[4096];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) { std::cerr << "executable path too long\n"; return 2; }
    execv(path, argv);
    std::cerr << "cannot relaunch\n";
    return 2;
}
#endif

// プラグインを調べる子プロセスの代わり。本物のプラグインは開かず、名前どおりにふるまう:
//   Good… = 見つかる (Ara と付けば ARA 対応) / Multi… = 1 つのファイルに 3 種類 / Slow… = 時間がかかる
//   Crash… = 調べる途中で落ちる / Hang… = 返事をしない / Garbage… = 壊れた返事 / その他 = 何も入っていない
// 一時フォルダに UtawaveFlowNoScanner があれば、起動してすぐ終わる (子プロセスを動かせない環境の代わり)
// UtawaveFlowRealScanner があれば、アプリと同じ本物の子プロセスとして動く
struct FakeScanner : juce::ChildProcessWorker
{
    void handleMessageFromCoordinator(const juce::MemoryBlock& mb) override
    {
        juce::MemoryInputStream in(mb, false);
        const auto format = in.readString(), id = in.readString();
        const auto name = juce::File(id).getFileNameWithoutExtension();
        if (name.startsWith("Crash")) std::_Exit(1);
        if (name.startsWith("Hang")) return;
        if (name.startsWith("Slow")) juce::Thread::sleep(400);
        if (name.startsWith("Garbage")) { const juce::String bad("<LIST><PLUGIN name="); sendMessageToCoordinator({ bad.toRawUTF8(), bad.getNumBytesAsUTF8() }); return; }
        juce::XmlElement list("LIST");
        const int kinds = name.startsWith("Multi") ? 3 : name.startsWith("Good") || name.startsWith("Slow") ? 1 : 0;
        for (int i = 0; i < kinds; ++i)
        {
            juce::PluginDescription d;
            d.name = kinds > 1 ? name + " " + juce::String(i + 1) : name; d.uniqueId = d.name.hashCode();
            d.pluginFormatName = format; d.fileOrIdentifier = id; d.hasARAExtension = name.contains("Ara");
            d.lastFileModTime = juce::File(id).getLastModificationTime();
            list.addChildElement(d.createXml().release());
        }
        const auto s = list.toString();
        sendMessageToCoordinator({ s.toRawUTF8(), s.getNumBytesAsUTF8() });
    }
    void handleConnectionLost() override { std::_Exit(0); }
};
int runAsScanner(const juce::String& argument)
{
    if (juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveFlowNoScanner").exists()) return 0;
    juce::ScopedJuceInitialiser_GUI gui;
   #if JUCE_MAC
    juce::Process::setDockIconVisible(false);
   #endif
    std::unique_ptr<juce::ChildProcessWorker> real;
    if (juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveFlowRealScanner").exists())
        if ((real = PluginScannerProcess::createWorkerIfInvoked(argument)) != nullptr)
            for (;;) juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    FakeScanner worker;
    if (worker.initialiseFromCommandLine(argument, "utawavePluginScanner"))
        for (;;) juce::MessageManager::getInstance()->runDispatchLoopUntil(100);   // 親が切れば handleConnectionLost で終わる
    return 0;
}

int runTests()
{
    // アプリとして動いていると JUCE に伝える (Mac のメニューバーは単独のアプリでしか使えない)
    juce::JUCEApplicationBase::createInstance = []() -> juce::JUCEApplicationBase* { return nullptr; };
    juce::ScopedJuceInitialiser_GUI gui;
    exitQuicklyWhenCrashed();
    ConsoleLogger logger;
    juce::Logger::setCurrentLogger(&logger);

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure(false);
    const auto filter = juce::SystemStats::getEnvironmentVariable("UTAWAVE_TEST_FILTER", {});
    juce::Array<juce::UnitTest*> picked;
    for (auto* t : juce::UnitTest::getAllTests())
        if (filter.isEmpty() || t->getName().containsIgnoreCase(filter)) picked.add(t);
    runner.runTests(picked);

    int passes = 0, failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
    {
        passes   += runner.getResult(i)->passes;
        failures += runner.getResult(i)->failures;
    }
    std::cout << "\n==== UtawaveFlowTests: " << passes << " checks passed, "
              << failures << " failed ====" << std::endl;
    juce::Logger::setCurrentLogger(nullptr);
    return failures == 0 && passes > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    // プラグインスキャナの子として起動された場合
    for (int i = 1; i < argc; ++i)
        if (juce::String(argv[i]).contains("utawavePluginScanner")) return runAsScanner(argv[i]);

   #if JUCE_MAC
    const char* homeEnv = getenv(kHomeEnv);
    if (homeEnv == nullptr) return relaunchWithTemporaryHome(argv);

    // 本当に差し替わっているか確かめてから動かす。違っていれば何もせずに終わる
    const auto home  = juce::File(juce::String::fromUTF8(homeEnv));
    const auto same  = [&home](juce::File f) { return f.getLinkedTarget() == home.getLinkedTarget()
                                                      || f.isAChildOf(home); };
    using F = juce::File;
    if (! home.getFileName().startsWith("UtawaveFlowHome-")
        || ! same(F::getSpecialLocation(F::userHomeDirectory))
        || ! same(F::getSpecialLocation(F::userDocumentsDirectory))
        || ! same(F::getSpecialLocation(F::userApplicationDataDirectory)))
    {
        std::cerr << "the home folder was not redirected - refusing to run\n";
        return 2;
    }
    const int result = runTests();
    home.deleteRecursively();
    return result;
   #else
    if (juce::SystemStats::getEnvironmentVariable("UTAWAVE_FLOW_REAL_HOME", {}) != "1")
    {
        std::cerr << "This test uses the real settings and documents folders on this OS.\n"
                     "Set UTAWAVE_FLOW_REAL_HOME=1 only on a disposable machine (CI).\n";
        return 2;
    }
    return runTests();
   #endif
}
