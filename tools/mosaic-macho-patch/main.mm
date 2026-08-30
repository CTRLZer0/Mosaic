// Mosaic — host-side Mach-O conversion utility used by runtime packaging.
// Copyright (C) 2026 seregonwar and Mosaic contributors.
// License: GNU Affero General Public License v3.0
// SPDX-License-Identifier: AGPL-3.0-only

#import <Foundation/Foundation.h>

#import "MosaicMachO.h"

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        if (argc != 4) {
            fprintf(stderr,
                    "usage: mosaic-macho-patch <input-macho> <dylib-name> <output>\n");
            return 2;
        }

        NSString* inputPath = [NSString stringWithUTF8String:argv[1]];
        NSString* dylibName = [NSString stringWithUTF8String:argv[2]];
        NSString* outputPath = [NSString stringWithUTF8String:argv[3]];
        NSError* error = nil;
        NSData* input = [NSData dataWithContentsOfFile:inputPath options:0 error:&error];
        if (input == nil) {
            fprintf(stderr, "read input: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        NSData* patched = MOSAICPatchHostToolMachO(input, dylibName, &error);
        if (patched == nil) {
            fprintf(stderr, "patch: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        if (![patched writeToFile:outputPath options:NSDataWritingAtomic error:&error]) {
            fprintf(stderr, "write output: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        return 0;
    }
}
