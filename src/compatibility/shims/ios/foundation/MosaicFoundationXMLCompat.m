/*
 * Mosaic — Foundation XML DOM compatibility for iOS guests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * macOS still exposes the NSXMLNode/NSXMLElement/NSXMLDocument DOM API used by
 * developer tools such as Xcode. iOS exposes NSXMLParser but not those DOM
 * classes. This facade rebuilds the supported DOM semantics on NSXMLParser.
 */

#import <Foundation/Foundation.h>

@class NSXMLElement;
@class NSXMLDocument;
@class NSXMLNamedNode;

@interface NSXMLNode : NSObject <NSCopying> {
@protected
    NSUInteger _mosaicKind;
    NSString* _mosaicName;
    id _mosaicObjectValue;
    __weak NSXMLNode* _mosaicParent;
    NSMutableArray<NSXMLNode*>* _mosaicChildren;
    NSString* _mosaicURI;
}
+ (instancetype)document;
+ (instancetype)documentWithRootElement:(NSXMLElement*)element;
+ (instancetype)elementWithName:(NSString*)name;
+ (instancetype)elementWithName:(NSString*)name stringValue:(NSString*)stringValue;
+ (instancetype)elementWithName:(NSString*)name URI:(NSString*)URI;
+ (instancetype)attributeWithName:(NSString*)name stringValue:(NSString*)stringValue;
+ (instancetype)attributeWithName:(NSString*)name URI:(NSString*)URI stringValue:(NSString*)stringValue;
+ (instancetype)elementWithName:(NSString*)name children:(NSArray*)children attributes:(NSArray*)attributes;
+ (instancetype)namespaceWithName:(NSString*)name stringValue:(NSString*)stringValue;
+ (instancetype)processingInstructionWithName:(NSString*)name stringValue:(NSString*)stringValue;
+ (instancetype)textWithStringValue:(NSString*)stringValue;
+ (instancetype)commentWithStringValue:(NSString*)stringValue;
- (instancetype)initWithKind:(NSUInteger)kind;
- (instancetype)initWithKind:(NSUInteger)kind options:(NSUInteger)options;
- (NSUInteger)kind;
- (NSString*)name;
- (void)setName:(NSString*)name;
- (NSString*)localName;
- (NSString*)URI;
- (void)setURI:(NSString*)URI;
- (NSString*)prefix;
- (id)objectValue;
- (void)setObjectValue:(id)value;
- (NSString*)stringValue;
- (void)setStringValue:(NSString*)value;
- (void)setStringValue:(NSString*)value resolvingEntities:(BOOL)resolve;
- (NSXMLNode*)parent;
- (NSUInteger)level;
- (NSXMLDocument*)rootDocument;
- (NSXMLNode*)previousSibling;
- (NSXMLNode*)nextSibling;
- (NSUInteger)index;
- (NSArray*)children;
- (NSUInteger)childCount;
- (NSXMLNode*)childAtIndex:(NSUInteger)index;
- (void)detach;
- (NSString*)XMLString;
- (NSString*)XMLStringWithOptions:(NSUInteger)options;
- (NSString*)canonicalXMLStringPreservingComments:(BOOL)comments;
+ (NSString*)localNameForName:(NSString*)name;
+ (NSString*)prefixForName:(NSString*)name;
- (NSData*)XMLData;
@end

@interface NSXMLNamedNode : NSXMLNode
@end

@interface NSXMLElement : NSXMLNode {
@protected
    NSMutableArray<NSXMLNode*>* _mosaicAttributes;
    NSMutableArray<NSXMLNode*>* _mosaicNamespaces;
}
- (instancetype)initWithName:(NSString*)name;
- (instancetype)initWithName:(NSString*)name stringValue:(NSString*)stringValue;
- (instancetype)initWithName:(NSString*)name URI:(NSString*)URI;
- (instancetype)initWithLocalName:(NSString*)name URI:(NSString*)URI;
- (instancetype)initWithXMLString:(NSString*)string error:(NSError**)error;
- (NSArray*)attributes;
- (void)setAttributes:(NSArray*)attributes;
- (void)setAttributesAsDictionary:(NSDictionary*)attributes;
- (void)setAttributesWithDictionary:(NSDictionary*)attributes;
- (void)addAttribute:(NSXMLNode*)attribute;
- (void)removeAttributeForName:(NSString*)name;
- (NSXMLNode*)attributeForName:(NSString*)name;
- (NSXMLNode*)attributeForLocalName:(NSString*)localName URI:(NSString*)URI;
- (NSArray*)elementsForName:(NSString*)name;
- (NSArray*)elementsForLocalName:(NSString*)localName URI:(NSString*)URI;
- (void)addChild:(NSXMLNode*)child;
- (void)insertChild:(NSXMLNode*)child atIndex:(NSUInteger)index;
- (void)insertChildren:(NSArray*)children atIndex:(NSUInteger)index;
- (void)setChildren:(NSArray*)children;
- (void)removeChildAtIndex:(NSUInteger)index;
- (void)replaceChildAtIndex:(NSUInteger)index withNode:(NSXMLNode*)node;
- (NSArray*)namespaces;
- (void)setNamespaces:(NSArray*)namespaces;
- (void)addNamespace:(NSXMLNode*)namespaceNode;
- (void)removeNamespaceForPrefix:(NSString*)prefix;
- (NSXMLNode*)namespaceForPrefix:(NSString*)prefix;
- (NSXMLNode*)resolveNamespaceForName:(NSString*)name;
- (NSString*)resolvePrefixForNamespaceURI:(NSString*)URI;
- (void)normalizeAdjacentTextNodesPreservingCDATA:(BOOL)preserve;
@end

@interface NSXMLDocument : NSXMLNode {
@private
    BOOL _mosaicHadXMLDeclaration;
    NSString* _mosaicCharacterEncoding;
    NSString* _mosaicVersion;
    BOOL _mosaicStandalone;
}
- (instancetype)initWithRootElement:(NSXMLElement*)element;
- (instancetype)initWithXMLString:(NSString*)string options:(NSUInteger)options error:(NSError**)error;
- (instancetype)initWithData:(NSData*)data options:(NSUInteger)options error:(NSError**)error;
- (instancetype)initWithContentsOfURL:(NSURL*)URL options:(NSUInteger)options error:(NSError**)error;
- (NSString*)characterEncoding;
- (void)setCharacterEncoding:(NSString*)encoding;
- (NSString*)version;
- (void)setVersion:(NSString*)version;
- (BOOL)isStandalone;
- (void)setStandalone:(BOOL)standalone;
- (NSXMLElement*)rootElement;
- (void)setRootElement:(NSXMLElement*)element;
- (void)addChild:(NSXMLNode*)child;
- (void)insertChild:(NSXMLNode*)child atIndex:(NSUInteger)index;
- (void)insertChildren:(NSArray*)children atIndex:(NSUInteger)index;
- (void)setChildren:(NSArray*)children;
- (void)removeChildAtIndex:(NSUInteger)index;
- (void)replaceChildAtIndex:(NSUInteger)index withNode:(NSXMLNode*)node;
- (NSData*)XMLDataWithOptions:(NSUInteger)options;
@end

@interface NSXMLNode (MosaicInternal)
- (void)mosaic_setParent:(NSXMLNode*)parent;
- (void)mosaic_setURI:(NSString*)URI;
- (void)mosaic_detachNode:(NSXMLNode*)node;
- (NSString*)mosaic_serializedXMLWithOptions:(NSUInteger)options;
@end

static NSString* MosaicXMLEscapeText(NSString* value) {
    if (value.length == 0) return value ?: @"";
    NSMutableString* result = [value mutableCopy];
    [result replaceOccurrencesOfString:@"&" withString:@"&amp;" options:0 range:NSMakeRange(0, result.length)];
    [result replaceOccurrencesOfString:@"<" withString:@"&lt;" options:0 range:NSMakeRange(0, result.length)];
    [result replaceOccurrencesOfString:@">" withString:@"&gt;" options:0 range:NSMakeRange(0, result.length)];
    return result;
}

static NSString* MosaicXMLEscapeAttribute(NSString* value) {
    NSMutableString* result = [MosaicXMLEscapeText(value ?: @"") mutableCopy];
    [result replaceOccurrencesOfString:@"\"" withString:@"&quot;" options:0 range:NSMakeRange(0, result.length)];
    return result;
}

@implementation NSXMLNode

+ (instancetype)document { return [[NSXMLDocument alloc] initWithKind:1]; }
+ (instancetype)documentWithRootElement:(NSXMLElement*)element {
    return [[NSXMLDocument alloc] initWithRootElement:element];
}
+ (instancetype)elementWithName:(NSString*)name { return [[NSXMLElement alloc] initWithName:name]; }
+ (instancetype)elementWithName:(NSString*)name stringValue:(NSString*)value {
    return [[NSXMLElement alloc] initWithName:name stringValue:value];
}
+ (instancetype)elementWithName:(NSString*)name URI:(NSString*)URI {
    return [[NSXMLElement alloc] initWithName:name URI:URI];
}
+ (instancetype)attributeWithName:(NSString*)name stringValue:(NSString*)value {
    NSXMLNamedNode* node = [[NSXMLNamedNode alloc] initWithKind:3];
    [node setName:name];
    [node setStringValue:value];
    return node;
}
+ (instancetype)attributeWithName:(NSString*)name URI:(NSString*)URI stringValue:(NSString*)value {
    NSXMLNamedNode* node = (NSXMLNamedNode*)[self attributeWithName:name stringValue:value];
    [node mosaic_setURI:URI];
    return node;
}
+ (instancetype)elementWithName:(NSString*)name children:(NSArray*)children attributes:(NSArray*)attributes {
    NSXMLElement* element = [[NSXMLElement alloc] initWithName:name];
    [element setChildren:children];
    [element setAttributes:attributes];
    return element;
}
+ (instancetype)namespaceWithName:(NSString*)name stringValue:(NSString*)value {
    NSXMLNamedNode* node = [[NSXMLNamedNode alloc] initWithKind:4];
    [node setName:name];
    [node setStringValue:value];
    return node;
}
+ (instancetype)processingInstructionWithName:(NSString*)name stringValue:(NSString*)value {
    NSXMLNamedNode* node = [[NSXMLNamedNode alloc] initWithKind:5];
    [node setName:name];
    [node setStringValue:value];
    return node;
}
+ (NSString*)localNameForName:(NSString*)name {
    NSRange colon = [name rangeOfString:@":"];
    return colon.location == NSNotFound ? name : [name substringFromIndex:NSMaxRange(colon)];
}
+ (NSString*)prefixForName:(NSString*)name {
    NSRange colon = [name rangeOfString:@":"];
    return colon.location == NSNotFound ? nil : [name substringToIndex:colon.location];
}
+ (instancetype)textWithStringValue:(NSString*)value {
    NSXMLNode* node = [[NSXMLNode alloc] initWithKind:7];
    [node setStringValue:value];
    return node;
}
+ (instancetype)commentWithStringValue:(NSString*)value {
    NSXMLNode* node = [[NSXMLNode alloc] initWithKind:6];
    [node setStringValue:value];
    return node;
}

- (instancetype)init { return [self initWithKind:0]; }
- (instancetype)initWithKind:(NSUInteger)kind { return [self initWithKind:kind options:0]; }
- (instancetype)initWithKind:(NSUInteger)kind options:(NSUInteger)options {
    (void)options;
    self = [super init];
    if (self) {
        _mosaicKind = kind;
        _mosaicChildren = [NSMutableArray array];
    }
    return self;
}
- (NSUInteger)kind { return _mosaicKind; }
- (NSString*)name { return _mosaicName; }
- (void)setName:(NSString*)name { _mosaicName = [name copy]; }
- (NSString*)URI { return _mosaicURI; }
- (void)setURI:(NSString*)URI { _mosaicURI = [URI copy]; }
- (NSString*)prefix {
    NSRange colon = [_mosaicName rangeOfString:@":"];
    return colon.location == NSNotFound ? nil : [_mosaicName substringToIndex:colon.location];
}
- (NSString*)localName {
    NSRange colon = [_mosaicName rangeOfString:@":"];
    return colon.location == NSNotFound ? _mosaicName : [_mosaicName substringFromIndex:NSMaxRange(colon)];
}
- (id)objectValue { return [self stringValue]; }
- (void)setObjectValue:(id)value {
    if ([value isKindOfClass:NSString.class] || value == nil) [self setStringValue:value];
    else _mosaicObjectValue = value;
}
- (NSString*)stringValue {
    if (_mosaicKind == 1 || _mosaicKind == 2) {
        NSMutableString* result = [NSMutableString string];
        for (NSXMLNode* child in _mosaicChildren) {
            NSString* value = child.stringValue;
            if (value != nil) [result appendString:value];
        }
        return result;
    }
    if ([_mosaicObjectValue isKindOfClass:NSString.class]) return _mosaicObjectValue;
    return [_mosaicObjectValue description];
}
- (void)setStringValue:(NSString*)value {
    if (_mosaicKind == 1) {
        [[(NSXMLDocument*)self rootElement] setStringValue:value];
        return;
    }
    if (_mosaicKind == 2) {
        for (NSXMLNode* child in [_mosaicChildren copy]) [child mosaic_setParent:nil];
        [_mosaicChildren removeAllObjects];
        if (value.length > 0) {
            NSXMLNode* text = [NSXMLNode textWithStringValue:value];
            [text mosaic_setParent:self];
            [_mosaicChildren addObject:text];
        }
        return;
    }
    _mosaicObjectValue = [value copy];
}
- (void)setStringValue:(NSString*)value resolvingEntities:(BOOL)resolve {
    // NSXMLParser has already resolved XML predefined entities for parsed nodes.
    // For programmatic values, Foundation treats this setter as content-setting;
    // serialization performs the required escaping regardless of this flag.
    (void)resolve;
    [self setStringValue:value];
}
- (NSXMLNode*)parent { return _mosaicParent; }
- (NSUInteger)level {
    NSUInteger result = 0;
    for (NSXMLNode* node = _mosaicParent; node != nil; node = node.parent) ++result;
    return result;
}
- (NSXMLDocument*)rootDocument {
    NSXMLNode* node = self;
    while (node.parent != nil) node = node.parent;
    return node.kind == 1 ? (NSXMLDocument*)node : nil;
}
- (NSXMLNode*)previousSibling {
    NSXMLNode* parent = _mosaicParent;
    if (parent == nil) return nil;
    NSArray* siblings = parent.children;
    NSUInteger i = [siblings indexOfObjectIdenticalTo:self];
    return (i != NSNotFound && i > 0) ? siblings[i - 1] : nil;
}
- (NSXMLNode*)nextSibling {
    NSXMLNode* parent = _mosaicParent;
    if (parent == nil) return nil;
    NSArray* siblings = parent.children;
    NSUInteger i = [siblings indexOfObjectIdenticalTo:self];
    return (i != NSNotFound && i + 1 < siblings.count) ? siblings[i + 1] : nil;
}
- (void)mosaic_setParent:(NSXMLNode*)parent { _mosaicParent = parent; }
- (void)mosaic_setURI:(NSString*)URI { _mosaicURI = [URI copy]; }
- (NSUInteger)index {
    NSXMLNode* parent = _mosaicParent;
    if (parent == nil) return 0;
    if ([parent isKindOfClass:NSXMLElement.class]) {
        NSUInteger idx = [[(NSXMLElement*)parent attributes] indexOfObjectIdenticalTo:self];
        if (idx != NSNotFound) return idx;
    }
    NSUInteger idx = [[parent children] indexOfObjectIdenticalTo:self];
    return idx == NSNotFound ? 0 : idx;
}
- (NSArray*)children { return [_mosaicChildren copy]; }
- (NSUInteger)childCount { return _mosaicChildren.count; }
- (NSXMLNode*)childAtIndex:(NSUInteger)index { return index < _mosaicChildren.count ? _mosaicChildren[index] : nil; }
- (void)detach { [_mosaicParent mosaic_detachNode:self]; }
- (void)mosaic_detachNode:(NSXMLNode*)node { (void)node; }
- (NSString*)XMLString { return [self XMLStringWithOptions:0]; }
- (NSString*)XMLStringWithOptions:(NSUInteger)options { return [self mosaic_serializedXMLWithOptions:options]; }
- (NSString*)canonicalXMLStringPreservingComments:(BOOL)comments {
    if (comments || _mosaicKind != 6) return [self XMLString];
    return @"";
}
- (NSData*)XMLData { return [[self XMLString] dataUsingEncoding:NSUTF8StringEncoding]; }
- (NSString*)description { return [self XMLString]; }

- (NSString*)mosaic_serializedXMLWithOptions:(NSUInteger)options {
    (void)options;
    switch (_mosaicKind) {
        case 3:
            return [NSString stringWithFormat:@"%@=\"%@\"", _mosaicName ?: @"", MosaicXMLEscapeAttribute(self.stringValue)];
        case 4: {
            NSString* label = _mosaicName.length ? [NSString stringWithFormat:@"xmlns:%@", _mosaicName] : @"xmlns";
            return [NSString stringWithFormat:@"%@=\"%@\"", label, MosaicXMLEscapeAttribute(self.stringValue)];
        }
        case 5:
            return [NSString stringWithFormat:@"<?%@%@%@?>", _mosaicName ?: @"", self.stringValue.length ? @" " : @"", self.stringValue ?: @""];
        case 6:
            return [NSString stringWithFormat:@"<!--%@-->", self.stringValue ?: @""];
        case 7:
            return (options & (1UL << 5)) ? (self.stringValue ?: @"") : MosaicXMLEscapeText(self.stringValue ?: @"");
        default:
            return MosaicXMLEscapeText(self.stringValue ?: @"");
    }
}

- (id)copyWithZone:(NSZone*)zone {
    (void)zone;
    NSXMLNode* copy = [[[self class] alloc] initWithKind:_mosaicKind];
    copy->_mosaicName = [_mosaicName copy];
    copy->_mosaicURI = [_mosaicURI copy];
    copy->_mosaicObjectValue = [_mosaicObjectValue copy];
    return copy;
}
@end

@implementation NSXMLNamedNode
@end

@implementation NSXMLElement

- (instancetype)init { return [self initWithName:nil]; }
- (instancetype)initWithKind:(NSUInteger)kind options:(NSUInteger)options {
    self = [super initWithKind:(kind == 0 ? 2 : kind) options:options];
    if (self) {
        _mosaicAttributes = [NSMutableArray array];
        _mosaicNamespaces = [NSMutableArray array];
    }
    return self;
}
- (instancetype)initWithName:(NSString*)name {
    self = [self initWithKind:2 options:0];
    if (self) _mosaicName = [name copy];
    return self;
}
- (instancetype)initWithName:(NSString*)name stringValue:(NSString*)value {
    self = [self initWithName:name];
    if (self) [self setStringValue:value];
    return self;
}
- (instancetype)initWithName:(NSString*)name URI:(NSString*)URI {
    self = [self initWithName:name];
    if (self) _mosaicURI = [URI copy];
    return self;
}
- (instancetype)initWithLocalName:(NSString*)name URI:(NSString*)URI { return [self initWithName:name URI:URI]; }
- (instancetype)initWithXMLString:(NSString*)string error:(NSError**)error {
    NSError* parseError = nil;
    NSXMLDocument* document = [[NSXMLDocument alloc] initWithXMLString:string options:0 error:&parseError];
    NSXMLElement* root = document.rootElement;
    if (root == nil) { if (error) *error = parseError; return nil; }
    self = [self initWithName:root.name URI:root.URI];
    if (self) { [self setAttributes:root.attributes]; [self setChildren:root.children]; }
    if (error) *error = parseError;
    return self;
}

- (NSArray*)attributes { return [_mosaicAttributes copy]; }
- (void)setAttributes:(NSArray*)attributes {
    for (NSXMLNode* old in [_mosaicAttributes copy]) [old mosaic_setParent:nil];
    [_mosaicAttributes removeAllObjects];
    for (NSXMLNode* node in attributes) [self addAttribute:node];
}
- (void)setAttributesAsDictionary:(NSDictionary*)attributes {
    [_mosaicAttributes removeAllObjects];
    [attributes enumerateKeysAndObjectsUsingBlock:^(id key, id obj, BOOL* stop) {
        (void)stop;
        [self addAttribute:[NSXMLNode attributeWithName:[key description] stringValue:[obj description]]];
    }];
}
- (void)setAttributesWithDictionary:(NSDictionary*)attributes { [self setAttributesAsDictionary:attributes]; }
- (void)addAttribute:(NSXMLNode*)attribute {
    if (attribute == nil) return;
    [attribute detach];
    [self removeAttributeForName:attribute.name];
    [attribute mosaic_setParent:self];
    [_mosaicAttributes addObject:attribute];
}
- (void)removeAttributeForName:(NSString*)name {
    NSXMLNode* node = [self attributeForName:name];
    if (node != nil) { [node mosaic_setParent:nil]; [_mosaicAttributes removeObjectIdenticalTo:node]; }
}
- (NSXMLNode*)attributeForName:(NSString*)name {
    for (NSXMLNode* node in _mosaicAttributes) if ([node.name isEqualToString:name]) return node;
    return nil;
}
- (NSXMLNode*)attributeForLocalName:(NSString*)localName URI:(NSString*)URI {
    for (NSXMLNode* node in _mosaicAttributes) {
        BOOL nameMatches = [node.localName isEqualToString:localName];
        BOOL uriMatches = (URI == nil && node.URI == nil) || [node.URI isEqualToString:URI];
        if (nameMatches && uriMatches) return node;
    }
    return nil;
}
- (NSArray*)elementsForName:(NSString*)name {
    NSMutableArray* result = [NSMutableArray array];
    for (NSXMLNode* node in _mosaicChildren) {
        if (node.kind == 2 && [node.name isEqualToString:name]) [result addObject:node];
    }
    return result;
}
- (NSArray*)elementsForLocalName:(NSString*)localName URI:(NSString*)URI {
    NSMutableArray* result = [NSMutableArray array];
    for (NSXMLNode* node in _mosaicChildren) {
        BOOL uriMatches = (URI == nil && node.URI == nil) || [node.URI isEqualToString:URI];
        if (node.kind == 2 && [node.localName isEqualToString:localName] && uriMatches) [result addObject:node];
    }
    return result;
}
- (void)addChild:(NSXMLNode*)child { [self insertChild:child atIndex:_mosaicChildren.count]; }
- (void)insertChild:(NSXMLNode*)child atIndex:(NSUInteger)index {
    if (child == nil) return;
    [child detach];
    [child mosaic_setParent:self];
    [_mosaicChildren insertObject:child atIndex:MIN(index, _mosaicChildren.count)];
}
- (void)insertChildren:(NSArray*)children atIndex:(NSUInteger)index {
    NSUInteger cursor = MIN(index, _mosaicChildren.count);
    for (NSXMLNode* child in children) [self insertChild:child atIndex:cursor++];
}
- (void)setChildren:(NSArray*)children {
    for (NSXMLNode* old in [_mosaicChildren copy]) [old mosaic_setParent:nil];
    [_mosaicChildren removeAllObjects];
    [self insertChildren:children ?: @[] atIndex:0];
}
- (void)removeChildAtIndex:(NSUInteger)index {
    if (index >= _mosaicChildren.count) return;
    NSXMLNode* child = _mosaicChildren[index]; [child mosaic_setParent:nil]; [_mosaicChildren removeObjectAtIndex:index];
}
- (void)replaceChildAtIndex:(NSUInteger)index withNode:(NSXMLNode*)node {
    if (index >= _mosaicChildren.count || node == nil) return;
    [node detach]; NSXMLNode* old = _mosaicChildren[index]; [old mosaic_setParent:nil];
    [node mosaic_setParent:self]; _mosaicChildren[index] = node;
}
- (NSArray*)namespaces { return [_mosaicNamespaces copy]; }
- (void)setNamespaces:(NSArray*)namespaces {
    [_mosaicNamespaces removeAllObjects];
    for (NSXMLNode* node in namespaces) [self addNamespace:node];
}
- (void)addNamespace:(NSXMLNode*)node {
    if (node == nil) return; [node detach]; [node mosaic_setParent:self]; [_mosaicNamespaces addObject:node];
}
- (void)removeNamespaceForPrefix:(NSString*)prefix {
    NSXMLNode* node = [self namespaceForPrefix:prefix];
    if (node != nil) { [node mosaic_setParent:nil]; [_mosaicNamespaces removeObjectIdenticalTo:node]; }
}
- (NSXMLNode*)namespaceForPrefix:(NSString*)prefix {
    for (NSXMLNode* node in _mosaicNamespaces) if ([node.name isEqualToString:prefix]) return node;
    return nil;
}
- (NSXMLNode*)resolveNamespaceForName:(NSString*)name {
    NSString* prefix = [NSXMLNode prefixForName:name] ?: @"";
    for (NSXMLElement* element = self; element != nil; element = [element.parent isKindOfClass:NSXMLElement.class] ? (NSXMLElement*)element.parent : nil) {
        NSXMLNode* node = [element namespaceForPrefix:prefix];
        if (node != nil) return node;
    }
    return nil;
}
- (NSString*)resolvePrefixForNamespaceURI:(NSString*)URI {
    for (NSXMLElement* element = self; element != nil; element = [element.parent isKindOfClass:NSXMLElement.class] ? (NSXMLElement*)element.parent : nil) {
        for (NSXMLNode* node in element.namespaces) if ([node.stringValue isEqualToString:URI]) return node.name ?: @"";
    }
    return nil;
}
- (void)normalizeAdjacentTextNodesPreservingCDATA:(BOOL)preserve {
    (void)preserve;
    NSMutableArray* normalized = [NSMutableArray array];
    for (NSXMLNode* child in _mosaicChildren) {
        NSXMLNode* last = normalized.lastObject;
        if (child.kind == 7 && last.kind == 7) [last setStringValue:[(last.stringValue ?: @"") stringByAppendingString:child.stringValue ?: @""]];
        else if (child.kind != 7 || child.stringValue.length > 0) [normalized addObject:child];
        if ([child isKindOfClass:NSXMLElement.class]) [(NSXMLElement*)child normalizeAdjacentTextNodesPreservingCDATA:preserve];
    }
    [self setChildren:normalized];
}
- (void)mosaic_detachNode:(NSXMLNode*)node {
    NSUInteger idx = [_mosaicChildren indexOfObjectIdenticalTo:node];
    if (idx != NSNotFound) { [node mosaic_setParent:nil]; [_mosaicChildren removeObjectAtIndex:idx]; return; }
    idx = [_mosaicAttributes indexOfObjectIdenticalTo:node];
    if (idx != NSNotFound) { [node mosaic_setParent:nil]; [_mosaicAttributes removeObjectAtIndex:idx]; return; }
    idx = [_mosaicNamespaces indexOfObjectIdenticalTo:node];
    if (idx != NSNotFound) { [node mosaic_setParent:nil]; [_mosaicNamespaces removeObjectAtIndex:idx]; }
}
- (NSString*)mosaic_serializedXMLWithOptions:(NSUInteger)options {
    NSMutableString* result = [NSMutableString stringWithFormat:@"<%@", _mosaicName ?: @""];
    for (NSXMLNode* ns in _mosaicNamespaces) {
        NSString* label = ns.name.length ? [NSString stringWithFormat:@"xmlns:%@", ns.name] : @"xmlns";
        [result appendFormat:@" %@=\"%@\"", label, MosaicXMLEscapeAttribute(ns.stringValue)];
    }
    for (NSXMLNode* attr in _mosaicAttributes) [result appendFormat:@" %@", [attr mosaic_serializedXMLWithOptions:options]];
    if (_mosaicChildren.count == 0 && (options & (1UL << 2))) { [result appendString:@"/>"]; return result; }
    [result appendString:@">"];
    for (NSXMLNode* child in _mosaicChildren) [result appendString:[child mosaic_serializedXMLWithOptions:options]];
    [result appendFormat:@"</%@>", _mosaicName ?: @""];
    return result;
}
- (id)copyWithZone:(NSZone*)zone {
    NSXMLElement* copy = [[[self class] allocWithZone:zone] initWithName:_mosaicName URI:_mosaicURI];
    for (NSXMLNode* attr in _mosaicAttributes) [copy addAttribute:[attr copy]];
    for (NSXMLNode* child in _mosaicChildren) [copy addChild:[child copy]];
    return copy;
}
@end

@interface MosaicXMLDOMBuilder : NSObject <NSXMLParserDelegate>
@property(nonatomic,strong) NSXMLDocument* document;
@property(nonatomic,strong) NSMutableArray<NSXMLElement*>* stack;
@property(nonatomic,strong) NSError* error;
@end

@implementation MosaicXMLDOMBuilder
- (instancetype)init { self=[super init]; if(self){ _document=[[NSXMLDocument alloc] initWithKind:1]; _stack=[NSMutableArray array]; } return self; }
- (void)parser:(NSXMLParser*)parser didStartElement:(NSString*)elementName namespaceURI:(NSString*)namespaceURI qualifiedName:(NSString*)qualifiedName attributes:(NSDictionary<NSString*,NSString*>*)attributeDict {
    (void)parser;
    NSString* name = qualifiedName.length ? qualifiedName : elementName;
    NSXMLElement* element = [[NSXMLElement alloc] initWithName:name URI:namespaceURI];
    [attributeDict enumerateKeysAndObjectsUsingBlock:^(NSString* key, NSString* value, BOOL* stop) {
        (void)stop; [element addAttribute:[NSXMLNode attributeWithName:key stringValue:value]];
    }];
    NSXMLElement* parent = _stack.lastObject;
    if (parent != nil) [parent addChild:element]; else [_document setRootElement:element];
    [_stack addObject:element];
}
- (void)parser:(NSXMLParser*)parser didEndElement:(NSString*)elementName namespaceURI:(NSString*)namespaceURI qualifiedName:(NSString*)qName {
    (void)parser; (void)elementName; (void)namespaceURI; (void)qName; if (_stack.count) [_stack removeLastObject];
}
- (void)parser:(NSXMLParser*)parser foundCharacters:(NSString*)string {
    (void)parser; if (string.length == 0 || _stack.count == 0) return;
    NSXMLElement* parent = _stack.lastObject; NSXMLNode* last = parent.children.lastObject;
    if (last.kind == 7) [last setStringValue:[(last.stringValue ?: @"") stringByAppendingString:string]];
    else [parent addChild:[NSXMLNode textWithStringValue:string]];
}
- (void)parser:(NSXMLParser*)parser foundCDATA:(NSData*)CDATABlock {
    NSString* value = [[NSString alloc] initWithData:CDATABlock encoding:NSUTF8StringEncoding] ?: @""; [self parser:parser foundCharacters:value];
}
- (void)parser:(NSXMLParser*)parser foundComment:(NSString*)comment {
    (void)parser; if (_stack.count) [_stack.lastObject addChild:[NSXMLNode commentWithStringValue:comment]];
}
- (void)parser:(NSXMLParser*)parser parseErrorOccurred:(NSError*)parseError { (void)parser; _error = parseError; }
@end

@implementation NSXMLDocument
- (instancetype)initWithKind:(NSUInteger)kind options:(NSUInteger)options {
    return [super initWithKind:(kind == 0 ? 1 : kind) options:options];
}
- (instancetype)initWithRootElement:(NSXMLElement*)element {
    self = [self initWithKind:1 options:0]; if (self) [self setRootElement:element]; return self;
}
- (instancetype)initWithXMLString:(NSString*)string options:(NSUInteger)options error:(NSError**)error {
    NSData* data = [string dataUsingEncoding:NSUTF8StringEncoding];
    self = [self initWithData:data options:options error:error];
    if (self) _mosaicHadXMLDeclaration = [[string stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] hasPrefix:@"<?xml"];
    return self;
}
- (instancetype)initWithData:(NSData*)data options:(NSUInteger)options error:(NSError**)error {
    (void)options;
    self = [self initWithKind:1 options:0];
    if (!self || data == nil) return nil;
    MosaicXMLDOMBuilder* builder = [[MosaicXMLDOMBuilder alloc] init];
    NSXMLParser* parser = [[NSXMLParser alloc] initWithData:data];
    parser.delegate = builder; parser.shouldProcessNamespaces = NO; parser.shouldReportNamespacePrefixes = YES;
    if (![parser parse] || builder.document.rootElement == nil) { if (error) *error = builder.error ?: parser.parserError; return nil; }
    [self setRootElement:[builder.document.rootElement copy]];
    if (error) *error = nil;
    return self;
}
- (instancetype)initWithContentsOfURL:(NSURL*)URL options:(NSUInteger)options error:(NSError**)error {
    NSData* data = [NSData dataWithContentsOfURL:URL options:0 error:error];
    return data ? [self initWithData:data options:options error:error] : nil;
}
- (NSString*)characterEncoding { return _mosaicCharacterEncoding; }
- (void)setCharacterEncoding:(NSString*)encoding { _mosaicCharacterEncoding = [encoding copy]; }
- (NSString*)version { return _mosaicVersion; }
- (void)setVersion:(NSString*)version { _mosaicVersion = [version copy]; }
- (BOOL)isStandalone { return _mosaicStandalone; }
- (void)setStandalone:(BOOL)standalone { _mosaicStandalone = standalone; }
- (NSXMLElement*)rootElement {
    for (NSXMLNode* child in _mosaicChildren) if (child.kind == 2) return (NSXMLElement*)child;
    return nil;
}
- (void)setRootElement:(NSXMLElement*)element { [self setChildren:element ? @[element] : @[]]; }
- (void)addChild:(NSXMLNode*)child { [self insertChild:child atIndex:_mosaicChildren.count]; }
- (void)insertChild:(NSXMLNode*)child atIndex:(NSUInteger)index {
    if (child == nil) return; [child detach]; [child mosaic_setParent:self]; [_mosaicChildren insertObject:child atIndex:MIN(index,_mosaicChildren.count)];
}
- (void)insertChildren:(NSArray*)children atIndex:(NSUInteger)index { NSUInteger i=MIN(index,_mosaicChildren.count); for(NSXMLNode* n in children)[self insertChild:n atIndex:i++]; }
- (void)setChildren:(NSArray*)children {
    for(NSXMLNode* old in [_mosaicChildren copy])[old mosaic_setParent:nil]; [_mosaicChildren removeAllObjects]; [self insertChildren:children ?: @[] atIndex:0];
}
- (void)removeChildAtIndex:(NSUInteger)index { if(index<_mosaicChildren.count){NSXMLNode*n=_mosaicChildren[index];[n mosaic_setParent:nil];[_mosaicChildren removeObjectAtIndex:index];} }
- (void)replaceChildAtIndex:(NSUInteger)index withNode:(NSXMLNode*)node { if(index>=_mosaicChildren.count||!node)return;[node detach];NSXMLNode*old=_mosaicChildren[index];[old mosaic_setParent:nil];[node mosaic_setParent:self];_mosaicChildren[index]=node; }
- (void)mosaic_detachNode:(NSXMLNode*)node { NSUInteger i=[_mosaicChildren indexOfObjectIdenticalTo:node]; if(i!=NSNotFound){[node mosaic_setParent:nil];[_mosaicChildren removeObjectAtIndex:i];} }
- (NSString*)mosaic_serializedXMLWithOptions:(NSUInteger)options {
    NSMutableString* result=[NSMutableString string];
    if(_mosaicHadXMLDeclaration)[result appendString:@"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"];
    for(NSXMLNode*child in _mosaicChildren)[result appendString:[child mosaic_serializedXMLWithOptions:options]];
    return result;
}
- (NSData*)XMLDataWithOptions:(NSUInteger)options { return [[self XMLStringWithOptions:options] dataUsingEncoding:NSUTF8StringEncoding]; }
- (id)copyWithZone:(NSZone*)zone { NSXMLDocument*copy=[[[self class] allocWithZone:zone]initWithKind:1 options:0]; copy->_mosaicHadXMLDeclaration=_mosaicHadXMLDeclaration; for(NSXMLNode*child in _mosaicChildren)[copy addChild:[child copy]]; return copy; }
@end
