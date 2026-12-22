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

#include <JuceHeader.h>
#include <iostream>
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

int runTests()
{
    // アプリとして動いていると JUCE に伝える (Mac のメニューバーは単独のアプリでしか使えない)
    juce::JUCEApplicationBase::createInstance = []() -> juce::JUCEApplicationBase* { return nullptr; };
    juce::ScopedJuceInitialiser_GUI gui;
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
    // プラグインスキャナの子として起動された場合は何もしない (ExportEngineTests.cpp の main と同じ)
    for (int i = 1; i < argc; ++i)
        if (juce::String(argv[i]).contains("utawavePluginScanner")) return 0;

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
