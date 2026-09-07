#!/usr/bin/env python3
"""Host contract for exact/subtree persistent sandbox permission semantics."""
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
if platform.system() != "Darwin":
    print("sandbox permission scope contract skipped: Foundation host required")
    raise SystemExit(0)
CC = shutil.which("clang++") or shutil.which("clang")
if CC is None:
    raise SystemExit("Objective-C++ compiler unavailable")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="mosaic-permission-scope-") as tmp:
        root = Path(tmp)
        source = root / "scope.mm"
        source.write_text(textwrap.dedent(r'''
            #import <Foundation/Foundation.h>
            #import "MosaicSandboxPermissions.h"

            static void require(BOOL condition, NSString* message) {
                if (!condition) {
                    fprintf(stderr, "FAIL: %s\n", message.UTF8String);
                    exit(70);
                }
            }

            int main(void) {
                @autoreleasepool {
                    NSString* key = @"MOSAICSandbox.PersistentRules.v1";
                    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
                    id old = [defaults objectForKey:key];
                    [defaults removeObjectForKey:key];
                    MOSAICSandboxPermissionStore* store = MOSAICSandboxPermissionStore.sharedStore;

                    [store setPersistentDecision:YES operation:@"read" resource:@"/Files/exact.txt"
                        resourceScope:MOSAICSandboxResourceScopeExact risk:MOSAICSandboxRiskLevelLow
                        forBundleIdentifier:@"entry-a"];
                    require([store matchingPersistentRuleForBundleIdentifier:@"entry-a"
                        operation:@"read" resource:@"/Files/exact.txt"] != nil, @"exact path matches");
                    require([store matchingPersistentRuleForBundleIdentifier:@"entry-a"
                        operation:@"read" resource:@"/Files/exact.txt/child"] == nil, @"exact cannot widen");
                    require([store matchingPersistentRuleForBundleIdentifier:@"entry-b"
                        operation:@"read" resource:@"/Files/exact.txt"] == nil, @"entry identity isolation");

                    [store setPersistentDecision:YES operation:@"read" resource:@"/Files/workspace"
                        resourceScope:MOSAICSandboxResourceScopeSubtree risk:MOSAICSandboxRiskLevelLow
                        forBundleIdentifier:@"entry-a"];
                    MOSAICSandboxPermissionRule* subtree = [store matchingPersistentRuleForBundleIdentifier:@"entry-a"
                        operation:@"read" resource:@"/Files/workspace/project/file"];
                    require(subtree != nil && subtree.resourceScope == MOSAICSandboxResourceScopeSubtree,
                            @"subtree explicitly covers descendants");
                    require([store matchingPersistentRuleForBundleIdentifier:@"entry-a"
                        operation:@"write" resource:@"/Files/workspace/project/file"] == nil,
                        @"operation remains bound");

                    NSDictionary* legacy = @{
                        @"legacy-entry": @[@{
                            @"operation": @"read", @"resource": @"/Files/legacy",
                            @"allowed": @YES, @"risk": @0,
                            @"createdAt": @([[NSDate date] timeIntervalSince1970])
                        }]
                    };
                    [defaults setObject:legacy forKey:key];
                    NSArray<MOSAICSandboxPermissionRule*>* rules =
                        [store persistentRulesForBundleIdentifier:@"legacy-entry"];
                    require(rules.count == 1 && rules.firstObject.resourceScope == MOSAICSandboxResourceScopeExact,
                            @"legacy rules migrate fail-closed to exact");
                    require([store matchingPersistentRuleForBundleIdentifier:@"legacy-entry"
                        operation:@"read" resource:@"/Files/legacy/child"] == nil,
                        @"legacy grant does not become subtree");

                    if (old != nil) [defaults setObject:old forKey:key];
                    else [defaults removeObjectForKey:key];
                }
                puts("mosaic sandbox permission scope contract passed");
                return 0;
            }
        '''), encoding="utf-8")
        exe = root / "scope"
        subprocess.run([
            CC, "-std=c++17", "-fobjc-arc", "-framework", "Foundation",
            "-I", str(ROOT / "apps/mobile-host/include/security"),
            str(source), str(ROOT / "apps/mobile-host/src/security/MosaicSandboxPermissions.mm"),
            "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
