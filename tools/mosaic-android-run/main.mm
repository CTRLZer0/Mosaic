#import <AppKit/AppKit.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include <mosaic/android/AndroidBionicABI.h>
#include <mosaic/android/AndroidNativeSyscallTrap.h>
#include <csignal>
#include <mach/mach.h>
#include <mach/vm_region.h>
#include <mosaic/android/AndroidDeferredGraphicsABI.h>
#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/android/ApkPackage.h>
#include <mosaic/process/ProcessTransport.h>

namespace fs = std::filesystem;

@interface MosaicAndroidRunDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate> {
@public
    mosaic::android::AndroidRuntimeSession* _session;
    BOOL _rebuilding;
    uint32_t _lastLayoutWidth;
    uint32_t _lastLayoutHeight;
    BOOL _inputRefreshScheduled;
    // Automation steps are plain C++ state: the driver is a host test harness, so it must
    // not depend on Cocoa collection lifetimes while the guest owns the main thread.
    std::vector<std::string> _automationSteps;
    size_t _automationIndex;
}
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, copy) NSString* packageName;
- (void)rebuildContent;
- (void)viewClicked:(id)sender;
- (void)pointerAction:(mosaic::android::AndroidPointerAction)action atPoint:(NSPoint)point;
- (void)textInput:(const std::string&)utf8;
- (void)keyPress:(int32_t)keyCode;
- (void)refreshAfterInput;
- (void)startAutomationIfRequested;
- (void)runNextAutomationStep;
@end

@interface MosaicAndroidInputView : NSView
@property(nonatomic, assign) MosaicAndroidRunDelegate* target;
@end

@implementation MosaicAndroidInputView
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}
- (void)sendPointerAction:(mosaic::android::AndroidPointerAction)action event:(NSEvent*)event {
    NSPoint local = [self convertPoint:event.locationInWindow fromView:nil];
    NSPoint androidPoint = NSMakePoint(local.x, self.bounds.size.height - local.y);
    [self.target pointerAction:action atPoint:androidPoint];
}
- (void)mouseDown:(NSEvent*)event {
    [self sendPointerAction:mosaic::android::AndroidPointerAction::Down event:event];
}
- (void)mouseDragged:(NSEvent*)event {
    [self sendPointerAction:mosaic::android::AndroidPointerAction::Move event:event];
}
- (void)mouseUp:(NSEvent*)event {
    [self sendPointerAction:mosaic::android::AndroidPointerAction::Up event:event];
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
// Host typing goes through the semantic input path: printable characters become text input,
// editing keys become Android key codes, and the focused guest widget owns the caret.
- (void)keyDown:(NSEvent*)event {
    if (self.target == nil) return;
    int32_t androidKey = 0;
    switch (event.keyCode) {
        case 51: androidKey = 67; break;   // delete/backspace
        case 36: androidKey = 66; break;   // return
        case 48: androidKey = 61; break;   // tab
        case 123: androidKey = 21; break;  // left
        case 124: androidKey = 22; break;  // right
        case 115: androidKey = 122; break; // home
        case 119: androidKey = 123; break; // end
        default: break;
    }
    NSString* typed = event.characters;
    const bool controlKey = typed == nil || typed.length == 0 ||
                            [typed characterAtIndex:0] < 0x20 ||
                            [typed characterAtIndex:0] == 0x7f;
    if (androidKey != 0 && controlKey) {
        [self.target keyPress:androidKey];
        return;
    }
    if ([typed length] == 0) return;
    const char* utf8 = typed.UTF8String;
    if (utf8 != nullptr && *utf8 != '\0') [self.target textInput:std::string(utf8)];
}
@end

static uint32_t viewField(const mosaic::android::AndroidObjectInfo& object,
                          std::string_view key,
                          uint32_t fallback = 0) {
    const auto found = object.instanceFields.find(std::string(key));
    return found == object.instanceFields.end() ? fallback
                                                 : static_cast<uint32_t>(found->second.bits);
}

static std::string shortClassName(std::string_view descriptor) {
    if (descriptor.size() >= 2 && descriptor.front() == 'L' && descriptor.back() == ';') {
        descriptor.remove_prefix(1);
        descriptor.remove_suffix(1);
    }
    const auto slash = descriptor.find_last_of('/');
    if (slash != std::string_view::npos) descriptor.remove_prefix(slash + 1);
    const auto dollar = descriptor.find_last_of('$');
    if (dollar != std::string_view::npos && dollar + 1 < descriptor.size())
        descriptor.remove_prefix(dollar + 1);
    return std::string(descriptor);
}

static std::string semanticText(mosaic::android::AndroidExecutionContext* execution,
                                const mosaic::android::AndroidObjectInfo& object) {
    if (!object.textValue.empty()) return object.textValue;
    // A widget that carries an icon renders the icon; its contentDescription is an
    // accessibility label, not text to draw.
    if (object.instanceFields.contains("generated:Landroid/widget/ImageView;:drawable"))
        return {};
    for (const std::string_view key : {
             "generated:Landroid/view/View;:contentDescription",
             "android.view.View:contentDescription"}) {
        const auto found = object.instanceFields.find(std::string(key));
        if (found == object.instanceFields.end() || found->second.bits == 0) continue;
        const auto* value = execution->object(
            static_cast<mosaic::android::AndroidObjectHandle>(found->second.bits));
        if (value == nullptr) continue;
        if (!value->stringValue.empty()) return value->stringValue;
        if (!value->textValue.empty()) return value->textValue;
    }
    return {};
}

static void dumpSemanticTree(mosaic::android::AndroidExecutionContext* execution,
                             mosaic::android::AndroidObjectHandle handle,
                             unsigned depth = 0) {
    const auto* object = execution->object(handle);
    if (object == nullptr || depth > 64) return;
    const uint32_t visibility = viewField(*object, "android.view.View:visibility", 0);
    std::cerr << std::string(depth * 2, ' ')
              << "[view] " << handle << ' ' << object->classDescriptor
              << " vis=" << visibility
              << " click=" << (object->clickListenerHandle != 0 ? 1 : 0)
              << " children=" << object->children.size()
              << " bounds=" << viewField(*object, "android.view.View:left", 0) << ','
              << viewField(*object, "android.view.View:top", 0) << '-'
              << viewField(*object, "android.view.View:right", 0) << ','
              << viewField(*object, "android.view.View:bottom", 0)
              << " measured=" << viewField(*object, "android.view.View:measuredWidth", 0)
              << 'x' << viewField(*object, "android.view.View:measuredHeight", 0);
    if (const auto lp = object->instanceFields.find("android.view.View:layoutParams");
        lp != object->instanceFields.end() && lp->second.bits != 0) {
        const auto* params = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(lp->second.bits));
        if (params != nullptr) {
            std::cerr << " lp=" << params->classDescriptor
                      << '(' << static_cast<int32_t>(viewField(*params, "Landroid/view/ViewGroup$LayoutParams;->width:I", 0))
                      << 'x' << static_cast<int32_t>(viewField(*params, "Landroid/view/ViewGroup$LayoutParams;->height:I", 0)) << ')';
        }
    }
    const auto text = semanticText(execution, *object);
    if (!text.empty()) std::cerr << " text=\"" << text << "\"";
    if (object->classDescriptor.find("ImageView") != std::string::npos ||
        object->classDescriptor.find("ImageButton") != std::string::npos) {
        const auto drawableField = object->instanceFields.find(
            "generated:Landroid/widget/ImageView;:drawable");
        if (drawableField != object->instanceFields.end() && drawableField->second.bits != 0) {
            const auto drawableHandle = static_cast<mosaic::android::AndroidObjectHandle>(drawableField->second.bits);
            const auto* drawable = execution->object(drawableHandle);
            if (drawable != nullptr) {
                std::cerr << " drawable=" << drawableHandle << ':' << drawable->classDescriptor
                          << " res=0x" << std::hex << static_cast<uint32_t>(drawable->intValue)
                          << std::dec;
                if (!drawable->stringValue.empty())
                    std::cerr << " path=\"" << drawable->stringValue << "\"";
            }
        }
    }
    if (object->classDescriptor.find("BottomNavigationItemView") != std::string::npos ||
        object->classDescriptor.find("NavigationBarItemView") != std::string::npos ||
        object->classDescriptor.find("ImageView") != std::string::npos) {
        for (const auto& [key, value] : object->instanceFields) {
            if (key.find("item") == std::string::npos && key.find("Item") == std::string::npos &&
                key.find("title") == std::string::npos && key.find("Title") == std::string::npos &&
                key.find("icon") == std::string::npos && key.find("Icon") == std::string::npos &&
                key.find("tint") == std::string::npos && key.find("Tint") == std::string::npos &&
                key.find("checked") == std::string::npos && key.find("Checked") == std::string::npos)
                continue;
            std::cerr << " " << key << '=' << value.bits;
            if (value.kind == mosaic::android::DexValueKind::ObjectReference && value.bits != 0) {
                const auto* linked = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(value.bits));
                if (linked != nullptr) {
                    std::cerr << '[' << linked->classDescriptor;
                    if (!linked->stringValue.empty()) std::cerr << " str=\"" << linked->stringValue << "\"";
                    if (!linked->textValue.empty()) std::cerr << " text=\"" << linked->textValue << "\"";
                    if (linked->classDescriptor.find("MenuItemImpl") != std::string::npos) {
                        for (const auto& [linkedKey, linkedValue] : linked->instanceFields) {
                            if (linkedKey.find("title") == std::string::npos && linkedKey.find("Title") == std::string::npos &&
                                linkedKey.find("checked") == std::string::npos && linkedKey.find("Checked") == std::string::npos &&
                                linkedKey.find("id") == std::string::npos && linkedKey.find("Id") == std::string::npos &&
                                linkedKey.find("icon") == std::string::npos && linkedKey.find("Icon") == std::string::npos)
                                continue;
                            std::cerr << ' ' << linkedKey << '=' << linkedValue.bits;
                            if (linkedValue.kind == mosaic::android::DexValueKind::ObjectReference && linkedValue.bits != 0) {
                                const auto* nested = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(linkedValue.bits));
                                if (nested != nullptr) {
                                    std::cerr << '{' << nested->classDescriptor;
                                    if (!nested->stringValue.empty()) std::cerr << " str=\"" << nested->stringValue << "\"";
                                    if (!nested->textValue.empty()) std::cerr << " text=\"" << nested->textValue << "\"";
                                    std::cerr << '}';
                                }
                            }
                        }
                    } else if (linked->classDescriptor == "Landroid/content/res/ColorStateList;") {
                        std::cerr << " default=0x" << std::hex << static_cast<uint32_t>(linked->longValue) << std::dec;
                        for (const auto& [stateIndex, color] : linked->indexedValues)
                            std::cerr << " c" << stateIndex << "=0x" << std::hex << static_cast<uint32_t>(color.bits) << std::dec;
                    }
                    std::cerr << ']';
                }
            }
        }
    }
    if (object->classDescriptor.find("ViewPager2") != std::string::npos ||
        object->classDescriptor.find("RecyclerView") != std::string::npos) {
        for (const auto& [key, value] : object->instanceFields) {
            if (key.find("Adapter") != std::string::npos || key.find("adapter") != std::string::npos ||
                key.find("Recycler") != std::string::npos || key.find("recycler") != std::string::npos ||
                key.find("current") != std::string::npos || key.find("Fragment") != std::string::npos)
                std::cerr << " " << key << "=" << value.bits;
            if (key.find("->mAdapter:") != std::string::npos &&
                value.kind == mosaic::android::DexValueKind::ObjectReference && value.bits != 0) {
                const auto* adapter = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(value.bits));
                if (adapter != nullptr) {
                    std::cerr << " {adapter=" << adapter->classDescriptor;
                    for (const auto& [adapterKey, adapterValue] : adapter->instanceFields) {
                        if (adapterKey.find("Fragment") == std::string::npos &&
                            adapterKey.find("fragment") == std::string::npos &&
                            adapterKey.find("Saved") == std::string::npos &&
                            adapterKey.find("saved") == std::string::npos) continue;
                        std::cerr << " " << adapterKey << "=" << adapterValue.bits;
                        if (adapterValue.kind == mosaic::android::DexValueKind::ObjectReference && adapterValue.bits != 0) {
                            const auto* state = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(adapterValue.bits));
                            if (state != nullptr) {
                                std::cerr << "[" << state->classDescriptor
                                          << " list=" << state->objectList.size()
                                          << " map=" << state->objectMap.size()
                                          << " indexed=" << state->indexedValues.size();
                                if (state->classDescriptor.find("LongSparseArray") != std::string::npos) {
                                    for (const auto& [stateKey, stateValue] : state->instanceFields) {
                                        if (stateKey.find("->mKeys:") == std::string::npos &&
                                            stateKey.find("->mValues:") == std::string::npos &&
                                            stateKey.find("->mSize:") == std::string::npos) continue;
                                        std::cerr << " " << stateKey << "=" << stateValue.bits;
                                        if (stateValue.kind == mosaic::android::DexValueKind::ObjectReference && stateValue.bits != 0) {
                                            const auto* array = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(stateValue.bits));
                                            if (array != nullptr) {
                                                std::cerr << "{" << array->arrayDescriptor << ':' << array->arrayElements.size();
                                                for (size_t ai = 0; ai < array->arrayElements.size(); ++ai) {
                                                    const auto& element = array->arrayElements[ai];
                                                    if (element.kind != mosaic::android::DexValueKind::ObjectReference || element.bits == 0) continue;
                                                    const auto* entry = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(element.bits));
                                                    if (entry == nullptr) continue;
                                                    std::cerr << " a" << ai << '=' << element.bits << ':' << entry->classDescriptor;
                                                    if (entry->classDescriptor.find("Fragment") != std::string::npos ||
                                                        entry->classDescriptor.find("fragment") != std::string::npos) {
                                                        for (const auto& [fragmentKey, fragmentValue] : entry->instanceFields) {
                                                            if (fragmentKey.find("->mState:I") != std::string::npos ||
                                                                fragmentKey.find("->mView:") != std::string::npos ||
                                                                fragmentKey.find("->mContainer:") != std::string::npos ||
                                                                fragmentKey.find("->mWho:") != std::string::npos ||
                                                                fragmentKey.find("->mContainerId:I") != std::string::npos)
                                                                std::cerr << " " << fragmentKey << '=' << fragmentValue.bits;
                                                        }
                                                    }
                                                }
                                                std::cerr << '}';
                                            }
                                        }
                                    }
                                }
                                std::cerr << "]";
                                for (const auto h : state->objectList) {
                                    const auto* entry = execution->object(h);
                                    if (entry != nullptr) std::cerr << " entry=" << h << ':' << entry->classDescriptor;
                                }
                                for (const auto& [idx, entryValue] : state->indexedValues) {
                                    if (entryValue.kind != mosaic::android::DexValueKind::ObjectReference || entryValue.bits == 0) continue;
                                    const auto* entry = execution->object(static_cast<mosaic::android::AndroidObjectHandle>(entryValue.bits));
                                    if (entry != nullptr) std::cerr << " idx" << idx << '=' << entryValue.bits << ':' << entry->classDescriptor;
                                }
                            }
                        }
                    }
                    std::cerr << '}';
                }
            }
        }
    }
    std::cerr << '\n';
    for (const auto child : object->children) dumpSemanticTree(execution, child, depth + 1);
}

static NSColor* androidColor(uint32_t argb) {
    const CGFloat a = ((argb >> 24u) & 0xffu) / 255.0;
    const CGFloat r = ((argb >> 16u) & 0xffu) / 255.0;
    const CGFloat g = ((argb >> 8u) & 0xffu) / 255.0;
    const CGFloat b = (argb & 0xffu) / 255.0;
    return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a];
}

static uint32_t colorForStateList(mosaic::android::AndroidExecutionContext* execution,
                                  const mosaic::android::AndroidObjectInfo& list,
                                  bool checked) {
    constexpr int32_t kStateEnabled = 0x0101009e;
    constexpr int32_t kStateChecked = 0x010100a0;
    constexpr int32_t kStateSelected = 0x010100a1;
    auto statePresent = [&](int32_t state) {
        if (state == kStateEnabled) return true;
        if (state == kStateChecked || state == kStateSelected) return checked;
        return false;
    };
    for (size_t index = 0; index < list.objectList.size(); ++index) {
        const auto* spec = execution->object(list.objectList[index]);
        if (spec == nullptr) continue;
        bool matches = true;
        for (const auto& value : spec->arrayElements) {
            const int32_t state = static_cast<int32_t>(value.bits);
            const int32_t attr = state < 0 ? -state : state;
            const bool present = statePresent(attr);
            if ((state > 0 && !present) || (state < 0 && present)) {
                matches = false;
                break;
            }
        }
        if (!matches) continue;
        const auto color = list.indexedValues.find(static_cast<uint32_t>(index));
        if (color != list.indexedValues.end()) return static_cast<uint32_t>(color->second.bits);
    }
    return static_cast<uint32_t>(list.longValue);
}

static bool navigationTintForView(mosaic::android::AndroidExecutionContext* execution,
                                  const mosaic::android::AndroidObjectInfo& view,
                                  uint32_t& colorOut) {
    mosaic::android::AndroidObjectHandle current = view.handle;
    for (unsigned depth = 0; current != 0 && depth < 6; ++depth) {
        const auto* node = execution->object(current);
        if (node == nullptr) break;
        mosaic::android::AndroidObjectHandle tintHandle = 0;
        for (const auto& [key, value] : node->instanceFields) {
            if (key.find("->iconTint:") != std::string::npos &&
                value.kind == mosaic::android::DexValueKind::ObjectReference) {
                tintHandle = static_cast<mosaic::android::AndroidObjectHandle>(value.bits);
                break;
            }
        }
        if (tintHandle != 0) {
            const auto* tint = execution->object(tintHandle);
            if (tint != nullptr && tint->classDescriptor == "Landroid/content/res/ColorStateList;") {
                bool checked = false;
                for (const auto& [key, value] : node->instanceFields) {
                    if (key.find("->activeIndicatorProgress:F") == std::string::npos) continue;
                    const float progress = std::bit_cast<float>(static_cast<uint32_t>(value.bits));
                    checked = std::isfinite(progress) && progress > 0.5f;
                    break;
                }
                colorOut = colorForStateList(execution, *tint, checked);
                return true;
            }
        }
        const auto parent = node->instanceFields.find("android.view.View:parent");
        if (parent == node->instanceFields.end() ||
            parent->second.kind != mosaic::android::DexValueKind::ObjectReference)
            break;
        current = static_cast<mosaic::android::AndroidObjectHandle>(parent->second.bits);
    }
    return false;
}

static NSRect androidFrame(const mosaic::android::AndroidObjectInfo& object,
                           CGFloat parentHeight,
                           bool root) {
    if (root) {
        const int32_t left = static_cast<int32_t>(viewField(object, "android.view.View:left", 0));
        const int32_t top = static_cast<int32_t>(viewField(object, "android.view.View:top", 0));
        const int32_t right = static_cast<int32_t>(viewField(object, "android.view.View:right", 0));
        const int32_t bottom = static_cast<int32_t>(viewField(object, "android.view.View:bottom", 0));
        int32_t width = std::max(0, right - left);
        int32_t height = std::max(0, bottom - top);
        if (width == 0) width = static_cast<int32_t>(viewField(object, "android.view.View:measuredWidth", 0));
        if (height == 0) height = static_cast<int32_t>(viewField(object, "android.view.View:measuredHeight", 0));
        if (width == 0) width = 640;
        if (height == 0) height = std::max<int32_t>(1, static_cast<int32_t>(parentHeight));
        return NSMakeRect(0, 0, width, height);
    }
    const int32_t left = static_cast<int32_t>(viewField(object, "android.view.View:left", 0));
    const int32_t top = static_cast<int32_t>(viewField(object, "android.view.View:top", 0));
    int32_t right = static_cast<int32_t>(viewField(object, "android.view.View:right", 0));
    int32_t bottom = static_cast<int32_t>(viewField(object, "android.view.View:bottom", 0));
    int32_t width = std::max(0, right - left);
    int32_t height = std::max(0, bottom - top);
    if (width == 0) width = static_cast<int32_t>(viewField(object, "android.view.View:measuredWidth", 0));
    if (height == 0) height = static_cast<int32_t>(viewField(object, "android.view.View:measuredHeight", 0));
    if (right <= left) right = left + width;
    if (bottom <= top) bottom = top + height;
    return NSMakeRect(left, parentHeight - bottom, width, height);
}

static bool hasUsableAndroidLayout(mosaic::android::AndroidExecutionContext* execution,
                                   mosaic::android::AndroidObjectHandle handle,
                                   unsigned depth = 0) {
    const auto* object = execution->object(handle);
    if (object == nullptr || depth > 64) return false;
    if (viewField(*object, "android.view.View:visibility", 0) == 8u) return false;
    const int32_t left = static_cast<int32_t>(viewField(*object, "android.view.View:left", 0));
    const int32_t top = static_cast<int32_t>(viewField(*object, "android.view.View:top", 0));
    const int32_t right = static_cast<int32_t>(viewField(*object, "android.view.View:right", 0));
    const int32_t bottom = static_cast<int32_t>(viewField(*object, "android.view.View:bottom", 0));
    const uint32_t measuredWidth = viewField(*object, "android.view.View:measuredWidth", 0);
    const uint32_t measuredHeight = viewField(*object, "android.view.View:measuredHeight", 0);
    const bool sized = (right > left && bottom > top) || (measuredWidth > 0 && measuredHeight > 0);
    if (depth > 0 && sized) return true;
    for (const auto child : object->children) {
        if (hasUsableAndroidLayout(execution, child, depth + 1)) return true;
    }
    return false;
}

static NSView* buildSemanticView(mosaic::android::AndroidExecutionContext* execution,
                                 mosaic::android::AndroidObjectHandle handle,
                                 MosaicAndroidRunDelegate* target,
                                 CGFloat parentHeight,
                                 unsigned depth = 0,
                                 NSColor* inheritedBackground = nil) {
    const auto* object = execution->object(handle);
    if (object == nullptr || depth > 64) return nil;
    const uint32_t visibility = viewField(*object, "android.view.View:visibility", 0);
    if (visibility == 8u) return nil;

    const NSRect frame = androidFrame(*object, parentHeight, depth == 0);
    NSView* container = [[NSView alloc] initWithFrame:frame];
    if (depth == 0)
        container.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    container.wantsLayer = YES;
    container.layer.masksToBounds = NO;

    NSColor* backgroundColor = inheritedBackground;
    const auto backgroundField = object->instanceFields.find("android.view.View:background");
    if (backgroundField != object->instanceFields.end() && backgroundField->second.bits != 0) {
        const auto* drawable = execution->object(
            static_cast<mosaic::android::AndroidObjectHandle>(backgroundField->second.bits));
        if (drawable != nullptr) {
            const auto color = drawable->instanceFields.find("android.graphics.drawable.Drawable:color");
            if (color != drawable->instanceFields.end()) {
                backgroundColor = androidColor(static_cast<uint32_t>(color->second.bits));
                container.layer.backgroundColor = backgroundColor.CGColor;
            } else if (drawable->classDescriptor.find("ColorDrawable") != std::string::npos) {
                backgroundColor = androidColor(static_cast<uint32_t>(drawable->intValue));
                container.layer.backgroundColor = backgroundColor.CGColor;
            }
        }
    }

    const auto imageDrawableField = object->instanceFields.find(
        "generated:Landroid/widget/ImageView;:drawable");
    if (imageDrawableField != object->instanceFields.end() && imageDrawableField->second.bits != 0) {
        const auto* drawable = execution->object(
            static_cast<mosaic::android::AndroidObjectHandle>(imageDrawableField->second.bits));
        if (drawable != nullptr &&
            drawable->classDescriptor.find("BitmapDrawable") != std::string::npos &&
            !drawable->bytePayload.empty()) {
            NSData* data = [NSData dataWithBytes:drawable->bytePayload.data()
                                           length:drawable->bytePayload.size()];
            NSImage* image = [[NSImage alloc] initWithData:data];
            if (image != nil) {
                NSImageView* imageView = [[NSImageView alloc] initWithFrame:container.bounds];
                imageView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
                uint32_t tintColor = 0;
                if (navigationTintForView(execution, *object, tintColor)) {
                    [image setTemplate:YES];
                    imageView.contentTintColor = androidColor(tintColor);
                }
                imageView.image = image;
                imageView.imageAlignment = NSImageAlignCenter;
                imageView.imageScaling = NSImageScaleProportionallyUpOrDown;
                [container addSubview:imageView];
            }
        }
    }

    const std::string text = semanticText(execution, *object);
    const bool textLike = object->kind == mosaic::android::AndroidObjectKind::TextView ||
        object->classDescriptor.find("TextView") != std::string::npos ||
        object->classDescriptor.find("Button") != std::string::npos ||
        object->classDescriptor.find("EditText") != std::string::npos;
    if (textLike && !text.empty()) {
        NSTextField* label = [NSTextField labelWithString:[NSString stringWithUTF8String:text.c_str()]];
        label.frame = container.bounds;
        label.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        label.maximumNumberOfLines = 0;
        label.lineBreakMode = NSLineBreakByTruncatingTail;
        label.alignment = NSTextAlignmentLeft;
        label.drawsBackground = NO;
        label.bordered = NO;
        const auto sizeBits = object->instanceFields.find("android.widget.TextView:textSizePx");
        if (sizeBits != object->instanceFields.end()) {
            const float px = std::bit_cast<float>(static_cast<uint32_t>(sizeBits->second.bits));
            if (std::isfinite(px) && px >= 6.0f && px <= 96.0f)
                label.font = [NSFont systemFontOfSize:px];
        }
        const auto colors = object->instanceFields.find("android.widget.TextView:textColors");
        if (colors != object->instanceFields.end() && colors->second.bits != 0) {
            const auto* stateList = execution->object(
                static_cast<mosaic::android::AndroidObjectHandle>(colors->second.bits));
            if (stateList != nullptr) {
                const auto def = stateList->instanceFields.find("android.content.res.ColorStateList:defaultColor");
                if (def != stateList->instanceFields.end())
                    label.textColor = androidColor(static_cast<uint32_t>(def->second.bits));
            }
        } else if (const auto plain = object->instanceFields.find("android.widget.TextView:textColor");
                   plain != object->instanceFields.end() && plain->second.bits != 0) {
            // Inflated textColor (including ?attr/... colors) reaches the label here.
            label.textColor = androidColor(static_cast<uint32_t>(plain->second.bits));
        } else if (inheritedBackground != nil) {
            // A widget without an explicit color inherits contrast from the surface it sits on
            // (Material bottoms navigation labels are light on the navigation bar tint).
            CGFloat red = 0.0, green = 0.0, blue = 0.0, alpha = 0.0;
            NSColor* rgb = [inheritedBackground colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (rgb != nil) {
                [rgb getRed:&red green:&green blue:&blue alpha:&alpha];
                const CGFloat luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
                label.textColor = luminance < 0.5 ? NSColor.whiteColor : NSColor.labelColor;
            }
        }
        // android:gravity decides where the text sits inside the widget; a toolbar title is
        // centered, a list row is start-aligned.
        const uint32_t gravity = viewField(*object, "android.widget.TextView:gravity", 0x00800033u);
        switch (gravity & 0x07u) {
            case 0x01u: label.alignment = NSTextAlignmentCenter; break;
            case 0x05u: label.alignment = NSTextAlignmentRight; break;
            default: label.alignment = NSTextAlignmentLeft; break;
        }
        const bool centerVertical = (gravity & 0x70u) == 0x10u;
        if (centerVertical) {
            const NSSize fitted = label.intrinsicContentSize;
            const CGFloat height = std::min<CGFloat>(fitted.height, container.bounds.size.height);
            label.frame = NSMakeRect(0, (container.bounds.size.height - height) / 2.0, container.bounds.size.width, height);
        }
        [container addSubview:label];
    }

    const CGFloat childParentHeight = std::max<CGFloat>(0.0, container.bounds.size.height);
    for (const auto child : object->children) {
        if (NSView* childView = buildSemanticView(execution, child, target, childParentHeight,
                                                  depth + 1, backgroundColor))
            [container addSubview:childView];
    }
    // Scrolling is expressed as the container's visible origin: Android's scrollX/scrollY move
    // the content the same way a Cocoa bounds origin does, so the presenter applies them
    // directly instead of translating every child frame. The container clips while scrolled.
    const uint32_t scrollX = viewField(*object, "android.view.View:scrollX", 0u);
    const uint32_t scrollY = viewField(*object, "android.view.View:scrollY", 0u);
    if (scrollX != 0u || scrollY != 0u) {
        const NSSize size = container.bounds.size;
        container.bounds = NSMakeRect(static_cast<CGFloat>(scrollX), static_cast<CGFloat>(scrollY),
                                      size.width, size.height);
        container.layer.masksToBounds = YES;
    }

    return container;
}


static NSView* buildFallbackSemanticView(mosaic::android::AndroidExecutionContext* execution,
                                         mosaic::android::AndroidObjectHandle handle,
                                         MosaicAndroidRunDelegate* target,
                                         unsigned depth = 0) {
    const auto* object = execution->object(handle);
    if (object == nullptr || depth > 64 || viewField(*object, "android.view.View:visibility", 0) == 8u)
        return nil;
    const std::string text = semanticText(execution, *object);
    const bool clickable = object->clickListenerHandle != 0;
    const bool hasChildren = !object->children.empty();
    if (!hasChildren && text.empty() && !clickable) return nil;

    if (!hasChildren) {
        NSString* title = [NSString stringWithUTF8String:
            (text.empty() ? shortClassName(object->classDescriptor) : text).c_str()];
        if (clickable) {
            NSButton* button = [NSButton buttonWithTitle:title target:target action:@selector(viewClicked:)];
            button.tag = static_cast<NSInteger>(handle);
            return button;
        }
        NSTextField* label = [NSTextField labelWithString:title];
        label.maximumNumberOfLines = 0;
        label.textColor = NSColor.labelColor;
        return label;
    }

    NSStackView* stack = [[NSStackView alloc] initWithFrame:NSZeroRect];
    stack.spacing = depth == 0 ? 8.0 : 4.0;
    stack.alignment = NSLayoutAttributeLeading;
    stack.distribution = NSStackViewDistributionFill;
    const uint32_t orientation = viewField(*object, "android.widget.LinearLayout:orientation", 1);
    const bool linear = object->classDescriptor.find("LinearLayout") != std::string::npos;
    stack.orientation = linear && orientation == 0
        ? NSUserInterfaceLayoutOrientationHorizontal
        : NSUserInterfaceLayoutOrientationVertical;
    if (!text.empty()) {
        NSTextField* label = [NSTextField labelWithString:[NSString stringWithUTF8String:text.c_str()]];
        label.maximumNumberOfLines = 0;
        label.textColor = NSColor.labelColor;
        [stack addArrangedSubview:label];
    }
    for (const auto child : object->children) {
        if (NSView* childView = buildFallbackSemanticView(execution, child, target, depth + 1))
            [stack addArrangedSubview:childView];
    }
    if (stack.arrangedSubviews.count == 0 && clickable) {
        NSButton* button = [NSButton buttonWithTitle:
            [NSString stringWithUTF8String:shortClassName(object->classDescriptor).c_str()]
                                           target:target action:@selector(viewClicked:)];
        button.tag = static_cast<NSInteger>(handle);
        [stack addArrangedSubview:button];
    }
    return stack.arrangedSubviews.count == 0 ? nil : stack;
}

static void writeToolchainEvidence(mosaic::android::AndroidExecutionContext* execution) {
    if (execution == nullptr) return;
    const char* tracePath = std::getenv("MOSAIC_ANDROID_TOOLCHAIN_TRACE");
    const char* supportPath = std::getenv("MOSAIC_ANDROID_TOOLCHAIN_SUPPORT");
    const char* fallbackPath = std::getenv("MOSAIC_ANDROID_TOOLCHAIN_PROPERTY_FALLBACKS");
    if ((tracePath == nullptr || *tracePath == '\0') &&
        (supportPath == nullptr || *supportPath == '\0') &&
        (fallbackPath == nullptr || *fallbackPath == '\0')) return;
    const auto evidence = execution->frameworkDispatchEvidence();
    if (tracePath != nullptr && *tracePath != '\0') {
        std::ofstream trace(tracePath, std::ios::trunc);
        for (const auto& item : evidence) trace << item.hits << '\t' << item.symbol << '\n';
    }
    if (supportPath != nullptr && *supportPath != '\0') {
        std::ofstream support(supportPath, std::ios::trunc);
        for (const auto& item : evidence) if (item.supported) support << item.symbol << '\n';
    }
    if (fallbackPath != nullptr && *fallbackPath != '\0') {
        std::ofstream fallbacks(fallbackPath, std::ios::trunc);
        for (const auto& symbol : execution->propertyBagFallbacks()) fallbacks << symbol << '\n';
        // Unimplemented calls share the gap file: both are work for the Toolchain, one stored
        // and one raised as a Java exception the guest could continue past.
        for (const auto& symbol : execution->unimplementedFrameworkCalls())
            fallbacks << symbol << '\n';
        for (const auto& symbol : execution->unappliedViewAttributes())
            fallbacks << symbol << '\n';
    }
}

@implementation MosaicAndroidRunDelegate
- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    const NSRect frame = NSMakeRect(0, 0, 640, 420);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = self.packageName.length > 0
        ? [NSString stringWithFormat:@"Android — %@", self.packageName]
        : @"Android — Mosaic";
    self.window.delegate = self;
    [self rebuildContent];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self startAutomationIfRequested];
}

- (void)rebuildContent {
    if (_rebuilding || _session == nullptr || _session->execution() == nullptr) return;
    _rebuilding = YES;
    auto* execution = _session->execution();
    const NSSize viewport = self.window.contentView != nil
        ? self.window.contentView.bounds.size : NSMakeSize(640.0, 420.0);
    const uint32_t viewportWidth = static_cast<uint32_t>(std::clamp<CGFloat>(
        std::floor(viewport.width + 0.5), 1.0, 8192.0));
    const uint32_t viewportHeight = static_cast<uint32_t>(std::clamp<CGFloat>(
        std::floor(viewport.height + 0.5), 1.0, 8192.0));
    _lastLayoutWidth = viewportWidth;
    _lastLayoutHeight = viewportHeight;
    bool materialized = false;
    const auto materializeStatus = execution->materializeVisibleAdapterContent(materialized);
    if (!materializeStatus)
        std::cerr << "mosaic-android-run: lazy Android content materialization failed: "
                  << materializeStatus.message << '\n';
    auto layoutStatus = execution->performViewLayoutPass(viewportWidth, viewportHeight);
    if (!layoutStatus)
        std::cerr << "mosaic-android-run: Android measure/layout pass failed: "
                  << layoutStatus.message << '\n';

    // RecyclerView/FragmentStateAdapter can create its ViewHolder only while laying out.
    // Reconcile adapter-backed content afterwards so Fragment.mView becomes reachable from
    // the holder container, then give the newly attached subtree one layout opportunity.
    bool postLayoutMaterialized = false;
    const auto postMaterializeStatus = execution->materializeVisibleAdapterContent(postLayoutMaterialized);
    if (!postMaterializeStatus)
        std::cerr << "mosaic-android-run: post-layout Android content materialization failed: "
                  << postMaterializeStatus.message << '\n';
    if (postLayoutMaterialized) {
        const auto reconciledLayoutStatus = execution->performViewLayoutPass(viewportWidth, viewportHeight);
        if (reconciledLayoutStatus)
            layoutStatus = reconciledLayoutStatus;
        else
            std::cerr << "mosaic-android-run: reconciled Android layout remains partial: "
                      << reconciledLayoutStatus.message << '\n';
    }
    const auto rootHandle = execution->contentViewHandle();
    if (rootHandle == 0) {
        _rebuilding = NO;
        return;
    }

    // A late framework gap must not hide an otherwise valid Android layout. The
    // semantic tree is mutated incrementally during measure/layout, so prefer the
    // best reachable geometry we already have and use the fallback only when no
    // usable Android frames exist at all.
    const bool layoutReady = hasUsableAndroidLayout(execution, rootHandle);
    if (!layoutStatus && layoutReady)
        std::cerr << "mosaic-android-run: presenting partial Android layout after recoverable layout gap\n";
    NSView* host = [[NSView alloc] initWithFrame:NSMakeRect(
        0, 0, static_cast<CGFloat>(viewportWidth), static_cast<CGFloat>(viewportHeight))];
    host.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    host.wantsLayer = YES;
    host.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
    NSView* semantic = layoutReady
        ? buildSemanticView(execution, rootHandle, self, static_cast<CGFloat>(viewportHeight), 0)
        : buildFallbackSemanticView(execution, rootHandle, self, 0);
    if (semantic == nil) {
        semantic = [NSTextField labelWithString:@"Android view tree is empty"];
        semantic.frame = host.bounds;
    }
    if (!layoutReady) {
        semantic.frame = NSInsetRect(host.bounds, 16, 16);
        semantic.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    }
    [host addSubview:semantic];
    if (layoutReady) {
        MosaicAndroidInputView* input = [[MosaicAndroidInputView alloc] initWithFrame:host.bounds];
        input.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        input.target = self;
        [host addSubview:input positioned:NSWindowAbove relativeTo:nil];
    }
    [host layoutSubtreeIfNeeded];
    self.window.contentView = host;
    dumpSemanticTree(execution, rootHandle);
    writeToolchainEvidence(execution);
    // Optional headless snapshot: rendering the semantic NSView into a bitmap verifies what the
    // presenter produces without depending on the window being on screen (Spaces, permissions).
    static int snapshotIndex = 0;
    if (const char* snapshot = std::getenv("MOSAIC_ANDROID_SNAPSHOT");
        snapshot != nullptr && *snapshot != '\0') {
        ++snapshotIndex;
        NSBitmapImageRep* rep = [host bitmapImageRepForCachingDisplayInRect:host.bounds];
        if (rep != nil) {
            [host cacheDisplayInRect:host.bounds toBitmapImageRep:rep];
            NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            if (png != nil) {
                // One file per rebuild keeps every page of a scenario in the run output.
                std::string path = snapshot;
                const size_t dot = path.rfind('.');
                const std::string suffix = "-" + std::to_string(snapshotIndex);
                path = dot == std::string::npos ? path + suffix
                                                : path.substr(0, dot) + suffix + path.substr(dot);
                if (png.length > 0 && [png writeToFile:@(path.c_str()) atomically:YES])
                    std::cerr << "mosaic-android-run: snapshot written to " << path << '\n';
            }
        }
    }
    _rebuilding = NO;
}

- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    if (_rebuilding || self.window.inLiveResize || self.window.contentView == nil) return;
    const NSSize size = self.window.contentView.bounds.size;
    const uint32_t width = static_cast<uint32_t>(std::clamp<CGFloat>(
        std::floor(size.width + 0.5), 1.0, 8192.0));
    const uint32_t height = static_cast<uint32_t>(std::clamp<CGFloat>(
        std::floor(size.height + 0.5), 1.0, 8192.0));
    if (width == _lastLayoutWidth && height == _lastLayoutHeight) return;
    [self rebuildContent];
}

- (void)windowDidEndLiveResize:(NSNotification*)notification {
    if (_rebuilding) return;
    [self windowDidResize:notification];
}

- (void)pointerAction:(mosaic::android::AndroidPointerAction)action atPoint:(NSPoint)point {
    if (_session == nullptr || _session->execution() == nullptr) return;
    bool handled = false;
    std::cerr << "mosaic-android-run: pointer action=" << static_cast<unsigned>(action)
              << " x=" << point.x << " y=" << point.y << '\n';
    const auto status = _session->execution()->performPointerEvent(
        action, static_cast<float>(point.x), static_cast<float>(point.y), handled);
    std::cerr << "mosaic-android-run: pointer handled=" << (handled ? 1 : 0) << '\n';
    if (!status) {
        std::cerr << "mosaic-android-run: pointer event failed at "
                  << point.x << ',' << point.y << ": " << status.message << '\n';
        return;
    }
    if (!handled && action != mosaic::android::AndroidPointerAction::Up &&
        action != mosaic::android::AndroidPointerAction::Cancel)
        return;

    // Keep the host input surface stable for the complete Android gesture.
    // Rebuilding after DOWN/MOVE replaces the NSView receiving the mouse sequence,
    // which prevents AppKit from delivering mouseUp to the same gesture target.
    if (action == mosaic::android::AndroidPointerAction::Down ||
        action == mosaic::android::AndroidPointerAction::Move)
        return;

    if (_inputRefreshScheduled) return;
    _inputRefreshScheduled = YES;
    [self performSelector:@selector(refreshAfterInput) withObject:nil afterDelay:0.0];
}

- (void)refreshAfterInput {
    _inputRefreshScheduled = NO;
    [self rebuildContent];
}

// Semantic text input: the runtime routes the bytes to the focused guest widget, runs its
// filters and watchers, and the rebuild below presents whatever the guest produced.
- (void)textInput:(const std::string&)utf8 {
    if (_session == nullptr || _session->execution() == nullptr) return;
    bool handled = false;
    const auto status = _session->execution()->performTextInput(utf8, handled);
    if (!status) {
        std::cerr << "mosaic-android-run: text input failed: " << status.message << '\n';
        return;
    }
    if (!handled) {
        std::cerr << "mosaic-android-run: text input ignored (no focused editable view)\n";
        return;
    }
    if (_inputRefreshScheduled) return;
    _inputRefreshScheduled = YES;
    [self performSelector:@selector(refreshAfterInput) withObject:nil afterDelay:0.0];
}

- (void)keyPress:(int32_t)keyCode {
    if (_session == nullptr || _session->execution() == nullptr) return;
    bool handled = false;
    const auto status = _session->execution()->performKeyPress(keyCode, handled);
    if (!status) {
        std::cerr << "mosaic-android-run: key press failed: " << status.message << '\n';
        return;
    }
    if (!handled) return;
    if (_inputRefreshScheduled) return;
    _inputRefreshScheduled = YES;
    [self performSelector:@selector(refreshAfterInput) withObject:nil afterDelay:0.0];
}

// Automation scenario: MOSAIC_ANDROID_AUTOMATION holds ';'-separated steps of the form
// "click:x,y", "wait:ms" or "quit". Every step waits for the previous one to settle so a
// single launch can drive a whole navigation scenario and record one tree dump per step.
- (void)runNextAutomationStep {
    if (_automationIndex >= _automationSteps.size()) return;
    // A click triggers an asynchronous guest rebuild; the next step waits for it to finish so
    // scenarios stay deterministic without guessing a fixed settle time.
    if (_rebuilding || _inputRefreshScheduled) {
        [self performSelector:@selector(runNextAutomationStep) withObject:nil afterDelay:0.5];
        return;
    }
    const std::string step = _automationSteps[_automationIndex++];
    const double settleSeconds =
        std::getenv("MOSAIC_ANDROID_AUTOMATION_SETTLE_MS") != nullptr
            ? std::strtod(std::getenv("MOSAIC_ANDROID_AUTOMATION_SETTLE_MS"), nullptr) / 1000.0
            : 1.0;
    if (step.rfind("drag:", 0) == 0) {
        // drag:x1,y1,x2,y2 delivers a press, interpolated moves and a release, which is what
        // scrolling and swipe gestures need from the host.
        const std::string payload = step.substr(5);
        double values[4] = {0, 0, 0, 0};
        size_t cursor = 0;
        for (int index = 0; index < 4; ++index) {
            const size_t comma = payload.find(',', cursor);
            values[index] = std::strtod(payload.c_str() + cursor, nullptr);
            if (comma == std::string::npos) {
                if (index < 3) return;
                break;
            }
            cursor = comma + 1;
        }
        const NSPoint from = NSMakePoint(values[0], values[1]);
        const NSPoint to = NSMakePoint(values[2], values[3]);
        std::cerr << "mosaic-android-run: automation drag " << values[0] << ',' << values[1]
                  << " -> " << values[2] << ',' << values[3] << '\n';
        [self pointerAction:mosaic::android::AndroidPointerAction::Down atPoint:from];
        constexpr int kSteps = 8;
        for (int index = 1; index <= kSteps; ++index) {
            const double t = static_cast<double>(index) / kSteps;
            NSPoint point = NSMakePoint(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t);
            [self pointerAction:mosaic::android::AndroidPointerAction::Move atPoint:point];
            usleep(20000);
        }
        [self pointerAction:mosaic::android::AndroidPointerAction::Up atPoint:to];
    } else if (step.rfind("key:", 0) == 0) {
        // key:text types literal text through the semantic input path; \n and \t are literal.
        std::string payload = step.substr(4);
        for (size_t index = 0; index + 1 < payload.size(); ++index) {
            if (payload[index] != '\\') continue;
            if (payload[index + 1] == 'n') { payload.replace(index, 2, "\n"); }
            else if (payload[index + 1] == 't') { payload.replace(index, 2, "\t"); }
        }
        std::cerr << "mosaic-android-run: automation key " << payload << '\n';
        [self textInput:payload];
    } else if (step.rfind("keycode:", 0) == 0) {
        const int32_t code = static_cast<int32_t>(std::strtol(step.c_str() + 8, nullptr, 10));
        std::cerr << "mosaic-android-run: automation keycode " << code << '\n';
        [self keyPress:code];
    } else if (step.rfind("click:", 0) == 0) {
        const std::string payload = step.substr(6);
        const size_t comma = payload.find(',');
        if (comma != std::string::npos) {
            NSPoint point = NSMakePoint(std::strtod(payload.c_str(), nullptr),
                                        std::strtod(payload.c_str() + comma + 1, nullptr));
            std::cerr << "mosaic-android-run: automation click " << point.x << ',' << point.y << '\n';
            [self pointerAction:mosaic::android::AndroidPointerAction::Down atPoint:point];
            [self pointerAction:mosaic::android::AndroidPointerAction::Up atPoint:point];
        }
    } else if (step.rfind("quit", 0) == 0) {
        std::cerr << "mosaic-android-run: automation complete\n";
        fflush(stderr);
        [NSApp terminate:nil];
        return;
    }
    [self performSelector:@selector(runNextAutomationStep) withObject:nil afterDelay:settleSeconds];
}

- (void)startAutomationIfRequested {
    const char* script = std::getenv("MOSAIC_ANDROID_AUTOMATION");
    if (script == nullptr || *script == '\0') return;
    std::string current;
    for (const char* cursor = script;; ++cursor) {
        if (*cursor == ';' || *cursor == '\0') {
            if (!current.empty()) _automationSteps.push_back(current);
            current.clear();
            if (*cursor == '\0') break;
            continue;
        }
        current.push_back(*cursor);
    }
    std::cerr << "mosaic-android-run: automation steps=" << _automationSteps.size() << '\n';
    fflush(stderr);
    [self performSelector:@selector(runNextAutomationStep) withObject:nil afterDelay:2.0];
}

- (void)viewClicked:(id)sender {
    if (_session == nullptr || _session->execution() == nullptr ||
        ![sender isKindOfClass:[NSButton class]]) return;
    const auto handle = static_cast<mosaic::android::AndroidObjectHandle>(((NSButton*)sender).tag);
    bool handled = false;
    const auto status = _session->execution()->performViewClick(handle, handled);
    if (!status) {
        std::cerr << "mosaic-android-run: click failed for view " << handle
                  << ": " << status.message << '\n';
        NSBeep();
        return;
    }
    if (handled) [self rebuildContent];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return YES;
}
@end

static fs::path defaultVFSRoot() {
    NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(
        NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString* base = paths.firstObject != nil ? paths.firstObject : NSTemporaryDirectory();
    return fs::path(base.fileSystemRepresentation) / "Mosaic" / "VFS";
}

static bool ensureVFSLayout(const fs::path& root, std::string& error) {
    std::error_code ec;
    for (const char* name : {"Applications", "AppData", "Files", "Shared"}) {
        fs::create_directories(root / name, ec);
        if (ec) {
            error = "cannot create Mosaic VFS directory '" +
                    (root / name).string() + "': " + ec.message();
            return false;
        }
    }
    return true;
}

static void drainTransport(const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    if (!transport) return;
    for (const auto& chunk : transport->takeOutput(1024 * 1024)) {
        std::ostream& stream = chunk.stream == mosaic::process::ProcessStream::Stderr
            ? std::cerr : std::cout;
        stream << chunk.data;
    }
}

// An APKS bundle is a ZIP of split APKs: base.apk plus configuration splits that carry the
// native libraries, density resources and locales. Installing one means extracting the base
// and the splits that match this host, which is what Android's PackageManager does before the
// runtime ever sees the app.
static bool isSplitBundle(const fs::path& path) {
    const std::string extension = path.extension().string();
    if (extension == ".apks" || extension == ".xapk") return true;
    mosaic::android::ApkPackageInfo info;
    const auto status = mosaic::android::inspectApk(path, info);
    return status && !info.hasManifest;
}

struct InstalledSplitSet {
    fs::path baseApk;
    std::vector<fs::path> splitApks;
};

static bool extractBundle(const fs::path& bundlePath, const fs::path& packageRoot,
                          InstalledSplitSet& out) {
    // Density preference follows the runtime profile: a window this size behaves like an
    // xxhdpi phone, with the smaller buckets as fallbacks.
    const std::array<const char*, 6> kDensityOrder = {"xxhdpi", "xhdpi", "hdpi", "xxxhdpi",
                                                      "mdpi", "ldpi"};
    std::vector<std::string> wanted{"base.apk", "split_config.arm64_v8a.apk"};
    for (const char* density : kDensityOrder) {
        wanted.push_back(std::string("split_config.") + density + ".apk");
        break;  // the first bucket that exists wins; others are probed below
    }
    wanted.push_back("split_config.en.apk");
    wanted.push_back("split_config.en_US.apk");
    // Non-split bundles also ship config.<abi>.apk names.
    wanted.push_back("config.arm64_v8a.apk");
    wanted.push_back("config.en.apk");

    bool baseExtracted = false;
    for (const auto& name : wanted) {
        std::vector<uint8_t> bytes;
        auto status = mosaic::android::readApkEntry(bundlePath, name,
                                                    512u * 1024u * 1024u, bytes);
        if (!status) continue;
        const fs::path destination = packageRoot / name;
        std::ofstream outFile(destination, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open()) {
            std::cerr << "mosaic-android-run: cannot write split " << destination << '\n';
            return false;
        }
        outFile.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        outFile.close();
        if (name == "base.apk") {
            baseExtracted = true;
            out.baseApk = destination;
        } else {
            out.splitApks.push_back(destination);
        }
    }
    return baseExtracted;
}

/// Reports where a guest fault landed, using the mapping the session built, then
/// lets the default handler run so the crash stays visible to the debugger.
static void installGuestFaultReporter(mosaic::android::AndroidRuntimeSession* session) {
    static mosaic::android::AndroidRuntimeSession* active = session;
    static struct sigaction action {};
    action.sa_sigaction = [](int signal, siginfo_t* info, void* context) {
        const uintptr_t address = info != nullptr
                                      ? reinterpret_cast<uintptr_t>(info->si_addr)
                                      : 0;
        const std::string described =
            active != nullptr ? active->describeGuestAddress(address) : std::string{};
        // The instruction at the program counter tells a trapped guest syscall from a
        // genuine illegal instruction, so both are reported.
        uint32_t instruction = 0;
        if (context != nullptr) {
            const auto* machine = static_cast<ucontext_t*>(context);
            const uint64_t programCounter = machine->uc_mcontext->__ss.__pc;
            if (programCounter != 0) {
                std::memcpy(&instruction,
                            reinterpret_cast<const void*>(static_cast<uintptr_t>(programCounter)),
                            sizeof(instruction));
            }
            std::cerr << "mosaic-android-run: trapped syscalls so far: "
                      << mosaic::android::androidNativeTrappedSyscallCount() << '\n';
        }
        // The kernel's own view settles whether the page really carries the
        // protection the runtime published for it.
        vm_address_t regionAddress = static_cast<vm_address_t>(address);
        vm_size_t regionSize = 0;
        vm_region_basic_info_data_64_t regionInfo{};
        mach_msg_type_number_t regionInfoCount = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t objectName = MACH_PORT_NULL;
        std::string kernelProtection = "unknown";
        if (vm_region_64(mach_task_self(), &regionAddress, &regionSize,
                         VM_REGION_BASIC_INFO_64,
                         reinterpret_cast<vm_region_info_t>(&regionInfo),
                         &regionInfoCount, &objectName) == KERN_SUCCESS) {
            const bool readable = (regionInfo.protection & VM_PROT_READ) != 0;
            const bool writable = (regionInfo.protection & VM_PROT_WRITE) != 0;
            const bool executable = (regionInfo.protection & VM_PROT_EXECUTE) != 0;
            kernelProtection = executable ? (writable ? "rwx" : "rx")
                                          : (writable ? "rw" : (readable ? "r" : "none"));
        }
        std::cerr << "mosaic-android-run: guest fault signal " << signal << " at "
                  << static_cast<void*>(reinterpret_cast<void*>(address)) << ": " << described
                  << " kernel=" << kernelProtection << '\n';
        ::signal(signal, SIG_DFL);
        ::raise(signal);
    };
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGABRT, &action, nullptr);
    sigaction(SIGTRAP, &action, nullptr);
    sigaction(SIGFPE, &action, nullptr);
}

static int runAndroidPackage(const fs::path& sourceApk, const fs::path& vfsRoot) {
    std::string layoutError;
    if (!ensureVFSLayout(vfsRoot, layoutError)) {
        std::cerr << "mosaic-android-run: " << layoutError << '\n';
        return 1;
    }

    // A bundle has to be unpacked before anything can be inspected: its manifest lives inside
    // base.apk, which is what identifies the application and its package directory.
    const bool bundle = isSplitBundle(sourceApk);
    fs::path stagingDir;
    fs::path installSource = sourceApk;
    std::vector<fs::path> stagedSplits;
    if (bundle) {
        stagingDir = vfsRoot / ".runtime" / "bundle-staging";
        std::error_code stagingError;
        fs::remove_all(stagingDir, stagingError);
        fs::create_directories(stagingDir, stagingError);
        std::cerr << "mosaic-android-run: unpacking split bundle " << sourceApk.filename().string() << '\n';
        InstalledSplitSet staged;
        if (!extractBundle(sourceApk, stagingDir, staged)) {
            std::cerr << "mosaic-android-run: bundle unpack failed\n";
            return 1;
        }
        installSource = staged.baseApk;
        stagedSplits = staged.splitApks;
        for (const auto& split : stagedSplits)
            std::cerr << "mosaic-android-run: staged split " << split.filename().string() << '\n';
    }

    mosaic::android::AndroidPreparedPackage prepared;
    auto status = mosaic::android::prepareAndroidRuntimePackage(installSource, stagedSplits, prepared);
    if (!status) {
        std::cerr << "mosaic-android-run: APK preflight failed: " << status.message << '\n';
        return 1;
    }

    const fs::path packageRoot = vfsRoot / "Applications" / prepared.launch.packageName;
    std::error_code ec;
    fs::create_directories(packageRoot, ec);
    if (ec) {
        std::cerr << "mosaic-android-run: cannot create package directory: " << ec.message() << '\n';
        return 1;
    }
    fs::path installedApk = packageRoot / "base.apk";
    std::vector<fs::path> installedSplits;
    if (bundle) {
        // Move the staged archives into the package directory; everything stays on one
        // filesystem, so this is a rename and not another 130 MB copy.
        for (const auto& split : stagedSplits) {
            const fs::path destination = packageRoot / split.filename();
            fs::rename(split, destination, ec);
            if (ec) {
                std::cerr << "mosaic-android-run: split install failed: " << ec.message() << '\n';
                return 1;
            }
            installedSplits.push_back(destination);
        }
        fs::rename(installSource, installedApk, ec);
        if (ec) {
            std::cerr << "mosaic-android-run: base install failed: " << ec.message() << '\n';
            return 1;
        }
        for (const auto& split : installedSplits)
            std::cerr << "mosaic-android-run: installed split " << split.filename().string() << '\n';
    } else {
        fs::copy_file(sourceApk, installedApk, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            std::cerr << "mosaic-android-run: APK install failed: " << ec.message() << '\n';
            return 1;
        }
    }

    status = mosaic::android::prepareAndroidRuntimePackage(installedApk, installedSplits, prepared);
    if (!status) {
        std::cerr << "mosaic-android-run: installed APK validation failed: " << status.message << '\n';
        return 1;
    }
    auto transport = std::make_shared<mosaic::process::ProcessTransport>();
    mosaic::android::AndroidRuntimeSessionConfig config;
    config.inputKey = "macos-android-" + prepared.launch.packageName;
    config.screenWidth = 640;
    config.screenHeight = 420;
    config.launcherFrame = {0.0, 0.0, 640.0, 420.0};
    config.backend.sharedVfsRoot = vfsRoot.string();
    config.backend.sharedStorageAccess = mosaic::android::AndroidSharedStorageAccess::ReadWrite;
    config.backend.appKey = prepared.launch.packageName;
    config.backend.packageName = prepared.launch.packageName;
    config.backend.packageRoot = packageRoot.string();
    config.backend.transport = transport;
    config.backend.surfaceSlotRoot = (vfsRoot / ".runtime" / "android-surfaces").string();

    mosaic::android::AndroidRuntimeSession session;
    status = mosaic::android::AndroidRuntimeSession::create(std::move(prepared),
                                                             std::move(config), session);
    if (!status) {
        std::cerr << "mosaic-android-run: session creation failed: " << status.message << '\n';
        return 1;
    }
    installGuestFaultReporter(&session);
    status = session.launch();
    drainTransport(transport);
    if (!status) {
        std::cerr << "mosaic-android-run: launch failed: " << status.message << '\n';
        return 1;
    }

    const std::string packageName = session.package().launch.packageName;
    std::string content = session.execution() != nullptr
        ? std::string(session.execution()->contentViewText()) : std::string{};
    if (content.empty()) content = "Android Activity avviata da Mosaic";

    std::cout << "Android package: " << packageName << '\n'
              << "Installed APK:   " << installedApk << '\n'
              << "Mosaic VFS:      " << vfsRoot << '\n'
              << "Content view:    " << content << '\n';

    NSApplication* app = [NSApplication sharedApplication];
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    MosaicAndroidRunDelegate* delegate = [MosaicAndroidRunDelegate new];
    delegate->_session = &session;
    delegate.packageName = [NSString stringWithUTF8String:packageName.c_str()];
    app.delegate = delegate;
    [app run];

    status = session.terminate();
    drainTransport(transport);
    if (!status) {
        std::cerr << "mosaic-android-run: shutdown failed: " << status.message << '\n';
        return 1;
    }
    return 0;
}

static void printUsage() {
    std::cerr << "Usage: mosaic-android-run [--vfs-root DIR] [--dump-native-support FILE] <application.apk>\n";
}

/// Publishes the platform symbols the runtime can satisfy, one per line, in the
/// format the Dependency Engine consumes as a support catalog. Planning then
/// reports every other demanded symbol as actionable instead of reachable.
static int dumpNativeSupport(const fs::path& destination) {
    std::vector<std::string> names;
    mosaic::android::appendAndroidBionicSymbolNames(names);
    mosaic::android::appendAndroidDeferredGraphicsSymbolNames(names);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::ofstream out(destination, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "mosaic-android-run: cannot write native support catalog: "
                  << destination << '\n';
        return 73;
    }
    for (const auto& name : names) out << name << '\n';
    std::cout << "Android native support symbols: " << names.size() << '\n'
              << "Support catalog: " << destination << '\n';
    return 0;
}

int main(int argc, char** argv) {
    @autoreleasepool {
        fs::path vfsRoot = defaultVFSRoot();
        int index = 1;
        if (index < argc && std::string_view(argv[index]) == "--vfs-root") {
            if (++index >= argc) {
                printUsage();
                return 64;
            }
            vfsRoot = fs::absolute(argv[index++]);
        }
        if (index < argc && std::string_view(argv[index]) == "--dump-native-support") {
            if (++index >= argc) {
                printUsage();
                return 64;
            }
            return dumpNativeSupport(fs::absolute(argv[index++]));
        }
        if (index + 1 != argc) {
            printUsage();
            return 64;
        }
        const fs::path apk = fs::absolute(argv[index]);
        if (!fs::is_regular_file(apk)) {
            std::cerr << "mosaic-android-run: APK not found: " << apk << '\n';
            return 66;
        }
        return runAndroidPackage(apk, fs::absolute(vfsRoot));
    }
}
