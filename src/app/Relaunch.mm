#include "Relaunch.h"

#include <juce_core/juce_core.h>

#import <AppKit/AppKit.h>

namespace carve::app
{

void launchNewInstance()
{
    @autoreleasepool
    {
        // A new instance on purpose: this one is still running, and asked to
        // open an app that is running, the system would only bring it forward.
        auto* configuration = [NSWorkspaceOpenConfiguration configuration];
        configuration.createsNewApplicationInstance = YES;
        configuration.activates = YES;

        auto* launched = dispatch_semaphore_create (0);

        // The handler runs on a queue of its own, not the main thread, so
        // waiting for it here cannot hold it up.
        [[NSWorkspace sharedWorkspace] openApplicationAtURL: [[NSBundle mainBundle] bundleURL]
                                              configuration: configuration
                                          completionHandler: ^(NSRunningApplication*, NSError* error)
                                          {
                                              // Braced: DBG is nothing in a release build.
                                              if (error != nil)
                                              {
                                                  DBG ("Relaunch failed: " << juce::String::fromUTF8 (error.localizedDescription.UTF8String));
                                              }

                                              dispatch_semaphore_signal (launched);
                                          }];

        dispatch_semaphore_wait (launched, dispatch_time (DISPATCH_TIME_NOW, 5 * (int64_t) NSEC_PER_SEC));
    }
}

} // namespace carve::app
