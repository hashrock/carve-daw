#include "PhoneLayout.h"

namespace carve::app
{

PhoneLayout PhoneLayout::layOut (const Request& request)
{
    // As tall as the details need, but never the whole view: a strip of it
    // stays in sight to say what the sheet is about.
    constexpr int sheetHeight = 440;
    constexpr int leastViewLeft = 96;

    PhoneLayout result;
    auto area = request.area;

    result.tabs = area.removeFromTop (request.tabsHeight);
    result.transport = area.removeFromBottom (transportHeight);
    result.window = area.withTrimmedTop (request.modeRowHeight);

    if (request.windowUp)
        result.modeRow = area.removeFromTop (request.modeRowHeight);

    result.topBar = area.removeFromTop (request.topBarHeight);

    if (! request.windowUp)
        result.modeRow = area.removeFromTop (request.modeRowHeight);

    result.view = area;

    const auto height = juce::jlimit (0, sheetHeight, area.getHeight() - leastViewLeft);
    const auto shown = juce::roundToInt (request.details.getAmount() * (float) height);
    result.sheet = area.withTop (area.getBottom() - shown).withHeight (height);
    return result;
}

} // namespace carve::app
