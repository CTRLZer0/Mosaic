#include <mosaic/exec/InterpreterProvider.h>

namespace mosaic::exec {

bool InterpreterProvider::isAvailable() {
    return true;
}

bool InterpreterProvider::prepare() {
    return true;
}

bool InterpreterProvider::enableForProcess(mosaic::platform::ProcessId) {
    return true;
}

JITCapabilities InterpreterProvider::capabilities() {
    return {};
}

}  // namespace mosaic::exec
