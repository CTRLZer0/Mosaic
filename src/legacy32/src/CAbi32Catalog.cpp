#include <CAbi32Catalog.h>

#include <array>
#include <utility>

namespace mosaic::legacy32 {
namespace {

constexpr std::string_view kHeader = "MOSAIC-C-ABI\t1";
constexpr std::size_t kMaximumBytes = 8U * 1024U * 1024U;
constexpr std::size_t kMaximumRecords = 65'536U;
constexpr std::size_t kMaximumFieldBytes = 8U * 1024U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unescape(std::string_view field, std::string& value) {
    if (field.size() > kMaximumFieldBytes)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "C ABI catalog field exceeds safety limit");
    value.clear();
    value.reserve(field.size());
    for (std::size_t index = 0; index < field.size(); ++index) {
        if (field[index] != '\\') {
            value.push_back(field[index]);
            continue;
        }
        if (++index >= field.size())
            return invalid("C ABI catalog field ends with an escape");
        switch (field[index]) {
        case 't':
            value.push_back('\t');
            break;
        case 'n':
            value.push_back('\n');
            break;
        case 'r':
            value.push_back('\r');
            break;
        case '\\':
            value.push_back('\\');
            break;
        default:
            return invalid("C ABI catalog field contains an unsupported escape");
        }
    }
    return core::Status::ok();
}

core::Status splitFields(std::string_view line, std::array<std::string_view, 9>& fields) {
    std::size_t fieldIndex = 0;
    std::size_t start = 0;
    for (std::size_t index = 0; index <= line.size(); ++index) {
        if (index != line.size() && line[index] != '\t')
            continue;
        if (fieldIndex >= fields.size())
            return invalid("C ABI catalog record has too many fields");
        fields[fieldIndex++] = line.substr(start, index - start);
        start = index + 1U;
    }
    if (fieldIndex != fields.size())
        return invalid("C ABI catalog record field count is invalid");
    return core::Status::ok();
}

std::vector<std::string> splitParameters(std::string_view value) {
    std::vector<std::string> result;
    std::size_t start = 0;
    while (start < value.size()) {
        const std::size_t end = value.find(',', start);
        const std::size_t count =
            end == std::string_view::npos ? value.size() - start : end - start;
        if (count != 0U)
            result.emplace_back(value.substr(start, count));
        if (end == std::string_view::npos)
            break;
        start = end + 1U;
    }
    return result;
}

} // namespace

std::string CAbi32Catalog::canonicalSymbol(std::string_view symbol) {
    while (!symbol.empty() && symbol.front() == '_')
        symbol.remove_prefix(1);
    return std::string(symbol);
}

core::Status CAbi32Catalog::loadText(std::string_view text) {
    if (text.size() > kMaximumBytes)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "C ABI catalog exceeds byte safety limit");

    const std::size_t firstNewline = text.find('\n');
    if (firstNewline == std::string_view::npos || text.substr(0, firstNewline) != kHeader)
        return invalid("C ABI catalog has an unsupported header");

    std::vector<CAbi32Record> nextRecords;
    std::unordered_map<std::string, std::size_t> nextIndex;
    std::size_t cursor = firstNewline + 1U;
    while (cursor < text.size()) {
        const std::size_t newline = text.find('\n', cursor);
        const std::size_t end = newline == std::string_view::npos ? text.size() : newline;
        const std::string_view line = text.substr(cursor, end - cursor);
        cursor = newline == std::string_view::npos ? text.size() : newline + 1U;
        if (line.empty())
            continue;
        if (nextRecords.size() >= kMaximumRecords)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "C ABI catalog exceeds record safety limit");

        std::array<std::string_view, 9> fields{};
        auto status = splitFields(line, fields);
        if (!status)
            return status;

        std::array<std::string, 9> decoded{};
        for (std::size_t index = 0; index < fields.size(); ++index) {
            status = unescape(fields[index], decoded[index]);
            if (!status)
                return status;
        }

        CAbi32Record record;
        if (decoded[0] == "F")
            record.kind = CAbi32SymbolKind::Function;
        else if (decoded[0] == "D")
            record.kind = CAbi32SymbolKind::Data;
        else
            return invalid("C ABI catalog record kind is invalid");
        if (decoded[2].empty() || decoded[3].empty())
            return invalid("C ABI catalog record is incomplete");
        if (decoded[6] != "0" && decoded[6] != "1")
            return invalid("C ABI catalog variadic flag is invalid");

        record.provider = std::move(decoded[1]);
        record.symbol = canonicalSymbol(decoded[2]);
        record.type = std::move(decoded[3]);
        record.returnAbi = std::move(decoded[4]);
        record.parameterAbi = splitParameters(decoded[5]);
        record.variadic = decoded[6] == "1";
        record.ownership = std::move(decoded[7]);
        record.recipe = std::move(decoded[8]);
        if (record.kind == CAbi32SymbolKind::Data &&
            (!record.returnAbi.empty() || !record.parameterAbi.empty() || record.variadic))
            return invalid("C ABI data record contains function metadata");

        const auto existing = nextIndex.find(record.symbol);
        if (existing != nextIndex.end()) {
            const auto& previous = nextRecords[existing->second];
            if (previous.kind != record.kind || previous.type != record.type ||
                previous.returnAbi != record.returnAbi ||
                previous.parameterAbi != record.parameterAbi ||
                previous.variadic != record.variadic || previous.recipe != record.recipe)
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "C ABI catalog contains conflicting symbol contracts");
            continue;
        }
        const std::size_t index = nextRecords.size();
        nextIndex.emplace(record.symbol, index);
        nextRecords.push_back(std::move(record));
    }

    records_ = std::move(nextRecords);
    indexBySymbol_ = std::move(nextIndex);
    return core::Status::ok();
}

const CAbi32Record* CAbi32Catalog::find(std::string_view symbol) const noexcept {
    const auto found = indexBySymbol_.find(canonicalSymbol(symbol));
    return found == indexBySymbol_.end() ? nullptr : &records_[found->second];
}

} // namespace mosaic::legacy32
