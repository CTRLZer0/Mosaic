// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32GuestEnvironment.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <system_error>

namespace mosaic::runtime::detail {
namespace {

Win32GuestEnvironment::Values snapshotHostEnvironment() {
    Win32GuestEnvironment::Values result;
    using EnvironmentBlock = std::unique_ptr<char, decltype(&FreeEnvironmentStringsA)>;
    EnvironmentBlock block(GetEnvironmentStringsA(), &FreeEnvironmentStringsA);
    if (!block) return result;

    for (const char* entry = block.get(); *entry != '\0';
         entry += std::strlen(entry) + 1U) {
        if (*entry == '=') continue;
        const std::string_view text(entry);
        const size_t split = text.find('=');
        if (split == std::string_view::npos || split == 0) continue;
        result.insert_or_assign(std::string(text.substr(0, split)),
                                std::string(text.substr(split + 1)));
    }
    return result;
}

}  // namespace

Win32GuestEnvironment::Win32GuestEnvironment() : values_(snapshotHostEnvironment()) {}

core::Status Win32GuestEnvironment::parse(
    const std::vector<std::string>& entries, Values& out) {
    Values parsed;
    try {
        parsed.reserve(entries.size());
        for (const auto& entry : entries) {
            const size_t split = entry.find('=');
            if (split == std::string::npos || split == 0) continue;
            parsed.insert_or_assign(entry.substr(0, split), entry.substr(split + 1));
        }
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment exhausted host memory");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment exceeds host container limits");
    }
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status Win32GuestEnvironment::lookup(
    std::string_view name, std::string& value, bool& found) const {
    value.clear();
    found = false;
    try {
        std::shared_lock lock(mutex_);
        const auto entry = values_.find(std::string(name));
        if (entry == values_.end()) return core::Status::ok();
        value = entry->second;
        found = true;
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        value.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment lookup exhausted host memory");
    } catch (const std::length_error&) {
        value.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment lookup exceeds host container limits");
    } catch (const std::system_error&) {
        value.clear();
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest environment lookup lock failed");
    }
}

core::Status Win32GuestEnvironment::replace(Values&& values) {
    try {
        std::unique_lock lock(mutex_);
        values_.swap(values);
        return core::Status::ok();
    } catch (const std::system_error&) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest environment update lock failed");
    }
}

core::Status Win32GuestEnvironment::assign(std::string name, std::string value,
                                           bool overwrite, bool& changed) {
    changed = false;
    try {
        std::unique_lock lock(mutex_);
        const auto existing = values_.find(name);
        if (existing != values_.end() && !overwrite) {
            return core::Status::ok();
        }
        values_.insert_or_assign(std::move(name), std::move(value));
        changed = true;
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment update exhausted host memory");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment update exceeds host limits");
    } catch (const std::system_error&) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest environment update lock failed");
    }
}

core::Status Win32GuestEnvironment::erase(std::string_view name) {
    try {
        std::unique_lock lock(mutex_);
        values_.erase(std::string(name));
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment update exhausted host memory");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest environment update exceeds host limits");
    } catch (const std::system_error&) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest environment update lock failed");
    }
}

}  // namespace mosaic::runtime::detail

#endif
