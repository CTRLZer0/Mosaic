#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

enum class CAbi32SymbolKind : unsigned char { Function, Data };

struct CAbi32Record {
    CAbi32SymbolKind kind = CAbi32SymbolKind::Function;
    std::string provider;
    std::string symbol;
    std::string type;
    std::string returnAbi;
    std::vector<std::string> parameterAbi;
    bool variadic = false;
    std::string ownership;
    std::string recipe;
};

class CAbi32Catalog final {
  public:
    core::Status loadText(std::string_view text);
    const CAbi32Record* find(std::string_view symbol) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
    [[nodiscard]] const std::vector<CAbi32Record>& records() const noexcept { return records_; }

  private:
    static std::string canonicalSymbol(std::string_view symbol);

    std::vector<CAbi32Record> records_;
    std::unordered_map<std::string, std::size_t> indexBySymbol_;
};

} // namespace mosaic::legacy32
