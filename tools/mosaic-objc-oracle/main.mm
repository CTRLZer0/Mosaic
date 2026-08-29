/*
 * Mosaic — macOS Objective-C ABI oracle.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolve AppKit selector type encodings on a real macOS runtime from
 * Mosaic mobile logs. The output is data only; it never copies implementations.
 * Changelog:
 * - 2026-08-30: initial log-driven selector resolver and class dumper.
 */
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

struct Query {
    bool classMethod = false;
    std::string className;
    std::string selector;

    bool operator<(const Query& other) const noexcept {
        return std::tie(classMethod, className, selector) <
               std::tie(other.classMethod, other.className, other.selector);
    }
};

struct ResolvedMethod {
    Query query;
    std::string encoding;
};

void usage() {
    std::cout
        << "mosaic-objc-oracle — resolve macOS Objective-C selector ABIs\n\n"
        << "Usage:\n"
        << "  mosaic-objc-oracle from-log <runtime.log> -o <catalog.mosaicabi> [--strict]\n"
        << "  mosaic-objc-oracle resolve <Class> <selector> [--class]\n"
        << "  mosaic-objc-oracle dump-class <Class> -o <catalog.mosaicabi>\n";
}

std::optional<std::string> optionValue(const std::vector<std::string>& args,
                                       std::string_view option) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == option) return args[i + 1];
    }
    return std::nullopt;
}

bool hasFlag(const std::vector<std::string>& args, std::string_view flag) {
    return std::find(args.begin(), args.end(), flag) != args.end();
}

std::string escapeField(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::optional<ResolvedMethod> resolve(const Query& query) {
    @autoreleasepool {
        NSString* className = [NSString stringWithUTF8String:query.className.c_str()];
        if (className == nil) return std::nullopt;
        Class cls = NSClassFromString(className);
        if (cls == Nil) return std::nullopt;
        SEL selector = sel_registerName(query.selector.c_str());
        Method method = query.classMethod
            ? class_getClassMethod(cls, selector)
            : class_getInstanceMethod(cls, selector);
        if (method == nullptr) return std::nullopt;
        const char* encoding = method_getTypeEncoding(method);
        if (encoding == nullptr || encoding[0] == '\0') return std::nullopt;
        return ResolvedMethod{query, encoding};
    }
}

bool writeCatalog(const std::filesystem::path& path,
                  const std::vector<ResolvedMethod>& methods) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "MOSAIC-OBJC-ABI\t1\n";
    for (const auto& method : methods) {
        out << (method.query.classMethod ? 'C' : 'I') << '\t'
            << escapeField(method.query.className) << '\t'
            << escapeField(method.query.selector) << '\t'
            << escapeField(method.encoding) << '\n';
    }
    return static_cast<bool>(out);
}

std::set<Query> parseLog(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::set<Query> queries;
    if (!in) return queries;

    // Mosaic native trace:
    // [MosaicAppKit] missing selector class=NSFoo selector=bar:
    const std::regex mosaicTrace(
        R"(\[MosaicAppKit\]\s+([^\n]*selector)\s+class=([^\s]+)\s+selector=([^\s]+))");
    // Foundation exception text:
    // -[NSFoo bar:]: unrecognized selector sent to instance ...
    const std::regex exceptionTrace(
        R"(([+-])\[([^\]\s]+)\s+([^\]]+)\].*unrecognized selector)");

    std::string line;
    while (std::getline(in, line)) {
        std::smatch match;
        if (std::regex_search(line, match, mosaicTrace) && match.size() == 4) {
            Query query;
            const std::string phase = match[1].str();
            query.classMethod = phase.find("class selector") != std::string::npos;
            query.className = match[2].str();
            query.selector = match[3].str();
            if (!query.className.empty() && !query.selector.empty()) queries.insert(std::move(query));
            continue;
        }
        if (std::regex_search(line, match, exceptionTrace) && match.size() == 4) {
            Query query;
            query.classMethod = match[1].str() == "+";
            query.className = match[2].str();
            query.selector = match[3].str();
            if (!query.className.empty() && !query.selector.empty()) queries.insert(std::move(query));
        }
    }
    return queries;
}

void collectClassHierarchyMethods(Class cls, bool classMethods,
                                  std::set<std::string>& seen,
                                  std::vector<ResolvedMethod>& out) {
    for (Class current = cls; current != Nil; current = class_getSuperclass(current)) {
        Class owner = classMethods ? object_getClass(current) : current;
        if (owner == Nil) continue;
        unsigned int count = 0;
        Method* methods = class_copyMethodList(owner, &count);
        for (unsigned int index = 0; index < count; ++index) {
            SEL selector = method_getName(methods[index]);
            const char* name = selector != nullptr ? sel_getName(selector) : nullptr;
            const char* encoding = method_getTypeEncoding(methods[index]);
            if (name == nullptr || encoding == nullptr || !seen.emplace(name).second) continue;
            Query query;
            query.classMethod = classMethods;
            query.className = class_getName(cls);
            query.selector = name;
            out.push_back({std::move(query), encoding});
        }
        free(methods);
    }
}

int commandFromLog(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto output = optionValue(args, "-o");
    if (!output.has_value()) {
        std::cerr << "error: from-log requires -o <catalog.mosaicabi>\n";
        return 2;
    }
    const auto queries = parseLog(args[2]);
    if (queries.empty()) {
        std::cerr << "error: no missing Objective-C selectors found in log\n";
        return 1;
    }

    std::vector<ResolvedMethod> resolved;
    std::vector<Query> unresolved;
    resolved.reserve(queries.size());
    for (const auto& query : queries) {
        auto method = resolve(query);
        if (method.has_value()) resolved.push_back(std::move(*method));
        else unresolved.push_back(query);
    }
    std::sort(resolved.begin(), resolved.end(), [](const auto& a, const auto& b) {
        return a.query < b.query;
    });

    if (!writeCatalog(*output, resolved)) {
        std::cerr << "error: could not write catalog: " << *output << '\n';
        return 1;
    }
    std::cout << "resolved=" << resolved.size()
              << " unresolved=" << unresolved.size()
              << " output=" << *output << '\n';
    for (const auto& query : unresolved) {
        std::cerr << "unresolved: " << (query.classMethod ? '+' : '-')
                  << '[' << query.className << ' ' << query.selector << "]\n";
    }
    return hasFlag(args, "--strict") && !unresolved.empty() ? 1 : 0;
}

int commandResolve(const std::vector<std::string>& args) {
    if (args.size() < 4) {
        usage();
        return 2;
    }
    Query query;
    query.classMethod = hasFlag(args, "--class");
    query.className = args[2];
    query.selector = args[3];
    const auto method = resolve(query);
    if (!method.has_value()) {
        std::cerr << "unresolved\n";
        return 1;
    }
    std::cout << (query.classMethod ? 'C' : 'I') << '\t'
              << query.className << '\t' << query.selector << '\t'
              << method->encoding << '\n';
    return 0;
}

int commandDumpClass(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto output = optionValue(args, "-o");
    if (!output.has_value()) {
        std::cerr << "error: dump-class requires -o <catalog.mosaicabi>\n";
        return 2;
    }
    @autoreleasepool {
        NSString* className = [NSString stringWithUTF8String:args[2].c_str()];
        Class cls = className != nil ? NSClassFromString(className) : Nil;
        if (cls == Nil) {
            std::cerr << "error: class not found on this macOS runtime: " << args[2] << '\n';
            return 1;
        }
        std::set<std::string> instanceSeen;
        std::set<std::string> classSeen;
        std::vector<ResolvedMethod> methods;
        collectClassHierarchyMethods(cls, false, instanceSeen, methods);
        collectClassHierarchyMethods(cls, true, classSeen, methods);
        std::sort(methods.begin(), methods.end(), [](const auto& a, const auto& b) {
            return a.query < b.query;
        });
        if (!writeCatalog(*output, methods)) {
            std::cerr << "error: could not write catalog: " << *output << '\n';
            return 1;
        }
        std::cout << "methods=" << methods.size() << " output=" << *output << '\n';
        return 0;
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.size() < 2 || args[1] == "--help" || args[1] == "-h") {
        usage();
        return args.size() < 2 ? 2 : 0;
    }
    if (args[1] == "from-log") return commandFromLog(args);
    if (args[1] == "resolve") return commandResolve(args);
    if (args[1] == "dump-class") return commandDumpClass(args);
    usage();
    return 2;
}
