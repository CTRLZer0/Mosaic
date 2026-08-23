#include <mosaic/jit/PairingStore.h>

#include <cstdlib>
#include <cstdio>

namespace mosaic::jit {

std::string PairingStore::defaultPairingFilePath() {
    const char* home = std::getenv("HOME");
    if (!home) {
        return {};
    }
    return std::string(home) + "/Documents/StikJIT/pairingFile.plist";
}

bool PairingStore::isPairingReadable(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        return false;
    }
    std::fclose(file);
    return true;
}

}  // namespace mosaic::jit
