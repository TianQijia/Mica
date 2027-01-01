// Included only by the AppKit test driver, after NSApplication startup.
#import "Preview.h"
#import "Browser.h"
#import "Composer.h"
#include <stdexcept>

static void MCTestComponents(NSURL *input) {
    using mica::gsc::Bytes;
    using mica::gsc::Preview;
    constexpr size_t limit = 4u << 20;
    auto require = [](bool ok, const char *message) {
        if (!ok) throw std::runtime_error(message);
    };
    require(NSApp && NSThread.isMainThread, "components require the AppKit main thread");
    auto read = [&](NSURL *url) {
        NSData *data = [NSData dataWithContentsOfURL:url];
        require(data.length && data.length <= limit, "missing or oversized component fixture");
        const auto *bytes = static_cast<const unsigned char *>(data.bytes);
        return Bytes(bytes,bytes+data.length);
    };
    auto rejected = [&](auto action, const char *message) {
        size_t cost = 1;
        try { action(&cost); }
        catch (const std::runtime_error&) {
            require(cost == 0, "failed conversion charged to cache");
            return;
        }
        throw std::runtime_error(message);
    };
    // Draw the returned image into a known RGBA layout after the input owner
    // has gone away. Test displayed transparency independently of file hashes.
    auto rgba = [&](NSImage *image, size_t w, size_t h) {
        CGImageRef cg = [image CGImageForProposedRect:nullptr context:nil hints:nil];
        require(cg && CGImageGetWidth(cg)==w && CGImageGetHeight(cg)==h, "wrong preview bitmap dimensions");
        Bytes pixels(4*w*h);
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        require(space != nullptr,"missing sRGB");
        CGContextRef ctx = CGBitmapContextCreate(pixels.data(),w,h,8,w*4,space,
            CGBitmapInfo(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        require(ctx != nullptr,"cannot allocate test bitmap");
        CGContextSetBlendMode(ctx,kCGBlendModeCopy);
        CGContextDrawImage(ctx,CGRectMake(0,0,w,h),cg);
        CGContextRelease(ctx);
        return pixels;
    };

    size_t cost = 0;
    // Two straight-alpha rows separated by four nonzero padding bytes.
    auto padded = [] {
        return Preview{{255,0,0,0, 0,255,0,128, 13,14,15,16,
                        0,0,255,255, 255,255,255,255, 17,18,19,20},2,2,4,12,false};
    };
    NSImage *raw = MCDisplayImage(padded(),limit,&cost);
    require(cost>=24 && cost<=limit, "missing padded raster cache charge");
    const auto pixels = rgba(raw,2,2);
    require(pixels[3]==0 && pixels[7]==128 && pixels[5]==128, "straight RGBA transparency lost");
    require(pixels[10]==255 && pixels[11]==255 && pixels[12]==255 && pixels[15]==255, "padded row not honored");
    for (unsigned stride : {7u,13u}) {
        rejected([&](size_t *c) { auto p=padded(); p.stride=stride; MCDisplayImage(std::move(p),limit,c); },
                 "invalid row stride accepted");
    }
    rejected([&](size_t *c) { MCDisplayImage(padded(),23,c); }, "pixel budget ignored");
    rejected([&](size_t *c) { auto p=padded(); p.height=0; MCDisplayImage(std::move(p),limit,c); },
             "zero-height raster accepted");

    // 2x1 truecolor PNG, transparent red keyed by tRNS followed by opaque green.
    // This is a local source. It carries no archive verification result.
    const Bytes png = {
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,
        0,0,0,2,0,0,0,1,8,2,0,0,0,123,64,232,
        221,0,0,0,6,116,82,78,83,0,255,0,0,0,0,164,
        194,192,29,0,0,0,15,73,68,65,84,120,156,99,248,207,
        192,192,240,159,1,0,7,255,1,255,1,127,137,167,0,0,
        0,0,73,69,78,68,174,66,96,130
    };
    rejected([&](size_t *c) { Preview p; p.data=png; MCDisplayImage(std::move(p),limit,c); },
             "unverified archive bytes accepted");
    rejected([&](size_t *c) { MCDisplaySource(Bytes(png),png.size(),c); }, "decoded pixels missing from budget");
    const auto keyed = rgba(MCDisplaySource(Bytes(png),limit,&cost),2,1);
    require(keyed[3]==0 && keyed[7]==255 && keyed[5]>240, "PNG tRNS lost");
    require(cost>=png.size()+8 && cost<=limit, "original plus raster cache charge incorrect");

    NSURL *a = [input URLByAppendingPathComponent:@"images/a.png"];
    NSURL *b = [input URLByAppendingPathComponent:@"images/b.png"];
    NSURL *tiff = [input URLByAppendingPathComponent:@"images/rgb.tiff"];
    const Bytes aBytes = read(a), bBytes = read(b), tiffBytes = read(tiff);
    NSImage *rotated = MCDisplaySource(Bytes(tiffBytes),limit,&cost);
    require(NSEqualSizes(rotated.size,NSMakeSize(129,257)), "orientation 6 TIFF did not rotate");
    require(cost>tiffBytes.size() && cost<=limit, "TIFF cache charge incorrect");

    auto key = [](NSString *characters, NSEventModifierFlags modifiers=0) {
        return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:modifiers
            timestamp:0 windowNumber:0 context:nil characters:characters charactersIgnoringModifiers:characters
            isARepeat:NO keyCode:0];
    };
    MCPreview *preview = [[MCPreview alloc] initWithFrame:NSMakeRect(0,0,716,448)];
    preview.image = rotated;
    [preview layoutSubtreeIfNeeded];
    require(preview.image==rotated, "preview did not retain its image");
    NSButton *zoom = nil;
    for (NSView *view in preview.subviews) {
        if (![view isKindOfClass:NSGlassEffectView.class]) continue;
        for (NSView *v in ((NSGlassEffectView *)view).contentView.subviews) {
            if ([v isKindOfClass:NSButton.class] && [((NSButton *)v).title hasSuffix:@"%"]) zoom=(NSButton *)v;
        }
    }
    NSString *fit = zoom.title;
    require(zoom.enabled && fit.length && ![fit isEqual:@"100%"], "incorrect fit zoom");
    [preview actualSize];
    require([zoom.title isEqual:@"100%"], "actual size is not 100 percent");
    [preview keyDown:key(@"+")];
    require([zoom.title isEqual:@"125%"], "keyboard zoom in failed");
    [preview keyDown:key(@"-")];
    require([zoom.title isEqual:@"100%"], "keyboard zoom out failed");
    [preview fit];
    require([zoom.title isEqual:fit], "fit zoom not restored");

    __block int closed=0, previous=0, next=0, info=0, exported=0;
    preview.onClose=^{ ++closed; };
    preview.onPrevious=^{ ++previous; };
    preview.onNext=^{ ++next; };
    preview.onInfo=^{ ++info; };
    preview.onExport=^{ ++exported; };
    auto navigate = [&] {
        [preview keyDown:key(@"\uf702")];
        [preview keyDown:key(@"\uf703")];
        [preview keyDown:key(@"e",NSEventModifierFlagCommand)];
    };
    navigate();
    require(!previous && !next && !exported, "disabled preview action fired");
    preview.hasPrevious=preview.hasNext=preview.canExport=YES;
    navigate();
    [preview keyDown:key(@"i",NSEventModifierFlagCommand)];
    [preview keyDown:key(@"\033")];
    require(previous==1 && next==1 && info==1 && exported==1 && closed==1, "preview callbacks lost or repeated");
    [preview clear];
    require(!preview.image && !zoom.enabled, "preview clear retained image or zoom");

    MCBrowser *browser = [MCBrowser new];
    NSMutableArray<MCMember *> *members = [NSMutableArray array];
    for (NSString *path in @[@"images", @"images/a.png", @"images/b.png", @"docs", @"docs/empty", @"docs/a.txt"]) {
        MCMember *m = [MCMember new];
        m.path = path;
        m.directory = !path.pathExtension.length;
        if (!m.directory) m.originalBytes=read([input URLByAppendingPathComponent:path]).size();
        [members addObject:m];
    }
    [browser loadMembers:members archiveName:@"fixture.gsa"];
    [browser enterDirectory:@"images"];
    [browser.body layoutSubtreeIfNeeded];
    NSCollectionView *grid = nil;
    for (NSView *view in browser.body.subviews) {
        if (![view isKindOfClass:NSScrollView.class]) continue;
        NSView *doc = ((NSScrollView *)view).documentView;
        if ([doc isKindOfClass:NSCollectionView.class]) grid=(NSCollectionView *)doc;
    }
    require(grid && browser.visibleMembers.count==2, "missing archive image grid");
    [grid keyDown:key(@"\uf703")];
    MCMember *focus = browser.focused;
    require([focus.path isEqual:@"images/a.png"], "archive keyboard focus failed");
    [browser togglePath:@"images/b.png"];
    [browser togglePath:@"docs/empty"];
    NSArray *marked = browser.selection;
    require(marked.count==2 && [marked containsObject:@"docs/empty"] && [marked containsObject:@"images/b.png"],
            "cross-directory selection failed");
    __block MCMember *opened = nil;
    browser.onPreview=^(MCMember *m) { opened=m; };
    for (NSInteger mode : {1,2,0}) {
        [browser setViewMode:mode];
        [browser.body layoutSubtreeIfNeeded];
        [grid keyDown:key(@" ")];
        require(browser.focused==focus && opened==focus && [browser.selection isEqual:marked],
                "view mode changed preview focus or extraction selection");
        opened=nil;
    }
    [browser setFilter:@"no-such-entry"];
    require(!browser.visibleMembers.count && [browser.selection isEqual:marked], "zero results lost checked items");
    [browser setFilter:@""];
    [browser togglePath:@"images"];
    require(browser.selection.count==2 && [browser.selection containsObject:@"images"] &&
            [browser.selection containsObject:@"docs/empty"], "parent did not cover child");
    [browser togglePath:@"images/a.png"];
    require(browser.selection.count==2 && [browser.selection containsObject:@"images/b.png"] &&
            [browser.selection containsObject:@"docs/empty"], "unchecking a child lost its siblings");
    [browser showSelection];
    require(browser.visibleMembers.count==2 && browser.canGoBack, "selection review lost paths");
    [browser goBack];
    require(browser.canGoForward && [browser.title isEqual:@"images"], "directory history not restored");
    [browser clearSelection];
    require(!browser.selection.count, "selection not cleared");

    MCComposer *composer = [MCComposer new];
    [composer resetForImages:YES];
    composer.compactMode = YES;
    [composer addURLs:@[a,a]];
    require([composer.sources isEqual:@[a]] && [composer.focused isEqual:a] && !composer.pixelMode,
            "single-image defaults or duplicate filtering failed");
    composer.fastMode=YES;
    composer.pixelMode=YES;
    composer.image=MCDisplaySource(Bytes(aBytes),limit,&cost);
    [composer.body layoutSubtreeIfNeeded];
    [composer addURLs:@[a,b,b]];
    [composer.body layoutSubtreeIfNeeded];
    require([composer.sources isEqual:@[a,b]] && [composer.focused isEqual:a] &&
            composer.pixelMode && composer.fastMode && composer.image, "batch transition lost options or focus");
    [composer moveBy:1];
    require([composer.focused isEqual:b] && !composer.image, "source switch retained stale image");
    [composer removeFocused];
    require([composer.sources isEqual:@[a]] && [composer.focused isEqual:a], "wrong queued source removed");
    [composer addURLs:@[tiff]];
    require(!composer.pixelMode && composer.fastMode, "mixed inputs retained PNG-only mode");
    [composer resetForImages:NO];
    [composer addURLs:@[a,b,a]];
    [composer moveBy:1];
    [composer removeFocused];
    require([composer.sources isEqual:@[b]], "archive list removal or deduplication failed");
    require(read(a)==aBytes && read(b)==bBytes && read(tiff)==tiffBytes, "removing a source modified the original");
}
