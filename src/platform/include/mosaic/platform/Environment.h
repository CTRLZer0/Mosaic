#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace mosaic::platform {

void setEnvironmentVariable(const char* name, const char* value);
void unsetEnvironmentVariable(const char* name);
char** environmentEntries();
std::vector<const char*> environmentPointers();

}  // namespace mosaic::platform
