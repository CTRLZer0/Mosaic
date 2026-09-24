/*
 * Mosaic — macOS Objective-C compatibility oracle.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: resolve AppKit ABIs and infer non-executable semantic candidates from
 * a real macOS runtime. Observations never become executable contracts here.
 * Changelog:
 * - 2026-09-24 — ingest Silicon Cocoa wrapper surfaces as host-exact ABI corpus seeds.
 * - 2026-08-30 — infer ABI-consistent getter/setter state pairs as Observed candidates.
 * - 2026-08-30 — consume structured MosaicSemantic faults in log-driven analysis.
 * - 2026-08-30 — initial log-driven selector resolver and class dumper.
 */
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <limits.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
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

struct SurfaceMethod {
    std::string className;
    std::string selector;

    bool operator<(const SurfaceMethod& other) const noexcept {
        return std::tie(className, selector) <
               std::tie(other.className, other.selector);
    }
};

struct ResolvedMethod {
    Query query;
    std::string encoding;
};

struct SemanticCandidate {
    ResolvedMethod method;
    std::string strategy = "unsupported";
    std::string hostClass;
    std::string hostSelector;
    uint32_t stateSlot = 0;
    uint32_t argumentIndex = 0;
};

struct StatePair {
    ResolvedMethod getter;
    ResolvedMethod setter;
    std::string propertyKey;
};

void usage() {
    std::cout
        << "mosaic-objc-oracle — resolve macOS Objective-C contracts\n\n"
        << "Usage:\n"
        << "  mosaic-objc-oracle from-log <runtime.log> -o <catalog.mosaicabi> [--strict]\n"
        << "  mosaic-objc-oracle from-silicon <silicon.h> -o <catalog.mosaicabi> [--strict]\n"
        << "  mosaic-objc-oracle semantic-from-log <runtime.log> -o <catalog.mosaicsem> [--strict]\n"
        << "  mosaic-objc-oracle resolve <Class> <selector> [--class]\n"
        << "  mosaic-objc-oracle resolve-data <symbol> --kind nsstring [--framework NAME|PATH]\n"
        << "  mosaic-objc-oracle dump-class <Class> -o <catalog.mosaicabi>\n\n"
        << "semantic-from-log emits evidence only. Contracts are tagged Observed and\n"
        << "must be differentially verified before Mosaic may execute them.\n";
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

const char* skipQualifiers(const char* type) {
    if (type == nullptr) return "";
    while (*type == 'r' || *type == 'n' || *type == 'N' || *type == 'o' ||
           *type == 'O' || *type == 'R' || *type == 'V') ++type;
    return type;
}

bool pointerLike(char type) {
    return type == '@' || type == '#' || type == ':' || type == '*' ||
           type == '^' || type == '?';
}

bool integerLike(char type) {
    switch (type) {
        case 'c': case 'C': case 's': case 'S': case 'i': case 'I':
        case 'l': case 'L': case 'q': case 'Q': case 'B': return true;
        default: return false;
    }
}

bool typeABIEquivalent(const char* left, const char* right) {
    left = skipQualifiers(left);
    right = skipQualifiers(right);
    if (std::string_view(left) == std::string_view(right)) return true;
    if (*left == '\0' || *right == '\0') return false;
    if (pointerLike(*left) && pointerLike(*right)) return true;
    if (!integerLike(*left) || !integerLike(*right)) return false;

    NSUInteger leftSize = 0, leftAlignment = 0;
    NSUInteger rightSize = 0, rightAlignment = 0;
    @try {
        NSGetSizeAndAlignment(left, &leftSize, &leftAlignment);
        NSGetSizeAndAlignment(right, &rightSize, &rightAlignment);
    } @catch (__unused NSException* exception) {
        return false;
    }
    return leftSize == rightSize && leftAlignment == rightAlignment;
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

bool writeSemanticCatalog(const std::filesystem::path& path,
                          const std::vector<SemanticCandidate>& candidates) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "MOSAIC-OBJC-SEMANTIC\t1\n";
    for (const auto& candidate : candidates) {
        const auto& method = candidate.method;
        out << (method.query.classMethod ? 'C' : 'I') << '\t'
            << escapeField(method.query.className) << '\t'
            << escapeField(method.query.selector) << '\t'
            << escapeField(method.encoding) << '\t'
            << candidate.strategy << '\t'
            << "observed" << '\t'
            << escapeField(candidate.hostClass) << '\t'
            << escapeField(candidate.hostSelector) << '\t'
            << candidate.stateSlot << '\t'
            << candidate.argumentIndex << '\n';
    }
    return static_cast<bool>(out);
}

std::set<Query> parseLog(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::set<Query> queries;
    if (!in) return queries;

    // Old native trace:
    // [MosaicAppKit] missing selector class=NSFoo selector=bar:
    const std::regex mosaicTrace(
        R"(\[MosaicAppKit\]\s+([^\n]*selector)\s+class=([^\s]+)\s+selector=([^\s]+))");
    // Structured semantic fault and ordinary Foundation exceptions:
    // [MosaicSemantic] missing semantic contract -[NSFoo bar:] ...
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

std::optional<std::string> readTextFileBounded(const std::filesystem::path& path,
                                               size_t maximumBytes) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const std::streamoff size = in.tellg();
    if (size <= 0 || static_cast<uint64_t>(size) > maximumBytes) return std::nullopt;
    std::string text(static_cast<size_t>(size), '\0');
    in.seekg(0, std::ios::beg);
    in.read(text.data(), size);
    if (!in) return std::nullopt;
    return text;
}

std::set<SurfaceMethod> parseSiliconSurface(const std::filesystem::path& path) {
    constexpr size_t kMaximumSiliconBytes = 8 * 1024 * 1024;
    constexpr size_t kMaximumSurfaceMethods = 4096;
    const auto source = readTextFileBounded(path, kMaximumSiliconBytes);
    if (!source.has_value()) return {};

    const std::regex classPattern(
        R"REGEX(SI_NS_CLASSES\[([A-Z0-9_]+)\]\s*=\s*objc_getClass\("([^"]+)"\);)REGEX");
    const std::regex selectorPattern(
        R"REGEX(SI_NS_FUNCTIONS\[([A-Z0-9_]+)\]\s*=\s*sel_registerName\("([^"]+)"\);)REGEX");
    const std::regex macroPattern(
        R"REGEX(si_declare_(single|double)\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*[^,\n]+,\s*([A-Z0-9_]+))REGEX");
    const std::regex functionPattern(
        R"REGEX((^|\n)[A-Za-z_][A-Za-z0-9_ \t\*]*\b([A-Z][A-Za-z0-9_]+)\s*\([^;\n{}]*\)\s*\{)REGEX");
    const std::regex selectorUsePattern(
        R"REGEX(SI_NS_FUNCTIONS\[([A-Z0-9_]+)\])REGEX");

    std::map<std::string, std::string> selectorCodes;
    std::set<std::string> classes;
    for (std::sregex_iterator it(source->begin(), source->end(), classPattern), end;
         it != end; ++it) {
        classes.insert((*it)[2].str());
    }
    for (std::sregex_iterator it(source->begin(), source->end(), selectorPattern), end;
         it != end; ++it) {
        selectorCodes.insert_or_assign((*it)[1].str(), (*it)[2].str());
    }

    std::set<SurfaceMethod> surface;
    auto add = [&](const std::string& className, const std::string& selectorCode) {
        const auto selector = selectorCodes.find(selectorCode);
        if (!classes.contains(className) || selector == selectorCodes.end()) return;
        if (surface.size() < kMaximumSurfaceMethods) {
            surface.insert(SurfaceMethod{className, selector->second});
        }
    };

    for (std::sregex_iterator it(source->begin(), source->end(), macroPattern), end;
         it != end; ++it) {
        add((*it)[2].str(), (*it)[3].str());
    }

    for (std::sregex_iterator it(source->begin(), source->end(), functionPattern), end;
         it != end && surface.size() < kMaximumSurfaceMethods; ++it) {
        const std::string functionName = (*it)[2].str();
        std::string className;
        for (const auto& candidate : classes) {
            if (functionName.starts_with(candidate + "_") &&
                candidate.size() > className.size()) {
                className = candidate;
            }
        }
        if (className.empty()) continue;

        const size_t open = static_cast<size_t>(it->position(0) + it->length(0) - 1);
        size_t close = std::string::npos;
        int depth = 0;
        for (size_t cursor = open; cursor < source->size(); ++cursor) {
            if ((*source)[cursor] == '{') ++depth;
            else if ((*source)[cursor] == '}' && --depth == 0) {
                close = cursor;
                break;
            }
        }
        if (close == std::string::npos) continue;

        const std::string body = source->substr(open, close - open + 1);
        std::set<std::string> selectorUses;
        for (std::sregex_iterator use(body.begin(), body.end(), selectorUsePattern), useEnd;
             use != useEnd; ++use) {
            if (selectorCodes.contains((*use)[1].str())) {
                selectorUses.insert((*use)[1].str());
            }
        }
        if (selectorUses.size() == 1) add(className, *selectorUses.begin());
    }
    return surface;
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

std::string setterForGetter(std::string_view getter) {
    if (getter.empty() || getter.find(':') != std::string_view::npos) return {};
    std::string setter = "set";
    char first = getter.front();
    if (first >= 'a' && first <= 'z') first = static_cast<char>(first - 'a' + 'A');
    setter.push_back(first);
    setter.append(getter.substr(1));
    setter.push_back(':');
    return setter;
}

std::string getterForSetter(std::string_view setter) {
    if (setter.size() < 5 || !setter.starts_with("set") || setter.back() != ':' ||
        setter.find(':') != setter.size() - 1) return {};
    std::string getter(setter.substr(3, setter.size() - 4));
    if (getter.empty()) return {};
    if (getter.front() >= 'A' && getter.front() <= 'Z') {
        getter.front() = static_cast<char>(getter.front() - 'A' + 'a');
    }
    return getter;
}

bool validStatePair(const ResolvedMethod& getter, const ResolvedMethod& setter) {
    @autoreleasepool {
        NSMethodSignature* getterSignature =
            [NSMethodSignature signatureWithObjCTypes:getter.encoding.c_str()];
        NSMethodSignature* setterSignature =
            [NSMethodSignature signatureWithObjCTypes:setter.encoding.c_str()];
        if (getterSignature == nil || setterSignature == nil ||
            getterSignature.numberOfArguments != 2 || setterSignature.numberOfArguments != 3) return false;
        const char* setterReturn = skipQualifiers(setterSignature.methodReturnType);
        if (*setterReturn != 'v') return false;
        return typeABIEquivalent(getterSignature.methodReturnType,
                                 [setterSignature getArgumentTypeAtIndex:2]);
    }
}

std::optional<StatePair> inferStatePair(const Query& observed) {
    Query getterQuery = observed;
    Query setterQuery = observed;
    if (observed.selector.find(':') == std::string::npos) {
        setterQuery.selector = setterForGetter(observed.selector);
        if (setterQuery.selector.empty()) return std::nullopt;
    } else {
        getterQuery.selector = getterForSetter(observed.selector);
        if (getterQuery.selector.empty()) return std::nullopt;
    }

    const auto getter = resolve(getterQuery);
    const auto setter = resolve(setterQuery);
    if (!getter.has_value() || !setter.has_value() || !validStatePair(*getter, *setter)) {
        return std::nullopt;
    }
    StatePair pair;
    pair.getter = *getter;
    pair.setter = *setter;
    pair.propertyKey = std::string(observed.classMethod ? "+" : "-") + observed.className + "\0" + getterQuery.selector;
    return pair;
}

std::vector<SemanticCandidate> inferSemanticCandidates(const std::set<Query>& queries,
                                                       std::vector<Query>& unresolved) {
    std::map<std::string, StatePair> statePairs;
    std::map<Query, ResolvedMethod> resolvedQueries;
    for (const auto& query : queries) {
        const auto method = resolve(query);
        if (!method.has_value()) {
            unresolved.push_back(query);
            continue;
        }
        resolvedQueries.emplace(query, *method);
        const auto pair = inferStatePair(query);
        if (pair.has_value()) statePairs.insert_or_assign(pair->propertyKey, *pair);
    }

    std::map<std::string, uint32_t> stateSlots;
    uint32_t nextSlot = 1;
    for (const auto& [key, pair] : statePairs) {
        (void)pair;
        if (nextSlot == 0 || nextSlot > 65535) break;
        stateSlots.emplace(key, nextSlot++);
    }

    std::map<Query, SemanticCandidate> candidates;
    for (const auto& [query, method] : resolvedQueries) {
        candidates.emplace(query, SemanticCandidate{method, "unsupported", "", "", 0, 0});
    }

    // A state pair is a candidate relationship, not proof. Add both sides so
    // the differential verifier can test round-trip state even if only one
    // selector originally faulted on the device.
    for (const auto& [key, pair] : statePairs) {
        const auto slot = stateSlots.find(key);
        if (slot == stateSlots.end()) continue;
        SemanticCandidate getter{pair.getter, "unsupported", "", "", 0, 0};
        getter.strategy = "state-get";
        getter.stateSlot = slot->second;
        SemanticCandidate setter{pair.setter, "unsupported", "", "", 0, 0};
        setter.strategy = "state-set";
        setter.stateSlot = slot->second;
        setter.argumentIndex = 2;
        candidates.insert_or_assign(pair.getter.query, std::move(getter));
        candidates.insert_or_assign(pair.setter.query, std::move(setter));
    }

    std::vector<SemanticCandidate> out;
    out.reserve(candidates.size());
    for (auto& [query, candidate] : candidates) {
        (void)query;
        out.push_back(std::move(candidate));
    }
    return out;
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

int commandFromSilicon(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto output = optionValue(args, "-o");
    if (!output.has_value()) {
        std::cerr << "error: from-silicon requires -o <catalog.mosaicabi>\n";
        return 2;
    }

    const auto surface = parseSiliconSurface(args[2]);
    if (surface.empty()) {
        std::cerr << "error: no Silicon Objective-C surface found in " << args[2] << '\n';
        return 1;
    }

    std::map<Query, ResolvedMethod> unique;
    std::vector<SurfaceMethod> unresolved;
    size_t ambiguous = 0;
    for (const auto& method : surface) {
        bool found = false;
        size_t matches = 0;
        for (const bool classMethod : {false, true}) {
            Query query{classMethod, method.className, method.selector};
            auto resolved = resolve(query);
            if (!resolved.has_value()) continue;
            found = true;
            ++matches;
            unique.insert_or_assign(query, std::move(*resolved));
        }
        if (!found) unresolved.push_back(method);
        if (matches > 1) ++ambiguous;
    }

    std::vector<ResolvedMethod> resolved;
    resolved.reserve(unique.size());
    for (auto& [query, method] : unique) {
        (void)query;
        resolved.push_back(std::move(method));
    }
    if (!writeCatalog(*output, resolved)) {
        std::cerr << "error: could not write catalog: " << *output << '\n';
        return 1;
    }

    std::cout << "surface=" << surface.size()
              << " resolved=" << resolved.size()
              << " unresolved=" << unresolved.size()
              << " ambiguous=" << ambiguous
              << " source=silicon"
              << " trust=host-exact"
              << " output=" << *output << '\n';
    for (const auto& method : unresolved) {
        std::cerr << "unresolved: [" << method.className << ' '
                  << method.selector << "]\n";
    }
    return hasFlag(args, "--strict") && !unresolved.empty() ? 1 : 0;
}

int commandSemanticFromLog(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto output = optionValue(args, "-o");
    if (!output.has_value()) {
        std::cerr << "error: semantic-from-log requires -o <catalog.mosaicsem>\n";
        return 2;
    }
    const auto queries = parseLog(args[2]);
    if (queries.empty()) {
        std::cerr << "error: no Objective-C compatibility faults found in log\n";
        return 1;
    }

    std::vector<Query> unresolved;
    auto candidates = inferSemanticCandidates(queries, unresolved);
    if (!writeSemanticCatalog(*output, candidates)) {
        std::cerr << "error: could not write semantic catalog: " << *output << '\n';
        return 1;
    }
    const size_t stateful = static_cast<size_t>(std::count_if(
        candidates.begin(), candidates.end(), [](const SemanticCandidate& candidate) {
            return candidate.strategy == "state-get" || candidate.strategy == "state-set";
        }));
    std::cout << "candidates=" << candidates.size()
              << " stateful=" << stateful
              << " unresolved=" << unresolved.size()
              << " trust=observed output=" << *output << '\n';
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

std::string dlsymSpelling(std::string symbol) {
    if (!symbol.empty() && symbol.front() == '_' &&
        (symbol.size() == 1 || symbol[1] != '$')) {
        symbol.erase(symbol.begin());
    }
    return symbol;
}

int commandResolveData(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto kind = optionValue(args, "--kind");
    if (!kind.has_value() || *kind != "nsstring") {
        std::cerr << "error: resolve-data currently requires --kind nsstring\n";
        return 2;
    }

    @autoreleasepool {
        uint32_t executablePathSize = 0;
        (void)_NSGetExecutablePath(nullptr, &executablePathSize);
        if (executablePathSize == 0 || executablePathSize > static_cast<uint32_t>(PATH_MAX * 4)) {
            std::cerr << "error: oracle executable path is unavailable\n";
            return 1;
        }
        std::vector<char> executablePath(executablePathSize, '\0');
        if (_NSGetExecutablePath(executablePath.data(), &executablePathSize) != 0) {
            std::cerr << "error: oracle executable path could not be resolved\n";
            return 1;
        }
        NSString* executable = [[NSString stringWithUTF8String:executablePath.data()]
            stringByStandardizingPath];

        NSMutableArray<NSString*>* childArguments = [NSMutableArray array];
        [childArguments addObject:@"resolve-data-unsafe"];
        [childArguments addObject:[NSString stringWithUTF8String:args[2].c_str()]];
        [childArguments addObject:@"--kind"];
        [childArguments addObject:@"nsstring"];
        if (const auto framework = optionValue(args, "--framework")) {
            [childArguments addObject:@"--framework"];
            [childArguments addObject:[NSString stringWithUTF8String:framework->c_str()]];
        }

        NSTask* task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:executable];
        task.arguments = childArguments;
        NSPipe* outputPipe = [NSPipe pipe];
        NSPipe* errorPipe = [NSPipe pipe];
        task.standardOutput = outputPipe;
        task.standardError = errorPipe;
        NSError* launchError = nil;
        if (![task launchAndReturnError:&launchError]) {
            std::cerr << "error: could not launch isolated data oracle: "
                      << (launchError.localizedDescription.UTF8String != nullptr
                              ? launchError.localizedDescription.UTF8String : "unknown") << '\n';
            return 1;
        }
        [task waitUntilExit];
        NSData* outputData = [outputPipe.fileHandleForReading readDataToEndOfFile];
        NSData* errorData = [errorPipe.fileHandleForReading readDataToEndOfFile];
        if (task.terminationReason != NSTaskTerminationReasonExit || task.terminationStatus != 0) {
            NSString* childError = [[NSString alloc] initWithData:errorData
                                                          encoding:NSUTF8StringEncoding];
            std::cerr << "error: isolated data observation failed";
            if (task.terminationReason == NSTaskTerminationReasonUncaughtSignal) {
                std::cerr << " (child signal " << task.terminationStatus << ')';
            }
            if (childError.length != 0) std::cerr << ": " << childError.UTF8String;
            if (childError.length == 0 || ![childError hasSuffix:@"\n"]) std::cerr << '\n';
            return 1;
        }
        std::cout.write(reinterpret_cast<const char*>(outputData.bytes),
                        static_cast<std::streamsize>(outputData.length));
        return 0;
    }
}

int commandResolveDataUnsafe(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        usage();
        return 2;
    }
    const auto kind = optionValue(args, "--kind");
    if (!kind.has_value() || *kind != "nsstring") {
        std::cerr << "error: resolve-data currently requires --kind nsstring\n";
        return 2;
    }

    void* ownedHandle = nullptr;
    void* lookupHandle = RTLD_DEFAULT;
    const auto framework = optionValue(args, "--framework");
    std::string frameworkPath;
    if (framework.has_value() && !framework->empty()) {
        frameworkPath = framework->find('/') != std::string::npos
            ? *framework
            : "/System/Library/Frameworks/" + *framework + ".framework/" + *framework;
        ownedHandle = dlopen(frameworkPath.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (ownedHandle == nullptr) {
            const char* loadError = dlerror();
            std::cerr << "error: framework could not be loaded: "
                      << (loadError != nullptr ? loadError : frameworkPath.c_str()) << '\n';
            return 1;
        }
        lookupHandle = ownedHandle;
    }

    const std::string lookupName = dlsymSpelling(args[2]);
    dlerror();
    void* symbolAddress = dlsym(lookupHandle, lookupName.c_str());
    const char* symbolError = dlerror();
    if (symbolAddress == nullptr || symbolError != nullptr) {
        if (ownedHandle != nullptr) dlclose(ownedHandle);
        std::cerr << "unresolved data symbol: " << args[2] << '\n';
        return 1;
    }
    @autoreleasepool {
        id value = *reinterpret_cast<id const*>(symbolAddress);
        if (value == nil || ![value isKindOfClass:[NSString class]]) {
            if (ownedHandle != nullptr) dlclose(ownedHandle);
            std::cerr << "error: data symbol is not an NSString value: " << args[2] << '\n';
            return 1;
        }
        NSDictionary* payload = @{
            @"schemaVersion": @1,
            @"symbol": [NSString stringWithUTF8String:args[2].c_str()],
            @"kind": @"nsstring",
            @"value": (NSString*)value,
            @"runtime": [NSProcessInfo processInfo].operatingSystemVersionString,
            @"framework": framework.has_value()
                ? [NSString stringWithUTF8String:framework->c_str()] : @"RTLD_DEFAULT",
            @"trust": @"host-exact",
        };
        NSError* error = nil;
        NSData* json = [NSJSONSerialization dataWithJSONObject:payload options:0 error:&error];
        if (json == nil) {
            if (ownedHandle != nullptr) dlclose(ownedHandle);
            std::cerr << "error: could not serialize data observation\n";
            return 1;
        }
        std::cout.write(reinterpret_cast<const char*>(json.bytes),
                        static_cast<std::streamsize>(json.length));
        std::cout << '\n';
    }
    if (ownedHandle != nullptr) dlclose(ownedHandle);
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
    if (args[1] == "from-silicon") return commandFromSilicon(args);
    if (args[1] == "semantic-from-log") return commandSemanticFromLog(args);
    if (args[1] == "resolve") return commandResolve(args);
    if (args[1] == "resolve-data") return commandResolveData(args);
    if (args[1] == "resolve-data-unsafe") return commandResolveDataUnsafe(args);
    if (args[1] == "dump-class") return commandDumpClass(args);
    usage();
    return 2;
}
