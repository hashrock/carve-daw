// Everywhere but Apple's systems; see ReducedMotion.mm for those.
#include "ReducedMotion.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace carve::app
{

bool isMotionReduced()
{
   #ifdef _WIN32
    BOOL animates = TRUE;
    return SystemParametersInfoW (SPI_GETCLIENTAREAANIMATION, 0, &animates, 0) != 0 && animates == FALSE;
   #else
    return false;
   #endif
}

} // namespace carve::app
