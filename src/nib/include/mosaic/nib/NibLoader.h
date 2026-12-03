#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::nib {

enum class NibValueType : std::uint8_t {
    Int8 = 0,
    Int16 = 1,
    Int32 = 2,
    Int64 = 3,
    True = 4,
    False = 5,
    Float = 6,
    Double = 7,
    Data = 8,
    Null = 9,
    ObjectReference = 10,
};

struct NibValue {
    using Data = std::vector<std::uint8_t>;
    using Storage = std::variant<std::monostate, std::int64_t, double, bool, Data, std::uint32_t>;

    std::uint32_t keyIndex = 0;
    NibValueType type = NibValueType::Null;
    Storage storage;

    [[nodiscard]] std::optional<std::uint32_t> objectReference() const noexcept;
};

struct NibObjectRecord {
    std::uint32_t classIndex = 0;
    std::uint32_t valueIndex = 0;
    std::uint32_t valueCount = 0;
};

struct NibClassRecord {
    std::string name;
    std::vector<std::uint32_t> extraValues;
};

struct NibArchive {
    std::string path;
    std::uint32_t formatVersion = 0;
    std::uint32_t coderVersion = 0;
    std::vector<NibObjectRecord> objects;
    std::vector<std::string> keys;
    std::vector<NibValue> values;
    std::vector<NibClassRecord> classes;

    [[nodiscard]] std::string_view className(std::size_t objectIndex) const noexcept;
    [[nodiscard]] std::span<const NibValue> valuesForObject(std::size_t objectIndex) const noexcept;
    [[nodiscard]] std::vector<std::uint32_t> objectReferences(
        std::size_t objectIndex, std::string_view key) const;
    [[nodiscard]] std::optional<std::string> stringObject(std::size_t objectIndex) const;
};


struct NibRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct UIKitViewDescriptor {
    std::uint32_t objectIndex = 0;
    std::string className;
    std::string originalClassName;
    std::optional<NibRect> bounds;
    std::vector<std::uint32_t> subviews;
};

struct UIKitOutletDescriptor {
    std::string property;
    std::string sourceIdentifier;
    std::uint32_t destinationObject = 0;
};

struct StoryboardSceneDescriptor {
    std::string identifier;
    std::string controllerClassName;
    std::string controllerOriginalClassName;
    std::string viewNibName;
    NibArchive controllerArchive;
    NibArchive viewArchive;
    std::uint32_t rootViewObject = 0;
    std::vector<UIKitOutletDescriptor> outlets;

    [[nodiscard]] std::optional<UIKitViewDescriptor> view(std::uint32_t objectIndex) const;
    [[nodiscard]] std::optional<std::uint32_t> outletDestination(std::string_view property) const;
};

struct StoryboardManifest {
    std::string path;
    std::string designatedEntryPointIdentifier;
    std::map<std::string, std::string, std::less<>> controllerNibNames;

    [[nodiscard]] std::optional<std::string> nibNameForIdentifier(std::string_view identifier) const;
};

class NibLoader {
public:
    core::Status load(const std::string& path, NibArchive& out) const;
    core::Status loadStoryboardManifest(const std::string& storyboardPath,
                                        StoryboardManifest& out) const;
    core::Status loadInitialStoryboardScene(const std::string& storyboardPath,
                                            StoryboardSceneDescriptor& out) const;
    core::Status instantiate(const NibArchive& archive) const;
};

} // namespace mosaic::nib
