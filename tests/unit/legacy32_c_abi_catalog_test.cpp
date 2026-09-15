#include <AOT32MemoryArena.h>
#include <CAbi32Catalog.h>
#include <CAbi32RecipeRuntime.h>
#include <Darwin32Syscall.h>
#include <mosaic/vfs/VirtualFileSystem.h>
#include <Legacy32GuestHeap.h>

#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <vector>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/socket.h>
#endif

using namespace mosaic::legacy32;

namespace {

constexpr uint32_t kDataBase = 0x22000000U;
constexpr uint32_t kPageSize = 0x4000U;

void testCatalogContracts() {
    CAbi32Catalog catalog;
    const std::string valid =
        "MOSAIC-C-ABI\t1\n"
        "F\tlibSystem\t_snprintf\tint (char *, unsigned long, const char *, ...)\t"
        "integer\tpointer,integer,pointer\t1\tunspecified\tprintf-buffer\n"
        "D\tCFNetwork\t_kCFNetworkProxiesHTTPEnable\t"
        "const struct __CFString *const\t\t\t0\tn/a\t\n";
    auto status = catalog.loadText(valid);
    assert(status);
    assert(catalog.size() == 2U);

    const auto* function = catalog.find("snprintf");
    assert(function != nullptr);
    assert(function->kind == CAbi32SymbolKind::Function);
    assert(function->variadic);
    assert(function->recipe == "printf-buffer");
    assert(function->parameterAbi.size() == 3U);

    const auto* data = catalog.find("_kCFNetworkProxiesHTTPEnable");
    assert(data != nullptr);
    assert(data->kind == CAbi32SymbolKind::Data);

    status =
        catalog.loadText("MOSAIC-C-ABI\t1\n"
                         "F\tlibSystem\t_snprintf\tint (void)\tinteger\t\t0\tunspecified\tother\n"
                         "D\tlibSystem\t_snprintf\tconst void *\t\t\t0\tn/a\t\n");
    assert(!status);
    assert(catalog.size() == 2U);
    assert(catalog.find("snprintf") != nullptr);
    assert(catalog.find("snprintf")->recipe == "printf-buffer");
}

void testPrintfBufferRecipe() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));

    const std::string format = "%s";
    std::vector<uint8_t> formatBytes(format.begin(), format.end());
    formatBytes.push_back(0U);
    assert(memory.write(kDataBase + 0x100U, formatBytes));

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "printf-buffer";

    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    Arm32State state{};
    state.r[0] = kDataBase + 0x200U;
    state.r[1] = 5U;
    state.r[2] = kDataBase + 0x100U;

    const auto formatter = [](std::string_view, Arm32State&, uint32_t firstWord, bool allowObjects,
                              std::string& output) {
        assert(firstWord == 3U);
        assert(!allowObjects);
        output = "abcdef";
        return mosaic::core::Status::ok();
    };
    auto status = runtime.invoke(contract, state, formatter);
    assert(status);
    assert(state.r[0] == 6U);

    std::vector<uint8_t> bytes(5U);
    assert(memory.read(kDataBase + 0x200U, bytes));
    assert(std::string(reinterpret_cast<const char*>(bytes.data()), 4U) == "abcd");
    assert(bytes[4] == 0U);

    state.r[0] = 0U;
    state.r[1] = 0U;
    state.r[2] = kDataBase + 0x100U;
    status = runtime.invoke(contract, state, formatter);
    assert(status);
    assert(state.r[0] == 6U);
}

void testFortifiedPrintfBufferRecipe() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));

    const std::string format = "%s";
    std::vector<uint8_t> formatBytes(format.begin(), format.end());
    formatBytes.push_back(0U);
    assert(memory.write(kDataBase + 0x180U, formatBytes));

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "printf-buffer-fortified";
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    Arm32State state{};
    state.r[0] = kDataBase + 0x280U;
    state.r[1] = 0U;
    state.r[2] = 8U;
    state.r[3] = kDataBase + 0x180U;

    const auto formatter = [](std::string_view, Arm32State&, uint32_t firstWord, bool allowObjects,
                              std::string& output) {
        assert(firstWord == 4U);
        assert(!allowObjects);
        output = "mosaic";
        return mosaic::core::Status::ok();
    };
    auto status = runtime.invoke(contract, state, formatter);
    assert(status && state.r[0] == 6U);
    std::vector<uint8_t> bytes(7U);
    assert(memory.read(kDataBase + 0x280U, bytes));
    assert(std::string(reinterpret_cast<const char*>(bytes.data()), 6U) == "mosaic");
    assert(bytes[6] == 0U);

    state.r[0] = kDataBase + 0x280U;
    state.r[2] = 4U;
    status = runtime.invoke(contract, state, formatter);
    assert(!status && status.code == mosaic::core::StatusCode::IntegrityFailure);
}

void testVfsChdirRecipe() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-cabi-chdir-" + std::to_string(static_cast<long long>(::getpid())));
    const auto nested = root / "roms";
    std::filesystem::create_directories(nested);
    {
        std::ofstream stream(nested / "game.dat", std::ios::binary);
        stream << "mame";
    }

    mosaic::vfs::VirtualFileSystem vfs;
    vfs.mount("/sandbox", root.string());
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));
    Darwin32SyscallDispatcher files(memory, vfs);
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap, &files);

    const std::string path = "/sandbox/roms";
    assert(memory.write(kDataBase + 0x300U,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(path.c_str()), path.size() + 1U)));
    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "vfs-chdir";
    Arm32State state{};
    state.r[0] = kDataBase + 0x300U;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0U);
    assert(files.workingDirectory() == "/sandbox/roms");
    const auto relative = files.resolveGuestPath("game.dat");
    assert(relative.has_value() && *relative == (nested / "game.dat").string());

    const std::string relativeName = "game.dat";
    assert(memory.write(kDataBase + 0x380U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(relativeName.c_str()), relativeName.size() + 1U)));
    contract.recipe = "fd-open";
    state = {};
    state.r[0] = kDataBase + 0x380U;
    state.r[1] = 0U;
    assert(runtime.invoke(contract, state, {}));
    const uint32_t openedFd = state.r[0];
    assert(openedFd >= 3U && openedFd != std::numeric_limits<uint32_t>::max());
    contract.recipe = "fd-close";
    state.r[0] = openedFd;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0U);

    const std::string missingName = "missing.dat";
    assert(memory.write(kDataBase + 0x3c0U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(missingName.c_str()), missingName.size() + 1U)));
    contract.recipe = "fd-open";
    state = {};
    state.r[0] = kDataBase + 0x3c0U;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == std::numeric_limits<uint32_t>::max());
    contract.recipe = "errno-location";
    assert(runtime.invoke(contract, state, {}));
    const uint32_t errnoPointer = state.r[0];
    std::array<uint8_t, 4> errnoBytes{};
    assert(memory.read(errnoPointer, errnoBytes));
    const uint32_t guestErrno = static_cast<uint32_t>(errnoBytes[0]) |
        (static_cast<uint32_t>(errnoBytes[1]) << 8U) |
        (static_cast<uint32_t>(errnoBytes[2]) << 16U) |
        (static_cast<uint32_t>(errnoBytes[3]) << 24U);
    assert(guestErrno != 0U);
    contract.recipe = "errno-string";
    state.r[0] = guestErrno;
    assert(runtime.invoke(contract, state, {}));
    std::string errorText;
    assert(memory.readCString(state.r[0], 1024U, errorText));
    assert(!errorText.empty());

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

void testMath64Recipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;

    auto storeDouble = [](Arm32State& state, size_t word, double value) {
        uint64_t raw = 0U;
        std::memcpy(&raw, &value, sizeof(raw));
        state.ext[word] = static_cast<uint32_t>(raw);
        state.ext[word + 1U] = static_cast<uint32_t>(raw >> 32U);
    };
    auto loadDouble = [](const Arm32State& state) {
        const uint64_t raw = static_cast<uint64_t>(state.ext[0]) |
                             (static_cast<uint64_t>(state.ext[1]) << 32U);
        double value = 0.0;
        std::memcpy(&value, &raw, sizeof(value));
        return value;
    };

    Arm32State state{};
    contract.recipe = "math-f64-binary";
    contract.symbol = "_pow";
    storeDouble(state, 0U, 3.0);
    storeDouble(state, 2U, 4.0);
    assert(runtime.invoke(contract, state, {}));
    assert(std::abs(loadDouble(state) - 81.0) < 0.0000001);

    contract.recipe = "math-f64-unary";
    contract.symbol = "_floor";
    storeDouble(state, 0U, 3.75);
    assert(runtime.invoke(contract, state, {}));
    assert(loadDouble(state) == 3.0);

    contract.recipe = "math-f64-ldexp";
    storeDouble(state, 0U, 1.5);
    state.r[0] = 3U;
    assert(runtime.invoke(contract, state, {}));
    assert(loadDouble(state) == 12.0);
}

void testScanfStringRecipe() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);

    const std::string input = "12 0x2a 3.5 hello Z";
    const std::string format = "%d %x %f %5s %c";
    assert(memory.write(kDataBase + 0x400U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(input.c_str()), input.size() + 1U)));
    assert(memory.write(kDataBase + 0x480U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(format.c_str()), format.size() + 1U)));

    constexpr uint32_t integerOut = kDataBase + 0x600U;
    constexpr uint32_t hexOut = kDataBase + 0x604U;
    constexpr uint32_t floatOut = kDataBase + 0x608U;
    constexpr uint32_t stringOut = kDataBase + 0x610U;
    constexpr uint32_t charOut = kDataBase + 0x620U;
    constexpr uint32_t stack = kDataBase + 0x1000U;
    std::array<uint8_t, 12> stackArgs{};
    auto put32 = [&](size_t offset, uint32_t value) {
        stackArgs[offset] = static_cast<uint8_t>(value);
        stackArgs[offset + 1U] = static_cast<uint8_t>(value >> 8U);
        stackArgs[offset + 2U] = static_cast<uint8_t>(value >> 16U);
        stackArgs[offset + 3U] = static_cast<uint8_t>(value >> 24U);
    };
    put32(0U, floatOut);
    put32(4U, stringOut);
    put32(8U, charOut);
    assert(memory.write(stack, stackArgs));

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "scanf-string";
    Arm32State state{};
    state.r[0] = kDataBase + 0x400U;
    state.r[1] = kDataBase + 0x480U;
    state.r[2] = integerOut;
    state.r[3] = hexOut;
    state.sp = stack;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 5U);

    auto load32 = [](const std::array<uint8_t, 4>& value) {
        return static_cast<uint32_t>(value[0]) | (static_cast<uint32_t>(value[1]) << 8U) |
               (static_cast<uint32_t>(value[2]) << 16U) |
               (static_cast<uint32_t>(value[3]) << 24U);
    };
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(integerOut, bytes));
    assert(static_cast<int32_t>(load32(bytes)) == 12);
    assert(memory.read(hexOut, bytes));
    assert(load32(bytes) == 0x2aU);
    assert(memory.read(floatOut, bytes));
    uint32_t floatRaw = load32(bytes);
    float floatValue = 0.0f;
    std::memcpy(&floatValue, &floatRaw, sizeof(floatValue));
    assert(std::abs(floatValue - 3.5f) < 0.0001f);
    std::array<uint8_t, 6> stringBytes{};
    assert(memory.read(stringOut, stringBytes));
    assert(std::string(reinterpret_cast<const char*>(stringBytes.data())) == "hello");
    std::array<uint8_t, 1> charBytes{};
    assert(memory.read(charOut, charBytes));
    assert(charBytes[0] == 'Z');
}

void testCTypeRecipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    Arm32State state{};

    contract.recipe = "ctype-tolower";
    state.r[0] = 'Q';
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 'q');
    contract.recipe = "ctype-toupper";
    state.r[0] = 'm';
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 'M');
    contract.recipe = "ctype-maskrune";
    state.r[0] = 'F';
    state.r[1] = 0x00010000U;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0x00010000U);
}

void testFortifiedMemoryRecipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    const std::vector<uint8_t> source{'m', 'o', 's', 'a', 'i', 'c'};
    assert(memory.write(kDataBase + 0x500U, source));

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "guest-memory-copy-checked";
    Arm32State state{};
    state.r[0] = kDataBase + 0x600U;
    state.r[1] = kDataBase + 0x500U;
    state.r[2] = static_cast<uint32_t>(source.size());
    state.r[3] = static_cast<uint32_t>(source.size());
    auto status = runtime.invoke(contract, state, {});
    assert(status);
    std::vector<uint8_t> copied(source.size());
    assert(memory.read(kDataBase + 0x600U, copied));
    assert(copied == source);

    state.r[2] = 7U;
    state.r[3] = 6U;
    status = runtime.invoke(contract, state, {});
    assert(!status);
    assert(status.code == mosaic::core::StatusCode::IntegrityFailure);

    contract.recipe = "guest-memory-set-checked";
    state.r[0] = kDataBase + 0x700U;
    state.r[1] = 0xabU;
    state.r[2] = 4U;
    state.r[3] = 4U;
    assert(runtime.invoke(contract, state, {}));
    std::vector<uint8_t> filled(4U);
    assert(memory.read(kDataBase + 0x700U, filled));
    assert((filled == std::vector<uint8_t>{0xabU, 0xabU, 0xabU, 0xabU}));
}

void testCompilerArithmeticRecipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;

    contract.recipe = "compiler-udiv-u64";
    Arm32State state{};
    const uint64_t lhs = 1000U;
    const uint64_t rhs = 33U;
    state.r[0] = static_cast<uint32_t>(lhs);
    state.r[1] = static_cast<uint32_t>(lhs >> 32U);
    state.r[2] = static_cast<uint32_t>(rhs);
    state.r[3] = static_cast<uint32_t>(rhs >> 32U);
    assert(runtime.invoke(contract, state, {}));
    const uint64_t quotient =
        static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
    assert(quotient == lhs / rhs);

    state.r[2] = 0U;
    state.r[3] = 0U;
    auto status = runtime.invoke(contract, state, {});
    assert(!status && status.code == mosaic::core::StatusCode::InvalidArgument);

    contract.recipe = "compiler-umod-u32";
    state = {};
    state.r[0] = 101U;
    state.r[1] = 9U;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 2U);
}

void testRandomRecipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);
    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;

    contract.recipe = "random-u32";
    Arm32State state{};
    assert(runtime.invoke(contract, state, {}));

    contract.recipe = "random-uniform-u32";
    state.r[0] = 1U;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0U);
    for (uint32_t iteration = 0; iteration < 128U; ++iteration) {
        state.r[0] = 7U;
        assert(runtime.invoke(contract, state, {}));
        assert(state.r[0] < 7U);
    }
}

void testTimeAndPthreadRecipes() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "time-seconds";
    Arm32State state{};
    state.r[0] = kDataBase + 0x780U;
    assert(runtime.invoke(contract, state, {}));
    const uint32_t returnedTime = state.r[0];
    assert(returnedTime != 0U);
    std::array<uint8_t, 4> timeBytes{};
    assert(memory.read(kDataBase + 0x780U, timeBytes));
    const uint32_t storedTime =
        static_cast<uint32_t>(timeBytes[0]) | (static_cast<uint32_t>(timeBytes[1]) << 8U) |
        (static_cast<uint32_t>(timeBytes[2]) << 16U) | (static_cast<uint32_t>(timeBytes[3]) << 24U);
    assert(storedTime == returnedTime);

    constexpr uint32_t mutex = kDataBase + 0x7c0U;
    contract.recipe = "pthread-mutex-lock";
    state.r[0] = mutex;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0U);
    state.r[0] = mutex;
    auto status = runtime.invoke(contract, state, {});
    assert(!status && status.code == mosaic::core::StatusCode::Unsupported);

    contract.recipe = "pthread-mutex-unlock";
    state.r[0] = mutex;
    assert(runtime.invoke(contract, state, {}));
    assert(state.r[0] == 0U);
    state.r[0] = mutex;
    status = runtime.invoke(contract, state, {});
    assert(!status && status.code == mosaic::core::StatusCode::InvalidArgument);

    constexpr uint32_t recursiveAttributes = kDataBase + 0x800U;
    constexpr uint32_t recursiveMutex = kDataBase + 0x840U;
    contract.recipe = "pthread-mutexattr-init";
    state.r[0] = recursiveAttributes;
    assert(runtime.invoke(contract, state, {}));
    contract.recipe = "pthread-mutexattr-settype";
    state.r[0] = recursiveAttributes;
    state.r[1] = 2U;
    assert(runtime.invoke(contract, state, {}));
    contract.recipe = "pthread-mutex-init";
    state.r[0] = recursiveMutex;
    state.r[1] = recursiveAttributes;
    assert(runtime.invoke(contract, state, {}));
    contract.recipe = "pthread-mutex-lock";
    state.r[0] = recursiveMutex;
    assert(runtime.invoke(contract, state, {}));
    state.r[0] = recursiveMutex;
    assert(runtime.invoke(contract, state, {}));
    contract.recipe = "pthread-mutex-unlock";
    state.r[0] = recursiveMutex;
    assert(runtime.invoke(contract, state, {}));
    assert(runtime.pthreadRuntime().mutexLocked(recursiveMutex));
    state.r[0] = recursiveMutex;
    assert(runtime.invoke(contract, state, {}));
    assert(!runtime.pthreadRuntime().mutexLocked(recursiveMutex));
}

void testSocketRecipeOwnership() {
#if defined(__APPLE__)
    AOT32MemoryArena memory;
    assert(memory.reserve());
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "socket-create";
    Arm32State state{};
    state.r[0] = AF_INET;
    state.r[1] = SOCK_STREAM;
    state.r[2] = 0U;
    auto status = runtime.invoke(contract, state, {});
    assert(status);
    const int32_t descriptor = static_cast<int32_t>(state.r[0]);
    assert(descriptor >= 0x60000000 && descriptor < 0x70000000);

    contract.recipe = "fd-close";
    state.r[0] = static_cast<uint32_t>(descriptor);
    status = runtime.invoke(contract, state, {});
    assert(status);
    assert(static_cast<int32_t>(state.r[0]) == 0);

    state.r[0] = static_cast<uint32_t>(descriptor);
    status = runtime.invoke(contract, state, {});
    assert(!status);
    assert(status.code == mosaic::core::StatusCode::Unsupported);
#endif
}

void testBlockByrefRecipe() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kPageSize, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32GuestHeap heap(memory);
    CAbi32RecipeRuntime runtime(memory, heap);

    constexpr uint32_t byref = kDataBase + 0x300U;
    constexpr uint32_t destination = kDataBase + 0x380U;
    std::array<uint8_t, 16> layout{};
    auto store32 = [](std::span<uint8_t> bytes, uint32_t value) {
        bytes[0] = static_cast<uint8_t>(value);
        bytes[1] = static_cast<uint8_t>(value >> 8U);
        bytes[2] = static_cast<uint8_t>(value >> 16U);
        bytes[3] = static_cast<uint8_t>(value >> 24U);
    };
    store32(std::span<uint8_t>(layout).subspan(4, 4), byref);
    store32(std::span<uint8_t>(layout).subspan(8, 4), 0U);
    store32(std::span<uint8_t>(layout).subspan(12, 4), 16U);
    assert(memory.write(byref, layout));

    CAbi32Record contract;
    contract.kind = CAbi32SymbolKind::Function;
    contract.recipe = "block-object-assign";
    Arm32State state{};
    state.r[0] = destination;
    state.r[1] = byref;
    state.r[2] = 8U;
    auto status = runtime.invoke(contract, state, {});
    assert(status);

    std::array<uint8_t, 4> pointerBytes{};
    assert(memory.read(destination, pointerBytes));
    const uint32_t promoted = static_cast<uint32_t>(pointerBytes[0]) |
                              (static_cast<uint32_t>(pointerBytes[1]) << 8U) |
                              (static_cast<uint32_t>(pointerBytes[2]) << 16U) |
                              (static_cast<uint32_t>(pointerBytes[3]) << 24U);
    assert(promoted != 0U && promoted != byref);

    contract.recipe = "block-object-dispose";
    state.r[0] = byref;
    state.r[1] = 8U;
    assert(runtime.invoke(contract, state, {}));
    state.r[0] = promoted;
    assert(runtime.invoke(contract, state, {}));
    status = runtime.invoke(contract, state, {});
    assert(!status);
}

} // namespace

int main() {
    testCatalogContracts();
    testPrintfBufferRecipe();
    testFortifiedPrintfBufferRecipe();
    testVfsChdirRecipe();
    testScanfStringRecipe();
    testMath64Recipes();
    testCTypeRecipes();
    testFortifiedMemoryRecipes();
    testCompilerArithmeticRecipes();
    testRandomRecipes();
    testTimeAndPthreadRecipes();
    testSocketRecipeOwnership();
    testBlockByrefRecipe();
    return 0;
}
