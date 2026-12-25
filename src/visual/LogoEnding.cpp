#include "LogoEnding.h"

#include <array>
#include <cmath>
#include <vector>

namespace carve::visual
{

namespace
{
    // The logo's own project made this as a film, and these are its numbers:
    // the mark in the units of carve.svg, the times in seconds.
    constexpr float markLeft = 5.0f, markRight = 95.0f, markTop = 26.0f, markBottom = 75.0f;
    constexpr float notchX = 50.625f, notchDepth = 12.0f;

    // How far a notch reaches to either side for each unit of its depth.
    constexpr float slopeLeft = (notchX - 43.0f) / notchDepth, slopeRight = (58.25f - notchX) / notchDepth;

    constexpr int numLines = 12;
    constexpr float lineHeight = (markBottom - markTop) / (float) numLines;   // when they have closed up

    // "Carve" in Host Grotesk 500 (SIL Open Font License 1.1; see NOTICE.md),
    // as outlines, the round letters brought to the same height as the flat
    // ones. In the font's units: the capital 700 high, from the baseline up.
    struct Letter
    {
        float x, left, right;   // where it starts, and its ink from there
        const char* outline;    };

    constexpr float capital = 700.0f, inkLeft = 32.0f, inkRight = 2613.0f;

    const Letter letters[] {
        { 0.0f, 32.0f, 671.0f,
          "m 369 0 q 265 0 189 -43.99 q 113 -87.98 72.5 -166.78 q 32 -245.58 32 -349.03 q 32 -453.45 72.5 "
          "-532.25 q 113 -611.05 189 -655.52 q 265 -700 369 -700 q 493 -700 571 -641.51 q 649 -583.01 670 "
          "-477.62 l 548 -477.62 q 535 -536.6 489.5 -570.44 q 444 -604.28 368 -604.28 q 299 -604.28 249 -573.83 "
          "q 199 -543.37 171.5 -485.84 q 144 -428.31 144 -349.03 q 144 -269.75 171.5 -213.19 q 199 -156.63 249 "
          "-125.69 q 299 -94.75 368 -94.75 q 444 -94.75 489 -127.62 q 534 -160.5 549 -221.41 l 671 -221.41 q "
          "650 -116.02 571.5 -58.01 q 493 0 369 0 z" },
        { 671.0f, 34.0f, 533.0f,
          "m 214 0 q 156 0 115.5 -19.55 q 75 -39.11 54.5 -71.54 q 34 -103.97 34 -142.12 q 34 -217.48 91 -258.49 "
          "q 148 -299.51 241 -299.51 q 283 -299.51 316 -293.31 q 349 -287.11 370 -280.43 l 370 -302.37 q 370 "
          "-357.69 338.5 -384.4 q 307 -411.11 255 -411.11 q 216 -411.11 186 -395.85 q 156 -380.58 148 -342.43 l "
          "42 -342.43 q 48 -393.94 78.5 -427.8 q 109 -461.66 155 -478.83 q 201 -496 255 -496 q 363 -496 421.5 "
          "-444.49 q 480 -392.98 480 -302.37 l 480 -175 q 480 -137 484.5 -120 q 489 -103 499.5 -98.5 q 510 -94 "
          "528 -94 l 533 -94 l 533 0 l 509 0 q 459 0 425.5 -15 q 392 -30 379 -75 q 355 -47.69 314 -23.85 q 273 "
          "0 214 0 z m 236 -82.03 q 274 -82.03 301 -99.68 q 328 -117.32 344.5 -146.42 q 361 -175.51 365 -208.89 q "
          "343 -214.62 313 -220.34 q 283 -226.06 252 -226.06 q 199 -226.06 172 -205.08 q 145 -184.09 145 "
          "-149.75 q 145 -120.18 169 -101.11 q 193 -82.03 236 -82.03 z" },
        { 1224.0f, 50.0f, 347.0f,
          "m 160 0 l 50 0 l 50 -496 l 160 -496 l 160 -415.65 q 178 -453.34 208 -474.67 q 238 -496 278 -496 l "
          "347 -496 l 347 -397.79 l 267 -397.79 q 233 -397.79 209 -379.44 q 185 -361.09 172.5 -322.4 q 160 "
          "-283.71 160 -224.19 z" },
        { 1588.0f, 26.0f, 527.0f,
          "m 342 0 l 211 0 l 26 -496 l 141 -496 l 277 -105 l 412 -496 l 527 -496 z" },
        { 2091.0f, 27.0f, 522.0f,
          "m 279 0 q 205 0 148.5 -31 q 92 -62 59.5 -117.32 q 27 -172.65 27 -246.09 q 27 -319.54 59 -376.29 q 91 "
          "-433.05 148 -464.52 q 205 -496 280 -496 q 353 -496 407.5 -465.48 q 462 -434.95 492 -383.45 q 522 "
          "-331.94 522 -268.03 l 522 -248 q 522 -236.55 520 -223.2 l 135 -223.2 q 138 -184.09 155 -155.48 q 175 "
          "-121.14 207.5 -103.97 q 240 -86.8 279 -86.8 q 323 -86.8 353 -105.88 q 383 -124.95 397 -157.38 l 508 "
          "-157.38 q 495 -112.55 463.5 -76.78 q 432 -41.02 385.5 -20.51 q 339 0 279 0 z m 137 -293.78 l 412 "
          "-293.78 q 409 -347.2 371.5 -378.68 q 334 -410.15 280 -410.15 q 241 -410.15 208 -393.46 q 175 -376.77 "
          "155 -345.29 q 142 -323.35 137 -293.78 z" },
    };

    constexpr float wordScale = (markBottom - markTop) / capital;
    constexpr float wordX = markRight + 16.0f - inkLeft * wordScale;
    constexpr float logoCentre = (markLeft + wordX + inkRight * wordScale) / 2.0f;

    const std::vector<juce::Path>& getLetters()
    {
        static const auto paths = []
        {
            std::vector<juce::Path> made;

            for (const auto& letter : letters)
            {
                juce::Path path;
                path.restoreFromString (letter.outline);
                path.applyTransform (juce::AffineTransform::scale (wordScale).translated (wordX + letter.x * wordScale, markBottom));
                made.push_back (std::move (path));
            }

            return made;
        }();

        return paths;
    }

    float mix (float a, float b, float amount)  { return a + (b - a) * amount; }

    // How far `t` is on its way from `start` to `end`.
    float along (double t, double start, double end)  { return (float) juce::jlimit (0.0, 1.0, (t - start) / (end - start)); }

    // A sine's ease: nothing in it is sudden.
    float soft (float p)  { return (1.0f - std::cos (juce::MathConstants<float>::pi * p)) / 2.0f; }

    float inOut (float p)     { return p < 0.5f ? 16.0f * std::pow (p, 5.0f) : 1.0f - std::pow (2.0f - 2.0f * p, 5.0f) / 2.0f; }
    float outQuint (float p)  { return 1.0f - std::pow (1.0f - p, 5.0f); }

    juce::Path makeMark()
    {
        juce::Path mark;
        mark.startNewSubPath (markLeft, markTop);
        mark.lineTo (43.0f, markTop);
        mark.lineTo (notchX, markTop + notchDepth);
        mark.lineTo (58.25f, markTop);
        mark.lineTo (markRight, markTop);
        mark.lineTo (markRight, markBottom);
        mark.lineTo (markLeft, markBottom);
        mark.closeSubPath();
        return mark;
    }

    // One line with its notch, `width` thick measured downwards, so that lines
    // as thick as they are apart leave no gap. `even` thickens the notch's
    // slopes to look as thick as the rest, which only a thin line wants.
    juce::Path makeLine (float y, float x, float depth, float width, float even)
    {
        const auto at = [] (float value) { return juce::jlimit (markLeft, markRight, value); };
        const auto slope = (slopeLeft + slopeRight) / 2.0f;
        const auto under = depth + (std::hypot (1.0f, slope) / slope - 1.0f) * width * even;

        juce::Path line;
        line.startNewSubPath (markLeft, y);
        line.lineTo (at (x - depth * slopeLeft), y);
        line.lineTo (x, y + depth);
        line.lineTo (at (x + depth * slopeRight), y);
        line.lineTo (markRight, y);
        line.lineTo (markRight, y + width);
        line.lineTo (at (x + under * slopeRight), y + width);
        line.lineTo (x, y + under + width);
        line.lineTo (at (x - under * slopeLeft), y + width);
        line.lineTo (markLeft, y + width);
        line.closeSubPath();
        return line;
    }

    // The lines open out of one, a wave goes down through their notches, and
    // they close up into the mark.
    void drawLines (juce::Graphics& g, double t, float closing, float filling)
    {
        juce::Graphics::ScopedSaveState clip (g);
        const auto drawn = soft (along (t, 0.0, 0.45));
        juce::Path window;
        window.addRectangle (50.0f - 46.0f * drawn, -300.0f, 92.0f * drawn, 300.0f + mix (400.0f, markBottom, soft (along (t, 1.6, 2.5))));
        g.reduceClipRegion (window);

        const auto open = soft (along (t, 0.3, 1.1)), swing = 21.0f * soft (along (t, 0.4, 1.3));
        const auto width = mix (mix (2.0f, 1.7f, closing), lineHeight + 0.9f, filling);

        // From the bottom up: each hides the one under it behind its notch.
        for (int i = numLines; --i >= 0;)
        {
            const auto settled = soft (along (t, 1.6 + i * 0.02, 2.45 + i * 0.02));
            const auto y = mix (50.5f + ((float) i - (numLines - 1) / 2.0f) * 5.2f * open - 3.0f, markTop + (float) i * lineHeight, settled);
            const auto x = mix (notchX + swing * (float) std::sin (t * 2.4 - i * 0.6), notchX, settled);
            const auto depth = mix (7.0f, notchDepth, settled);

            juce::Path notch;
            notch.addTriangle (x - depth * slopeLeft, y, x, y + depth, x + depth * slopeRight, y);
            g.setColour (juce::Colours::black);
            g.fillPath (notch);
            g.setColour (juce::Colours::white);
            g.fillPath (makeLine (y, x, depth, width, 1.0f - closing));
        }
    }

    // The letters come as the same lines, one letter after another.
    void drawWord (juce::Graphics& g, double t)
    {
        g.setColour (juce::Colours::white);

        for (size_t i = 0; i < std::size (letters); ++i)
        {
            const auto start = 2.3 + (double) i * 0.06;
            const auto shown = outQuint (along (t, start, start + 0.45));

            if (shown <= 0.0f)
                continue;

            const auto& letter = letters[i];
            const auto left = wordX + (letter.x + letter.left) * wordScale - 1.0f;
            const auto width = ((letter.right - letter.left) * wordScale + 2.0f) * shown;
            const auto thickness = mix (1.7f, lineHeight + 0.9f, inOut (along (t, start + 0.1, start + 0.75)));

            juce::Path lines;

            for (int line = 0; line < numLines; ++line)
                lines.addRectangle (left, markTop + (float) line * lineHeight, width, thickness);

            juce::Graphics::ScopedSaveState clip (g);
            g.reduceClipRegion (getLetters()[i]);
            g.fillPath (lines);
        }
    }
} // namespace

void drawLogoEnding (juce::Graphics& g, juce::Rectangle<float> area, double seconds, bool onBlack)
{
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area.getSmallestIntegerContainer());

    if (onBlack)
        g.fillAll (juce::Colours::black);

    // As large as in the film: for a frame 1920 across, or an upright one,
    // where it takes more of the width.
    const auto perUnit = area.getWidth() / (area.getWidth() > area.getHeight() ? 1920.0f : 1700.0f);
    const auto closing = soft (along (seconds, 1.6, 2.7));

    g.addTransform (juce::AffineTransform::translation (-mix (50.0f, logoCentre, closing), -50.5f)
                        .scaled (mix (8.6f, 4.4f, closing) * perUnit)
                        .translated (area.getCentre()));

    const auto mark = makeMark();

    if (seconds >= 3.55)
    {
        g.setColour (juce::Colours::white);
        g.fillPath (mark);

        for (const auto& letter : getLetters())
            g.fillPath (letter);

        return;
    }

    const auto filling = soft (along (seconds, 2.45, 3.1));
    drawLines (g, seconds, closing, filling);

    // What the lines leave between them, where they meet, goes under this.
    g.setColour (juce::Colours::white.withAlpha (inOut (along (filling, 0.75, 1.0))));
    g.fillPath (mark);
    drawWord (g, seconds);
}

} // namespace carve::visual
