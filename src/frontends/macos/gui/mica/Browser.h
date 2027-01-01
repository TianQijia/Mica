#pragma once
#import <Cocoa/Cocoa.h>

@interface MCMember : NSObject
@property(copy) NSString *path;
@property BOOL directory;
@property uint64_t originalBytes, storedBytes;
@end

@interface MCBrowser : NSObject
@property(readonly) NSView *sidebar, *body;
@property(copy) void (^onChange)(void);
@property(copy) void (^onPreview)(MCMember *member);
@property(readonly) NSString *title, *summary, *filter;
@property(readonly) BOOL canGoBack, canGoForward;
@property(readonly) NSArray<NSString *> *selection;
@property(readonly) MCMember *focused;
@property(readonly) NSArray<MCMember *> *visibleMembers;
- (void)loadMembers:(NSArray<MCMember *> *)members archiveName:(NSString *)name;
- (void)goBack;
- (void)goForward;
- (void)setFilter:(NSString *)query;
- (void)setViewMode:(NSInteger)mode; // 0 list, 1 gallery, 2 compact
- (void)clearSelection;
- (void)selectAllVisible;
- (void)togglePath:(NSString *)path;
- (void)showSelection;
- (void)enterDirectory:(NSString *)path;
@end
