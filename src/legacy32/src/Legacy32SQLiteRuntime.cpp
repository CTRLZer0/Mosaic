#include <Legacy32SQLiteRuntime.h>

#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>
#include <Legacy32GuestHeap.h>

#include <sqlite3.h>

#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumSqlBytes = 16U * 1024U * 1024U;
constexpr size_t kMaximumSQLiteTextBytes = 64U * 1024U * 1024U;
constexpr uint32_t kMinimumDatabaseToken = 0xf0ff6000U;
constexpr uint32_t kMinimumStatementToken = 0xf0ff3000U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

} // namespace

Legacy32SQLiteRuntime::~Legacy32SQLiteRuntime() {
    for (auto& [token, value] : statements_) {
        (void)token;
        clearStatementMirrors(value);
        if (value.handle != nullptr)
            sqlite3_finalize(value.handle);
    }
    statements_.clear();
    for (auto& [token, value] : databases_) {
        (void)token;
        if (value.errorMirror != 0U)
            (void)heap_.deallocate(value.errorMirror);
        if (value.handle != nullptr)
            sqlite3_close_v2(value.handle);
    }
}

core::Status Legacy32SQLiteRuntime::readGuestU32(uint32_t address, uint32_t& value) const {
    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(address, bytes);
    if (!status)
        return status;
    value = static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8U) |
            (static_cast<uint32_t>(bytes[2]) << 16U) | (static_cast<uint32_t>(bytes[3]) << 24U);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::writeGuestU32(uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)};
    return memory_.write(address, bytes);
}

core::Status Legacy32SQLiteRuntime::copyHostString(std::string_view value, uint32_t& guestAddress) {
    guestAddress = 0;
    if (value.size() > kMaximumSQLiteTextBytes)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "SQLite text exceeds guest mirror safety limit");
    auto status = heap_.allocate(value.size() + 1U, guestAddress);
    if (!status)
        return status;
    if (!value.empty())
        std::memcpy(memory_.base() + guestAddress, value.data(), value.size());
    memory_.base()[guestAddress + value.size()] = 0;
    return core::Status::ok();
}

void Legacy32SQLiteRuntime::clearStatementMirrors(Statement& value) {
    for (const auto& [column, address] : value.textMirrors) {
        (void)column;
        if (address != 0U)
            (void)heap_.deallocate(address);
    }
    value.textMirrors.clear();
}

Legacy32SQLiteRuntime::Database* Legacy32SQLiteRuntime::database(uint32_t token) {
    const auto it = databases_.find(token);
    return it == databases_.end() ? nullptr : &it->second;
}

Legacy32SQLiteRuntime::Statement* Legacy32SQLiteRuntime::statement(uint32_t token) {
    const auto it = statements_.find(token);
    return it == statements_.end() ? nullptr : &it->second;
}

uint32_t Legacy32SQLiteRuntime::allocateDatabaseToken() {
    if (nextDatabaseToken_ < kMinimumDatabaseToken)
        return 0;
    const uint32_t token = nextDatabaseToken_;
    nextDatabaseToken_ -= 4U;
    return token;
}

uint32_t Legacy32SQLiteRuntime::allocateStatementToken() {
    if (nextStatementToken_ < kMinimumStatementToken)
        return 0;
    const uint32_t token = nextStatementToken_;
    nextStatementToken_ -= 4U;
    return token;
}

core::Status Legacy32SQLiteRuntime::invoke(std::string_view recipe, Arm32State& state) {
    if (recipe == "sqlite-open-v2")
        return open(state);
    if (recipe == "sqlite-close")
        return close(state);
    if (recipe == "sqlite-busy-timeout")
        return busyTimeout(state);
    if (recipe == "sqlite-exec")
        return exec(state);
    if (recipe == "sqlite-prepare-v2")
        return prepare(state);
    if (recipe == "sqlite-step")
        return step(state);
    if (recipe == "sqlite-reset")
        return reset(state);
    if (recipe == "sqlite-finalize")
        return finalize(state);
    if (recipe == "sqlite-bind-int")
        return bindInt(state);
    if (recipe == "sqlite-bind-int64")
        return bindInt64(state);
    if (recipe == "sqlite-bind-text")
        return bindText(state);
    if (recipe == "sqlite-column-int")
        return columnInt(state);
    if (recipe == "sqlite-column-int64")
        return columnInt64(state);
    if (recipe == "sqlite-column-text")
        return columnText(state);
    if (recipe == "sqlite-errmsg")
        return errorMessage(state);
    return unsupported("Legacy32 SQLite recipe is not implemented");
}

core::Status Legacy32SQLiteRuntime::open(Arm32State& state) {
    if (files_ == nullptr || state.r[0] == 0U || state.r[1] == 0U)
        return invalid("sqlite3_open_v2 received invalid guest arguments");
    auto status = memory_.validate(state.r[1], sizeof(uint32_t), MemoryAccess::Write);
    if (!status)
        return status;
    status = writeGuestU32(state.r[1], 0U);
    if (!status)
        return status;

    std::string guestPath;
    status = memory_.readCString(state.r[0], kMaximumSqlBytes, guestPath);
    if (!status)
        return status;
    std::string hostPath;
    if (guestPath == ":memory:") {
        hostPath = guestPath;
    } else {
        const auto resolved = files_->resolveGuestPath(guestPath);
        if (!resolved.has_value()) {
            state.r[0] = static_cast<uint32_t>(SQLITE_CANTOPEN);
            return core::Status::ok();
        }
        hostPath = *resolved;
    }
    if (state.r[3] != 0U)
        return unsupported("sqlite3_open_v2 custom VFS names are not supported yet");

    sqlite3* hostDatabase = nullptr;
    const int result =
        sqlite3_open_v2(hostPath.c_str(), &hostDatabase, static_cast<int>(state.r[2]), nullptr);
    if (hostDatabase != nullptr) {
        const uint32_t token = allocateDatabaseToken();
        if (token == 0U) {
            sqlite3_close_v2(hostDatabase);
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "SQLite database token range exhausted");
        }
        databases_.emplace(token, Database{hostDatabase, 0U});
        status = writeGuestU32(state.r[1], token);
        if (!status) {
            sqlite3_close_v2(hostDatabase);
            databases_.erase(token);
            return status;
        }
    }
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::close(Arm32State& state) {
    auto* value = database(state.r[0]);
    if (value == nullptr) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    const int result = sqlite3_close(value->handle);
    if (result == SQLITE_OK) {
        if (value->errorMirror != 0U)
            (void)heap_.deallocate(value->errorMirror);
        databases_.erase(state.r[0]);
    }
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::busyTimeout(Arm32State& state) {
    auto* value = database(state.r[0]);
    state.r[0] = static_cast<uint32_t>(
        value == nullptr ? SQLITE_MISUSE
                         : sqlite3_busy_timeout(value->handle, static_cast<int>(state.r[1])));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::exec(Arm32State& state) {
    auto* value = database(state.r[0]);
    if (value == nullptr || state.r[1] == 0U) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    if (state.r[2] != 0U)
        return unsupported("sqlite3_exec guest callbacks are not supported yet");
    std::string sql;
    auto status = memory_.readCString(state.r[1], kMaximumSqlBytes, sql);
    if (!status)
        return status;
    uint32_t guestErrorSlot = 0;
    status = readGuestU32(state.sp, guestErrorSlot);
    if (!status)
        return status;
    if (guestErrorSlot != 0U) {
        status = memory_.validate(guestErrorSlot, sizeof(uint32_t), MemoryAccess::Write);
        if (!status)
            return status;
        status = writeGuestU32(guestErrorSlot, 0U);
        if (!status)
            return status;
    }
    char* hostError = nullptr;
    const int result = sqlite3_exec(value->handle, sql.c_str(), nullptr, nullptr,
                                    guestErrorSlot == 0U ? nullptr : &hostError);
    if (guestErrorSlot != 0U && hostError != nullptr) {
        uint32_t mirror = 0;
        status = copyHostString(hostError, mirror);
        sqlite3_free(hostError);
        if (!status)
            return status;
        status = writeGuestU32(guestErrorSlot, mirror);
        if (!status)
            return status;
    }
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::prepare(Arm32State& state) {
    auto* value = database(state.r[0]);
    if (value == nullptr || state.r[1] == 0U || state.r[3] == 0U) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    auto status = memory_.validate(state.r[3], sizeof(uint32_t), MemoryAccess::Write);
    if (!status)
        return status;
    status = writeGuestU32(state.r[3], 0U);
    if (!status)
        return status;
    uint32_t guestTailSlot = 0;
    status = readGuestU32(state.sp, guestTailSlot);
    if (!status)
        return status;
    if (guestTailSlot != 0U) {
        status = memory_.validate(guestTailSlot, sizeof(uint32_t), MemoryAccess::Write);
        if (!status)
            return status;
        status = writeGuestU32(guestTailSlot, 0U);
        if (!status)
            return status;
    }

    const int32_t byteCount = static_cast<int32_t>(state.r[2]);
    std::string sql;
    int hostByteCount = byteCount;
    if (byteCount < 0) {
        status = memory_.readCString(state.r[1], kMaximumSqlBytes, sql);
        if (!status)
            return status;
        hostByteCount = -1;
    } else {
        if (static_cast<size_t>(byteCount) > kMaximumSqlBytes)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "sqlite3_prepare_v2 SQL exceeds safety limit");
        std::vector<uint8_t> bytes(static_cast<size_t>(byteCount));
        if (!bytes.empty()) {
            status = memory_.read(state.r[1], bytes);
            if (!status)
                return status;
        }
        sql.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    sqlite3_stmt* hostStatement = nullptr;
    const char* hostTail = nullptr;
    const int result = sqlite3_prepare_v2(value->handle, sql.data(), hostByteCount, &hostStatement,
                                          guestTailSlot == 0U ? nullptr : &hostTail);
    if (hostStatement != nullptr) {
        const uint32_t token = allocateStatementToken();
        if (token == 0U) {
            sqlite3_finalize(hostStatement);
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "SQLite statement token range exhausted");
        }
        statements_.emplace(token, Statement{hostStatement, state.r[0], {}});
        status = writeGuestU32(state.r[3], token);
        if (!status) {
            sqlite3_finalize(hostStatement);
            statements_.erase(token);
            return status;
        }
    }
    if (guestTailSlot != 0U && hostTail != nullptr) {
        const char* begin = sql.data();
        const char* end = begin + sql.size();
        if (hostTail < begin || hostTail > end)
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "sqlite3_prepare_v2 returned an invalid SQL tail");
        const uint32_t offset = static_cast<uint32_t>(hostTail - begin);
        status = writeGuestU32(guestTailSlot, state.r[1] + offset);
        if (!status)
            return status;
    }
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::step(Arm32State& state) {
    auto* value = statement(state.r[0]);
    if (value == nullptr) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    clearStatementMirrors(*value);
    state.r[0] = static_cast<uint32_t>(sqlite3_step(value->handle));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::reset(Arm32State& state) {
    auto* value = statement(state.r[0]);
    if (value == nullptr) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    clearStatementMirrors(*value);
    state.r[0] = static_cast<uint32_t>(sqlite3_reset(value->handle));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::finalize(Arm32State& state) {
    const auto it = statements_.find(state.r[0]);
    if (it == statements_.end()) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    clearStatementMirrors(it->second);
    const int result = sqlite3_finalize(it->second.handle);
    statements_.erase(it);
    state.r[0] = static_cast<uint32_t>(result);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::bindInt(Arm32State& state) {
    auto* value = statement(state.r[0]);
    state.r[0] = static_cast<uint32_t>(
        value == nullptr ? SQLITE_MISUSE
                         : sqlite3_bind_int(value->handle, static_cast<int>(state.r[1]),
                                            static_cast<int32_t>(state.r[2])));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::bindInt64(Arm32State& state) {
    auto* value = statement(state.r[0]);
    if (value == nullptr) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    const uint64_t bits =
        static_cast<uint64_t>(state.r[2]) | (static_cast<uint64_t>(state.r[3]) << 32U);
    state.r[0] = static_cast<uint32_t>(sqlite3_bind_int64(
        value->handle, static_cast<int>(state.r[1]), static_cast<sqlite3_int64>(bits)));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::bindText(Arm32State& state) {
    auto* value = statement(state.r[0]);
    if (value == nullptr) {
        state.r[0] = static_cast<uint32_t>(SQLITE_MISUSE);
        return core::Status::ok();
    }
    uint32_t destructorValue = 0;
    auto status = readGuestU32(state.sp, destructorValue);
    if (!status)
        return status;
    if (destructorValue != 0U && destructorValue != std::numeric_limits<uint32_t>::max())
        return unsupported("sqlite3_bind_text custom guest destructors are not supported");
    if (state.r[2] == 0U) {
        state.r[0] = static_cast<uint32_t>(sqlite3_bind_text(
            value->handle, static_cast<int>(state.r[1]), nullptr, 0, SQLITE_TRANSIENT));
        return core::Status::ok();
    }
    const int32_t byteCount = static_cast<int32_t>(state.r[3]);
    std::string text;
    if (byteCount < 0) {
        status = memory_.readCString(state.r[2], kMaximumSQLiteTextBytes, text);
        if (!status)
            return status;
    } else {
        if (static_cast<size_t>(byteCount) > kMaximumSQLiteTextBytes)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "sqlite3_bind_text value exceeds safety limit");
        std::vector<uint8_t> bytes(static_cast<size_t>(byteCount));
        if (!bytes.empty()) {
            status = memory_.read(state.r[2], bytes);
            if (!status)
                return status;
        }
        text.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    state.r[0] = static_cast<uint32_t>(
        sqlite3_bind_text(value->handle, static_cast<int>(state.r[1]), text.data(),
                          byteCount < 0 ? -1 : byteCount, SQLITE_TRANSIENT));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::columnInt(Arm32State& state) {
    auto* value = statement(state.r[0]);
    state.r[0] = value == nullptr ? 0U
                                  : static_cast<uint32_t>(sqlite3_column_int(
                                        value->handle, static_cast<int>(state.r[1])));
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::columnInt64(Arm32State& state) {
    auto* value = statement(state.r[0]);
    const uint64_t bits = value == nullptr ? 0U
                                           : static_cast<uint64_t>(sqlite3_column_int64(
                                                 value->handle, static_cast<int>(state.r[1])));
    state.r[0] = static_cast<uint32_t>(bits);
    state.r[1] = static_cast<uint32_t>(bits >> 32U);
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::columnText(Arm32State& state) {
    auto* value = statement(state.r[0]);
    if (value == nullptr) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    const int column = static_cast<int>(state.r[1]);
    const unsigned char* text = sqlite3_column_text(value->handle, column);
    if (text == nullptr) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    const int byteCount = sqlite3_column_bytes(value->handle, column);
    if (byteCount < 0 || static_cast<size_t>(byteCount) > kMaximumSQLiteTextBytes)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "sqlite3_column_text result exceeds safety limit");
    if (const auto old = value->textMirrors.find(column); old != value->textMirrors.end()) {
        (void)heap_.deallocate(old->second);
        value->textMirrors.erase(old);
    }
    uint32_t mirror = 0;
    auto status = heap_.allocate(static_cast<size_t>(byteCount) + 1U, mirror);
    if (!status)
        return status;
    if (byteCount != 0)
        std::memcpy(memory_.base() + mirror, text, static_cast<size_t>(byteCount));
    memory_.base()[mirror + static_cast<size_t>(byteCount)] = 0;
    value->textMirrors.emplace(column, mirror);
    state.r[0] = mirror;
    return core::Status::ok();
}

core::Status Legacy32SQLiteRuntime::errorMessage(Arm32State& state) {
    auto* value = database(state.r[0]);
    if (value == nullptr) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    if (value->errorMirror != 0U) {
        (void)heap_.deallocate(value->errorMirror);
        value->errorMirror = 0U;
    }
    const char* text = sqlite3_errmsg(value->handle);
    if (text == nullptr) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    auto status = copyHostString(text, value->errorMirror);
    if (!status)
        return status;
    state.r[0] = value->errorMirror;
    return core::Status::ok();
}

} // namespace mosaic::legacy32
