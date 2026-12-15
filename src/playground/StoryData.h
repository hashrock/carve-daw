#pragma once

// Made-up data more than one story file uses: a UTAU voicebank (an oto.ini
// in a temporary folder, no recordings) and a melody with lyrics.

#include "model/SongModel.h"
#include "voice/Voicebank.h"

namespace carve::playground
{

// A bank that sings Japanese kana, CV (one recording per kana) or CVVC
// (those, plus a vowel-to-consonant recording between notes).
inline std::shared_ptr<const voice::Voicebank> makeBank (bool cvvc)
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile (cvvc ? "carve-playground-bank-cvvc" : "carve-playground-bank-cv");
    folder.createDirectory();

    juce::String oto;
    const char* const kana[] = { "あ", "い", "う", "え", "お", "さ", "く", "ら", "や", "よ", "の", "そ", "は", "み", "わ" };

    for (auto* k : kana)
    {
        const auto alias = juce::String::fromUTF8 (k);
        const auto isVowel = alias == juce::String::fromUTF8 ("あ") || alias == juce::String::fromUTF8 ("い")
                          || alias == juce::String::fromUTF8 ("う") || alias == juce::String::fromUTF8 ("え")
                          || alias == juce::String::fromUTF8 ("お");

        // file=alias,offset,consonant,cutoff,preutterance,overlap
        oto << alias << ".wav=" << (cvvc ? "- " : "") << alias << ","
            << (isVowel ? "20,40,-200,15,5" : "30,110,-220,90,30") << "\n";

        if (cvvc)   // the plain CV too, for a note after a rest
            oto << alias << "_.wav=" << alias << ",30,110,-220,90,30\n";
    }

    if (cvvc)
        for (auto* v : { "a", "i", "u", "e", "o" })
            for (auto* c : { "s", "k", "r", "y", "n", "w", "h", "m" })
                oto << v << "_" << c << ".wav=" << v << " " << c << ",10,60,-160,60,25\n";

    folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");

    juce::String error;
    auto bank = voice::Voicebank::load (folder, error);
    jassert (bank != nullptr);
    return bank;
}

// A Korean CVVC bank, with the recordings hangulLine is sung from.
inline std::shared_ptr<const voice::Voicebank> makeKoreanBank()
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-playground-bank-ko");
    folder.createDirectory();
    juce::String oto;

    for (auto* alias : { "- a", "ga", "geu", "geo", "nyeo", "ha", "se", "yo", "sa", "ra", "he", "chi" })
        oto << "x.wav=" << alias << ",30,110,-300,60,20\n";

    for (auto* alias : { "a N", "N n", "eo NG", "NG h", "a s", "e y", "o s", "a r", "a NG", "a t", "eu g", "eo g", "o R", "i R" })
        oto << "x.wav=" << alias << ",10,130,-140,110,50\n";

    folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");

    juce::String error;
    auto bank = voice::Voicebank::load (folder, error);
    jassert (bank != nullptr);
    return bank;
}

struct SungNote
{
    double start, length;
    int pitch;
    const char* lyric;
};

// さくら さくら やよいの そらは, roughly.
inline const SungNote sakura[] = {
    { 0.0, 1.0, 69, "さ" }, { 1.0, 1.0, 69, "く" }, { 2.0, 2.0, 71, "ら" },
    { 4.0, 1.0, 69, "さ" }, { 5.0, 1.0, 69, "く" }, { 6.0, 2.0, 71, "ら" },
    { 8.0, 1.0, 69, "や" }, { 9.0, 1.0, 71, "よ" }, { 10.0, 1.0, 72, "い" }, { 11.0, 1.0, 71, "の" },
    { 12.0, 1.0, 69, "そ" }, { 13.0, 0.5, 71, "ら" }, { 13.5, 0.5, 69, "わ" }, { 14.0, 2.0, 65, "あ" },
};

inline const SungNote hangulLine[] = {
    { 0.0, 1.0, 69, "안" }, { 1.0, 1.0, 71, "녕" }, { 2.0, 1.0, 72, "하" }, { 3.0, 1.0, 71, "세" }, { 4.0, 2.0, 69, "요" },
    { 6.0, 1.0, 69, "사" }, { 7.0, 1.0, 71, "랑" }, { 8.0, 1.0, 72, "해" }, { 9.0, 2.0, 71, "요" },
    { 12.0, 1.0, 69, "같" }, { 13.0, 1.0, 71, "이" }, { 14.0, 2.0, 69, "-" },
};

} // namespace carve::playground
