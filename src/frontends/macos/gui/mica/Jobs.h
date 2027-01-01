#pragma once
#import <Cocoa/Cocoa.h>
#include "gsc_viewer.hpp"

typedef id (^MCWork)(const mica::gsc::ReadOptions&);
typedef void (^MCFinished)(id result, NSString *error, BOOL cancelled);
constexpr size_t MCImageLimit=192u<<20;

@interface MCJobs : NSObject
@property(nonatomic,readonly) NSView *panel;
@property(nonatomic,readonly) BOOL busy, interruptible;
@property(nonatomic) mica::gsc::Backend backend;
@property(nonatomic,readonly) mica::gsc::Usage usage;
@property(nonatomic,readonly) mica::gsc::ProgressEvent lastEvent;
@property(nonatomic,copy) void (^onCancel)(void);
- (void)start:(NSString *)name preview:(BOOL)preview work:(MCWork)work done:(MCFinished)done;
- (void)cancel;
- (void)invalidate;
@end
