// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::runtime::detail {

class Win32GuestEnvironment {
public:
    using Values = std::unordered_map<std::string, std::string>;

    Win32GuestEnvironment();

    static core::Status parse(const std::vector<std::string>& entries, Values& out);
    core::Status lookup(std::string_view name, std::string& value, bool& found) const;
    core::Status replace(Values&& values);
    core::Status assign(std::string name, std::string value, bool overwrite, bool& changed);
    core::Status erase(std::string_view name);

private:
    mutable std::shared_mutex mutex_;
    Values values_;
};

}  // namespace mosaic::runtime::detail

#endif
