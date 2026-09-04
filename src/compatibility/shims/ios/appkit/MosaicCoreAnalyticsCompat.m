/*
 * Mosaic — minimal CoreAnalytics compatibility surface.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Preserve lazy analytics semantics when Apple's private telemetry backend is
 * unavailable: do not evaluate the payload builder and report "not sent".
 */
#import <Foundation/Foundation.h>

BOOL AnalyticsSendEventLazy(NSString *eventName, NSDictionary *(^payloadBuilder)(void)) {
    (void)eventName;
    (void)payloadBuilder;
    return NO;
}
