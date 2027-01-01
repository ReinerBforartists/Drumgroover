// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
// macOS implementation of PlatformFileDialog.h (save / open panels, file drag) —
// see that header for the full contract. Only compiled on Mac (see
// CMakeLists.txt's `if(APPLE)` source guard); OS_MAC is also checked here
// so this file is inert (compiles to nothing) if it ever gets included in
// a non-Mac build by mistake.
#include "PlatformFileDialog.h"   // first: it defines OS_MAC

#ifdef OS_MAC

#import <Cocoa/Cocoa.h>

// Source of the file drag. One object for all drags, never released.
@interface DrumGrooverFileDragSource : NSObject <NSDraggingSource>
{
@public
  std::function<void(bool)> onEnd;
}
@end

@implementation DrumGrooverFileDragSource
- (NSDragOperation)draggingSession:(NSDraggingSession*)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context
{
  return NSDragOperationCopy;
}

- (void)draggingSession:(NSDraggingSession*)session endedAtPoint:(NSPoint)screenPoint operation:(NSDragOperation)operation
{
  std::function<void(bool)> done;
  done.swap(onEnd);
  if (done) done(operation != NSDragOperationNone);
}
@end

// AppKit ends a dragging session without delivering the mouse-up to the view the press went to. Without it
// the web view still takes the button for pressed and drops the next press.
static void ReleaseMouseInWebView(NSView* view)
{
  NSWindow* window = view.window;
  if (!window) return;
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                   location:[window mouseLocationOutsideOfEventStream]
                              modifierFlags:0
                                  timestamp:[[NSProcessInfo processInfo] systemUptime]
                               windowNumber:window.windowNumber
                                    context:nil
                                eventNumber:0
                                 clickCount:1
                                   pressure:0.0];
  NSView* webView = view.subviews.firstObject;   // iPlug2 puts the WKWebView into its editor view
  if (up) [(webView ? webView : view) mouseUp:up];
}

// allowedFileTypes (extension-string based) is deprecated in favor of
// allowedContentTypes (UTType-based) since macOS 11, but still works on
// every currently shipping macOS version and doesn't require picking a
// minimum deployment target for UTType — matches this project's
// not-yet-established macOS deployment target. Revisit once that's pinned
// down for a real Mac build.

std::string MacSaveFileDialog(void* nsView, const char* extension, const char* typeDescription, const std::string& suggestedFilename)
{
  (void)nsView; // see PlatformFileDialog.h — unused for now, runModal doesn't need an owning window
  @autoreleasepool
  {
    NSSavePanel* panel = [NSSavePanel savePanel];
    panel.allowedFileTypes = @[ [NSString stringWithUTF8String:extension] ];
    panel.allowsOtherFileTypes = NO;
    panel.canCreateDirectories = YES;
    panel.nameFieldStringValue = [NSString stringWithUTF8String:suggestedFilename.c_str()];
    if (typeDescription) panel.message = [NSString stringWithUTF8String:typeDescription];

    if ([panel runModal] == NSModalResponseOK)
      return std::string([[[panel URL] path] UTF8String]);

    return ""; // cancelled — same convention Win32SaveFileDialog uses
  }
}

std::string MacOpenFileDialog(void* nsView, const char* extension, const char* typeDescription)
{
  (void)nsView;
  @autoreleasepool
  {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.allowedFileTypes = @[ [NSString stringWithUTF8String:extension] ];
    panel.allowsOtherFileTypes = NO;
    panel.allowsMultipleSelection = NO;
    panel.canChooseDirectories = NO;
    panel.canChooseFiles = YES;
    if (typeDescription) panel.message = [NSString stringWithUTF8String:typeDescription];

    if ([panel runModal] == NSModalResponseOK)
    {
      NSURL* url = [[panel URLs] firstObject];
      if (url) return std::string([[url path] UTF8String]);
    }
    return ""; // cancelled — same convention Win32OpenFileDialog uses
  }
}

bool MacStartFileDrag(void* nsView, const std::string& path, std::function<void(bool accepted)> onEnd)
{
  @autoreleasepool
  {
    NSView* view = (__bridge NSView*) nsView;
    NSWindow* window = view.window;
    if (!window || !([NSEvent pressedMouseButtons] & 1)) return false;

    // The request arrives from the web view after the mouse event that caused it, so the
    // event AppKit asks for is made from the current pointer position.
    const NSPoint inWindow = [window mouseLocationOutsideOfEventStream];
    NSEvent* event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
                                        location:inWindow
                                   modifierFlags:0
                                       timestamp:[[NSProcessInfo processInfo] systemUptime]
                                    windowNumber:window.windowNumber
                                         context:nil
                                     eventNumber:0
                                      clickCount:1
                                        pressure:1.0];
    if (!event) return false;

    NSString* file = [NSString stringWithUTF8String:path.c_str()];
    NSDraggingItem* item = [[NSDraggingItem alloc] initWithPasteboardWriter:[NSURL fileURLWithPath:file]];
    const NSPoint at = [view convertPoint:inWindow fromView:nil];
    [item setDraggingFrame:NSMakeRect(at.x - 16, at.y - 16, 32, 32) contents:[[NSWorkspace sharedWorkspace] iconForFile:file]];

    static DrumGrooverFileDragSource* source = [[DrumGrooverFileDragSource alloc] init];
    source->onEnd = [view, onEnd](bool accepted)
    {
      ReleaseMouseInWebView(view);
      onEnd(accepted);
    };
    NSDraggingSession* session = [view beginDraggingSessionWithItems:@[ item ] event:event source:source];
#if !__has_feature(objc_arc)
    [item release];
#endif
    return session != nil;
  }
}

#endif // OS_MAC
