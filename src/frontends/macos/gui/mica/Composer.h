#pragma once

#import <AppKit/AppKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MCComposer : NSObject
@property(nonatomic, readonly) NSView *sidebar;
@property(nonatomic, readonly) NSView *body;
@property(nonatomic, readonly) NSArray<NSURL *> *sources;
@property(nonatomic, readonly, nullable) NSURL *focused;
@property(nonatomic, readonly) NSString *title;
@property(nonatomic, readonly) NSString *summary;

@property(nonatomic, strong, nullable) NSImage *image;
@property(nonatomic) BOOL compactMode;
@property(nonatomic) BOOL pixelMode;
@property(nonatomic) BOOL fastMode;

@property(nonatomic, copy, nullable) void (^onChange)(void);
@property(nonatomic, copy, nullable) void (^onAdd)(void);
@property(nonatomic, copy, nullable) void (^onPreview)(void);
@property(nonatomic, copy, nullable) void (^onDrop)(NSArray<NSURL *> *urls);
@property(nonatomic, copy, nullable) void (^onOptions)(BOOL pixelMode, BOOL fastMode);

- (void)resetForImages:(BOOL)images;
- (void)addURLs:(NSArray<NSURL *> *)urls;
- (void)removeFocused;
- (void)moveBy:(NSInteger)delta;
@end

NS_ASSUME_NONNULL_END
