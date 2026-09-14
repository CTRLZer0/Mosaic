/*
 * Mosaic — Objective-C ABI catalog codec contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/objc/ObjCABICatalogCodec.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

} // namespace

int main() {
    using namespace mosaic::objc;

    const ObjCABIMethodRecord instance{
        .className = "UIView\\Compat",
        .selector = "setFrame:",
        .encoding = "v20@0:4{CGRect={CGPoint=ff}{CGSize=ff}}8",
        .classMethod = false,
    };
    const ObjCABIMethodRecord classMethod{
        .className = "UIScreen",
        .selector = "mainScreen",
        .encoding = "@8@0:4",
        .classMethod = true,
    };

    std::vector<ObjCABIMethodRecord> input{classMethod, instance, instance};
    std::string encoded;
    auto status = ObjCABICatalogCodec::serialize(input, encoded);
    require(static_cast<bool>(status), "canonical catalog serializes");
    require(encoded.starts_with("MOSAIC-OBJC-ABI\t1\n"),
            "canonical catalog carries the version header");
    require(encoded.find("UIView\\\\Compat") != std::string::npos,
            "canonical catalog escapes backslashes");

    std::vector<ObjCABIMethodRecord> parsed;
    status = ObjCABICatalogCodec::parse(encoded, parsed);
    require(static_cast<bool>(status), "canonical catalog parses");
    require(parsed.size() == 2U, "duplicate canonical records are deduplicated");
    require(parsed[0].className == "UIScreen" || parsed[1].className == "UIScreen",
            "canonical parser preserves class records");
    require(parsed[0].className == "UIView\\Compat" || parsed[1].className == "UIView\\Compat",
            "canonical parser unescapes backslashes");

    std::vector<ObjCABIMethodRecord> preserved{{
        .className = "Preserved",
        .selector = "value",
        .encoding = "@8@0:4",
    }};
    const std::string legacy = "# historical Legacy32 catalog\n"
                               "I\tUIView\tsetFrame:\tv20@0:4{CGRect={CGPoint=ff}{CGSize=ff}}8\n";
    status = ObjCABICatalogCodec::parse(legacy, preserved);
    require(!status, "headerless catalog is rejected by canonical parser by default");
    require(preserved.size() == 1U && preserved.front().className == "Preserved",
            "failed canonical parse preserves caller output");

    ObjCABICatalogParseOptions legacyOptions;
    legacyOptions.allowLegacyHeaderless = true;
    status = ObjCABICatalogCodec::parse(legacy, preserved, legacyOptions);
    require(static_cast<bool>(status), "Legacy32 headerless catalog remains supported explicitly");
    require(preserved.size() == 1U && preserved.front().className == "UIView",
            "legacy catalog decodes into canonical records");
    const std::string conflict = "MOSAIC-OBJC-ABI\t1\n"
                                 "I\tUIView\tsetFrame:\tv20@0:4{CGRect={CGPoint=ff}{CGSize=ff}}8\n"
                                 "I\tUIView\tsetFrame:\tv12@0:4i8\n";
    status = ObjCABICatalogCodec::parse(conflict, preserved);
    require(!status && status.code == mosaic::core::StatusCode::IntegrityFailure,
            "conflicting canonical signatures fail closed");
    require(preserved.size() == 1U && preserved.front().className == "UIView",
            "conflict failure preserves previous successful output");

    std::string serializedPreserved = "unchanged";
    const std::vector<ObjCABIMethodRecord> invalid{{
        .className = "UIView",
        .selector = "",
        .encoding = "v8@0:4",
    }};
    status = ObjCABICatalogCodec::serialize(invalid, serializedPreserved);
    require(!status, "invalid record is rejected during serialization");
    require(serializedPreserved == "unchanged", "failed serialization preserves caller output");

    std::cout << "Objective-C ABI catalog codec contracts passed\n";
    return 0;
}
