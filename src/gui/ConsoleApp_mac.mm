#include "ConsoleApp.h"
#import <AppKit/AppKit.h>

namespace qianzou {
void initialiseConsoleApp() {
    // JUCEApplicationBase::main normally creates NSApp before JUCE installs its event queue.
    @autoreleasepool {
        [[NSApplication sharedApplication] setActivationPolicy:NSApplicationActivationPolicyAccessory];
    }
}
}
