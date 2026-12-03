#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include "AppleUIKit32StructuralCompat.h"
#include "AppleUIKit32Compat.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mosaic::legacy32::detail {
namespace {
#if TARGET_OS_OSX

std::once_flag gStructuralOnce;
char gPropertyStoreKey;
char gLayerKey;
std::unordered_map<std::string, Class> gStructuralClasses;
std::unordered_map<SEL, NSString*> gPropertyKeys;

NSMutableDictionary* propertyStore(id object, bool create) {
    auto* store = (NSMutableDictionary*)objc_getAssociatedObject(object, &gPropertyStoreKey);
    if (store == nil && create) {
        store = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(object, &gPropertyStoreKey, store,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return store;
}

NSString* propertyKey(SEL selector) {
    const auto found = gPropertyKeys.find(selector);
    return found == gPropertyKeys.end() ? NSStringFromSelector(selector) : found->second;
}

id objectGet(id self, SEL selector) {
    id value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    return [value isKindOfClass:NSValue.class] && strcmp([value objCType], @encode(void*)) == 0
               ? [value nonretainedObjectValue]
               : value;
}
void objectSet(id self, SEL selector, id value) {
    auto* store = propertyStore(self, true);
    NSString* key = propertyKey(selector);
    if (value != nil)
        store[key] = value;
    else
        [store removeObjectForKey:key];
}
void weakObjectSet(id self, SEL selector, id value) {
    auto* store = propertyStore(self, true);
    NSString* key = propertyKey(selector);
    if (value != nil)
        store[key] = [NSValue valueWithNonretainedObject:value];
    else
        [store removeObjectForKey:key];
}
BOOL boolGet(id self, SEL selector) {
    NSNumber* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    if (value != nil)
        return value.boolValue;
    const char* name = sel_getName(selector);
    return strcmp(name, "isEnabled") == 0 ? YES : NO;
}
void boolSet(id self, SEL selector, BOOL value) {
    propertyStore(self, true)[propertyKey(selector)] = @(value);
}
NSInteger integerGet(id self, SEL selector) {
    NSNumber* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    return value != nil ? value.integerValue : 0;
}
void integerSet(id self, SEL selector, NSInteger value) {
    propertyStore(self, true)[propertyKey(selector)] = @(value);
}
double doubleGet(id self, SEL selector) {
    NSNumber* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    return value != nil ? value.doubleValue : 0.0;
}
void doubleSet(id self, SEL selector, double value) {
    propertyStore(self, true)[propertyKey(selector)] = @(value);
}

bool addMethod(Class cls, const char* selector, IMP implementation, const char* encoding) {
    return cls != Nil && class_addMethod(cls, sel_registerName(selector), implementation, encoding);
}
void bindPropertyKey(const char* getter, const char* setter) {
    NSString* key = [NSString stringWithUTF8String:getter];
    gPropertyKeys[sel_registerName(getter)] = key;
    if (setter != nullptr)
        gPropertyKeys[sel_registerName(setter)] = key;
}
void addObjectProperty(Class cls, const char* getter, const char* setter, bool weak = false) {
    bindPropertyKey(getter, setter);
    addMethod(cls, getter, reinterpret_cast<IMP>(objectGet), "@@:");
    if (setter != nullptr)
        addMethod(cls, setter, reinterpret_cast<IMP>(weak ? weakObjectSet : objectSet), "v@:@");
}
void addBoolProperty(Class cls, const char* getter, const char* setter) {
    bindPropertyKey(getter, setter);
    addMethod(cls, getter, reinterpret_cast<IMP>(boolGet), "B@:");
    addMethod(cls, setter, reinterpret_cast<IMP>(boolSet), "v@:B");
}
void addIntegerProperty(Class cls, const char* getter, const char* setter) {
    bindPropertyKey(getter, setter);
    addMethod(cls, getter, reinterpret_cast<IMP>(integerGet), "q@:");
    addMethod(cls, setter, reinterpret_cast<IMP>(integerSet), "v@:q");
}
void addDoubleProperty(Class cls, const char* getter, const char* setter) {
    bindPropertyKey(getter, setter);
    addMethod(cls, getter, reinterpret_cast<IMP>(doubleGet), "d@:");
    addMethod(cls, setter, reinterpret_cast<IMP>(doubleSet), "v@:d");
}

Class structuralClass(std::string_view guestName) {
    const auto found = gStructuralClasses.find(std::string(guestName));
    return found == gStructuralClasses.end() ? Nil : found->second;
}
Class registerClass(const char* guestName, const char* superGuestName) {
    if (Class existing = structuralClass(guestName); existing != Nil)
        return existing;
    Class base = structuralClass(superGuestName);
    if (base == Nil)
        base = objc_getClass(superGuestName);
    if (base == Nil)
        return Nil;
    std::string hostName = "MosaicLegacy32";
    hostName += guestName;
    Class cls = objc_getClass(hostName.c_str());
    if (cls == Nil) {
        cls = objc_allocateClassPair(base, hostName.c_str(), 0);
        if (cls != Nil)
            objc_registerClassPair(cls);
    }
    if (cls != Nil)
        gStructuralClasses.emplace(guestName, cls);
    return cls;
}

id initWithFrameAndStyle(id self, SEL, CGRect frame, NSInteger) {
    using Fn = id (*)(id, SEL, CGRect);
    return reinterpret_cast<Fn>(objc_msgSend)(self, sel_registerName("initWithFrame:"), frame);
}
id initWithStyleReuse(id self, SEL, NSInteger, id reuseIdentifier) {
    using Fn = id (*)(id, SEL);
    self = reinterpret_cast<Fn>(objc_msgSend)(self, sel_registerName("init"));
    if (self != nil)
        objectSet(self, sel_registerName("setReuseIdentifier:"), reuseIdentifier);
    return self;
}
id cellContentView(id self, SEL) {
    id value = objectGet(self, sel_registerName("contentView"));
    if (value != nil)
        return value;
    Class viewClass = objc_getClass("UIView");
    value = viewClass != Nil ? [[viewClass alloc] init] : nil;
    objectSet(self, sel_registerName("setContentView:"), value);
    return value;
}
id cellTextLabel(id self, SEL) {
    id value = objectGet(self, sel_registerName("textLabel"));
    if (value != nil)
        return value;
    Class labelClass = objc_getClass("UILabel");
    value = labelClass != Nil ? [[labelClass alloc] init] : nil;
    objectSet(self, sel_registerName("setTextLabel:"), value);
    return value;
}
id classFactory(Class cls, SEL) {
    return [[cls alloc] init];
}

void imageViewSetImage(id self, SEL selector, id image) {
    objectSet(self, selector, image);
    applyAppleUIKit32CompatImageToView(
        reinterpret_cast<uintptr_t>((__bridge void*)self),
        reinterpret_cast<uintptr_t>((__bridge void*)image));
}

id imageViewInitWithImage(id self, SEL, id image) {
    using InitFn = id (*)(id, SEL);
    self = reinterpret_cast<InitFn>(objc_msgSend)(self, sel_registerName("init"));
    if (self != nil)
        imageViewSetImage(self, sel_registerName("setImage:"), image);
    return self;
}

id imageViewInitWithImages(id self, SEL, id image, id highlightedImage) {
    self = imageViewInitWithImage(self, nullptr, image);
    if (self != nil)
        objectSet(self, sel_registerName("setHighlightedImage:"), highlightedImage);
    return self;
}

void tableReload(id self, SEL) {
    auto* store = propertyStore(self, true);
    [store removeObjectForKey:@"__mosaicVisibleCells"];
    id dataSource = objectGet(self, sel_registerName("dataSource"));
    enqueueAppleUIKit32CompatTableReload(
        reinterpret_cast<uintptr_t>((__bridge void*)self),
        reinterpret_cast<uintptr_t>((__bridge void*)dataSource));
}

id tableDequeue(id, SEL, id) {
    return nil;
}
id tableCellAt(id self, SEL, id indexPath) {
    NSNumber* rowValue = nil;
    if (indexPath != nil && [indexPath respondsToSelector:sel_registerName("row")]) {
        using RowFn = NSInteger (*)(id, SEL);
        rowValue = @(reinterpret_cast<RowFn>(objc_msgSend)(indexPath, sel_registerName("row")));
    }
    NSArray* cells = [propertyStore(self, false) objectForKey:@"__mosaicVisibleCells"];
    if (rowValue == nil || ![cells isKindOfClass:NSArray.class])
        return nil;
    const NSInteger row = rowValue.integerValue;
    return row >= 0 && row < static_cast<NSInteger>(cells.count) ? cells[row] : nil;
}
NSArray* emptyArray(id, SEL) {
    return @[];
}
[[maybe_unused]] CGSize zeroSize(id, SEL) {
    return CGSizeZero;
}
[[maybe_unused]] CGPoint zeroPoint(id, SEL) {
    return CGPointZero;
}
void voidNoArgs(id, SEL) {
}
void voidObjectInteger(id, SEL, id, NSInteger) {
}
void voidObjectIntegerInteger(id, SEL, id, NSInteger, NSInteger) {
}
void voidIntegerBool(id, SEL, NSInteger, BOOL) {
}
void voidObjectBool(id, SEL, id, BOOL) {
}
void voidObjectIntegerBool(id, SEL, id, NSInteger, BOOL) {
}
void voidObjectTripleInteger(id, SEL, id, NSInteger, NSInteger) {
}

struct HostUIEdgeInsets {
    double top = 0.0;
    double left = 0.0;
    double bottom = 0.0;
    double right = 0.0;
};

HostUIEdgeInsets edgeInsetsGet(id self, SEL selector) {
    NSValue* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    HostUIEdgeInsets result{};
    if (value != nil && strcmp(value.objCType, @encode(HostUIEdgeInsets)) == 0)
        [value getValue:&result size:sizeof(result)];
    return result;
}
void edgeInsetsSet(id self, SEL selector, HostUIEdgeInsets value) {
    propertyStore(self, true)[propertyKey(selector)] = [NSValue value:&value
                                                         withObjCType:@encode(HostUIEdgeInsets)];
}

id viewLayer(id self, SEL) {
    id layer = objc_getAssociatedObject(self, &gLayerKey);
    if (layer != nil)
        return layer;
    Class cls = objc_getClass("MosaicLegacy32CALayer");
    layer = cls != Nil ? [[cls alloc] init] : nil;
    if (layer != nil)
        objc_setAssociatedObject(self, &gLayerKey, layer, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return layer;
}
void layerSetDouble(id self, SEL selector, double value) {
    propertyStore(self, true)[propertyKey(selector)] = @(value);
}
double layerDouble(id self, SEL selector) {
    NSNumber* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    return value != nil ? value.doubleValue : 0.0;
}
void layerSetBool(id self, SEL selector, BOOL value) {
    propertyStore(self, true)[propertyKey(selector)] = @(value);
}
BOOL layerBool(id self, SEL selector) {
    NSNumber* value = [propertyStore(self, false) objectForKey:propertyKey(selector)];
    return value != nil && value.boolValue;
}
void layerSetPointer(id, SEL, void*) {
}
void* layerPointer(id, SEL) {
    return nullptr;
}

void registerLayerSupport() {
    Class layer = objc_getClass("MosaicLegacy32CALayer");
    if (layer == Nil) {
        layer = objc_allocateClassPair(NSObject.class, "MosaicLegacy32CALayer", 0);
        if (layer != Nil)
            objc_registerClassPair(layer);
    }
    if (layer != Nil) {
        bindPropertyKey("cornerRadius", "setCornerRadius:");
        bindPropertyKey("borderWidth", "setBorderWidth:");
        bindPropertyKey("contentsScale", "setContentsScale:");
        bindPropertyKey("masksToBounds", "setMasksToBounds:");
        addMethod(layer, "cornerRadius", reinterpret_cast<IMP>(layerDouble), "d@:");
        addMethod(layer, "setCornerRadius:", reinterpret_cast<IMP>(layerSetDouble), "v@:d");
        addMethod(layer, "borderWidth", reinterpret_cast<IMP>(layerDouble), "d@:");
        addMethod(layer, "setBorderWidth:", reinterpret_cast<IMP>(layerSetDouble), "v@:d");
        addMethod(layer, "contentsScale", reinterpret_cast<IMP>(layerDouble), "d@:");
        addMethod(layer, "setContentsScale:", reinterpret_cast<IMP>(layerSetDouble), "v@:d");
        addMethod(layer, "masksToBounds", reinterpret_cast<IMP>(layerBool), "B@:");
        addMethod(layer, "setMasksToBounds:", reinterpret_cast<IMP>(layerSetBool), "v@:B");
        addMethod(layer, "borderColor", reinterpret_cast<IMP>(layerPointer), "^v@:");
        addMethod(layer, "setBorderColor:", reinterpret_cast<IMP>(layerSetPointer), "v@:^v");
    }
    Class view = objc_getClass("UIView");
    if (view != Nil)
        addMethod(view, "layer", reinterpret_cast<IMP>(viewLayer), "@@:");
}

id buttonTitleLabel(id self, SEL) {
    SEL key = sel_registerName("titleLabel");
    id label = objectGet(self, key);
    if (label != nil)
        return label;
    Class cls = objc_getClass("UILabel");
    label = cls != Nil ? [[cls alloc] init] : nil;
    if (label != nil)
        objectSet(self, key, label);
    return label;
}
id buttonImageView(id self, SEL) {
    SEL key = sel_registerName("imageView");
    id view = objectGet(self, key);
    if (view != nil)
        return view;
    Class cls = structuralClass("UIImageView");
    view = cls != Nil ? [[cls alloc] init] : nil;
    if (view != nil)
        objectSet(self, key, view);
    return view;
}

void buttonSetTitle(id self, SEL, id title, NSInteger state) {
    if (state == 0)
        objectSet(self, sel_registerName("setCurrentTitle:"), title);
    id label = buttonTitleLabel(self, nullptr);
    if (label == nil)
        return;
    using SetTextFn = void (*)(id, SEL, id);
    reinterpret_cast<SetTextFn>(objc_msgSend)(label, sel_registerName("setText:"), title);
    using SuperviewFn = id (*)(id, SEL);
    if (reinterpret_cast<SuperviewFn>(objc_msgSend)(label, sel_registerName("superview")) == nil) {
        using AddSubviewFn = void (*)(id, SEL, id);
        reinterpret_cast<AddSubviewFn>(objc_msgSend)(self, sel_registerName("addSubview:"), label);
    }
}

id buttonCurrentTitle(id self, SEL) {
    return objectGet(self, sel_registerName("currentTitle"));
}

void buttonSizeToFit(id self, SEL) {
    NSString* title = (NSString*)buttonCurrentTitle(self, nullptr);
    const NSUInteger characters = [title isKindOfClass:NSString.class] ? title.length : 0U;
    const HostUIEdgeInsets insets = edgeInsetsGet(self, sel_registerName("contentEdgeInsets"));
    const double textWidth = characters == 0U ? 0.0 : std::max(18.0, characters * 8.5);
    const double width = std::max(1.0, textWidth + insets.left + insets.right);
    const double height = std::max(30.0, 20.0 + insets.top + insets.bottom);
    using FrameFn = CGRect (*)(id, SEL);
    using SetFrameFn = void (*)(id, SEL, CGRect);
    CGRect frame = reinterpret_cast<FrameFn>(objc_msgSend)(self, sel_registerName("frame"));
    frame.size = CGSizeMake(width, height);
    reinterpret_cast<SetFrameFn>(objc_msgSend)(self, sel_registerName("setFrame:"), frame);
    id label = buttonTitleLabel(self, nullptr);
    if (label != nil) {
        const CGRect labelFrame = CGRectMake(insets.left, insets.top, textWidth,
                                             std::max(1.0, height - insets.top - insets.bottom));
        reinterpret_cast<SetFrameFn>(objc_msgSend)(label, sel_registerName("setFrame:"), labelFrame);
    }
}

void registerControls() {
    Class control = registerClass("UIControl", "UIView");
    addBoolProperty(control, "isEnabled", "setEnabled:");
    addMethod(control,
              "addTarget:action:forControlEvents:", reinterpret_cast<IMP>(voidObjectTripleInteger),
              "v@:@:Q");
    addMethod(control, "removeTarget:action:forControlEvents:",
              reinterpret_cast<IMP>(voidObjectTripleInteger), "v@:@:Q");

    Class button = registerClass("UIButton", "UIControl");
    if (button != Nil) {
        Class meta = object_getClass(button);
        addMethod(meta, "buttonWithType:", reinterpret_cast<IMP>(classFactory), "@@:q");
        addMethod(button, "titleLabel", reinterpret_cast<IMP>(buttonTitleLabel), "@@:");
        addMethod(button, "imageView", reinterpret_cast<IMP>(buttonImageView), "@@:");
        addMethod(button, "setTitle:forState:", reinterpret_cast<IMP>(buttonSetTitle), "v@:@Q");
        addMethod(button, "currentTitle", reinterpret_cast<IMP>(buttonCurrentTitle), "@@:");
        addMethod(button, "sizeToFit", reinterpret_cast<IMP>(buttonSizeToFit), "v@:");
        addMethod(button, "setTitleColor:forState:", reinterpret_cast<IMP>(voidObjectInteger),
                  "v@:@Q");
        addMethod(button, "setImage:forState:", reinterpret_cast<IMP>(voidObjectInteger), "v@:@Q");
        addMethod(button, "setBackgroundImage:forState:", reinterpret_cast<IMP>(voidObjectInteger),
                  "v@:@Q");
        addBoolProperty(button, "isSelected", "setSelected:");
        addBoolProperty(button, "isHighlighted", "setHighlighted:");
        bindPropertyKey("contentEdgeInsets", "setContentEdgeInsets:");
        addMethod(button, "contentEdgeInsets", reinterpret_cast<IMP>(edgeInsetsGet),
                  "{UIEdgeInsets=dddd}@:");
        addMethod(button, "setContentEdgeInsets:", reinterpret_cast<IMP>(edgeInsetsSet),
                  "v@:{UIEdgeInsets=dddd}");
    }

    Class search = registerClass("UISearchBar", "UIView");
    addObjectProperty(search, "placeholder", "setPlaceholder:");
    addObjectProperty(search, "text", "setText:");
    addObjectProperty(search, "delegate", "setDelegate:", true);
    addObjectProperty(search, "tintColor", "setTintColor:");
    addObjectProperty(search, "backgroundImage", "setBackgroundImage:");
    addIntegerProperty(search, "barStyle", "setBarStyle:");
    addIntegerProperty(search, "autocapitalizationType", "setAutocapitalizationType:");
    addIntegerProperty(search, "autocorrectionType", "setAutocorrectionType:");
    addBoolProperty(search, "showsCancelButton", "setShowsCancelButton:");
    addMethod(search, "setShowsCancelButton:animated:", reinterpret_cast<IMP>(voidIntegerBool),
              "v@:BB");
    addMethod(search,
              "setSearchFieldBackgroundImage:forState:", reinterpret_cast<IMP>(voidObjectInteger),
              "v@:@Q");

    Class textField = registerClass("UITextField", "UIControl");
    addObjectProperty(textField, "text", "setText:");
    addObjectProperty(textField, "placeholder", "setPlaceholder:");
    addObjectProperty(textField, "delegate", "setDelegate:", true);
    addIntegerProperty(textField, "autocapitalizationType", "setAutocapitalizationType:");
    addIntegerProperty(textField, "autocorrectionType", "setAutocorrectionType:");
    addIntegerProperty(textField, "keyboardType", "setKeyboardType:");
    addIntegerProperty(textField, "returnKeyType", "setReturnKeyType:");
    addIntegerProperty(textField, "keyboardAppearance", "setKeyboardAppearance:");
    addIntegerProperty(textField, "borderStyle", "setBorderStyle:");
    addIntegerProperty(textField, "clearButtonMode", "setClearButtonMode:");
    addObjectProperty(textField, "leftView", "setLeftView:");
    addIntegerProperty(textField, "leftViewMode", "setLeftViewMode:");
    addObjectProperty(textField, "rightView", "setRightView:");
    addIntegerProperty(textField, "rightViewMode", "setRightViewMode:");
    addIntegerProperty(textField, "textAlignment", "setTextAlignment:");
    addObjectProperty(textField, "font", "setFont:");
    addObjectProperty(textField, "textColor", "setTextColor:");
    addBoolProperty(textField, "isSecureTextEntry", "setSecureTextEntry:");

    Class textView = registerClass("UITextView", "UIScrollView");
    addObjectProperty(textView, "text", "setText:");
    addObjectProperty(textView, "delegate", "setDelegate:", true);
    addObjectProperty(textView, "font", "setFont:");
    addObjectProperty(textView, "textColor", "setTextColor:");
    addIntegerProperty(textView, "textAlignment", "setTextAlignment:");
    addIntegerProperty(textView, "keyboardAppearance", "setKeyboardAppearance:");
    addIntegerProperty(textView, "keyboardType", "setKeyboardType:");
    addIntegerProperty(textView, "returnKeyType", "setReturnKeyType:");

    Class sw = registerClass("UISwitch", "UIControl");
    addBoolProperty(sw, "isOn", "setOn:");
    addMethod(sw, "setOn:animated:", reinterpret_cast<IMP>(voidIntegerBool), "v@:BB");

    Class segmented = registerClass("UISegmentedControl", "UIControl");
    addIntegerProperty(segmented, "selectedSegmentIndex", "setSelectedSegmentIndex:");

    Class progress = registerClass("UIProgressView", "UIView");
    addDoubleProperty(progress, "progress", "setProgress:");
}

void registerTableFamily() {
    Class indexPath = registerClass("NSIndexPath", "NSObject");
    addIntegerProperty(indexPath, "row", "setRow:");
    addIntegerProperty(indexPath, "section", "setSection:");

    Class table = registerClass("UITableView", "UIScrollView");
    addMethod(table, "initWithFrame:style:", reinterpret_cast<IMP>(initWithFrameAndStyle),
              "@@:{CGRect={CGPoint=dd}{CGSize=dd}}q");
    addObjectProperty(table, "dataSource", "setDataSource:", true);
    addObjectProperty(table, "delegate", "setDelegate:", true);
    addObjectProperty(table, "tableHeaderView", "setTableHeaderView:");
    addObjectProperty(table, "tableFooterView", "setTableFooterView:");
    addObjectProperty(table, "backgroundView", "setBackgroundView:");
    addObjectProperty(table, "separatorColor", "setSeparatorColor:");
    addDoubleProperty(table, "rowHeight", "setRowHeight:");
    addIntegerProperty(table, "separatorStyle", "setSeparatorStyle:");
    addBoolProperty(table, "isDragging", "setDragging:");
    addBoolProperty(table, "isDecelerating", "setDecelerating:");
    addMethod(table, "reloadData", reinterpret_cast<IMP>(tableReload), "v@:");
    addMethod(table, "dequeueReusableCellWithIdentifier:", reinterpret_cast<IMP>(tableDequeue),
              "@@:@");
    addMethod(table, "cellForRowAtIndexPath:", reinterpret_cast<IMP>(tableCellAt), "@@:@");
    addMethod(table, "visibleCells", reinterpret_cast<IMP>(emptyArray), "@@:");
    addMethod(table, "indexPathsForVisibleRows", reinterpret_cast<IMP>(emptyArray), "@@:");
    addMethod(table, "indexPathForCell:", reinterpret_cast<IMP>(tableCellAt), "@@:@");
    addMethod(table, "deselectRowAtIndexPath:animated:", reinterpret_cast<IMP>(voidObjectBool),
              "v@:@B");
    addMethod(table, "scrollToRowAtIndexPath:atScrollPosition:animated:",
              reinterpret_cast<IMP>(voidObjectIntegerBool), "v@:@qB");
    addMethod(table,
              "reloadRowsAtIndexPaths:withRowAnimation:", reinterpret_cast<IMP>(voidObjectInteger),
              "v@:@q");
    addMethod(table, "reloadSections:withRowAnimation:", reinterpret_cast<IMP>(voidObjectInteger),
              "v@:@q");

    Class cell = registerClass("UITableViewCell", "UIView");
    addMethod(cell, "initWithStyle:reuseIdentifier:", reinterpret_cast<IMP>(initWithStyleReuse),
              "@@:q@");
    addMethod(cell, "contentView", reinterpret_cast<IMP>(cellContentView), "@@:");
    addMethod(cell, "textLabel", reinterpret_cast<IMP>(cellTextLabel), "@@:");
    addIntegerProperty(cell, "accessoryType", "setAccessoryType:");
    addIntegerProperty(cell, "selectionStyle", "setSelectionStyle:");
    addMethod(cell, "prepareForReuse", reinterpret_cast<IMP>(voidNoArgs), "v@:");

    registerClass("UITableViewHeaderFooterView", "UIView");
    Class controller = registerClass("UITableViewController", "UIViewController");
    addObjectProperty(controller, "tableView", "setTableView:");
}

void registerVisualFamily() {
    Class imageView = registerClass("UIImageView", "UIView");
    addMethod(imageView, "initWithImage:", reinterpret_cast<IMP>(imageViewInitWithImage), "@@:@");
    addMethod(imageView, "initWithImage:highlightedImage:",
              reinterpret_cast<IMP>(imageViewInitWithImages), "@@:@@");
    bindPropertyKey("image", "setImage:");
    addMethod(imageView, "image", reinterpret_cast<IMP>(objectGet), "@@:");
    addMethod(imageView, "setImage:", reinterpret_cast<IMP>(imageViewSetImage), "v@:@");
    addObjectProperty(imageView, "highlightedImage", "setHighlightedImage:");
    addIntegerProperty(imageView, "contentMode", "setContentMode:");

    Class toolbar = registerClass("UIToolbar", "UIView");
    addObjectProperty(toolbar, "items", "setItems:");
    addObjectProperty(toolbar, "tintColor", "setTintColor:");
    addIntegerProperty(toolbar, "barStyle", "setBarStyle:");
    addMethod(toolbar, "setBackgroundImage:forToolbarPosition:barMetrics:",
              reinterpret_cast<IMP>(voidObjectIntegerInteger), "v@:@qq");

    Class picker = registerClass("UIPickerView", "UIView");
    addObjectProperty(picker, "delegate", "setDelegate:", true);
    addObjectProperty(picker, "dataSource", "setDataSource:", true);
    addMethod(picker, "reloadAllComponents", reinterpret_cast<IMP>(voidNoArgs), "v@:");

    registerClass("UIPanGestureRecognizer", "UIGestureRecognizer");
    registerClass("UIImagePickerController", "UIViewController");
    registerClass("UIWebView", "UIView");
}

id pasteboardSingleton(Class cls, SEL) {
    static id pasteboard = nil;
    if (pasteboard == nil)
        pasteboard = [[cls alloc] init];
    return pasteboard;
}
void registerUtilityFamily() {
    Class pasteboard = registerClass("UIPasteboard", "NSObject");
    if (pasteboard != Nil) {
        addMethod(object_getClass(pasteboard), "generalPasteboard",
                  reinterpret_cast<IMP>(pasteboardSingleton), "@@:");
        addObjectProperty(pasteboard, "string", "setString:");
    }
    registerClass("UIAlertView", "NSObject");
    registerClass("UIActionSheet", "NSObject");
}

void initializeStructuralCompat() {
    registerLayerSupport();
    registerControls();
    registerTableFamily();
    registerVisualFamily();
    registerUtilityFamily();
}

#endif
} // namespace

uintptr_t createAppleUIKit32TableIndexPath(uint32_t row, uint32_t section) {
#if TARGET_OS_OSX
    registerAppleUIKit32StructuralCompat();
    Class cls = resolveAppleUIKit32StructuralClass("NSIndexPath");
    if (cls == Nil)
        return 0;
    id object = [[cls alloc] init];
    if (object == nil)
        return 0;
    integerSet(object, sel_registerName("setRow:"), static_cast<NSInteger>(row));
    integerSet(object, sel_registerName("setSection:"), static_cast<NSInteger>(section));
    return reinterpret_cast<uintptr_t>((__bridge void*)object);
#else
    (void)row;
    (void)section;
    return 0;
#endif
}

bool attachAppleUIKit32TableCell(uintptr_t tableHostObject, uintptr_t cellHostObject,
                                 uint32_t row, uint32_t section) {
    (void)section;
#if TARGET_OS_OSX
    if (tableHostObject == 0 || cellHostObject == 0)
        return false;
    id table = (__bridge id)reinterpret_cast<void*>(tableHostObject);
    id cell = (__bridge id)reinterpret_cast<void*>(cellHostObject);
    auto* store = propertyStore(table, true);
    NSMutableArray* cells = [store objectForKey:@"__mosaicVisibleCells"];
    if (![cells isKindOfClass:NSMutableArray.class]) {
        cells = [NSMutableArray array];
        store[@"__mosaicVisibleCells"] = cells;
    }
    while (cells.count <= row)
        [cells addObject:[NSNull null]];
    cells[row] = cell;

    using RectFn = CGRect (*)(id, SEL);
    using SetRectFn = void (*)(id, SEL, CGRect);
    using AddFn = void (*)(id, SEL, id);
    const CGRect bounds = reinterpret_cast<RectFn>(objc_msgSend)(table, sel_registerName("bounds"));
    double height = doubleGet(table, sel_registerName("rowHeight"));
    if (!(height > 0.0) || !std::isfinite(height))
        height = 44.0;
    const CGRect frame = CGRectMake(0.0, static_cast<double>(row) * height,
                                    std::max(0.0, bounds.size.width), height);
    reinterpret_cast<SetRectFn>(objc_msgSend)(cell, sel_registerName("setFrame:"), frame);
    reinterpret_cast<AddFn>(objc_msgSend)(table, sel_registerName("addSubview:"), cell);
    return true;
#else
    (void)tableHostObject;
    (void)cellHostObject;
    (void)row;
    (void)section;
    return false;
#endif
}

void registerAppleUIKit32StructuralCompat() {
#if TARGET_OS_OSX
    std::call_once(gStructuralOnce, initializeStructuralCompat);
#endif
}

Class resolveAppleUIKit32StructuralClass(std::string_view guestClassName) {
#if TARGET_OS_OSX
    registerAppleUIKit32StructuralCompat();
    return structuralClass(guestClassName);
#else
    (void)guestClassName;
    return Nil;
#endif
}
Class resolveAppleUIKit32StructuralMetaClass(std::string_view guestClassName) {
#if TARGET_OS_OSX
    Class cls = resolveAppleUIKit32StructuralClass(guestClassName);
    return cls != Nil ? object_getClass(cls) : Nil;
#else
    (void)guestClassName;
    return Nil;
#endif
}

} // namespace mosaic::legacy32::detail
