#pragma once

#include <rapidcheck.h>

#include "model/ModelProblems.h"

// model::findModelProblems as an assertion, for the tests that edit or load a
// song. Inside a property, so a failing case prints which rule broke before
// RapidCheck shrinks it; describeModelProblems is the same list as one string,
// for an example test to CHECK against "".

namespace carve::test
{

inline juce::String describeModelProblems (const model::Song& song)
{
    juce::String text;

    for (const auto& problem : model::findModelProblems (song))
        text << "\n  " << problem;

    return text;
}

inline void requireNoModelProblems (const model::Song& song)
{
    const auto problems = describeModelProblems (song);

    if (problems.isNotEmpty())
        RC_LOG() << "model problems:" << problems.toStdString() << "\n";

    RC_ASSERT (problems.isEmpty());
}

} // namespace carve::test
