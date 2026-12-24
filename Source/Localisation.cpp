// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "Localisation.h"
#include "TranslationData.h"   // CMake が作る

namespace Localisation
{

void install(Language lang)
{
    // 訳は Source/Translations/ の文字のファイル (CMake がアプリに埋め込む)
    using namespace TranslationData;
    const auto table = [lang]
    {
        switch (lang)
        {
            case Language::English:            return juce::String::fromUTF8(en_txt,     en_txtSize);
            case Language::SimplifiedChinese:  return juce::String::fromUTF8(zhHans_txt, zhHans_txtSize);
            case Language::TraditionalChinese: return juce::String::fromUTF8(zhHant_txt, zhHant_txtSize);
            case Language::Korean:             return juce::String::fromUTF8(ko_txt,     ko_txtSize);
            case Language::Japanese:           break;
        }
        return juce::String::fromUTF8(ja_txt, ja_txtSize);
    }();
    juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings(table, /*ignoreCaseOfKeys*/ false));
}

static juce::File languageStoreFile()
{
    auto root = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                    .getChildFile("Utawave");
    root.createDirectory();
    return root.getChildFile("language.txt");
}

juce::String getSavedLanguageCode()
{
    switch (getSavedLanguage())
    {
        case Language::Japanese:           return "ja";
        case Language::English:            return "en";
        case Language::SimplifiedChinese:  return "zh-Hans";
        case Language::TraditionalChinese: return "zh-Hant";
        case Language::Korean:             return "ko";
    }
    return "en";
}

Language getSavedLanguage()
{
    auto f = languageStoreFile();
    if (f.existsAsFile())
    {
        // ユーザが明示的に選んだ言語を優先
        const auto txt = f.loadFileAsString().trim().toLowerCase();
        if (txt == "english"  || txt == "en")                     return Language::English;
        if (txt == "japanese" || txt == "ja")                     return Language::Japanese;
        if (txt == "zh-hans"  || txt == "zh-cn" || txt == "zhs")  return Language::SimplifiedChinese;
        if (txt == "zh-hant"  || txt == "zh-tw" || txt == "zht")  return Language::TraditionalChinese;
        if (txt == "korean"   || txt == "ko")                     return Language::Korean;
    }
    // 初回起動 (未保存): システム言語に合わせる。
    const auto sys = juce::SystemStats::getUserLanguage().toLowerCase();
    if (sys.startsWith("ja")) return Language::Japanese;
    if (sys.startsWith("ko")) return Language::Korean;
    if (sys.startsWith("zh"))
    {
        // 繁体圏 (台湾/香港/マカオ) は繁体、それ以外 (中国/シンガポール等) は簡体
        if (sys.contains("hant") || sys.contains("tw") || sys.contains("hk") || sys.contains("mo"))
            return Language::TraditionalChinese;
        return Language::SimplifiedChinese;
    }
    return Language::English;
}

void saveLanguage(Language lang)
{
    const char* code = "japanese";
    switch (lang)
    {
        case Language::English:            code = "english"; break;
        case Language::SimplifiedChinese:  code = "zh-hans"; break;
        case Language::TraditionalChinese: code = "zh-hant"; break;
        case Language::Korean:             code = "korean";  break;
        case Language::Japanese:
        default:                           code = "japanese"; break;
    }
    languageStoreFile().replaceWithText(code);
}

juce::String displayName(Language lang)
{
    switch (lang)
    {
        case Language::English:            return "English";
        case Language::SimplifiedChinese:  return juce::String::fromUTF8(u8"简体中文");
        case Language::TraditionalChinese: return juce::String::fromUTF8(u8"繁體中文");
        case Language::Korean:             return juce::String::fromUTF8(u8"한국어");
        case Language::Japanese:
        default:                           return juce::String::fromUTF8(u8"日本語");
    }
}

} // namespace Localisation
