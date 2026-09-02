/*
 * Mosaic — Mac App Store app detail screen.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Rich detail presentation for a public Mac App Store application.
 * Changelog: 2026-08-27 — initial detail screen.
 */
#pragma once

#import <UIKit/UIKit.h>

@class MosaicStoreClient;

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStoreAppDetailController : UIViewController

- (instancetype)initWithApp:(NSDictionary<NSString*, id>*)app
                      client:(MosaicStoreClient*)client NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithNibName:(nullable NSString*)nibNameOrNil
                         bundle:(nullable NSBundle*)nibBundleOrNil NS_UNAVAILABLE;
- (instancetype)initWithCoder:(NSCoder*)coder NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
