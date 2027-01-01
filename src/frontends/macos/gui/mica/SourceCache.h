#pragma once
#import <AppKit/AppKit.h>
#include "viewer.hpp"

// A4 local source thumbnails only. Call thumbnailForURL on the image worker.
// Clearing from another thread also invalidates queued and in-flight lookups.
@interface MCSourceCache : NSObject
@property(nonatomic, readonly) NSUInteger totalBytes;
- (NSImage *)thumbnailForURL:(NSURL *)url options:(const mica::gsc::ReadOptions&)options;
- (void)clear;
- (void)setPreviewBudget:(size_t)bytes;
@end
