// Shulker box tooltips list everything inside, merged by item and sorted by count, instead of the first five.
// Hooks the function ShulkerBoxBlockItem::appendFormattedHovertext calls to write the list (found through its
// vtable) and replaces the text it made. The text is the game's std::string, so it is allocated with the game's
// own operator new.
#pragma once

#include <string>

namespace lamium::game::shulkertip {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see the status). */
bool install(std::string &status);

void set(bool on, bool chineseNames);

/** Lists written so far. */
int written();

} // namespace lamium::game::shulkertip
