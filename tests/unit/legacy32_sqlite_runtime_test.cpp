#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>
#include <Legacy32GuestHeap.h>
#include <Legacy32SQLiteRuntime.h>
#include <mosaic/vfs/VirtualFileSystem.h>

#include <sqlite3.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace mosaic::legacy32;

namespace {
constexpr uint32_t kDataBase = 0x00100000U;
constexpr uint32_t kDataSize = 0x00020000U;

void writeCString(AOT32MemoryArena& memory, uint32_t address, std::string_view value) {
    std::vector<uint8_t> bytes(value.begin(), value.end());
    bytes.push_back(0U);
    assert(memory.write(address, bytes));
}

void writeU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)};
    assert(memory.write(address, bytes));
}

uint32_t readU32(AOT32MemoryArena& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, bytes));
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) | (static_cast<uint32_t>(bytes[3]) << 24U);
}

} // namespace

int main() {
    AOT32MemoryArena memory;
    assert(memory.reserve());
    assert(memory.mapDataRegion(kDataBase, kDataSize, MemoryAccess::Read | MemoryAccess::Write));
    Legacy32GuestHeap heap(memory);

    const auto root = std::filesystem::temp_directory_path() / "mosaic-legacy32-sqlite-contract";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    error.clear();
    std::filesystem::create_directories(root, error);
    assert(!error);

    mosaic::vfs::VirtualFileSystem vfs;
    vfs.mount("/Users/mosaic", root.string());
    Darwin32SyscallDispatcher files(memory, vfs);
    Legacy32SQLiteRuntime sqlite(memory, heap, &files);

    constexpr uint32_t path = kDataBase + 0x100U;
    constexpr uint32_t databaseSlot = kDataBase + 0x200U;
    constexpr uint32_t statementSlot = kDataBase + 0x204U;
    constexpr uint32_t stackSlot = kDataBase + 0x300U;
    constexpr uint32_t sql = kDataBase + 0x1000U;
    constexpr uint32_t text = kDataBase + 0x3000U;
    writeCString(memory, path, "/Users/mosaic/catalog.db");

    Arm32State state{};
    state.r[0] = path;
    state.r[1] = databaseSlot;
    state.r[2] = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    state.r[3] = 0U;
    assert(sqlite.invoke("sqlite-open-v2", state));
    assert(state.r[0] == SQLITE_OK);
    const uint32_t database = readU32(memory, databaseSlot);
    assert(database != 0U);
    assert(std::filesystem::exists(root / "catalog.db"));

    state = {};
    state.r[0] = database;
    state.r[1] = 250U;
    assert(sqlite.invoke("sqlite-busy-timeout", state));
    assert(state.r[0] == SQLITE_OK);

    writeCString(memory, sql,
                 "CREATE TABLE values_table(i INTEGER, big INTEGER, text_value TEXT);");
    writeU32(memory, stackSlot, 0U);
    state = {};
    state.r[0] = database;
    state.r[1] = sql;
    state.r[2] = 0U;
    state.r[3] = 0U;
    state.sp = stackSlot;
    assert(sqlite.invoke("sqlite-exec", state));
    assert(state.r[0] == SQLITE_OK);

    writeCString(memory, sql, "INSERT INTO values_table VALUES(?1, ?2, ?3)");
    writeU32(memory, statementSlot, 0U);
    writeU32(memory, stackSlot, 0U);
    state = {};
    state.r[0] = database;
    state.r[1] = sql;
    state.r[2] = static_cast<uint32_t>(-1);
    state.r[3] = statementSlot;
    state.sp = stackSlot;
    assert(sqlite.invoke("sqlite-prepare-v2", state));
    assert(state.r[0] == SQLITE_OK);
    const uint32_t insertStatement = readU32(memory, statementSlot);
    assert(insertStatement != 0U);

    state = {};
    state.r[0] = insertStatement;
    state.r[1] = 1U;
    state.r[2] = 42U;
    assert(sqlite.invoke("sqlite-bind-int", state));
    assert(state.r[0] == SQLITE_OK);

    constexpr int64_t kLarge = 1'234'567'890'123LL;
    const uint64_t largeBits = static_cast<uint64_t>(kLarge);
    state = {};
    state.r[0] = insertStatement;
    state.r[1] = 2U;
    state.r[2] = static_cast<uint32_t>(largeBits);
    state.r[3] = static_cast<uint32_t>(largeBits >> 32U);
    assert(sqlite.invoke("sqlite-bind-int64", state));
    assert(state.r[0] == SQLITE_OK);

    writeCString(memory, text, "mosaic");
    writeU32(memory, stackSlot, 0xffffffffU); // SQLITE_TRANSIENT in the ARM32 ABI.
    state = {};
    state.r[0] = insertStatement;
    state.r[1] = 3U;
    state.r[2] = text;
    state.r[3] = static_cast<uint32_t>(-1);
    state.sp = stackSlot;
    assert(sqlite.invoke("sqlite-bind-text", state));
    assert(state.r[0] == SQLITE_OK);

    state = {};
    state.r[0] = insertStatement;
    assert(sqlite.invoke("sqlite-step", state));
    assert(state.r[0] == SQLITE_DONE);
    state = {};
    state.r[0] = insertStatement;
    assert(sqlite.invoke("sqlite-finalize", state));
    assert(state.r[0] == SQLITE_OK);

    writeCString(memory, sql, "SELECT i, big, text_value FROM values_table");
    writeU32(memory, statementSlot, 0U);
    writeU32(memory, stackSlot, 0U);
    state = {};
    state.r[0] = database;
    state.r[1] = sql;
    state.r[2] = static_cast<uint32_t>(-1);
    state.r[3] = statementSlot;
    state.sp = stackSlot;
    assert(sqlite.invoke("sqlite-prepare-v2", state));
    assert(state.r[0] == SQLITE_OK);
    const uint32_t selectStatement = readU32(memory, statementSlot);
    assert(selectStatement != 0U);

    state = {};
    state.r[0] = selectStatement;
    assert(sqlite.invoke("sqlite-step", state));
    assert(state.r[0] == SQLITE_ROW);

    state = {};
    state.r[0] = selectStatement;
    state.r[1] = 0U;
    assert(sqlite.invoke("sqlite-column-int", state));
    assert(static_cast<int32_t>(state.r[0]) == 42);

    state = {};
    state.r[0] = selectStatement;
    state.r[1] = 1U;
    assert(sqlite.invoke("sqlite-column-int64", state));
    const uint64_t returnedLarge =
        static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
    assert(static_cast<int64_t>(returnedLarge) == kLarge);

    state = {};
    state.r[0] = selectStatement;
    state.r[1] = 2U;
    assert(sqlite.invoke("sqlite-column-text", state));
    assert(state.r[0] != 0U);
    std::string returnedText;
    assert(memory.readCString(state.r[0], 64U, returnedText));
    assert(returnedText == "mosaic");

    state = {};
    state.r[0] = selectStatement;
    assert(sqlite.invoke("sqlite-reset", state));
    assert(state.r[0] == SQLITE_OK);
    state = {};
    state.r[0] = selectStatement;
    assert(sqlite.invoke("sqlite-finalize", state));
    assert(state.r[0] == SQLITE_OK);

    state = {};
    state.r[0] = database;
    assert(sqlite.invoke("sqlite-errmsg", state));
    assert(state.r[0] != 0U);
    std::string message;
    assert(memory.readCString(state.r[0], 256U, message));
    assert(!message.empty());

    state = {};
    state.r[0] = database;
    assert(sqlite.invoke("sqlite-close", state));
    assert(state.r[0] == SQLITE_OK);

    std::filesystem::remove_all(root, error);
    return 0;
}
