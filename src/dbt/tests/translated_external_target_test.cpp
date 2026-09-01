/*
 * Mosaic — translated external-target runtime contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

#include <mosaic/dbt/TranslatedBridgeTable.h>
#include <mosaic/dbt/TranslatedExecutionSession.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::dbt;

    TranslatedAOTHeader header;
    header.guestISA = static_cast<uint8_t>(GuestISA::X86_64);
    header.hostISA = static_cast<uint8_t>(HostISA::AArch64);
    header.binaryFormat = static_cast<uint8_t>(GuestBinaryFormat::MachO64);
    header.guestABI = static_cast<uint8_t>(GuestABI::DarwinX86_64);
    header.guestBase = 0x100000000ULL;
    header.guestImageSize = 0x1000;
    header.guestEntryPC = header.guestBase;
    header.blockTableOffset = sizeof(TranslatedAOTHeader);
    header.blockCount = 1;
    header.codeOffset = 0x4000;
    header.codeSize = 4;
    header.codeMappingSize = 0x4000;
    header.guestPayloadOffset = 0x8000;
    header.guestPayloadSize = header.guestImageSize;

    TranslatedAOTBlockDescriptor block;
    block.guestPC = header.guestBase;
    block.guestSize = 1;
    block.exitKind = static_cast<uint32_t>(BlockExitKind::Return);
    block.hostCodeOffset = 0;
    block.hostCodeSize = 4;
    block.dynamicTargetHostRegister = 16;

    std::vector<uint8_t> metadata(sizeof(header) + sizeof(block));
    std::memcpy(metadata.data(), &header, sizeof(header));
    std::memcpy(metadata.data() + sizeof(header), &block, sizeof(block));
    const std::array<uint8_t, 4> code{0xc0, 0x03, 0x5f, 0xd6};
    std::vector<uint8_t> guest(static_cast<size_t>(header.guestPayloadSize));

    TranslatedExecutionSession session;
    auto status = session.initialize(metadata, code, guest);
    require(static_cast<bool>(status), "translated session initializes");

    const uint64_t bridgePC = 0x200000000ULL;
    status = session.setExternalTargets(std::span<const uint64_t>(&bridgePC, 1));
    require(static_cast<bool>(status), "external bridge target registers");

    TranslatedExecutionState state;
    state.guestPC = bridgePC;
    DispatchDecision decision;
    status = session.executeOne(state, decision);
    require(static_cast<bool>(status), "external target classification succeeds");
    require(decision.action == DispatchAction::RuntimeExit &&
                decision.runtimeExitKind == RuntimeExitKind::ExternalTarget &&
                decision.guestPC == bridgePC,
            "preplanned bridge PC becomes structured external runtime exit");

    state.guestPC = bridgePC + 0x1000;
    status = session.executeOne(state, decision);
    require(static_cast<bool>(status), "uncovered target classification succeeds");
    require(decision.action == DispatchAction::AOTCoverageFailure &&
                decision.runtimeExitKind == RuntimeExitKind::None,
            "unregistered missing PC remains strict AOT coverage failure");

    status = session.setExternalTargets(std::array<uint64_t, 2>{bridgePC, bridgePC});
    require(!status, "duplicate external targets fail closed");

    TranslatedBridgeTableData bridgeTable;
    TranslatedBridgeRecord cBridge;
    cBridge.guestPC = bridgePC;
    cBridge.importerIndex = 3;
    cBridge.installName = "/usr/lib/libSystem.B.dylib";
    cBridge.symbolName = "_memcpy";
    cBridge.abi.callingConvention =
        TranslatedBridgeCallingConvention::DarwinX86_64C;
    cBridge.abi.result = TranslatedBridgeValueClass::GPR;
    cBridge.abi.argumentCount = 3;
    cBridge.abi.arguments[0] = TranslatedBridgeValueClass::GPR;
    cBridge.abi.arguments[1] = TranslatedBridgeValueClass::GPR;
    cBridge.abi.arguments[2] = TranslatedBridgeValueClass::GPR;
    bridgeTable.records.push_back(cBridge);

    TranslatedBridgeRecord objcBridge;
    objcBridge.guestPC = bridgePC + 0x10;
    objcBridge.installName = "/usr/lib/libobjc.A.dylib";
    objcBridge.symbolName = "_objc_msgSend";
    objcBridge.abi.callingConvention =
        TranslatedBridgeCallingConvention::DarwinX86_64ObjectiveCMessage;
    objcBridge.abi.result = TranslatedBridgeValueClass::Dynamic;
    objcBridge.abi.argumentCount = 2;
    objcBridge.abi.arguments[0] = TranslatedBridgeValueClass::GPR;
    objcBridge.abi.arguments[1] = TranslatedBridgeValueClass::GPR;
    objcBridge.abi.runtimeSignature = true;
    bridgeTable.records.push_back(objcBridge);

    std::vector<uint8_t> bridgeBytes;
    status = TranslatedBridgeTable().serialize(bridgeTable, bridgeBytes);
    require(static_cast<bool>(status) && !bridgeBytes.empty(),
            "typed bridge table serializes");

    TranslatedBridgeTableData parsedBridges;
    status = TranslatedBridgeTable().parse(bridgeBytes, parsedBridges);
    require(static_cast<bool>(status) && parsedBridges.records.size() == 2,
            "typed bridge table parses");
    require(parsedBridges.records[0].guestPC == cBridge.guestPC &&
                parsedBridges.records[0].symbolName == cBridge.symbolName &&
                parsedBridges.records[0].abi == cBridge.abi,
            "C bridge ABI survives immutable table round-trip");
    require(parsedBridges.records[1].abi == objcBridge.abi,
            "dynamic Objective-C bridge ABI survives table round-trip");

    auto invalidABI = cBridge.abi;
    invalidABI.runtimeSignature = true;
    status = validateTranslatedBridgeABI(invalidABI);
    require(!status, "C bridge cannot silently opt into runtime signatures");

    invalidABI = {};
    invalidABI.argumentCount = 1;
    invalidABI.arguments[0] = TranslatedBridgeValueClass::GPR;
    status = validateTranslatedBridgeABI(invalidABI);
    require(!status, "unspecified ABI cannot carry hidden argument metadata");

    std::cout << "Translated external-target contracts passed\n";
    return 0;
}
