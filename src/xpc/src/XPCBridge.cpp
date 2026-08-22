#include <mosaic/xpc/XPCBridge.h>

namespace mosaic::xpc {

std::shared_ptr<Connection> XPCBridge::connect(const std::string& serviceName) {
    auto connection = std::make_shared<Connection>();
    connection->serviceName = serviceName;
    connection->established = false;
    return connection;
}

}  // namespace mosaic::xpc
