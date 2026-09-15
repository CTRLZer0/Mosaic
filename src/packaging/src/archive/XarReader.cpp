/*
 * Mosaic — bounded XAR table-of-contents reader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "ArchiveInternal.h"

#include <mosaic/core/Deflate.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>

namespace mosaic::packaging::archive::detail {
namespace {

constexpr std::uint32_t kXarMagic = 0x78617221u; // "xar!"
constexpr std::size_t kXarHeaderSize = 28;
constexpr std::size_t kMaxXarNestingDepth = 256;
constexpr std::size_t kMaxXarFieldBytes = 1024 * 1024;
constexpr std::size_t kMaxXarPathBytes = 64 * 1024;

struct XmlToken {
    enum class Kind { Start, End, Text } kind = Kind::Text;
    std::string name;
    std::string_view text;
    std::string style;
    bool selfClosing = false;
};
[[nodiscard]] bool isXmlNameChar(char value) noexcept {
    const auto c = static_cast<unsigned char>(value);
    return std::isalnum(c) != 0 || value == '_' || value == ':' || value == '-' || value == '.';
}

void appendUtf8(std::string& output, std::uint32_t codepoint) {
    if (codepoint <= 0x7fu)
        output.push_back(static_cast<char>(codepoint));
    else if (codepoint <= 0x7ffu) {
        output.push_back(static_cast<char>(0xc0u | (codepoint >> 6u)));
        output.push_back(static_cast<char>(0x80u | (codepoint & 0x3fu)));
    } else if (codepoint <= 0xffffu) {
        output.push_back(static_cast<char>(0xe0u | (codepoint >> 12u)));
        output.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | (codepoint & 0x3fu)));
    } else {
        output.push_back(static_cast<char>(0xf0u | (codepoint >> 18u)));
        output.push_back(static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | (codepoint & 0x3fu)));
    }
}
[[nodiscard]] bool decodeXml(std::string_view input, std::string& output) {
    output.clear();
    output.reserve(input.size());
    for (std::size_t index = 0; index < input.size();) {
        if (input[index] != '&') {
            output.push_back(input[index++]);
            continue;
        }
        const auto semi = input.find(';', index + 1);
        if (semi == std::string_view::npos || semi - index > 16)
            return false;
        const auto entity = input.substr(index + 1, semi - index - 1);
        if (entity == "amp")
            output.push_back('&');
        else if (entity == "lt")
            output.push_back('<');
        else if (entity == "gt")
            output.push_back('>');
        else if (entity == "quot")
            output.push_back('"');
        else if (entity == "apos")
            output.push_back('\'');
        else if (!entity.empty() && entity.front() == '#') {
            std::uint32_t value = 0;
            const bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
            const auto digits = entity.substr(hex ? 2 : 1);
            if (digits.empty())
                return false;
            const auto result =
                std::from_chars(digits.data(), digits.data() + digits.size(), value, hex ? 16 : 10);
            if (result.ec != std::errc{} || result.ptr != digits.data() + digits.size() ||
                value > 0x10ffffu || (value >= 0xd800u && value <= 0xdfffu))
                return false;
            appendUtf8(output, value);
        } else
            return false;
        index = semi + 1;
    }
    return true;
}
class XmlCursor {
  public:
    explicit XmlCursor(std::string_view input) : input_(input) {}

    [[nodiscard]] Status next(XmlToken& token, bool& available) {
        available = false;
        for (;;) {
            if (position_ >= input_.size())
                return Status::ok();
            if (input_[position_] != '<') {
                const auto end = input_.find('<', position_);
                token = {};
                token.kind = XmlToken::Kind::Text;
                token.text = input_.substr(position_, end == std::string_view::npos
                                                          ? input_.size() - position_
                                                          : end - position_);
                position_ = end == std::string_view::npos ? input_.size() : end;
                available = true;
                return Status::ok();
            }
            if (input_.substr(position_, 4) == "<!--") {
                const auto end = input_.find("-->", position_ + 4);
                if (end == std::string_view::npos)
                    return fail(ErrorCode::Corrupt, "unterminated XAR XML comment");
                position_ = end + 3;
                continue;
            }
            if (input_.substr(position_, 2) == "<?") {
                const auto end = input_.find("?>", position_ + 2);
                if (end == std::string_view::npos)
                    return fail(ErrorCode::Corrupt, "unterminated XAR XML declaration");
                position_ = end + 2;
                continue;
            }
            if (input_.substr(position_, 2) == "<!") {
                return fail(ErrorCode::Unsupported,
                            "XAR TOC declarations/entities are not accepted");
            }
            break;
        }
        token = {};
        ++position_;
        if (position_ < input_.size() && input_[position_] == '/') {
            ++position_;
            token.kind = XmlToken::Kind::End;
            auto status = parseName(token.name);
            if (!status)
                return status;
            skipWhitespace();
            if (position_ >= input_.size() || input_[position_] != '>')
                return fail(ErrorCode::Corrupt, "malformed XAR XML closing tag");
            ++position_;
            available = true;
            return Status::ok();
        }

        token.kind = XmlToken::Kind::Start;
        auto status = parseName(token.name);
        if (!status)
            return status;
        for (;;) {
            skipWhitespace();
            if (position_ >= input_.size())
                return fail(ErrorCode::Corrupt, "truncated XAR XML start tag");
            if (input_[position_] == '>') {
                ++position_;
                available = true;
                return Status::ok();
            }
            if (input_[position_] == '/' && position_ + 1 < input_.size() &&
                input_[position_ + 1] == '>') {
                position_ += 2;
                token.selfClosing = true;
                available = true;
                return Status::ok();
            }
            std::string attribute;
            status = parseName(attribute);
            if (!status)
                return status;
            skipWhitespace();
            if (position_ >= input_.size() || input_[position_] != '=')
                return fail(ErrorCode::Corrupt, "malformed XAR XML attribute");
            ++position_;
            skipWhitespace();
            if (position_ >= input_.size() ||
                (input_[position_] != '"' && input_[position_] != '\''))
                return fail(ErrorCode::Corrupt, "unquoted XAR XML attribute");
            const char quote = input_[position_++];
            const auto end = input_.find(quote, position_);
            if (end == std::string_view::npos)
                return fail(ErrorCode::Corrupt, "unterminated XAR XML attribute");
            if (attribute == "style") {
                if (!decodeXml(input_.substr(position_, end - position_), token.style))
                    return fail(ErrorCode::Corrupt, "invalid XAR XML entity in style");
            }
            position_ = end + 1;
        }
    }

  private:
    void skipWhitespace() noexcept {
        while (position_ < input_.size() &&
               std::isspace(static_cast<unsigned char>(input_[position_])) != 0)
            ++position_;
    }

    [[nodiscard]] Status parseName(std::string& name) {
        const auto begin = position_;
        while (position_ < input_.size() && isXmlNameChar(input_[position_]))
            ++position_;
        if (position_ == begin)
            return fail(ErrorCode::Corrupt, "missing XAR XML name");
        name.assign(input_.substr(begin, position_ - begin));
        return Status::ok();
    }

    std::string_view input_;
    std::size_t position_ = 0;
};

[[nodiscard]] std::string trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0)
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0)
        text.remove_suffix(1);
    return std::string(text);
}
[[nodiscard]] bool parseU64(std::string_view text, std::uint64_t& value) {
    const auto cleaned = trim(text);
    if (cleaned.empty())
        return false;
    const auto result = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), value, 10);
    return result.ec == std::errc{} && result.ptr == cleaned.data() + cleaned.size();
}

struct PendingEntry {
    std::string name;
    std::string type;
    std::string encoding;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    std::uint64_t size = 0;
    bool hasData = false;
};

[[nodiscard]] std::string basenameOf(std::string_view path) {
    const auto slash = path.rfind('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

[[nodiscard]] Status parseToc(std::string_view xml, std::string_view wantedBasename,
                              const ExtractOptions& options, XarMember& result) {
    XmlCursor cursor(xml);
    std::vector<PendingEntry> stack;
    std::string field;
    std::string fieldText;
    std::uint64_t tokenCount = 0;
    std::uint64_t fileCount = 0;
    unsigned dataDepth = 0;
    bool found = false;
    for (;;) {
        XmlToken token;
        bool available = false;
        auto status = cursor.next(token, available);
        if (!status)
            return status;
        if (!available)
            break;
        if (++tokenCount > 8'000'000ull)
            return fail(ErrorCode::LimitExceeded, "XAR XML token count exceeds limit");
        if (token.kind == XmlToken::Kind::Text) {
            if (!field.empty()) {
                if (token.text.size() > kMaxXarFieldBytes - fieldText.size())
                    return fail(ErrorCode::LimitExceeded, "XAR XML field exceeds safety limit");
                fieldText.append(token.text);
            }
            continue;
        }
        if (token.kind == XmlToken::Kind::Start) {
            if (token.name == "file") {
                if (++fileCount > options.maxEntries)
                    return fail(ErrorCode::LimitExceeded,
                                "XAR file count exceeds configured limit");
                if (stack.size() >= kMaxXarNestingDepth)
                    return fail(ErrorCode::LimitExceeded, "XAR file nesting exceeds safety limit");
                stack.emplace_back();
            } else if (token.name == "data" && !stack.empty()) {
                ++dataDepth;
                stack.back().hasData = true;
            } else if (token.name == "encoding" && dataDepth > 0 && !stack.empty()) {
                stack.back().encoding = token.style;
            } else if (!stack.empty() &&
                       (token.name == "name" || token.name == "type" ||
                        (dataDepth > 0 && (token.name == "offset" || token.name == "length" ||
                                           token.name == "size")))) {
                field = token.name;
                fieldText.clear();
            }
            if (token.selfClosing && token.name == "data" && dataDepth > 0)
                --dataDepth;
            continue;
        }
        if (!field.empty() && token.name == field && !stack.empty()) {
            std::string decoded;
            if (!decodeXml(trim(fieldText), decoded))
                return fail(ErrorCode::Corrupt, "invalid XML entity in XAR TOC field");
            auto& current = stack.back();
            if (field == "name")
                current.name = std::move(decoded);
            else if (field == "type")
                current.type = std::move(decoded);
            else {
                std::uint64_t number = 0;
                if (!parseU64(decoded, number))
                    return fail(ErrorCode::Corrupt, "invalid numeric XAR TOC field");
                if (field == "offset")
                    current.offset = number;
                else if (field == "length")
                    current.length = number;
                else
                    current.size = number;
            }
            field.clear();
            fieldText.clear();
        }
        if (token.name == "data") {
            if (dataDepth == 0)
                return fail(ErrorCode::Corrupt, "unbalanced XAR data element");
            --dataDepth;
            continue;
        }
        if (token.name != "file")
            continue;
        if (stack.empty())
            return fail(ErrorCode::Corrupt, "unbalanced XAR file element");
        auto current = stack.back();
        std::string fullPath;
        for (const auto& entry : stack) {
            if (entry.name.empty())
                continue;
            const std::size_t separator = fullPath.empty() ? 0U : 1U;
            if (fullPath.size() > kMaxXarPathBytes ||
                separator > kMaxXarPathBytes - fullPath.size() ||
                entry.name.size() > kMaxXarPathBytes - fullPath.size() - separator)
                return fail(ErrorCode::LimitExceeded, "XAR member path exceeds safety limit");
            if (separator != 0U)
                fullPath.push_back('/');
            fullPath += entry.name;
        }
        if (current.type == "file" && current.hasData && basenameOf(fullPath) == wantedBasename) {
            if (found)
                return fail(ErrorCode::Corrupt, "XAR member basename is ambiguous");
            result.path = std::move(fullPath);
            result.encoding = std::move(current.encoding);
            result.offset = current.offset;
            result.archivedLength = current.length;
            result.unpackedSize = current.size;
            found = true;
        }
        stack.pop_back();
    }
    if (!stack.empty() || dataDepth != 0)
        return fail(ErrorCode::Corrupt, "unbalanced XAR TOC XML");
    if (!found)
        return fail(ErrorCode::Corrupt, "requested XAR member was not found");
    return Status::ok();
}

} // namespace
Status locateXarMember(const std::filesystem::path& xar, std::string_view basename,
                       const ExtractOptions& options, XarMember& member,
                       std::uint64_t& heapOffset) {
    if (basename.empty() || basename.find('/') != std::string_view::npos ||
        basename.find('\\') != std::string_view::npos)
        return fail(ErrorCode::InvalidFormat, "invalid XAR member selector");
    std::error_code error;
    const auto fileSize = std::filesystem::file_size(xar, error);
    if (error)
        return fail(ErrorCode::Io, "cannot stat XAR archive");
    if (fileSize < kXarHeaderSize)
        return fail(ErrorCode::InvalidFormat, "file is too small to be XAR");

    FileSliceReader headerReader(xar, 0, kXarHeaderSize);
    if (!headerReader.openStatus())
        return headerReader.openStatus();
    std::array<std::byte, kXarHeaderSize> header{};
    auto status = headerReader.readExact(header);
    if (!status)
        return status;
    if (loadBE<std::uint32_t>(header, 0) != kXarMagic)
        return fail(ErrorCode::InvalidFormat, "invalid XAR magic");
    const auto headerSize = loadBE<std::uint16_t>(header, 4);
    const auto version = loadBE<std::uint16_t>(header, 6);
    const auto tocCompressed = loadBE<std::uint64_t>(header, 8);
    const auto tocExpanded = loadBE<std::uint64_t>(header, 16);
    if ((version != 0 && version != 1) || headerSize < kXarHeaderSize || headerSize > fileSize ||
        tocCompressed == 0 || tocExpanded == 0 || tocCompressed > options.maxTocBytes ||
        tocExpanded > options.maxTocBytes || tocCompressed > fileSize - headerSize)
        return fail(ErrorCode::Bounds, "XAR header/TOC exceeds configured limits");
    if (!checkedAdd(headerSize, tocCompressed, heapOffset) || heapOffset > fileSize)
        return fail(ErrorCode::Bounds, "XAR heap offset overflow");

    FileSliceReader tocReader(xar, headerSize, tocCompressed);
    if (!tocReader.openStatus())
        return tocReader.openStatus();
    std::vector<std::byte> compressed(static_cast<std::size_t>(tocCompressed));
    status = tocReader.readExact(compressed);
    if (!status)
        return status;
    std::vector<std::byte> expanded(static_cast<std::size_t>(tocExpanded));
    if (!mosaic::core::inflateZlibExact(compressed, expanded))
        return fail(ErrorCode::Corrupt, "XAR table of contents failed zlib validation");
    const std::string_view xml(reinterpret_cast<const char*>(expanded.data()), expanded.size());
    status = parseToc(xml, basename, options, member);
    if (!status)
        return status;

    std::uint64_t absoluteOffset = 0;
    if (!checkedAdd(heapOffset, member.offset, absoluteOffset) || absoluteOffset > fileSize ||
        member.archivedLength > fileSize - absoluteOffset)
        return fail(ErrorCode::Bounds, "XAR member exceeds archive bounds");
    return Status::ok();
}

} // namespace mosaic::packaging::archive::detail
