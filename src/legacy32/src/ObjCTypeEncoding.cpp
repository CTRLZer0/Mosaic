/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/ObjCTypeEncoding.h>

#include <cctype>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

void skipQualifiers(std::string_view encoding, size_t& cursor) {
    while (cursor < encoding.size()) {
        switch (encoding[cursor]) {
            case 'r': case 'n': case 'N': case 'o': case 'O': case 'R': case 'V':
                ++cursor;
                continue;
            default:
                return;
        }
    }
}

void skipOffset(std::string_view encoding, size_t& cursor) {
    if (cursor < encoding.size() && (encoding[cursor] == '+' || encoding[cursor] == '-')) {
        ++cursor;
    }
    while (cursor < encoding.size() && std::isdigit(static_cast<unsigned char>(encoding[cursor]))) {
        ++cursor;
    }
}

bool consumeBalanced(std::string_view encoding, size_t& cursor, char open, char close) {
    if (cursor >= encoding.size() || encoding[cursor] != open) return false;
    size_t depth = 0;
    bool quoted = false;
    for (; cursor < encoding.size(); ++cursor) {
        const char ch = encoding[cursor];
        if (ch == '"') {
            quoted = !quoted;
            continue;
        }
        if (quoted) continue;
        if (ch == open) ++depth;
        else if (ch == close) {
            if (--depth == 0) {
                ++cursor;
                return true;
            }
        }
    }
    return false;
}

BridgeType primitive(BridgeValueKind kind, size_t size, size_t alignment, char code) {
    BridgeType result;
    result.kind = kind;
    result.guestSize = size;
    result.guestAlignment = alignment;
    result.encoding.assign(1, code);
    return result;
}

}  // namespace

core::Status ObjCTypeEncoding::parseType(std::string_view encoding, size_t& cursor,
                                         BridgeType& out) {
    skipQualifiers(encoding, cursor);
    if (cursor >= encoding.size()) return invalid("Objective-C type encoding is truncated");

    const size_t start = cursor;
    const char code = encoding[cursor++];
    switch (code) {
        case 'v': out = primitive(BridgeValueKind::Void, 0, 1, code); break;
        case 'c': out = primitive(BridgeValueKind::SignedInteger, 1, 1, code); break;
        case 'C': out = primitive(BridgeValueKind::UnsignedInteger, 1, 1, code); break;
        case 's': out = primitive(BridgeValueKind::SignedInteger, 2, 2, code); break;
        case 'S': out = primitive(BridgeValueKind::UnsignedInteger, 2, 2, code); break;
        case 'i': case 'l':
            out = primitive(BridgeValueKind::SignedInteger, 4, 4, code); break;
        case 'I': case 'L':
            out = primitive(BridgeValueKind::UnsignedInteger, 4, 4, code); break;
        // Apple's historical ARM iOS ABI intentionally caps natural alignment
        // for scalar types larger than four bytes at four bytes. This differs
        // from generic AAPCS32 and must be preserved when marshalling structs
        // and call frames from an ARMv7 guest.
        case 'q': out = primitive(BridgeValueKind::SignedInteger, 8, 4, code); break;
        case 'Q': out = primitive(BridgeValueKind::UnsignedInteger, 8, 4, code); break;
        case 'f': out = primitive(BridgeValueKind::Float, 4, 4, code); break;
        case 'd': case 'D':
            out = primitive(BridgeValueKind::Double, 8, 4, code); break;
        case 'B': out = primitive(BridgeValueKind::Bool, 1, 1, code); break;
        case '*': out = primitive(BridgeValueKind::CString, 4, 4, code); break;
        case '#': out = primitive(BridgeValueKind::Class, 4, 4, code); break;
        case ':': out = primitive(BridgeValueKind::Selector, 4, 4, code); break;
        case '@': {
            out = primitive(BridgeValueKind::Object, 4, 4, code);
            if (cursor < encoding.size() && encoding[cursor] == '?') {
                ++cursor;
                out.encoding = "@?";
            } else if (cursor < encoding.size() && encoding[cursor] == '"') {
                ++cursor;
                while (cursor < encoding.size() && encoding[cursor] != '"') ++cursor;
                if (cursor >= encoding.size()) return invalid("Objective-C object class name is unterminated");
                ++cursor;
                out.encoding.assign(encoding.substr(start, cursor - start));
            }
            break;
        }
        case '^': {
            BridgeType pointee;
            auto status = parseType(encoding, cursor, pointee);
            if (!status) return status;
            out = primitive(BridgeValueKind::Pointer, 4, 4, code);
            out.encoding.assign(encoding.substr(start, cursor - start));
            break;
        }
        case '{': case '[': case '(': {
            const char close = code == '{' ? '}' : (code == '[' ? ']' : ')');
            cursor = start;
            if (!consumeBalanced(encoding, cursor, code, close)) {
                return invalid("Objective-C aggregate type encoding is unterminated");
            }
            out.kind = BridgeValueKind::Aggregate;
            // Aggregate layout is intentionally deferred to the Apple ARM32
            // layout engine. Host NSGetSizeAndAlignment cannot be used because
            // it reports the ARM64 host ABI, not the guest's historical iOS ABI.
            out.guestSize = 0;
            out.guestAlignment = 1;
            out.encoding.assign(encoding.substr(start, cursor - start));
            break;
        }
        case 'b': {
            while (cursor < encoding.size() && std::isdigit(static_cast<unsigned char>(encoding[cursor]))) ++cursor;
            out.kind = BridgeValueKind::Aggregate;
            out.guestSize = 0;
            out.guestAlignment = 1;
            out.encoding.assign(encoding.substr(start, cursor - start));
            break;
        }
        case '?':
            out = primitive(BridgeValueKind::Unknown, 0, 1, code);
            break;
        default:
            return invalid("unsupported Objective-C type encoding");
    }
    return core::Status::ok();
}

core::Status ObjCTypeEncoding::parseMethod(std::string_view encoding,
                                           ObjCMethodSignature& out) {
    out = {};
    size_t cursor = 0;
    auto status = parseType(encoding, cursor, out.returnType);
    if (!status) return status;
    skipOffset(encoding, cursor);

    while (cursor < encoding.size()) {
        BridgeType argument;
        status = parseType(encoding, cursor, argument);
        if (!status) return status;
        out.arguments.push_back(std::move(argument));
        skipOffset(encoding, cursor);
    }
    if (out.arguments.size() < 2 || out.arguments[0].kind != BridgeValueKind::Object ||
        out.arguments[1].kind != BridgeValueKind::Selector) {
        return invalid("Objective-C method encoding does not contain self/_cmd arguments");
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
