#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Arm32State.h>
#include <CAbi32Catalog.h>
#include <Legacy32BlockRuntime.h>
#include <Legacy32PthreadRuntime.h>
#include <Legacy32SQLiteRuntime.h>
#include <Legacy32SocketTable.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Legacy32GuestHeap;
class Darwin32SyscallDispatcher;

using CAbi32VariadicFormatter =
    std::function<core::Status(std::string_view, Arm32State&, uint32_t, bool, std::string&)>;

class CAbi32RecipeRuntime final {
  public:
    CAbi32RecipeRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap,
                        Darwin32SyscallDispatcher* files = nullptr)
        : memory_(memory), heap_(heap), blocks_(memory, heap), sockets_(memory), pthreads_(memory),
          sqlite_(memory, heap, files), files_(files) {}

    core::Status invoke(const CAbi32Record& contract, Arm32State& state,
                        const CAbi32VariadicFormatter& formatter);
    Legacy32PthreadRuntime& pthreadRuntime() noexcept { return pthreads_; }

  private:
    core::Status invokePrintfBuffer(Arm32State& state, const CAbi32VariadicFormatter& formatter);
    core::Status invokeUnboundedPrintfBuffer(Arm32State& state,
                                                   const CAbi32VariadicFormatter& formatter);
    core::Status invokeVaPrintfBuffer(Arm32State& state,
                                      const CAbi32VariadicFormatter& formatter);
    core::Status invokeVaUnboundedPrintfBuffer(Arm32State& state,
                                               const CAbi32VariadicFormatter& formatter);
    core::Status invokeFortifiedPrintfBuffer(Arm32State& state,
                                             const CAbi32VariadicFormatter& formatter);
    core::Status invokeVfsChdir(Arm32State& state);
    core::Status invokeVfsMkdir(Arm32State& state);
    core::Status invokePrintfStdout(Arm32State& state, const CAbi32VariadicFormatter& formatter);
    core::Status invokeStdoutPrimitive(std::string_view recipe, Arm32State& state);
    core::Status invokeGuestHeap(std::string_view recipe, Arm32State& state);
    core::Status invokeGuestMemory(std::string_view recipe, Arm32State& state);
    core::Status invokeGuestString(std::string_view recipe, Arm32State& state);
    core::Status invokeMathF32Unary(const CAbi32Record& contract, Arm32State& state);
    core::Status invokeMathF64Unary(const CAbi32Record& contract, Arm32State& state);
    core::Status invokeMathF64Binary(const CAbi32Record& contract, Arm32State& state);
    core::Status invokeMathF64Ldexp(Arm32State& state);
    core::Status invokeMathF32Lround(Arm32State& state);
    core::Status invokeStdlibParse(std::string_view recipe, Arm32State& state);
    core::Status invokeScanfString(Arm32State& state);
    core::Status invokeCType(std::string_view recipe, Arm32State& state);
    core::Status invokeCheckedMemoryCopy(Arm32State& state);
    core::Status invokeCheckedMemorySet(Arm32State& state);
    core::Status invokeTimeSeconds(Arm32State& state);
    core::Status invokeTimeOfDay(Arm32State& state);
    core::Status invokeCalendarTime(std::string_view recipe, Arm32State& state);
    core::Status invokeMktime(Arm32State& state);
    core::Status writeCalendarTm(const std::tm& converted, bool utc, uint32_t destination);
    core::Status invokeSleepMicroseconds(Arm32State& state);
    core::Status invokeRandomU32(Arm32State& state);
    core::Status invokeRandomUniformU32(Arm32State& state);
    core::Status invokeCompilerIntegerArithmetic(std::string_view recipe, Arm32State& state);
    core::Status invokeGetAddrInfo(Arm32State& state);
    core::Status invokeFreeAddrInfo(Arm32State& state);
    core::Status invokeGaiStrError(Arm32State& state);
    core::Status invokeSocketCreate(Arm32State& state);
    core::Status invokeSocketConnect(Arm32State& state);
    core::Status invokeSocketSend(Arm32State& state);
    core::Status invokeSocketReceive(Arm32State& state);
    core::Status invokeSocketSetOption(Arm32State& state);
    core::Status invokeErrnoLocation(Arm32State& state);
    core::Status invokeErrnoString(Arm32State& state);
    core::Status setGuestErrno(int errorNumber);
    core::Status invokeFdOpen(Arm32State& state);
    core::Status invokeFdClose(Arm32State& state);
    core::Status invokeDirectory(std::string_view recipe, Arm32State& state);
    core::Status invokeFileStat(std::string_view recipe, Arm32State& state);
    core::Status invokePthread(std::string_view recipe, Arm32State& state);
    core::Status invokeCGRectInset(Arm32State& state);
    core::Status invokeCGRectScalar(std::string_view recipe, Arm32State& state);
    core::Status invokeCGRectContainsPoint(Arm32State& state);
    core::Status invokeCGRectIsEmpty(Arm32State& state);

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    Legacy32BlockRuntime blocks_;
    Legacy32SocketTable sockets_;
    Legacy32PthreadRuntime pthreads_;
    Legacy32SQLiteRuntime sqlite_;
    Darwin32SyscallDispatcher* files_ = nullptr;
    std::unordered_map<uint32_t, std::vector<uint32_t>> addrinfoAllocations_;
    std::unordered_map<int32_t, uint32_t> gaiStrings_;
    uint32_t strtokNext_ = 0U;
    uint32_t errnoAddress_ = 0U;
    uint32_t calendarTmAddress_ = 0U;
    uint32_t calendarZoneAddress_ = 0U;
    struct DirectoryEntry { std::string name; uint8_t type = 0; uint64_t inode = 0; };
    struct DirectoryState { std::vector<DirectoryEntry> entries; size_t index = 0; uint32_t direntAddress = 0; };
    std::unordered_map<uint32_t, DirectoryState> directories_;
    std::unordered_map<int32_t, uint32_t> errnoStrings_;
};

} // namespace mosaic::legacy32
