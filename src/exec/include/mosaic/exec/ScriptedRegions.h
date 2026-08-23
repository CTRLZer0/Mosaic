#pragma once

#include <cstddef>

namespace mosaic::exec {

void setScriptedRegionsActive(bool active);
bool scriptedRegionsActive();
bool debuggerAttached();
bool prepareScriptedRegion(void* address, size_t length);
void detachScriptedRegions();

}  // namespace mosaic::exec
