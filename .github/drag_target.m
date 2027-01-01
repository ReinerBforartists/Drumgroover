// Drop target for drag_test.py: a small floating window that accepts a file and copies it.
// Usage: drag_target <copy destination>. Prints its window center (screen points, origin top left).
#import <Cocoa/Cocoa.h>

static NSString* destination;

@interface DropView : NSView <NSDraggingDestination>
@end

@implementation DropView
- (void)drawRect:(NSRect)rect
{
  [[NSColor blackColor] setFill];
  NSRectFill(rect);
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
  printf("entered\n");
  return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
  NSArray<NSURL*>* urls = [[sender draggingPasteboard] readObjectsForClasses:@[ [NSURL class] ]
                                                                     options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }];
  if (urls.count == 0) return NO;
  printf("dropped %s\n", urls[0].path.UTF8String);
  [[NSFileManager defaultManager] removeItemAtPath:destination error:nil];
  return [[NSFileManager defaultManager] copyItemAtPath:urls[0].path toPath:destination error:nil];
}
@end

int main(int argc, const char** argv)
{
  @autoreleasepool
  {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) return 2;
    destination = [NSString stringWithUTF8String:argv[1]];
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

    // Bottom right corner of the main screen, above every normal window.
    const NSRect screen = NSScreen.screens[0].frame;
    const NSRect frame = NSMakeRect(NSMaxX(screen) - 220, 20, 200, 160);
    NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    DropView* view = [[DropView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
    [view registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
    window.contentView = view;
    window.level = NSFloatingWindowLevel;
    [window orderFrontRegardless];

    printf("center %d %d\n", (int)NSMidX(frame), (int)(NSMaxY(screen) - NSMidY(frame)));
    [NSApp run];
  }
  return 0;
}
