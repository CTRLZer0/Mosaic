#include <Darwin32Syscall.h>
#include <Legacy32FoundationFileBridge.h>

#include <mosaic/vfs/VirtualFileSystem.h>

#include <cassert>
#include <cstring>
#include <string>
#include <unordered_map>

using namespace mosaic::legacy32;

namespace {

class FakeStrings final : public ObjC32HostRuntime {
  public:
    uintptr_t resolveClass(std::string_view) override { return 0; }
    uintptr_t resolveMetaClass(std::string_view) override { return 0; }
    uintptr_t resolveSelector(std::string_view) override { return 0; }
    mosaic::core::Status selectorName(uintptr_t, std::string&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }
    mosaic::core::Status createString(std::string_view value, uintptr_t& object) override {
        object = next_;
        next_ += 0x10U;
        strings_[object] = std::string(value);
        return mosaic::core::Status::ok();
    }
    mosaic::core::Status stringValue(uintptr_t object, std::string& value) override {
        const auto it = strings_.find(object);
        if (it == strings_.end())
            return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound, "string");
        value = it->second;
        return mosaic::core::Status::ok();
    }
    mosaic::core::Status cstringValue(uintptr_t, size_t, std::string&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }
    mosaic::core::Status className(uintptr_t, bool, std::string&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }
    mosaic::core::Status describeMethod(uintptr_t, std::string_view, bool,
                                        ObjC32HostMethod&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }
    mosaic::core::Status invoke(uintptr_t, const ObjC32HostMethod&,
                                std::span<const ObjC32HostArgument>, ObjC32HostResult&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported, "unused");
    }

  private:
    uintptr_t next_ = 0x10000000U;
    std::unordered_map<uintptr_t, std::string> strings_;
};

ObjC32HostArgument pathArgument(FakeStrings& strings, std::string_view path) {
    uintptr_t object = 0;
    assert(strings.createString(path, object));
    ObjC32HostArgument argument;
    argument.type.kind = BridgeValueKind::Object;
    argument.type.size = sizeof(uintptr_t);
    argument.bytes.resize(sizeof(uintptr_t));
    std::memcpy(argument.bytes.data(), &object, sizeof(object));
    return argument;
}

std::string argumentString(FakeStrings& strings, const ObjC32HostArgument& argument) {
    uintptr_t object = 0;
    std::memcpy(&object, argument.bytes.data(), sizeof(object));
    std::string value;
    assert(strings.stringValue(object, value));
    return value;
}

} // namespace

int main() {
    GuestAddressSpace memory;
    mosaic::vfs::VirtualFileSystem vfs;
    vfs.mount("/Users/mosaic", "/private/tmp/mosaic-legacy32-home");
    vfs.mount("/var/mobile", "/private/tmp/mosaic-legacy32-home");
    Darwin32SyscallDispatcher files(memory, vfs);
    FakeStrings strings;
    Legacy32FoundationFileBridge bridge(&files, &strings);

    std::vector<ObjC32HostArgument> args;
    args.push_back(pathArgument(strings, "/Users/mosaic/Library/Caches/catalog.db"));
    assert(bridge.rewritePathArguments("NSFileManager", "fileExistsAtPath:", args));
    assert(argumentString(strings, args[0]) ==
           "/private/tmp/mosaic-legacy32-home/Library/Caches/catalog.db");

    args.clear();
    args.push_back(pathArgument(strings, "/var/mobile/Documents/source"));
    args.push_back(pathArgument(strings, "/Users/mosaic/Documents/destination"));
    args.push_back({});
    assert(bridge.rewritePathArguments("NSFileManager", "moveItemAtPath:toPath:error:", args));
    assert(argumentString(strings, args[0]) ==
           "/private/tmp/mosaic-legacy32-home/Documents/source");
    assert(argumentString(strings, args[1]) ==
           "/private/tmp/mosaic-legacy32-home/Documents/destination");

    args.clear();
    args.push_back(pathArgument(strings, "/Users/mosaic/Documents/note.txt"));
    args.push_back({});
    args.push_back({});
    assert(bridge.rewritePathArguments("NSString", "writeToFile:atomically:encoding:error:", args));
    assert(argumentString(strings, args[0]) ==
           "/private/tmp/mosaic-legacy32-home/Documents/note.txt");

    args.clear();
    args.push_back(pathArgument(strings, "/Users/mosaic/Documents/notes.json"));
    args.push_back({});
    assert(bridge.rewritePathArguments("NSConcreteData", "writeToFile:atomically:", args));
    assert(argumentString(strings, args[0]) ==
           "/private/tmp/mosaic-legacy32-home/Documents/notes.json");

    args.clear();
    args.push_back(pathArgument(strings, "/var/mobile/Documents/notes.json"));
    assert(bridge.rewritePathArguments("NSData", "dataWithContentsOfFile:", args));
    assert(argumentString(strings, args[0]) ==
           "/private/tmp/mosaic-legacy32-home/Documents/notes.json");

    args.clear();
    args.push_back(pathArgument(strings, "/Users/mosaic/Documents"));
    const auto cwdBefore = args[0].bytes;
    assert(bridge.rewritePathArguments("NSFileManager", "changeCurrentDirectoryPath:", args));
    assert(args[0].bytes == cwdBefore);

    args.clear();
    args.push_back(pathArgument(strings, "/Users/mosaic/Documents/link"));
    const auto symlinkBefore = args[0].bytes;
    args.push_back({});
    assert(bridge.rewritePathArguments("NSFileManager",
                                       "destinationOfSymbolicLinkAtPath:error:", args));
    assert(args[0].bytes == symlinkBefore);

    args.clear();
    args.push_back(pathArgument(strings, "/etc/passwd"));
    const auto status = bridge.rewritePathArguments("NSFileManager", "fileExistsAtPath:", args);
    assert(!status && status.code == mosaic::core::StatusCode::NotFound);
    return 0;
}
