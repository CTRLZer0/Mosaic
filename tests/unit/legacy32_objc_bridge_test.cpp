/*
 * Mosaic — legacy iOS ARM32 Objective-C bridge contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AppleARM32CallLayout.h>
#include <ObjC32ABICatalog.h>
#include <ObjC32ProxyRegistry.h>
#include <ObjCTypeEncoding.h>

#include <cassert>
#include <cstdint>
#include <string>
#include <utility>

using namespace mosaic::legacy32;

int main() {
    {
        size_t cursor = 0;
        BridgeType rect;
        auto status = ObjCTypeEncoding::parseType("{CGRect={CGPoint=ff}{CGSize=ff}}", cursor, rect);
        assert(status);
        assert(rect.kind == BridgeValueKind::Aggregate);
        assert(rect.guestSize == 16);
        assert(rect.guestAlignment == 4);
    }

    {
        size_t cursor = 0;
        BridgeType withLongLong;
        auto status = ObjCTypeEncoding::parseType("{Pair=q}", cursor, withLongLong);
        assert(status);
        assert(withLongLong.guestSize == 8);
        assert(withLongLong.guestAlignment == 8);

        cursor = 0;
        BridgeType withDouble;
        status = ObjCTypeEncoding::parseType("{Pair=d}", cursor, withDouble);
        assert(status);
        assert(withDouble.guestSize == 8);
        assert(withDouble.guestAlignment == 4);
    }

    {
        ObjCMethodSignature signature;
        auto status = ObjCTypeEncoding::parseMethod("v24@0:4i8q12", signature);
        assert(status);
        assert(signature.arguments.size() == 4);

        AppleARM32CallLayout layout;
        status = AppleARM32CallPlanner::plan(signature, layout);
        assert(status);
        assert(!layout.hiddenStructReturnPointer);
        assert(layout.returnConvention == ARM32ReturnConvention::Void);
        assert(layout.arguments[0].words[0].kind == ARM32WordLocationKind::CoreRegister);
        assert(layout.arguments[0].words[0].indexOrOffset == 0);  // self
        assert(layout.arguments[1].words[0].indexOrOffset == 1);  // _cmd
        assert(layout.arguments[2].words[0].indexOrOffset == 2);  // int
        assert(layout.arguments[3].words.size() == 2);            // long long
        assert(layout.arguments[3].words[0].kind == ARM32WordLocationKind::CoreRegister);
        assert(layout.arguments[3].words[0].indexOrOffset == 3);
        assert(layout.arguments[3].words[1].kind == ARM32WordLocationKind::Stack);
        assert(layout.arguments[3].words[1].indexOrOffset == 0);
        assert(layout.stackBytes == 4);
    }

    {
        ObjCMethodSignature signature;
        auto status = ObjCTypeEncoding::parseMethod("{CGRect={CGPoint=ff}{CGSize=ff}}8@0:4", signature);
        assert(status);
        AppleARM32CallLayout layout;
        status = AppleARM32CallPlanner::plan(signature, layout);
        assert(status);
        assert(layout.hiddenStructReturnPointer);
        assert(layout.returnConvention == ARM32ReturnConvention::Indirect);
        // r0 is the hidden return pointer, so self/_cmd shift to r1/r2.
        assert(layout.arguments[0].words[0].indexOrOffset == 1);
        assert(layout.arguments[1].words[0].indexOrOffset == 2);
    }

    {
        ObjC32ProxyRegistry proxies;
        auto status = proxies.bind(0x1000U, uintptr_t{0x123456789ULL}, ObjC32ProxyKind::Object);
        assert(status);
        auto guest = proxies.byGuest(0x1000U);
        assert(guest.has_value());
        assert(guest->host == uintptr_t{0x123456789ULL});
        auto host = proxies.byHost(uintptr_t{0x123456789ULL}, ObjC32ProxyKind::Object);
        assert(host.has_value());
        assert(host->guest == 0x1000U);

        status = proxies.bind(0x1000U, uintptr_t{0x9999U}, ObjC32ProxyKind::Object);
        assert(!status);
        proxies.eraseGuest(0x1000U);
        assert(proxies.size() == 0);
    }

    {
        ObjC32ABICatalog catalog;
        auto status = catalog.loadText(
            "# iOS 10.3 ARM32 signatures\n"
            "I\tUIView\tsetFrame:\tv20@0:4{CGRect={CGPoint=ff}{CGSize=ff}}8\n"
            "C\tUIScreen\tmainScreen\t@8@0:4\n");
        assert(status);
        assert(catalog.size() == 2);
        auto setFrame = catalog.lookup("UIView", "setFrame:", false);
        assert(setFrame.has_value());
        assert(setFrame->guestEncoding.find("CGPoint=ff") != std::string::npos);

        status = catalog.loadText("MOSAIC-OBJC-ABI\t1\n"
                                  "I\tNSString\tsubstringFromIndex:\t@12@0:4I8\n");
        assert(status);
        auto substring = catalog.lookup("NSString", "substringFromIndex:", false);
        assert(substring.has_value());
        assert(substring->guestEncoding == "@12@0:4I8");

        const size_t beforeConflict = catalog.size();
        status = catalog.loadText("MOSAIC-OBJC-ABI\t1\n"
                                  "I\tUILabel\ttext\t@8@0:4\n"
                                  "I\tUIView\tsetFrame:\tv12@0:4i8\n");
        assert(!status);
        assert(catalog.size() == beforeConflict);
        assert(!catalog.lookup("UILabel", "text", false).has_value());

        ObjC32MethodABI arcLiteA;
        arcLiteA.className = "__ARCLite__";
        arcLiteA.selector = "load";
        arcLiteA.guestEncoding = "v8@0:4";
        arcLiteA.classMethod = true;
        arcLiteA.guestClassAddress = 0x10000U;
        arcLiteA.guestSelectorAddress = 0x10100U;
        arcLiteA.guestIMP = 0x10201U;
        assert(catalog.add(arcLiteA));
        ObjC32MethodABI arcLiteB = arcLiteA;
        arcLiteB.guestClassAddress = 0x20000U;
        arcLiteB.guestIMP = 0x20201U;
        assert(catalog.add(arcLiteB));
        assert(catalog.lookupGuest(0x10000U, "load", true)->guestIMP == 0x10201U);
        assert(catalog.lookupGuest(0x20000U, "load", true)->guestIMP == 0x20201U);
        assert(!catalog.guestClassAddress("__ARCLite__").has_value());

        ObjC32MethodABI conflict;
        conflict.className = "UIView";
        conflict.selector = "setFrame:";
        conflict.classMethod = false;
        conflict.guestEncoding = "v12@0:4i8";
        status = catalog.add(std::move(conflict));
        assert(!status);
    }

    return 0;
}
