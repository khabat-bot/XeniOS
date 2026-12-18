/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#import "xenia/ui/ios/shared/ios_state_reporting.h"

#import <Foundation/Foundation.h>
// Weak-linked: the framework is new in iOS 27, the app runs on 26. Xcode 26
// has no StateReporting header, so older SDKs compile the call out entirely.
#if __has_include(<StateReporting/StateReporting.h>)
#import <StateReporting/StateReporting.h>
#define XE_IOS_HAS_STATE_REPORTING 1
#else
#define XE_IOS_HAS_STATE_REPORTING 0
#endif

void xe_ios_state_reporting_note_title(uint32_t title_id) {
#if XE_IOS_HAS_STATE_REPORTING
  if (@available(iOS 27.0, *)) {
    @autoreleasepool {
      // Rare (a game starting or ending), far below the rate limit.
      SRStateReporter* reporter = [SRStateReporter reporterForDomain:@XE_IOS_STATE_DOMAIN_TITLE];
      if (!title_id) {
        [reporter reportTransitionToStateLabel:nil stableMetadata:nil volatileMetadata:nil];
        return;
      }
      [reporter reportTransitionToStateLabel:@"game"
                              stableMetadata:@{
                                @"titleId" : [NSString stringWithFormat:@"%08X", title_id]
                              }
                            volatileMetadata:nil];
    }
  }
#else
  (void)title_id;
#endif
}
