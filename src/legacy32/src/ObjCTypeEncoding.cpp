/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/ObjCTypeEncoding.h>

#include <algorithm>
#include <cctype>
#include <limits>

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

void skipQuotedName(std::string_view encoding, size_t& cursor) {
    if (cursor >= encoding.size() || encoding[cursor] != '"') return;
    ++cursor;
    while (cursor < encoding.size() && encoding[cursor] != '"') ++cursor;
    if (cursor < encoding.size()) ++cursor;
}

bool checkedAdd(size_t lhs, size_t rhs, size_t& out) {
    if (rhs > std::numeric_limits<size_t>::max() - lhs) return false;
    out = lhs + rhs;
    return true;
}

bool checkedMultiply(size_t lhs, size_t rhs, size_t& out) {
    if (lhs != 0 && rhs > std::numeric_limits<size_t>::max() / lhs) return false;
    out = lhs * rhs;
    return true;
}

bool alignUp(size_t value, size_t alignment, size_t& out) {
    if (alignment == 0) return false;
    const size_t mask = alignment - 1U;
    if ((alignment & mask) != 0) return false;
    if (value > std::numeric_limits<size_t>::max() - mask) return false;
    out = (value + mask) & ~mask;
    return true;
}

BridgeType primitive(BridgeValueKind kind, size_t size, size_t alignment, char code) {
    BridgeType result;
    result.kind = kind;
    result.guestSize = size;
    result.guestAlignment = alignment;
    result.encoding.assign(1, code);
    return result;
}

core::Status parseStructOrUnion(std::string_view encoding, size_t start, size_t& cursor,
                                char open, char close, BridgeType& out) {
    // cursor points just after the opening delimiter.
    while (cursor < encoding.size() && encoding[cursor] != '=' && encoding[cursor] != close) {
        ++cursor;
    }
    if (cursor >= encoding.size()) return invalid("Objective-C aggregate name is unterminated");
    if (encoding[cursor] == close) {
        ++cursor;
        out.kind = BridgeValueKind::Aggregate;
        out.guestSize = 0;
        out.guestAlignment = 1;
        out.encoding.assign(encoding.substr(start, cursor - start));
        return core::Status::ok();
    }
    ++cursor;  // '='

    size_t aggregateSize = 0;
    size_t aggregateAlignment = 1;
    while (cursor < encoding.size() && encoding[cursor] != close) {
        skipQuotedName(encoding, cursor);
        if (cursor >= encoding.size() || encoding[cursor] == close) break;

        BridgeType field;
        auto status = ObjCTypeEncoding::parseType(encoding, cursor, field);
        if (!status) return status;
        if (field.kind == BridgeValueKind::Void || field.kind == BridgeValueKind::Unknown) {
            return invalid("Objective-C aggregate contains a field with unknown layout");
        }
        const size_t fieldAlignment = std::clamp<size_t>(field.guestAlignment, 1, 4);
        aggregateAlignment = std::max(aggregateAlignment, fieldAlignment);

        if (open == '{') {
            size_t aligned = 0;
            if (!alignUp(aggregateSize, fieldAlignment, aligned) ||
                !checkedAdd(aligned, field.guestSize, aggregateSize)) {
                return invalid("Objective-C struct layout overflows");
            }
        } else {
            aggregateSize = std::max(aggregateSize, field.guestSize);
        }
    }
    if (cursor >= encoding.size() || encoding[cursor] != close) {
        return invalid("Objective-C aggregate type encoding is unterminated");
    }
    ++cursor;

    size_t roundedSize = 0;
    if (!alignUp(aggregateSize, aggregateAlignment, roundedSize)) {
        return invalid("Objective-C aggregate size overflows");
    }
    out.kind = BridgeValueKind::Aggregate;
    out.guestSize = roundedSize;
    out.guestAlignment = aggregateAlignment;
    out.encoding.assign(encoding.substr(start, cursor - start));
    return core::Status::ok();
}

core::Status parseArray(std::string_view encoding, size_t start, size_t& cursor, BridgeType& out) {
    size_t count = 0;
    bool sawDigit = false;
    while (cursor < encoding.size() && std::isdigit(static_cast<unsigned char>(encoding[cursor]))) {
        sawDigit = true;
        const unsigned digit = static_cast<unsigned>(encoding[cursor] - '0');
        if (count > (std::numeric_limits<size_t>::max() - digit) / 10U) {
            return invalid("Objective-C array count overflows");
        }
        count = count * 10U + digit;
        ++cursor;
    }
    if (!sawDigit) return invalid("Objective-C array encoding is missing its element count");

    BridgeType element;
    auto status = ObjCTypeEncoding::parseType(encoding, cursor, element);
    if (!status) return status;
    if (cursor >= encoding.size() || encoding[cursor] != ']') {
        return invalid("Objective-C array type encoding is unterminated");
    }
    ++cursor;

    size_t stride = 0;
    if (!alignUp(element.guestSize, std::clamp<size_t>(element.guestAlignment, 1, 4), stride)) {
        return invalid("Objective-C array element stride overflows");
    }
    size_t total = 0;
    if (!checkedMultiply(stride, count, total)) {
        return invalid("Objective-C array layout overflows");
    }
    out.kind = BridgeValueKind::Aggregate;
    out.guestSize = total;
    out.guestAlignment = std::clamp<size_t>(element.guestAlignment, 1, 4);
    out.encoding.assign(encoding.substr(start, cursor - start));
    return core::Status::ok();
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
        // Historical Apple ARM iOS caps scalar natural alignment at four bytes.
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
        case '{':
            return parseStructOrUnion(encoding, start, cursor, '{', '}', out);
        case '(':
            return parseStructOrUnion(encoding, start, cursor, '(', ')', out);
        case '[':
            return parseArray(encoding, start, cursor, out);
        case 'b': {
            // Bitfields are represented as aggregate storage. They are uncommon
            // in public Objective-C method signatures; layout is rounded to the
            // minimum number of bytes and kept byte-aligned for safe marshalling.
            size_t bits = 0;
            bool sawDigit = false;
            while (cursor < encoding.size() && std::isdigit(static_cast<unsigned char>(encoding[cursor]))) {
                sawDigit = true;
                const unsigned digit = static_cast<unsigned>(encoding[cursor] - '0');
                if (bits > (std::numeric_limits<size_t>::max() - digit) / 10U) {
                    return invalid("Objective-C bitfield width overflows");
                }
                bits = bits * 10U + digit;
                ++cursor;
            }
            if (!sawDigit) return invalid("Objective-C bitfield has no width");
            out.kind = BridgeValueKind::Aggregate;
            out.guestSize = (bits + 7U) / 8U;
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
