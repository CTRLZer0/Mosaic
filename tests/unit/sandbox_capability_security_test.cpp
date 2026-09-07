/* Mosaic — adversarial sandbox capability tests. */
#include <mosaic/process/SandboxPolicy.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "sandbox security failure: " << message << '\n';
        std::exit(1);
    }
}
void require(const mosaic::core::Status& status, const char* message) {
    require(static_cast<bool>(status), message);
}
}

int main() {
    using namespace mosaic::process;
    SandboxPolicy unconfigured;
    require(!unconfigured.allows("/safe/file", SandboxAccess::Read),
            "unconfigured policy must fail closed");

    const auto read = SandboxCapabilityRight::Metadata | SandboxCapabilityRight::Read;
    const auto write = read | SandboxCapabilityRight::Write;
    const auto execute = read | SandboxCapabilityRight::Execute;

    SandboxPolicy invalid;
    require(!invalid.configureCapabilities({{"/", read, SandboxCapabilityOrigin::UserGrant,
                                             SandboxCapabilityLifetime::Persistent}}),
            "filesystem root cannot be granted");
    require(!invalid.configureCapabilities({{"/safe", 0, SandboxCapabilityOrigin::UserGrant,
                                             SandboxCapabilityLifetime::Session}}),
            "empty capability cannot authorize anything");
    require(!invalid.configureCapabilities({
        {"/safe", write | SandboxCapabilityRight::Execute,
         SandboxCapabilityOrigin::UserGrant, SandboxCapabilityLifetime::Session}}),
        "single writable+executable capability violates W^X");
    require(!invalid.configureCapabilities({
        {"/safe/data", write, SandboxCapabilityOrigin::PrivateData,
         SandboxCapabilityLifetime::Persistent},
        {"/safe/data/tools", execute, SandboxCapabilityOrigin::MosaicRuntime,
         SandboxCapabilityLifetime::Launch}}),
        "overlapping write and execute capabilities violate W^X");

    SandboxPolicy rights;
    require(rights.configureCapabilities({
        {"/safe/data", write, SandboxCapabilityOrigin::UserGrant,
         SandboxCapabilityLifetime::Session}}),
        "narrow user capability configures");
    require(rights.allows("/safe/data/file", SandboxAccess::Write),
            "explicit write right is honored");
    require(!rights.allows("/safe/data/new", SandboxAccess::Create),
            "write does not silently imply create");
    require(!rights.allows("/safe/data/file", SandboxAccess::Remove),
            "write does not silently imply remove");
    require(!rights.allows("/safe/data2/file", SandboxAccess::Read),
            "component-boundary prefix collision is denied");
    std::string embeddedNul("/safe/data/ok\0/escape", 20);
    require(!rights.allows(std::string_view(embeddedNul.data(), embeddedNul.size()),
                           SandboxAccess::Read),
            "embedded NUL path is denied");
    require(!rights.allows("/safe/data/../outside", SandboxAccess::Read),
            "parent traversal is denied before matching");
    require(!rights.allows("/safe/data/./file", SandboxAccess::Read),
            "dot components are denied before matching");

    SandboxPolicy alias;
    require(alias.configureCapabilities({
        {"/private/var/mobile/app", write, SandboxCapabilityOrigin::PrivateData,
         SandboxCapabilityLifetime::Persistent},
        {"/foo/private", read, SandboxCapabilityOrigin::UserGrant,
         SandboxCapabilityLifetime::Session}}),
        "Darwin alias test policy configures");
    require(alias.allows("/var/mobile/app/config", SandboxAccess::Write),
            "known Darwin /private/var alias is equivalent");
    require(!alias.allows("/private/foo/private/file", SandboxAccess::Read),
            "arbitrary /private namespace is not collapsed");

    SandboxPolicy strict(SandboxMode::Strict);
    require(strict.configureCapabilities({
        {"/usr/share", read, SandboxCapabilityOrigin::Compatibility,
         SandboxCapabilityLifetime::Launch}}),
        "compatibility-only capability configures");
    require(!strict.wouldAllow("/usr/share/zoneinfo/UTC", SandboxAccess::Read),
            "strict mode ignores compatibility authority");
    strict.setMode(SandboxMode::Compatible);
    auto compatibleDecision = strict.evaluate("/usr/share/zoneinfo/UTC", SandboxAccess::Read);
    require(compatibleDecision.policyAllowed && compatibleDecision.effectiveAllowed &&
            compatibleDecision.matchedOrigin == SandboxCapabilityOrigin::Compatibility,
            "compatible mode activates compatibility capability explicitly");

    strict.setMode(SandboxMode::Audit);
    auto auditDecision = strict.evaluate("/outside/secret", SandboxAccess::Read);
    require(!auditDecision.policyAllowed && auditDecision.effectiveAllowed &&
            auditDecision.disposition == SandboxDecisionDisposition::AllowedAuditBypass,
            "audit exposes denial without blocking");

    strict.setMode(SandboxMode::Disabled);
    auto disabledDecision = strict.evaluate("/outside/secret", SandboxAccess::Read);
    require(!disabledDecision.policyAllowed && disabledDecision.effectiveAllowed &&
            disabledDecision.disposition == SandboxDecisionDisposition::AllowedDisabledBypass,
            "disabled bypass remains distinguishable from an actual grant");

    std::cout << "mosaic sandbox capability security tests passed\n";
    return 0;
}
