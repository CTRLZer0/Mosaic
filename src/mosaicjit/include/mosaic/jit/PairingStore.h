#pragma once

#include <string>

namespace mosaic::jit {

class PairingStore {
public:
    static std::string defaultPairingFilePath();
    static bool isPairingReadable(const std::string& path);
};

}  // namespace mosaic::jit
