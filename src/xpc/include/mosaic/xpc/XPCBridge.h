#pragma once

#include <memory>
#include <string>

namespace mosaic::xpc {

struct Connection {
    std::string serviceName;
    bool established = false;
};

class XPCBridge {
public:
    std::shared_ptr<Connection> connect(const std::string& serviceName);
};

}  // namespace mosaic::xpc
