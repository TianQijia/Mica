#pragma once
#import <Cocoa/Cocoa.h>
#include "gsc_viewer.hpp"

// Consumes a worker result. The returned image owns its backing storage.
// On failure throws std::runtime_error and leaves the cache charge at zero.
NSImage *MCDisplayImage(mica::gsc::Preview&& image, size_t maxBytes, size_t *cost);

// A user-selected local source has no archive checksum or verification state.
NSImage *MCDisplaySource(mica::gsc::Bytes&& bytes, size_t maxBytes, size_t *cost);

@interface MCPreview : NSView
@property(nonatomic, copy) void (^onClose)(void);
@property(nonatomic, copy) void (^onExport)(void);
@property(nonatomic, copy) void (^onInfo)(void);
@property(nonatomic, copy) void (^onPrevious)(void);
@property(nonatomic, copy) void (^onNext)(void);
@property(nonatomic, strong) NSImage *image;
@property(nonatomic, copy) NSString *fileTitle;
@property(nonatomic, copy) NSString *formatTitle;
@property(nonatomic, copy) NSString *exportTitle;
@property(nonatomic) BOOL canExport;
@property(nonatomic) BOOL hasPrevious;
@property(nonatomic) BOOL hasNext;
- (void)fit;
- (void)actualSize;
- (void)clear;
@end
