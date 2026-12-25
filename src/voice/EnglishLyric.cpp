#include "EnglishLyric.h"

#include <carve_singing.h>

namespace carve::voice::english
{

void setDictionary (const char* text, std::size_t size)  { carve_english_set_dictionary ({ text, size }); }
bool hasDictionary()                                     { return carve_english_has_dictionary(); }
bool isExtender (const std::string& lyric)               { return carve_english_is_extender ({ lyric.data(), lyric.size() }); }

} // namespace carve::voice::english
