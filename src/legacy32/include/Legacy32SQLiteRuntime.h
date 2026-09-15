#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>

#include <Arm32State.h>
#include <mosaic/core/Status.h>

struct sqlite3;
struct sqlite3_stmt;

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Darwin32SyscallDispatcher;
class Legacy32GuestHeap;

class Legacy32SQLiteRuntime final {
  public:
    Legacy32SQLiteRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap,
                          Darwin32SyscallDispatcher* files)
        : memory_(memory), heap_(heap), files_(files) {}
    ~Legacy32SQLiteRuntime();

    Legacy32SQLiteRuntime(const Legacy32SQLiteRuntime&) = delete;
    Legacy32SQLiteRuntime& operator=(const Legacy32SQLiteRuntime&) = delete;

    core::Status invoke(std::string_view recipe, Arm32State& state);

  private:
    struct Database {
        sqlite3* handle = nullptr;
        uint32_t errorMirror = 0;
    };
    struct Statement {
        sqlite3_stmt* handle = nullptr;
        uint32_t databaseToken = 0;
        std::unordered_map<int32_t, uint32_t> textMirrors;
    };

    core::Status open(Arm32State& state);
    core::Status close(Arm32State& state);
    core::Status busyTimeout(Arm32State& state);
    core::Status exec(Arm32State& state);
    core::Status prepare(Arm32State& state);
    core::Status step(Arm32State& state);
    core::Status reset(Arm32State& state);
    core::Status finalize(Arm32State& state);
    core::Status bindInt(Arm32State& state);
    core::Status bindInt64(Arm32State& state);
    core::Status bindText(Arm32State& state);
    core::Status columnInt(Arm32State& state);
    core::Status columnInt64(Arm32State& state);
    core::Status columnText(Arm32State& state);
    core::Status errorMessage(Arm32State& state);

    core::Status readGuestU32(uint32_t address, uint32_t& value) const;
    core::Status writeGuestU32(uint32_t address, uint32_t value);
    core::Status copyHostString(std::string_view value, uint32_t& guestAddress);
    void clearStatementMirrors(Statement& statement);
    Database* database(uint32_t token);
    Statement* statement(uint32_t token);
    uint32_t allocateDatabaseToken();
    uint32_t allocateStatementToken();

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    Darwin32SyscallDispatcher* files_ = nullptr;
    std::unordered_map<uint32_t, Database> databases_;
    std::unordered_map<uint32_t, Statement> statements_;
    uint32_t nextDatabaseToken_ = 0xf0ff7000U;
    uint32_t nextStatementToken_ = 0xf0ff5000U;
};

} // namespace mosaic::legacy32
