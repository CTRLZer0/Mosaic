/*
 * Mosaic — ARM64e unsigned pointer-authentication contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Encoding-level checks run on every host. When the Dynarmic translator is
 * built, a real ARM64e instruction sequence is also executed end to end.
 */
#include <mosaic/exec/PointerAuthentication.h>

#if MOSAIC_ENABLE_ARM64_DBT
#include <mosaic/exec/AArch64GuestExecutor.h>
#endif

#include <array>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <map>
#include <vector>

using namespace mosaic::exec;

namespace {

int failures = 0;

void expectRewrite(const char* name, std::uint32_t input, std::uint32_t expected) {
    const auto actual = rewritePointerAuthenticationInstruction(input);
    if (actual != expected) {
        std::cerr << "FAIL " << name << ": 0x" << std::hex << input << " -> 0x" << actual
                  << " expected 0x" << expected << std::dec << "\n";
        ++failures;
    }
}

struct FakeRegisters final : PointerAuthenticationRegisters {
    std::array<std::uint64_t, 31> x{};
    std::uint64_t sp = 0;
    std::map<std::uint64_t, std::uint64_t> memory;
    std::uint64_t get(std::uint32_t index) const override { return x[index]; }
    void set(std::uint32_t index, std::uint64_t value) override { x[index] = value; }
    std::uint64_t stackPointer() const override { return sp; }
    void setStackPointer(std::uint64_t value) override { sp = value; }
    std::optional<std::uint64_t> load64(std::uint64_t address) override {
        const auto it = memory.find(address);
        if (it == memory.end()) return std::nullopt;
        return it->second;
    }
};

void encodingContracts() {
    constexpr std::uint32_t nop = 0xD503201F;
    expectRewrite("PACIA x0, x1", 0xDAC10020, nop);
    expectRewrite("PACIZA x3", 0xDAC123E3, nop);
    expectRewrite("AUTIA x0, x1", 0xDAC11020, nop);
    expectRewrite("AUTDB x8, x9", 0xDAC11D28, nop);
    expectRewrite("XPACI x0", 0xDAC143E0, nop);
    expectRewrite("XPACD x5", 0xDAC147E5, nop);
    expectRewrite("BRAA x16, x17", 0xD71F0A11, 0xD61F0200);
    expectRewrite("BRAAZ x16", 0xD61F081F | (16U << 5), 0xD61F0200);
    expectRewrite("BLRAA x8, x9", 0xD73F0909, 0xD63F0100);
    expectRewrite("BLRABZ x2", 0xD63F0C5F, 0xD63F0040);
    expectRewrite("RETAA", 0xD65F0BFF, 0xD65F03C0);
    expectRewrite("RETAB", 0xD65F0FFF, 0xD65F03C0);
    // LDRAA x16, [x17]           -> LDR x16, [x17]
    expectRewrite("LDRAA [x17]", 0xF8200630, 0xF9400230);
    // LDRAA x0, [x1, #16]        -> LDR x0, [x1, #16]
    expectRewrite("LDRAA #16", 0xF8202420, 0xF9400820);
    // LDRAA x0, [x1, #-8]        -> LDUR x0, [x1, #-8]
    expectRewrite("LDRAA #-8", 0xF87FF420, 0xF85F8020);
    // LDRAB x0, [x1, #8]!        -> LDR x0, [x1, #8]!
    expectRewrite("LDRAB #8!", 0xF8A01C20, 0xF8408C20);
    // LDRAA x3, [x2, #-4096]!    -> needs the fallback emulator
    expectRewrite("LDRAA #-4096!", 0xF8600C43, 0xF8600C43);
    // Hint-space forms and ordinary instructions stay untouched.
    expectRewrite("PACIASP", 0xD503233F, 0xD503233F);
    expectRewrite("AUTIASP", 0xD50323BF, 0xD50323BF);
    expectRewrite("RET", 0xD65F03C0, 0xD65F03C0);
    expectRewrite("BR x16", 0xD61F0200, 0xD61F0200);
    expectRewrite("LDR x0,[x1,#8]", 0xF9400420, 0xF9400420);
    expectRewrite("LDADD", 0xF8200020, 0xF8200020);
    expectRewrite("LDR (register)", 0xF8626820, 0xF8626820);
    expectRewrite("REV x0,x1", 0xDAC00C20, 0xDAC00C20);

    FakeRegisters registers;
    registers.x[2] = 0x10000 + 4096;
    registers.memory[0x10000] = 0x1234;
    auto result = pointerAuthenticationFallback(0xF8600C43, registers);
    if (result != PointerAuthenticationFallback::Executed || registers.x[3] != 0x1234 ||
        registers.x[2] != 0x10000) {
        std::cerr << "FAIL LDRAA pre-index fallback\n";
        ++failures;
    }
    registers.x[2] = 0x20000;
    if (pointerAuthenticationFallback(0xF8600C43, registers) != PointerAuthenticationFallback::Faulted) {
        std::cerr << "FAIL LDRAA fallback must report a fault on unmapped memory\n";
        ++failures;
    }
    // PACGA x0, x1, x2: deterministic, low half clear.
    registers.x[1] = 7;
    registers.x[2] = 9;
    result = pointerAuthenticationFallback(0x9AC23020, registers);
    const auto first = registers.x[0];
    (void)pointerAuthenticationFallback(0x9AC23020, registers);
    if (result != PointerAuthenticationFallback::Executed || first != registers.x[0] ||
        (first & 0xFFFFFFFFULL) != 0) {
        std::cerr << "FAIL PACGA fallback\n";
        ++failures;
    }
    if (pointerAuthenticationFallback(0xD503201F, registers) !=
        PointerAuthenticationFallback::NotPointerAuthentication) {
        std::cerr << "FAIL NOP is not a PAC fallback\n";
        ++failures;
    }
}

#if MOSAIC_ENABLE_ARM64_DBT
void translatedExecution() {
    if constexpr (!usesUnsignedPointerAuthentication()) return;
    alignas(16) std::array<std::uint32_t, 14> code{
        0xD28000A0,  // movz x0, #5
        0xDAC10020,  // pacia x0, x1
        0xDAC11020,  // autia x0, x1
        0xDAC143E0,  // xpaci x0
        0x10000064,  // adr x4, #12          (-> movz-skip target)
        0xD71F0885,  // braa x4, x5
        0xD2807CE0,  // movz x0, #999         (must be skipped)
        0xF87FF426,  // ldraa x6, [x1, #-8]   (rewritten to LDUR)
        0xF8600C43,  // ldraa x3, [x2, #-4096]! (fallback emulated)
        0x8B060000,  // add x0, x0, x6
        0x8B030000,  // add x0, x0, x3
        0xF9400047,  // ldr x7, [x2]          (observes the writeback)
        0x8B070000,  // add x0, x0, x7
        0xD65F0BFF,  // retaa
    };
    alignas(16) std::array<std::uint64_t, 520> data{};
    data[0] = 1000;
    data[1] = 100;

    auto executor = makeDynarmicAArch64GuestExecutor();
    if (!executor) {
        std::cerr << "FAIL Dynarmic executor unavailable\n";
        ++failures;
        return;
    }
    const auto codeBase = reinterpret_cast<std::uint64_t>(code.data());
    const auto dataBase = reinterpret_cast<std::uint64_t>(data.data());
    std::vector<AArch64GuestMemoryRegion> memory{
        {codeBase, reinterpret_cast<std::uint8_t*>(code.data()), sizeof(code),
         GuestMemoryAccess::Read | GuestMemoryAccess::Execute},
        {dataBase, reinterpret_cast<std::uint8_t*>(data.data()), sizeof(data),
         GuestMemoryAccess::Read | GuestMemoryAccess::Write},
    };
    AArch64GuestCall call;
    call.entryPoint = codeBase;
    call.arguments[1] = dataBase + 16;        // ldraa [x1, #-8] -> data[1]
    call.arguments[2] = dataBase + 4096;      // ldraa [x2, #-4096]! -> data[0]
    call.argumentCount = 3;
    AArch64GuestCallResult result;
    const auto status = executor->invoke(call, memory, result);
    if (!status) {
        std::cerr << "FAIL translated ARM64e sequence: " << status.message << "\n";
        ++failures;
        return;
    }
    if (result.x0 != 5 + 100 + 1000 + 1000) {
        std::cerr << "FAIL translated ARM64e sequence returned " << result.x0 << "\n";
        ++failures;
    }
}
#endif

}  // namespace

int main() {
    encodingContracts();
#if MOSAIC_ENABLE_ARM64_DBT
    translatedExecution();
#endif
    if (failures == 0) std::cout << "pointer authentication contracts passed\n";
    return failures == 0 ? 0 : 1;
}
