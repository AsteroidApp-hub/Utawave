// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — Localisation (多言語化) のユニットテスト
//
// アプリ文言は日本語をキーに tr(u8"...") → juce::translate で表示する。English モードでは
// englishTranslations テーブルを引く。テーブルのキーは末尾スペース・改行・エスケープまで
// 完全一致が要るため、ここで代表キーを固定して回帰 (キー drift / 訳抜け) を捕捉する。
//   ・install(English) で代表キーが英訳される (末尾/先頭スペース・埋め込み改行を含む)
//   ・未訳キーは日本語キーのままフォールバックする
//   ・install(Japanese) ではアプリキーは素通り (元の日本語)
//   ・displayName
// install は process グローバルな setCurrentMappings を呼ぶため、終了時に Japanese へ戻す。
// 永続化 (language.txt) はユーザ設定ファイルを触るので本テストでは呼ばない。
// expect は ASCII (メッセージのみ。u8 リテラルのキーは日本語可)。

#include <JuceHeader.h>
#include "../Source/Localisation.h"
#include "../Source/Audio/builtin/BuiltInFactory.h"
#include <cctype>
#include <string>

namespace
{
class LocalisationTests : public juce::UnitTest
{
public:
    LocalisationTests() : juce::UnitTest("Localisation") {}

    void runTest() override
    {
        testEnglishTable();
        testFallback();
        testJapanesePassThrough();
        testCjkTables();
        testDisplayName();
        testEverySourceStringTranslated();
        testEffectNamesTranslated();
        testNoRawJapaneseUiText();

        // グローバル mappings を既定 (Japanese) に戻して後続テストへ影響させない
        Localisation::install(Localisation::Language::Japanese);
    }

    // ソース中の tr(u8"...") の日本語の文言が、全言語の翻訳表にそろっているか (抜けると英語/中国語/
    // 韓国語の画面に日本語がそのまま出る)。ソースを読んで文言を集め、各言語で訳されるか確かめる
    static juce::StringArray collectSourceKeys(const juce::File& sourceDir)
    {
        juce::StringArray keys;
        for (const auto& f : sourceDir.findChildFiles(juce::File::findFiles, true, "*.cpp;*.h"))
        {
            const auto text = f.loadFileAsString().toStdString();
            for (size_t pos = text.find("tr("); pos != std::string::npos; pos = text.find("tr(", pos + 3))
            {
                if (pos > 0 && (std::isalnum((unsigned char) text[pos - 1]) || text[pos - 1] == '_')) continue;
                const size_t lineStart = text.rfind('\n', pos);
                const auto line = text.substr(lineStart == std::string::npos ? 0 : lineStart + 1,
                                              pos - (lineStart == std::string::npos ? 0 : lineStart + 1));
                if (line.find("//") != std::string::npos) continue;   // コメント中
                size_t p = pos + 3;
                std::string key;
                bool ok = false;
                for (;;)
                {
                    while (p < text.size() && std::isspace((unsigned char) text[p])) ++p;
                    // 先頭は u8 リテラル。続きの連結は u8 無し ("...") でも同じ文言になる
                    if (text.compare(p, 3, "u8\"") == 0)    p += 3;
                    else if (ok && text[p] == '"')          p += 1;
                    else break;
                    for (; p < text.size() && text[p] != '"'; ++p)
                    {
                        if (text[p] != '\\') { key += text[p]; continue; }
                        const char e = text[++p];
                        key += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                    }
                    ++p;
                    ok = true;
                }
                while (p < text.size() && std::isspace((unsigned char) text[p])) ++p;
                if (! ok || p >= text.size() || text[p] != ')') continue;
                // かな/漢字を含む文言だけ (記号だけの文言 = 訳さないもの は対象外)
                const auto s = juce::String::fromUTF8(key.c_str());
                bool japanese = false;
                for (auto c : s)
                    if ((c >= 0x3040 && c <= 0x30ff) || (c >= 0x4e00 && c <= 0x9fff)) { japanese = true; break; }
                if (japanese) keys.addIfNotAlreadyThere(s);
            }
        }
        return keys;
    }

    static juce::String marks(const juce::String& s)
    {
        juce::StringArray found;
        for (int i = 0; (i = s.indexOfChar(i, '{')) >= 0; ++i) found.add(s.substring(i).upToFirstOccurrenceOf("}", true, false));
        for (int i = 0; (i = s.indexOfChar(i, '%')) >= 0; ++i) if (juce::CharacterFunctions::isLetter(s[i + 1])) found.add(s.substring(i, i + 2));
        found.sort(false);
        return found.joinIntoString(" ");
    }
    static juce::String edges(const juce::String& s)
    {
        auto space = [](juce::juce_wchar c) { return c == '\n'; };   // 空白は言語で違ってよい (全角の括弧の前など)
        int a = 0, b = s.length();
        while (a < b && space(s[a])) ++a;
        while (b > a && space(s[b - 1])) --b;
        return s.substring(0, a) + "|" + s.substring(b);
    }

    void testEverySourceStringTranslated()
    {
        beginTest("every Japanese tr() string in the source has a translation in every language");
       #ifdef UTAWAVE_TESTS_DIR
        const auto sourceDir = juce::File(juce::String::fromUTF8(UTAWAVE_TESTS_DIR)).getSiblingFile("Source");
        const auto keys = collectSourceKeys(sourceDir);
        expect(keys.size() > 500, "found the source strings");
        using L = Localisation::Language;
        for (auto lang : { L::English, L::SimplifiedChinese, L::TraditionalChinese, L::Korean })
        {
            Localisation::install(lang);
            // 訳が同じ字面の言語 (中国語の「停止」等) もあるので、訳した結果ではなく表に載っているかで見る
            const auto* mappings = juce::LocalisedStrings::getCurrentMappings();
            const auto tableKeys = mappings != nullptr ? mappings->getMappings().getAllKeys() : juce::StringArray();
            int missing = 0;
            for (const auto& k : keys)
                if (! tableKeys.contains(k))
                {
                    if (++missing <= 10) logMessage("  untranslated: " + k);
                    }
            expectEquals(missing, 0, "untranslated strings in language " + juce::String((int) lang));

            // 差し込む所 ({TARGET} 等) や前後の改行が訳で変わると、値が入らない / 文がくっつく
            int broken = 0;
            for (const auto& k : keys)
            {
                const auto t = juce::translate(k);
                if ((marks(k) != marks(t) || edges(k) != edges(t)) && ++broken <= 20)
                    logMessage("  placeholder or spacing differs: [" + k + "] -> [" + t + "]");
            }
            expectEquals(broken, 0, "broken translations in language " + juce::String((int) lang));
        }
        Localisation::install(L::Japanese);
       #endif
    }

    // 内蔵エフェクトのつまみとプリセットの名前は、tr(u8"...") と直接書かずに変数で渡すので、上の検査にかからない
    void testEffectNamesTranslated()
    {
        beginTest("every knob and preset name of the built-in effects has a translation in every language");
        juce::StringArray names;
        int effects = 0;
        for (;; ++effects)
        {
            const auto made = BuiltInFactory::createFromMenuId(BuiltInFactory::kMenuIdBase + 1 + effects);
            const auto* fx = dynamic_cast<BuiltInEffect*>(made.get());
            if (fx == nullptr) break;
            for (int i = 0; i < fx->getParamCount(); ++i) names.addIfNotAlreadyThere(juce::String::fromUTF8(fx->getParamInfo(i).label));
            for (const auto& p : fx->getPresets())        names.addIfNotAlreadyThere(juce::String::fromUTF8(p.name));
        }
        expect(effects >= 8 && names.size() > 40, "found the effects");
        using L = Localisation::Language;
        for (auto lang : { L::English, L::SimplifiedChinese, L::TraditionalChinese, L::Korean })
        {
            Localisation::install(lang);
            const auto* mappings = juce::LocalisedStrings::getCurrentMappings();
            const auto tableKeys = mappings != nullptr ? mappings->getMappings().getAllKeys() : juce::StringArray();
            int missing = 0;
            for (const auto& n : names)
                if (n.containsNonWhitespaceChars() && ! n.containsOnly(juce::String(" 0123456789./:%ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")) && ! tableKeys.contains(n))
                {
                    ++missing;
                    logMessage("  untranslated: " + n);
                }
            expectEquals(missing, 0, "untranslated effect names in language " + juce::String((int) lang));
        }
        Localisation::install(L::Japanese);
    }

    // juce::String::fromUTF8(u8"<日本語>") で文言を直接表示すると、翻訳表に訳があっても訳されない
    // (tr() を通らない)。言語名 (日本語/简体中文/繁體中文) と言語別のサンプル広告だけ許す
    void testNoRawJapaneseUiText()
    {
        beginTest("no UI text bypasses tr() via fromUTF8(u8\"<Japanese>\")");
       #ifdef UTAWAVE_TESTS_DIR
        const auto sourceDir = juce::File(juce::String::fromUTF8(UTAWAVE_TESTS_DIR)).getSiblingFile("Source");
        int found = 0;
        for (const auto& f : sourceDir.findChildFiles(juce::File::findFiles, true, "*.cpp;*.h"))
        {
            const auto name = f.getFileName();
            if (name == "Localisation.cpp" || name == "AdService.cpp") continue;
            const auto text = f.loadFileAsString().toStdString();
            for (size_t pos = text.find("fromUTF8"); pos != std::string::npos; pos = text.find("fromUTF8", pos + 8))
            {
                size_t p = pos + 8;
                while (p < text.size() && std::isspace((unsigned char) text[p])) ++p;
                if (p >= text.size() || text[p] != '(') continue;
                ++p;
                // 引数の最初の 200 文字に、かな/漢字を含む u8 リテラルがあるか
                // UTF-8 の途中で切ると fromUTF8 の検証に失敗するので文字境界まで戻す
                auto end = juce::jmin(p + 200, text.size());
                while (end > p && end < text.size() && (text[end] & 0xc0) == 0x80) --end;
                const auto arg = juce::String::fromUTF8(text.substr(p, end - p).c_str())
                                     .upToFirstOccurrenceOf(")", false, false);
                if (! arg.contains("u8\"")) continue;
                const auto lit = arg.fromFirstOccurrenceOf("u8\"", false, false).upToFirstOccurrenceOf("\"", false, false);
                if (lit == juce::String::fromUTF8(u8"日本語") || lit == juce::String::fromUTF8(u8"简体中文")
                    || lit == juce::String::fromUTF8(u8"繁體中文")) continue;
                bool japanese = false;
                for (auto c : lit)
                    if ((c >= 0x3040 && c <= 0x30ff) || (c >= 0x4e00 && c <= 0x9fff)) { japanese = true; break; }
                if (japanese && ++found <= 10) logMessage("  raw text: " + name + ": " + lit);
            }
        }
        expectEquals(found, 0, "UI text shown without tr()");
       #endif
    }

    // ── 追加言語 (簡体 / 繁体 / 韓国): 代表キーが各言語へ訳される ──
    // キーは機械生成で englishTranslations と完全一致 (空白/改行込み) を保証済み。
    // ここでは各テーブルが install され代表キーを引けること + 連結断片の末尾スペース保持を固定する。
    void testCjkTables()
    {
        beginTest("install(SimplifiedChinese): representative keys translate");
        Localisation::install(Localisation::Language::SimplifiedChinese);
        expect(tr(u8"保存") == juce::String::fromUTF8(u8"保存"), "zh-Hans save");
        expect(tr(u8"録音") == juce::String::fromUTF8(u8"录音"), "zh-Hans record");
        expect(tr(u8"プラグイン管理") == juce::String::fromUTF8(u8"插件管理"), "zh-Hans menu");
        expect(tr(u8" (コピー)") == juce::String::fromUTF8(u8" (副本)"), "zh-Hans leading-space fragment");

        beginTest("install(TraditionalChinese): representative keys translate");
        Localisation::install(Localisation::Language::TraditionalChinese);
        expect(tr(u8"保存") == juce::String::fromUTF8(u8"儲存"), "zh-Hant save");
        expect(tr(u8"書き出し") == juce::String::fromUTF8(u8"匯出"), "zh-Hant export");
        expect(tr(u8"プラグイン管理") == juce::String::fromUTF8(u8"外掛程式管理"), "zh-Hant menu");

        beginTest("install(Korean): representative keys translate");
        Localisation::install(Localisation::Language::Korean);
        expect(tr(u8"保存") == juce::String::fromUTF8(u8"저장"), "ko save");
        expect(tr(u8"録音") == juce::String::fromUTF8(u8"녹음"), "ko record");
        expect(tr(u8"書き出し") == juce::String::fromUTF8(u8"내보내기"), "ko export");
        expect(tr(u8"テンポ: ") == juce::String::fromUTF8(u8"템포: "), "ko trailing-space fragment");
        expect(tr(u8"クロスフェードをゼロクロス点でつなぐ")
                   == juce::String::fromUTF8(u8"크로스페이드를 제로 크로싱에서 연결"), "ko preferences toggle");

        // 未訳キーは日本語キーへフォールバック (英語と同じ契約)
        const char* missing = u8"このキーは翻訳テーブルに存在しない98765";
        expect(tr(missing) == juce::String::fromUTF8(missing), "ko missing key falls back");
    }

    // ── English テーブル: 代表キーが正しく英訳される (空白/改行/エスケープ込み) ──
    void testEnglishTable()
    {
        beginTest("install(English): representative keys translate exactly");
        Localisation::install(Localisation::Language::English);

        expect(tr(u8"保存") == "Save", "plain key");
        expect(tr(u8"プラグイン管理") == "Plugin Manager", "menu key");
        expect(tr(u8"クロスフェードを描く") == "Create Crossfade", "edit menu key");
        expect(tr(u8"トラックを複製") == "Duplicate Track", "track menu key");
        // 環境設定トグル (一度訳抜けしていた回帰防止)
        expect(tr(u8"クロスフェードをゼロクロス点でつなぐ") == "Connect crossfades at zero crossings",
               "preferences toggle key");
        // 末尾スペースまで一致が要る連結断片
        expect(tr(u8"テンポ: ") == "Tempo: ", "key with a trailing space");
        // 先頭スペースの断片 (複製サフィックス)
        expect(tr(u8" (コピー)") == " (copy)", "key with a leading space");
        // 埋め込み改行 (テーブルは \\n、ソースは実 LF) が一致する
        expect(tr(u8"このプロジェクトには未保存の変更があります。\n保存しますか?")
                   == "This project has unsaved changes.\nDo you want to save?",
               "key with an embedded newline");
    }

    // ── 未訳キーは日本語キーのままフォールバック ──
    void testFallback()
    {
        beginTest("untranslated keys fall back to the Japanese key itself");
        Localisation::install(Localisation::Language::English);
        const char* missing = u8"このキーは翻訳テーブルに存在しない12345";
        expect(tr(missing) == juce::String::fromUTF8(missing),
               "missing key returns the key unchanged");
    }

    // ── Japanese モードではアプリキーは素通り (元の日本語) ──
    void testJapanesePassThrough()
    {
        beginTest("install(Japanese): app keys pass through unchanged");
        Localisation::install(Localisation::Language::Japanese);
        expect(tr(u8"保存") == juce::String::fromUTF8(u8"保存"),
               "Japanese mode returns the original Japanese key");
        expect(tr(u8"プラグイン管理") == juce::String::fromUTF8(u8"プラグイン管理"),
               "Japanese mode passes app key through");
    }

    // ── displayName ──
    void testDisplayName()
    {
        beginTest("displayName returns the language label");
        expect(Localisation::displayName(Localisation::Language::English) == "English",
               "English label");
        expect(Localisation::displayName(Localisation::Language::Japanese)
                   == juce::String::fromUTF8(u8"日本語"),
               "Japanese label");
        expect(Localisation::displayName(Localisation::Language::SimplifiedChinese)
                   == juce::String::fromUTF8(u8"简体中文"), "zh-Hans label");
        expect(Localisation::displayName(Localisation::Language::TraditionalChinese)
                   == juce::String::fromUTF8(u8"繁體中文"), "zh-Hant label");
        expect(Localisation::displayName(Localisation::Language::Korean)
                   == juce::String::fromUTF8(u8"한국어"), "ko label");
    }
};

static LocalisationTests localisationTests;
}
