/*
 * Mosaic - shared handle/compositing layer for retained scene graphs.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/SceneCompositor.h>

#include <algorithm>
#include <cstring>

namespace mosaic::graphics {

SceneNodePtr SceneCompositor::nodeLocked(SceneHandle handle) const {
    const auto found = nodes_.find(handle);
    return found == nodes_.end() ? nullptr : found->second;
}

SceneHandle SceneCompositor::createNode(SceneNodeType type,
                                        const SceneRect& frame) {
    std::lock_guard lock(mutex_);
    SceneHandle handle = nextHandle_++;
    if (handle == kInvalidSceneHandle) handle = nextHandle_++;
    auto node = makeSceneNode(type);
    node->frame = frame;
    nodes_.emplace(handle, std::move(node));
    return handle;
}

bool SceneCompositor::contains(SceneHandle handle) const {
    std::lock_guard lock(mutex_);
    return nodes_.contains(handle);
}

bool SceneCompositor::destroyNode(SceneHandle handle) {
    std::lock_guard lock(mutex_);
    auto found = nodes_.find(handle);
    if (found == nodes_.end()) return false;
    auto target = found->second;
    if (const auto parent = parentByNode_.find(handle);
        parent != parentByNode_.end()) {
        if (auto parentNode = nodeLocked(parent->second)) {
            auto& children = parentNode->children;
            children.erase(std::remove(children.begin(), children.end(), target),
                           children.end());
        }
        parentByNode_.erase(parent);
    }
    std::vector<SceneHandle> toErase{handle};
    for (size_t index = 0; index < toErase.size(); ++index) {
        auto node = nodeLocked(toErase[index]);
        if (!node) continue;
        for (const auto& child : node->children) {
            if (!child) continue;
            for (const auto& entry : nodes_) {
                if (entry.second == child) {
                    if (std::find(toErase.begin(), toErase.end(), entry.first) ==
                        toErase.end()) {
                        toErase.push_back(entry.first);
                    }
                    break;
                }
            }
        }
    }
    for (const SceneHandle erased : toErase) {
        parentByNode_.erase(erased);
        nodes_.erase(erased);
    }
    return true;
}

bool SceneCompositor::frameOf(SceneHandle handle, SceneRect& frame) const {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    frame = node->frame;
    return true;
}

bool SceneCompositor::setFrame(SceneHandle handle, const SceneRect& frame) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->frame = frame;
    return true;
}

bool SceneCompositor::setText(SceneHandle handle, std::string_view text) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->text.assign(text);
    return true;
}

bool SceneCompositor::setTextColor(SceneHandle handle, ColorRGBA color) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->textColor = color;
    return true;
}

bool SceneCompositor::setBackground(SceneHandle handle, ColorRGBA color) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->background = color;
    return true;
}

bool SceneCompositor::setBorder(SceneHandle handle, ColorRGBA color,
                                double width) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->border = color;
    node->borderWidth = width < 0.0 ? 0.0 : width;
    return true;
}

bool SceneCompositor::setCornerRadius(SceneHandle handle, double radius) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->cornerRadius = radius < 0.0 ? 0.0 : radius;
    return true;
}

bool SceneCompositor::setOpacity(SceneHandle handle, double opacity) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->opacity = opacity;
    return true;
}

bool SceneCompositor::setHidden(SceneHandle handle, bool hidden) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->hidden = hidden;
    return true;
}

bool SceneCompositor::setClipsToBounds(SceneHandle handle, bool clips) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->clipsToBounds = clips;
    return true;
}

bool SceneCompositor::setTextAlignment(SceneHandle handle, int alignment) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->textAlignment = alignment;
    return true;
}

bool SceneCompositor::setFontSize(SceneHandle handle, double size) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->fontSize = size;
    return true;
}

bool SceneCompositor::setFontFamily(SceneHandle handle, std::string_view family) {
    std::lock_guard lock(mutex_);
    const auto node = nodeLocked(handle);
    if (!node) return false;
    node->fontFamily = std::string(family);
    return true;
}

bool SceneCompositor::setFontWeight(SceneHandle handle, int weight) {
    std::lock_guard lock(mutex_);
    const auto node = nodeLocked(handle);
    if (!node) return false;
    node->fontWeight = weight;
    return true;
}

bool SceneCompositor::addShape(SceneHandle handle, const SceneShape& shape) {
    if (shape.path.empty()) return false;
    std::lock_guard lock(mutex_);
    const auto node = nodeLocked(handle);
    if (!node) return false;
    node->shapes.push_back(shape);
    return true;
}

bool SceneCompositor::clearShapes(SceneHandle handle) {
    std::lock_guard lock(mutex_);
    const auto node = nodeLocked(handle);
    if (!node) return false;
    node->shapes.clear();
    return true;
}

bool SceneCompositor::setTag(SceneHandle handle, uint64_t tag) {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->tag = tag;
    return true;
}

bool SceneCompositor::setImageRGBA(SceneHandle handle, uint32_t width,
                                   uint32_t height, const uint8_t* rgba,
                                   size_t length, uint32_t bytesPerRow) {
    if (width == 0 || height == 0 || rgba == nullptr) return false;
    if (bytesPerRow < width * 4U) return false;
    const size_t required =
        static_cast<size_t>(bytesPerRow) * static_cast<size_t>(height);
    if (length < required) return false;
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4U);
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(pixels.data() + static_cast<size_t>(y) * width * 4U,
                    rgba + static_cast<size_t>(y) * bytesPerRow,
                    static_cast<size_t>(width) * 4U);
    }
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(handle);
    if (!node) return false;
    node->imageWidth = width;
    node->imageHeight = height;
    node->imagePixels = std::move(pixels);
    return true;
}

bool SceneCompositor::attach(SceneHandle parent, SceneHandle child) {
    std::lock_guard lock(mutex_);
    if (parent == child) return false;
    auto parentNode = nodeLocked(parent);
    auto childNode = nodeLocked(child);
    if (!parentNode || !childNode) return false;
    if (const auto existing = parentByNode_.find(child);
        existing != parentByNode_.end()) {
        if (existing->second == parent) return true;
        if (auto oldParent = nodeLocked(existing->second)) {
            auto& siblings = oldParent->children;
            siblings.erase(std::remove(siblings.begin(), siblings.end(), childNode),
                           siblings.end());
        }
        parentByNode_.erase(existing);
    }
    // Prevent cycles: the new parent must not be a descendant of the child.
    for (SceneHandle cursor = parent; cursor != kInvalidSceneHandle;) {
        if (cursor == child) return false;
        const auto found = parentByNode_.find(cursor);
        if (found == parentByNode_.end()) break;
        cursor = found->second;
    }
    parentNode->children.push_back(childNode);
    parentByNode_.emplace(child, parent);
    return true;
}

bool SceneCompositor::detach(SceneHandle child) {
    std::lock_guard lock(mutex_);
    const auto existing = parentByNode_.find(child);
    if (existing == parentByNode_.end()) return false;
    if (auto parentNode = nodeLocked(existing->second)) {
        const auto childNode = nodeLocked(child);
        auto& siblings = parentNode->children;
        siblings.erase(std::remove(siblings.begin(), siblings.end(), childNode),
                       siblings.end());
    }
    parentByNode_.erase(existing);
    return true;
}

SceneHandle SceneCompositor::parentOf(SceneHandle child) const {
    std::lock_guard lock(mutex_);
    const auto found = parentByNode_.find(child);
    return found == parentByNode_.end() ? kInvalidSceneHandle : found->second;
}

SceneHandle SceneCompositor::rootOf(SceneHandle handle) const {
    std::lock_guard lock(mutex_);
    SceneHandle cursor = handle;
    for (size_t depth = 0; depth < 4096; ++depth) {
        const auto found = parentByNode_.find(cursor);
        if (found == parentByNode_.end()) break;
        if (found->second == cursor) break;
        cursor = found->second;
    }
    return cursor;
}

size_t SceneCompositor::attachedCount() const {
    std::lock_guard lock(mutex_);
    return parentByNode_.size();
}

namespace {
bool hitTestNode(const SceneNode& node, double parentX, double parentY,
                 double x, double y, uint64_t& tag) {
    if (node.hidden || node.tag == 0 && node.children.empty()) return false;
    const double left = parentX + node.frame.x;
    const double top = parentY + node.frame.y;
    const double right = left + node.frame.width;
    const double bottom = top + node.frame.height;
    if (node.frame.width <= 0.0 || node.frame.height <= 0.0 ||
        x < left || x >= right || y < top || y >= bottom) {
        return false;
    }
    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) {
        if (*it && hitTestNode(**it, left, top, x, y, tag)) return true;
    }
    if (node.tag != 0) {
        tag = node.tag;
        return true;
    }
    return false;
}
}  // namespace

bool SceneCompositor::hitTest(SceneHandle root, double x, double y,
                              uint64_t& tag) const {
    tag = 0;
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(root);
    if (!node) return false;
    return hitTestNode(*node, 0.0, 0.0, x, y, tag);
}

bool SceneCompositor::render(SceneHandle root, SoftwareSurface& surface,
                             ColorRGBA clearColor,
                             SceneRenderStats* stats) const {
    std::lock_guard lock(mutex_);
    auto node = nodeLocked(root);
    if (!node) return false;
    return SoftwareSceneRenderer::render(*node, surface, clearColor, stats);
}

}  // namespace mosaic::graphics
