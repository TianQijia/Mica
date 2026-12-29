// Mica Studio • AppKit front end. Build with ARC, Cocoa and UniformTypeIdentifiers.
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include "scores.hpp"
#include "../../archive/convert.hpp"
#include "../../image_limits.hpp"
#include <vector>

extern "C" int sh_run(const char *, const char *, int, int, char *, size_t);
extern "C" int sh_preview(const char *src, int mode,
                          void (*accept)(int, int, const unsigned char *, const unsigned char *, void *),
                          void *context, char *msg, size_t cap);
extern "C" int sh_cli(int argc, const char **argv);

struct PreviewFrame {
    NSBitmapImageRep *__strong bitmap = nil;
};

// sh_preview lends tightly packed RGB and optional straight alpha only for this synchronous call.
// Passing null planes gives AppKit ownership of a separate, persistent allocation.
static void copyPreview(int w, int h, const unsigned char *rgb, const unsigned char *alpha, void *context) {
    if (!context || !rgb || w<=0 || h<=0) return;
    const int channels=alpha?4:3;
    const size_t row=size_t(w)*channels;
    if (row>size_t(NSIntegerMax)/h) return;
    NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
        pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:channels hasAlpha:alpha!=nullptr
        isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:(alpha?NSBitmapFormatAlphaNonpremultiplied:NSBitmapFormat(0))
        bytesPerRow:row bitsPerPixel:8*channels];
    unsigned char *dst=rep.bitmapData;
    if (!dst || rep.bytesPerRow<NSInteger(row)) return;
    const size_t stride=rep.bytesPerRow;
    if (alpha) {
        for(int y=0;y<h;++y) for(int x=0;x<w;++x){
            const size_t at=size_t(y)*w+x;
            auto* out=dst+stride*y+4*x;
            std::memcpy(out,rgb+3*at,3); out[3]=alpha[at];
        }
    } else if (stride==row) std::memcpy(dst,rgb,row*h);
    else for (int y=0;y<h;++y) std::memcpy(dst+stride*y,rgb+row*y,row);
    rep=[rep bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace] ?: rep;
    rep.size=NSMakeSize(w,h);
    static_cast<PreviewFrame *>(context)->bitmap=rep;
}

static NSString *const appName = @"Mica Studio";
static constexpr CGFloat headH = 73, sideW = 364, footH = 56;
static constexpr int autoMode = 25;
static_assert(shscores::count==autoMode);
static NSString *const scoreGuide =
    @"34 幅彩稿的历史参考分，FUS1 各项为 100，分数越高越好。打开速度按内存解码计算。"
    @"\nJPEG XL（8 线程）和 WebP（单线程）采用独立编解码器的测试结果，实际表现取决于图片和设备。"
    @"\n◆ 表示没有其他可选模式在三项得分都不低于它的同时，至少有一项更高。";
// The same measured columns are used by the pop-up, its menu and the legend.
// Explicit figure spaces keep the native plain-text fallback readable, too.
static NSAttributedString *scoreRow(NSString *name, NSInteger mode) {
    BOOL heading=mode<0;
    NSFont *font=[NSFont systemFontOfSize:heading ? 11.5 : 13 weight:NSFontWeightMedium];
    NSDictionary *attr=@{NSFontAttributeName:font};
    NSMutableAttributedString *row=[[NSMutableAttributedString alloc] initWithString:name attributes:attr];
    NSFont *digits=[NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightRegular];
    NSDictionary *num=@{NSFontAttributeName:heading ? font : digits};
    CGFloat unit=[@"\u2007" sizeWithAttributes:num].width;
    for (int j=0;j<3;++j) {
        NSString *v=heading ? @[@"省空间",@"压缩速度",@"打开速度"][j] :
            (mode<shscores::count ? [NSString stringWithFormat:@"%d",shscores::points[mode][j]] : @"—");
        // Right-align up to four digits while leaving room for the pop-up arrow.
        CGFloat gap=std::max(4.,163+58*j-row.size.width-[v sizeWithAttributes:num].width);
        NSUInteger n=std::max(1.,floor(gap/unit));
        NSString *pad=[@"" stringByPaddingToLength:n withString:@"\u2007" startingAtIndex:0];
        [row appendAttributedString:[[NSAttributedString alloc] initWithString:pad attributes:num]];
        [row addAttribute:NSKernAttributeName value:@(gap-n*unit) range:NSMakeRange(row.length-1,1)];
        [row appendAttributedString:[[NSAttributedString alloc] initWithString:v attributes:num]];
    }
    return row;
}
static NSColor *ink(unsigned rgb) {
    return [NSColor colorWithSRGBRed:((rgb>>16)&255)/255.0 green:((rgb>>8)&255)/255.0
                               blue:(rgb&255)/255.0 alpha:1];
}
static NSFont *song(CGFloat size) {
    return [NSFont fontWithName:@"Songti SC Bold" size:size] ?:
           [NSFont fontWithName:@"STSongti-SC-Bold" size:size] ?:
           [NSFont systemFontOfSize:size weight:NSFontWeightSemibold];
}
static void fill(NSRect r, unsigned rgb) { [ink(rgb) setFill]; NSRectFill(r); }
static NSString *fileSize(NSURL *url) {
    NSNumber *n = nil;
    [url getResourceValue:&n forKey:NSURLFileSizeKey error:nil];
    if (!n) return @"—";
    if (n.longLongValue < 1024) return [NSString stringWithFormat:@"%@ B", n];
    if (n.longLongValue < 1048576) return [NSString stringWithFormat:@"%.1f KiB", n.doubleValue / 1024];
    return [NSString stringWithFormat:@"%.2f MiB", n.doubleValue / 1048576];
}
static UTType *archiveType() {
    return [UTType typeWithIdentifier:@"com.shihui.shc"] ?: [UTType typeWithFilenameExtension:@"shc"];
}
static NSArray<UTType*> *imageTypes() {
    NSMutableOrderedSet<UTType*> *types=[NSMutableOrderedSet orderedSet];
    for(const auto& ext:shp::imageExtensions()){
        NSString *name=[NSString stringWithUTF8String:ext.c_str()];
        UTType *type=[UTType typeWithFilenameExtension:name];
        if(type) [types addObject:type];
    }
    return types.array;
}
static NSString *imageNames() {
    NSMutableArray<NSString*> *names=[NSMutableArray array];
    for(const auto& ext:shp::imageExtensions())
        [names addObject:[NSString stringWithUTF8String:ext.c_str()].uppercaseString];
    return [names componentsJoinedByString:@"、"];
}
static BOOL supported(NSURL *url) {
    return url.isFileURL && ([url.pathExtension.lowercaseString isEqualToString:@"shc"] ||
                             shp::canConvert(url.fileSystemRepresentation?:""));
}

#include "gallery.inl"
@class Studio;
@interface Page : NSView
@property(nonatomic, weak) Studio *owner;
@property(nonatomic) BOOL hovered;
@end
@interface Canvas : NSView
@property(nonatomic, weak) Studio *owner;
@property(nonatomic, strong) NSImage *picture;
@property(nonatomic) NSSize paperSize;
@property(nonatomic) NSPoint grabPoint, initialOrigin;
@property(nonatomic) BOOL showDropTarget;
@end
@interface InkButton : NSButton
@property(nonatomic) BOOL primary;
@end
@interface Studio : NSObject <NSApplicationDelegate, NSWindowDelegate>
- (BOOL)canOpen;
- (void)loadFile:(NSURL *)url;
- (void)open:(id)sender;
- (void)zoomBy:(CGFloat)factor;
- (void)toggleZoom:(id)sender;
@end

@implementation Page
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)dirty {
    const CGFloat w=NSWidth(self.bounds), h=NSHeight(self.bounds), split=w-sideW;
    fill(self.bounds,0xfcfbf7);
    fill(NSMakeRect(0,headH,split,h-headH-footH),0xedece6);
    fill(NSMakeRect(0,headH-1,w,1),0xdcdedb);
    fill(NSMakeRect(split,headH,1,h-headH),0xdcdedb);
    fill(NSMakeRect(0,h-footH,split,1),0xdcdedb);
    fill(NSMakeRect(split+24,headH+134,sideW-48,1),0xdcdedb);
    fill(NSMakeRect(split+24,headH+291,sideW-48,1),0xdcdedb);
    NSRect tile = NSMakeRect(23,19,34,35);
    [ink(0xa64337) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:tile xRadius:5 yRadius:5] fill];
    [ink(0xfff5e5) setStroke];
    NSBezierPath *inner=[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(tile,3,3) xRadius:2 yRadius:2];
    inner.lineWidth=.8; [inner stroke];
    NSDictionary *stamp=@{NSFontAttributeName:song(21),NSForegroundColorAttributeName:ink(0xfff6e6)};
    NSSize s=[@"拾" sizeWithAttributes:stamp];
    [@"拾" drawAtPoint:NSMakePoint(NSMidX(tile)-s.width/2,NSMidY(tile)-s.height/2) withAttributes:stamp];
    if (_hovered) {
        [ink(0x365965) setStroke];
        NSBezierPath *outline=[NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds,2,2)];
        outline.lineWidth=4; [outline stroke];
    }
}
- (NSURL *)dropURL:(id<NSDraggingInfo>)info {
    NSArray *urls = [info.draggingPasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    return urls.count==1 && supported(urls.firstObject) ? urls.firstObject : nil;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    _hovered=[_owner canOpen] && [self dropURL:info]!=nil;
    self.needsDisplay=YES;
    return _hovered ? NSDragOperationCopy : NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender { _hovered=NO; self.needsDisplay=YES; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    [self draggingExited:info];
    NSURL *url=[self dropURL:info];
    if (!url || ![_owner canOpen]) return NO;
    [_owner loadFile:url]; return YES;
}
@end

@implementation InkButton
- (void)drawRect:(NSRect)dirty {
    NSRect bounds=NSInsetRect(self.bounds,1,1);
    NSBezierPath *shape=[NSBezierPath bezierPathWithRoundedRect:bounds xRadius:8 yRadius:8];
    BOOL down=self.cell.isHighlighted;
    [ink(_primary ? (!self.enabled ? 0xc4cfcc : down ? 0x1d4148 : 0x335b60)
                  : (down ? 0xdce8e5 : 0xfafaf7)) setFill];
    [shape fill];
    if (!_primary) { [ink(0xc9d3cf) setStroke]; [shape stroke]; }
    NSDictionary *attr=@{NSFontAttributeName:self.font,NSForegroundColorAttributeName:
        ink(_primary ? 0xffffff : (self.enabled ? 0x30545b : 0x9aa5a4))};
    NSSize s=[self.title sizeWithAttributes:attr];
    [self.title drawAtPoint:NSMakePoint(NSMidX(bounds)-s.width/2,NSMidY(bounds)-s.height/2) withAttributes:attr];
}
- (void)drawFocusRingMask {
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,1,1) xRadius:8 yRadius:8] fill];
}
@end

@implementation Canvas
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)dirty {
    fill(dirty,0xedece6);
    if (_showDropTarget) {
        NSRect pad=NSInsetRect(self.bounds,24,24);
        const CGFloat dash[]={6,5};
        NSBezierPath *edge=[NSBezierPath bezierPathWithRoundedRect:pad xRadius:12 yRadius:12];
        [ink(0xc0c8c1) setStroke]; [edge setLineDash:dash count:2 phase:0]; [edge stroke];
        NSImage *mark=[NSImage imageWithSystemSymbolName:@"photo.on.rectangle.angled" accessibilityDescription:nil];
        NSImageSymbolConfiguration *colors=[NSImageSymbolConfiguration configurationWithPaletteColors:
            @[ink(0x466765),ink(0x849a94)]];
        mark=[mark imageWithSymbolConfiguration:colors];
        [mark drawInRect:NSMakeRect(NSMidX(pad)-28,NSMidY(pad)-73,56,46)
                fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    }
    if (!_picture) return;
    NSRect r=NSMakeRect((NSWidth(self.bounds)-_paperSize.width)/2,
                        (NSHeight(self.bounds)-_paperSize.height)/2,_paperSize.width,_paperSize.height);
    r=[self backingAlignedRect:r options:NSAlignAllEdgesNearest];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext.imageInterpolation =
        _paperSize.width*self.window.backingScaleFactor >= _picture.size.width ? NSImageInterpolationNone : NSImageInterpolationHigh;
    if(_picture.representations.firstObject.hasAlpha) {
        // Clip to the exposed portion even when zoomed far into a large image.
        NSRect visible=NSIntersectionRect(NSIntersectionRect(dirty,self.visibleRect),r);
        if(!NSIsEmptyRect(visible)) {
            [NSGraphicsContext saveGraphicsState];
            NSRectClip(visible);fill(visible,0xffffff);
            constexpr CGFloat cell=10;
            const int x0=int(std::floor((NSMinX(visible)-r.origin.x)/cell));
            const int y0=int(std::floor((NSMinY(visible)-r.origin.y)/cell));
            [ink(0xe6e9e7) setFill];
            for(int y=y0;r.origin.y+y*cell<NSMaxY(visible);++y)
                for(int x=x0+((x0+y)&1);r.origin.x+x*cell<NSMaxX(visible);x+=2)
                    NSRectFill(NSMakeRect(r.origin.x+x*cell,r.origin.y+y*cell,cell,cell));
            [NSGraphicsContext restoreGraphicsState];
        }
    }
    [_picture drawInRect:r fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1
            respectFlipped:YES hints:nil];
    [NSGraphicsContext restoreGraphicsState];
}
- (BOOL)canPan {
    return _picture && (NSWidth(self.bounds)>NSWidth(self.visibleRect)+.5 ||
                        NSHeight(self.bounds)>NSHeight(self.visibleRect)+.5);
}
- (void)resetCursorRects {
    if ([self canPan]) [self addCursorRect:self.visibleRect cursor:NSCursor.openHandCursor];
}
- (void)mouseDown:(NSEvent *)e {
    if (!_picture) { [_owner open:nil]; return; }
    if (e.clickCount==2) { [_owner toggleZoom:nil]; return; }
    _grabPoint=e.locationInWindow;
    _initialOrigin=self.visibleRect.origin;
    if ([self canPan]) [NSCursor.closedHandCursor set];
}
- (void)mouseDragged:(NSEvent *)e {
    if (![self canPan]) return;
    [self scrollPoint:NSMakePoint(_initialOrigin.x+_grabPoint.x-e.locationInWindow.x,
                                  _initialOrigin.y+e.locationInWindow.y-_grabPoint.y)];
}
- (void)mouseUp:(NSEvent *)e { [self.window invalidateCursorRectsForView:self]; }
- (void)magnifyWithEvent:(NSEvent *)e { [_owner zoomBy:1+e.magnification]; }
@end

static NSTextField *label(Page *parent, NSString *text, CGFloat size, unsigned color) {
    NSTextField *v=[NSTextField labelWithString:text];
    v.font=[NSFont systemFontOfSize:size]; v.textColor=ink(color);
    v.lineBreakMode=NSLineBreakByTruncatingTail; v.maximumNumberOfLines=1;
    [parent addSubview:v]; return v;
}
static InkButton *button(Page *parent, Studio *target, NSString *title, SEL action) {
    InkButton *b=[[InkButton alloc] initWithFrame:NSZeroRect];
    b.title=title; b.bordered=NO; b.font=[NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    b.target=target; b.action=action; b.focusRingType=NSFocusRingTypeExterior;
    [b setButtonType:NSButtonTypeMomentaryChange]; [parent addSubview:b];
    return b;
}
static void at(NSView *v, CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
    v.frame=NSMakeRect(round(x),round(y),round(w),round(h));
}

@implementation Studio {
    SHWindow *_window;
    Page *_page;
    NSScrollView *_viewport, *_reportBox;
    NSScrollView *_shelf;
    SHStrip *_rail;
    NSURL *_requested;
    NSUInteger _directoryTicket;
    BOOL _previewing;
    Canvas *_canvas;
    NSTextView *_report;
    NSProgressIndicator *_spinner;
    NSPopUpButton *_mode;
    NSTextField *_brand, *_subhead, *_fileHead, *_file, *_size, *_pixels, *_modeHead, *_hint;
    NSTextField *_status, *_zoom, *_help, *_placeholder, *_types, *_scoreNote;
    InkButton *_choose, *_execute, *_reveal, *_less, *_more, *_fit, *_real;
    NSURL *_source, *_saved;
    BOOL _busy, _archive, _fastArchive, _fitting, _terminating;
    NSInteger _encodeMode, _networkMode, _forcedMode;
    CGFloat _scale;
    dispatch_queue_t _worker;
}

- (void)buildMenu {
    NSMenu *main=[[NSMenu alloc] init];
    NSMenu *(^submenu)(NSString *)=^NSMenu *(NSString *name) {
        NSMenu *menu=[[NSMenu alloc] initWithTitle:name];
        [main addItemWithTitle:name action:nil keyEquivalent:@""].submenu=menu;
        return menu;
    };
    NSMenu *app=submenu(appName);
    [app addItemWithTitle:@"关于Mica Studio" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:@"隐藏Mica Studio" action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:@"退出Mica Studio" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu *file=submenu(@"文件");
    [file addItemWithTitle:@"打开…" action:@selector(open:) keyEquivalent:@"o"].target=self;
    [file addItemWithTitle:@"另存结果…" action:@selector(save:) keyEquivalent:@"s"].target=self;
    [file addItemWithTitle:@"关闭窗口" action:@selector(performClose:) keyEquivalent:@"w"];
    NSMenu *edit=submenu(@"编辑");
    [edit addItemWithTitle:@"拷贝" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSMenu *view=submenu(@"显示");
    [view addItemWithTitle:@"适应窗口" action:@selector(fit:) keyEquivalent:@"0"].target=self;
    [view addItemWithTitle:@"实际像素" action:@selector(actual:) keyEquivalent:@"1"].target=self;
    [view addItemWithTitle:@"放大" action:@selector(zoomIn:) keyEquivalent:@"="].target=self;
    [view addItemWithTitle:@"缩小" action:@selector(zoomOut:) keyEquivalent:@"-"].target=self;
    [view addItem:NSMenuItem.separatorItem];
    for(int i=0;i<2;i++){
        unichar arrow=i?NSRightArrowFunctionKey:NSLeftArrowFunctionKey;
        NSMenuItem *item=[view addItemWithTitle:i?@"下一张":@"上一张"
           action:i?@selector(nextPicture:):@selector(prevPicture:)
           keyEquivalent:[NSString stringWithCharacters:&arrow length:1]];
        item.keyEquivalentModifierMask=0;item.target=self;
    }
    NSMenu *help=submenu(@"帮助");
    [help addItemWithTitle:@"图像尺寸与内存预算…" action:@selector(imageLimits:) keyEquivalent:@""].target=self;
    NSApp.mainMenu=main;
}
- (void)imageLimits:(id)sender {
    NSAlert *alert=[NSAlert new];
    alert.messageText=@"图像尺寸与内存预算";
    NSString *limits=[NSString stringWithUTF8String:shlimit::summary().c_str()];
    alert.informativeText=[limits stringByAppendingString:
        @"\n\n压缩和还原前会按当前可用内存及文件大小重新估算。内存充足时支持 16K，总计最多 268435456 像素。"
        @"\n\nWebP 无损模式的单边上限为 16383 像素。SHC 和还原的 PNG 每份最多 512 MiB。较早版本的阅读器可能无法打开大图。"];
    [alert addButtonWithTitle:@"知道了"];
    [alert beginSheetModalForWindow:_window completionHandler:nil];
}
- (void)applicationWillFinishLaunching:(NSNotification *)note {
    _worker=dispatch_queue_create("io.github.tianqijia.mica.studio.codec",DISPATCH_QUEUE_SERIAL);
    _encodeMode=autoMode; _networkMode=1; _forcedMode=-1; _scale=1; _fitting=YES;
    [self buildMenu];
    NSRect screen=NSScreen.mainScreen.visibleFrame;
    NSRect frame=NSMakeRect(0,0,std::min(1180.,screen.size.width*.91),std::min(790.,screen.size.height*.88));
    _window=[[SHWindow alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.title=appName; _window.titleVisibility=NSWindowTitleHidden;
    _window.titlebarAppearsTransparent=YES; _window.backgroundColor=ink(0xfcfbf7);
    _window.appearance=[NSAppearance appearanceNamed:NSAppearanceNameAqua];
    _window.contentMinSize=NSMakeSize(820,580);
    _window.releasedWhenClosed=NO;
    _page=[[Page alloc] initWithFrame:frame]; _page.owner=self;
    _page.autoresizesSubviews=NO;
    _page.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    [_page registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    _window.contentView=_page;
    _brand=label(_page,@"Mica",25,0x24393c); _brand.font=song(25);
    _subhead=label(_page,@"Studio",15,0x4e6265);
    _choose=button(_page,self,@"打开文件…",@selector(open:)); _choose.toolTip=@"⌘O";
    _viewport=[[NSScrollView alloc] initWithFrame:NSZeroRect];
    _viewport.hasVerticalScroller=YES; _viewport.hasHorizontalScroller=YES;
    _viewport.autohidesScrollers=YES; _viewport.scrollerStyle=NSScrollerStyleOverlay;
    _viewport.backgroundColor=ink(0xedece6);
    _viewport.verticalScrollElasticity=NSScrollElasticityNone;
    _viewport.horizontalScrollElasticity=NSScrollElasticityNone;
    _canvas=[[Canvas alloc] initWithFrame:NSZeroRect]; _canvas.owner=self;
    _viewport.documentView=_canvas; [_page addSubview:_viewport];
    _shelf=[[NSScrollView alloc] initWithFrame:NSZeroRect];
    _shelf.backgroundColor=ink(0xf8f7f2);_shelf.hasVerticalScroller=YES;
    _shelf.hasHorizontalScroller=NO;_shelf.autohidesScrollers=YES;
    _shelf.scrollerStyle=NSScrollerStyleOverlay; _shelf.hidden=YES;
    _rail=[[SHStrip alloc] initWithFrame:NSMakeRect(0,0,stripWidth,1)];
    _rail.worker=_worker;
    __weak Studio *weakSelf=self;
    _rail.activate=^(NSInteger i){[weakSelf selectSibling:i];};
    _window.navigate=^BOOL(NSInteger step){
        Studio *owner=weakSelf;
        if(!owner||![owner canBrowse])return NO;
        [owner selectSibling:owner->_rail.current+step];return YES;
    };
    _shelf.toolTip=@"点击定位，使用 ↑ ↓ 或 ← → 切换同目录文件";
    _shelf.documentView=_rail;[_page addSubview:_shelf];
    _placeholder=label(_page,@"将一张图片或档案拖到这里",21,0x365965); _placeholder.font=song(21);
    _types=label(_page,@"静态图像  ·  JPEG XL、WebP 等  ·  SHC",13,0x637571);
    _placeholder.alignment=_types.alignment=NSTextAlignmentCenter;
    _types.toolTip=[imageNames() stringByAppendingString:@"、SHC"];
    _less=button(_page,self,@"−",@selector(zoomOut:)); _more=button(_page,self,@"＋",@selector(zoomIn:));
    _less.accessibilityLabel=@"缩小"; _more.accessibilityLabel=@"放大";
    _zoom=label(_page,@"—",13,0x365965); _zoom.alignment=NSTextAlignmentCenter;
    _fit=button(_page,self,@"适应",@selector(fit:)); _real=button(_page,self,@"100%",@selector(actual:));
    _fit.toolTip=@"适应窗口  ⌘0"; _real.toolTip=@"实际像素  ⌘1";
    _help=label(_page,@"双击切换比例，拖动查看",12,0x666f71); _help.alignment=NSTextAlignmentRight;
    _fileHead=label(_page,@"原文件",13,0x657271);
    _file=label(_page,@"尚未打开文件",17,0x213838);
    _file.font=[NSFont systemFontOfSize:17 weight:NSFontWeightMedium];
    _file.lineBreakMode=NSLineBreakByTruncatingMiddle;
    _pixels=label(_page,@"—",13,0x516566); _size=label(_page,@"",13,0x516566);
    _modeHead=label(_page,@"压缩方式",15,0x294446);
    _mode=[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _mode.autoenablesItems=NO;
    _mode.usesItemFromMenu=YES;
    _scoreNote=label(_page,@"34 幅彩稿 · 历史参考分 · FUS1 = 100 · ◆ 帕累托前沿",11,0x52696c);
    _scoreNote.toolTip=scoreGuide;
    _mode.target=self; _mode.action=@selector(modeChanged:); [_page addSubview:_mode];
    _hint=label(_page,@"",13,0x617171); _hint.maximumNumberOfLines=3;
    _hint.lineBreakMode=NSLineBreakByWordWrapping; _hint.cell.wraps=YES;
    _status=label(_page,@"准备就绪",14,0x365965);
    _spinner=[[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    _spinner.style=NSProgressIndicatorStyleSpinning; _spinner.controlSize=NSControlSizeSmall;
    _spinner.displayedWhenStopped=NO; [_page addSubview:_spinner];
    _reportBox=[NSTextView scrollableTextView]; _reportBox.drawsBackground=NO;
    _reportBox.hasVerticalScroller=YES; _reportBox.autohidesScrollers=YES; _reportBox.borderType=NSNoBorder;
    _report=(NSTextView *)_reportBox.documentView;
    _report.drawsBackground=NO; _report.editable=NO; _report.selectable=YES; _report.richText=NO;
    _report.textContainer.lineFragmentPadding=0; _report.textContainer.widthTracksTextView=YES;
    _report.font=[NSFont systemFontOfSize:13]; _report.textColor=ink(0x46585a);
    _report.string=@"SHC 保留尺寸和每个像素，包括透明处的颜色。\nEXIF、ICC 等元数据不会写入 SHC。\n\n内存充足时支持 16K。在「帮助」中查看预算。";
    [_page addSubview:_reportBox];
    _execute=button(_page,self,@"压缩为 SHC…",@selector(save:)); _execute.primary=YES;
    _execute.font=[NSFont systemFontOfSize:15 weight:NSFontWeightMedium]; _execute.toolTip=@"⌘S";
    _reveal=button(_page,self,@"在访达中显示结果",@selector(reveal:));
    [self configureModes]; [self updateControls]; [self layoutWindow];
    [_window center]; _window.delegate=self;
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [_window makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES]; [self layoutWindow];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return YES; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    if (!_busy) return NSTerminateNow;
    _terminating=YES; _status.stringValue=@"任务完成后退出"; return NSTerminateLater;
}
- (BOOL)windowShouldClose:(NSWindow *)window {
    if (_busy) { [NSApp terminate:nil]; return NO; }
    return YES;
}
- (void)application:(NSApplication *)app openFiles:(NSArray<NSString *> *)paths {
    NSURL *u=paths.count==1 ? [NSURL fileURLWithPath:paths.firstObject] : nil;
    BOOL ok=[self canOpen] && supported(u);
    if (ok) { [_window makeKeyAndOrderFront:nil]; [self loadFile:u]; }
    else NSBeep();
    [app replyToOpenOrPrint:ok ? NSApplicationDelegateReplySuccess : NSApplicationDelegateReplyFailure];
}
- (void)windowDidResize:(NSNotification *)note { [self layoutWindow]; }
- (void)windowDidChangeBackingProperties:(NSNotification *)note { [self layoutWindow]; }
- (void)layoutWindow {
    CGFloat w=NSWidth(_page.bounds),h=NSHeight(_page.bounds),mid=w-sideW,x=mid+24,sw=sideW-48;
    CGFloat y=headH,bottom=h-footH,center=(bottom+y)/2;
    at(_brand,70,16,72,39); at(_subhead,144,27,100,24); at(_choose,w-139,18,115,37);
    const CGFloat reserved=_shelf.hidden?0:stripWidth;
    at(_shelf,0,y,stripWidth,bottom-y);[_rail fitHeight:bottom-y];
    at(_viewport,reserved,y,mid-reserved,bottom-y); at(_placeholder,20,center-8,mid-40,34); at(_types,20,center+31,mid-40,24);
    at(_less,20,bottom+12,33,33); at(_zoom,53,bottom+19,68,21); at(_more,121,bottom+12,33,33);
    at(_fit,169,bottom+12,60,33); at(_real,235,bottom+12,65,33);
    at(_help,308,bottom+20,mid-328,21);
    _help.stringValue=_shelf.hidden?@"双击切换比例，拖动查看":
        [NSString stringWithFormat:@"↑  %ld / %lu  ↓",(long)(_rail.current+1),(unsigned long)_rail.urls.count];
    at(_fileHead,x,y+20,sw,20); at(_file,x,y+46,sw,25);
    at(_pixels,x,y+80,sw,21); at(_size,x,y+101,sw,21);
    at(_modeHead,x+6,y+146,sw-6,22); at(_mode,x-3,y+170,sw+6,30);
    at(_scoreNote,x,y+202,sw,19);
    at(_hint,x,y+224,sw,60); at(_status,x,y+311,sw-28,22); at(_spinner,x+sw-19,y+312,16,16);
    at(_reportBox,x,y+344,sw,h-y-344-(_saved ? 123 : 83));
    at(_reveal,x,h-110,sw,35); at(_execute,x,h-65,sw,44);
    _page.needsDisplay=YES; [self resizePicture:NO];
}
- (void)resizePicture:(BOOL)center {
    NSSize area=_viewport.contentSize, size=_canvas.picture.size;
    if (area.width<=0 || area.height<=0) return;
    NSRect previous=_canvas.visibleRect;
    NSSize old=_canvas.paperSize;
    CGFloat fx=!center && old.width>0 ? (NSMidX(previous)-NSMidX(_canvas.bounds))/old.width : 0;
    CGFloat fy=!center && old.height>0 ? (NSMidY(previous)-NSMidY(_canvas.bounds))/old.height : 0;
    CGFloat backing=_window.backingScaleFactor;
    if (_fitting && size.width && size.height)
        _scale=backing*std::min((area.width-44)/size.width,(area.height-44)/size.height);
    if (_canvas.picture) {
        _zoom.stringValue=[NSString stringWithFormat:_scale<.1 ? @"%.1f%%" : @"%.0f%%",100*_scale];
        size=NSMakeSize(size.width*_scale/backing,size.height*_scale/backing);
    } else { _zoom.stringValue=@"—"; size=NSZeroSize; }
    _canvas.paperSize=size;
    [_canvas setFrameSize:NSMakeSize(std::max(ceil(size.width),area.width),std::max(ceil(size.height),area.height))];
    NSPoint target=NSMakePoint(NSMidX(_canvas.bounds)+fx*size.width-area.width/2,
                               NSMidY(_canvas.bounds)+fy*size.height-area.height/2);
    [_canvas scrollPoint:target]; _canvas.needsDisplay=YES;
    [_window invalidateCursorRectsForView:_canvas];
}
- (void)zoomBy:(CGFloat)factor {
    if (!_canvas.picture) return;
    _fitting=NO;
    _scale=std::clamp(_scale*factor,0.002,32.0); [self resizePicture:NO];
}
- (void)zoomIn:(id)sender { [self zoomBy:1.25]; }
- (void)zoomOut:(id)sender { [self zoomBy:.8]; }
- (void)fit:(id)sender { _fitting=YES; [self resizePicture:YES]; }
- (void)actual:(id)sender { _fitting=NO; _scale=1; [self resizePicture:NO]; }
- (void)toggleZoom:(id)sender { if (_fitting) [self actual:sender]; else [self fit:sender]; }

- (void)configureModes {
    NSArray *modes=@[@"PYM1  ·  并行神经网络（Metal）",@"PYM1  ·  并行神经网络（CPU）",
                     @"CHR1  ·  高压缩彩稿（CPU）",@"DEN1  ·  快速线稿（CPU）",
                     @"CXM  ·  深度彩稿（CPU）",@"PYF1  ·  8 路神经网络（Metal）",
                     @"PYF1  ·  8 路神经网络（CPU）",@"TUR1  ·  极速（CPU 8 线程）",
                     @"FIT1  ·  快速拟合（CPU）",@"PRI1  ·  分区选优（CPU）",
                     @"PRO1  ·  扫描选优",
                     @"FUS1  ·  智能无损",@"DIC1  ·  动态字典",
                     @"QCH1  ·  均衡回归",@"QCH1  ·  精细回归",@"QCH1  ·  快速回归",@"归档  ·  双路选优（慢速解码）",
                     @"MGD1  ·  Metal 逐图训练",@"VIV1  ·  轻量逐图训练",@"HUE1  ·  快速色彩拟合",@"SPD1  ·  CPU 轻量拟合",
                     @"JXL1  ·  JPEG XL 极速（e1）",@"JXL1  ·  JPEG XL 快速（e3）",
                     @"JXL1  ·  JPEG XL 高压缩（e7）",@"WBP1  ·  WebP 无损（z4）",@"自动选优（默认）"];
    [_mode removeAllItems];
    NSArray<NSString *> *shortNames=@[
        @"PYM1 · 网络 Metal",@"PYM1 · 网络 CPU",@"CHR1 · 高压彩稿",@"DEN1 · 快速线稿",
        @"CXM · 深度彩稿",@"PYF1 · 8 路 Metal",@"PYF1 · 8 路 CPU",@"TUR1 · 极速",
        @"FIT1 · 快速拟合",@"PRI1 · 分区选优",@"PRO1 · 扫描选优",@"FUS1 · 智能无损",
        @"DIC1 · 动态字典",@"QCH1 · 均衡回归",@"QCH1 · 精细回归",@"QCH1 · 快速回归",
        @"归档 · 双路选优",@"MGD1 · 逐图训练",@"VIV1 · 轻量训练",@"HUE1 · 色彩拟合",@"SPD1 · 轻量 CPU",
        @"JPEG XL · 极速 e1",@"JPEG XL · 快速 e3",@"JPEG XL · 高压缩 e7",@"WebP · 无损 z4",@"自动选优 · 默认"];
    _scoreNote.hidden=_archive;
    if (!_archive) {
        NSAttributedString *head=scoreRow(@"FUS1 = 100 · 越高越好",-1);
        [_mode addItemWithTitle:head.string];
        _mode.lastItem.attributedTitle=head;
        _mode.lastItem.tag=-2;
        _mode.lastItem.enabled=NO;_mode.menu.autoenablesItems=NO;
    }
    // Menu order is independent of the stable sh_run mode numbers.
    for (NSInteger i : {autoMode,11,21,22,23,24,18,19,17,20,7,16,12,13,14,15,2,10,8,9,3,4,5,6,0,1}) {
        if (_archive && (_forcedMode>=0 ? i!=_forcedMode : i>1)) continue;
        // The stream selects PYM1 or PYF1. Its menu tags only select the device.
        NSInteger titleIndex=(_archive && _fastArchive && i<2) ? i+5 : i;
        NSString *full=modes[titleIndex];
        NSString *shortName=shortNames[i];
        if(i<shscores::count && shscores::front[i])shortName=[@"◆ " stringByAppendingString:shortName];
        NSAttributedString *row=_archive ? nil : scoreRow(shortName,i);
        [_mode addItemWithTitle:row ? row.string : full];
        NSMenuItem *item=_mode.lastItem;
        item.tag=i;
        if (row) {
            item.attributedTitle=row;
            NSString *description=full;
            if (i<shscores::count) {
                const int *s=shscores::points[i];
                description=[NSString stringWithFormat:@"%@　省空间 %d，压缩速度 %d，打开速度 %d%@",
                             full,s[0],s[1],s[2],shscores::front[i]?@" · 前沿":@""];
                item.toolTip=[description stringByAppendingFormat:@"\n%@",scoreGuide];
            } else {
                description=[full stringByAppendingString:@"　按当前图像试压选取，没有固定参考分。"];
                item.toolTip=description;
            }
            item.accessibilityLabel=description;
        }
    }
    [_mode selectItemWithTag:_archive ? (_forcedMode>=0 ? _forcedMode : _networkMode) : _encodeMode];
    if (_archive) _modeHead.stringValue=@"解压方式";
    else _modeHead.attributedStringValue=scoreRow(@"压缩方式",-1);
    _execute.title=_archive ? @"还原为 PNG…" : @"压缩为 SHC…";
    [self updateHint];
}
- (void)updateHint {
    if (_archive && _forcedMode>=21 && _forcedMode<=24)
        _hint.stringValue=@"此 SHC 档案需 Studio 1.5 或更高版本打开。还原为 PNG 时会核对全部像素和透明度。";
    else if (_archive && _forcedMode>=17 && _forcedMode<=19)
        _hint.stringValue=@"图内已保存模型参数。使用 CPU 整数运算，读取时无需训练或调用 GPU。";
    else if (_archive && _forcedMode==11)
        _hint.stringValue=@"FUS1 智能无损。自动重建字典并校验像素，适合日常快速打开。";
    else if (_archive && _forcedMode==7)
        _hint.stringValue=@"TUR1 档案使用 CPU 进行 8 线程解压，结果另存为 PNG。";
    else if (_archive) _hint.stringValue=_forcedMode>=0 ?
        @"已根据档案格式选择 CPU 解码。还原后会另存为 PNG。" :
        @"同一神经网络档案可在 Metal 与 CPU 间切换。切换时将重新解码预览。";
    else _hint.stringValue=@[
        @"使用 Metal 加速神经网络。生成的 PYM1 档案也能在 CPU 上解压。",
        @"使用与 Metal 版相同的 PYM1 网络，适合没有可用图形加速的设备。",
        @"优先节省彩稿的存储空间，适合归档。处理时间较长。",
        @"适合轮廓清晰、留白较多的线稿。使用 CPU 处理。",
        @"使用 CPU 深入分析彩稿中的纹理与色彩，处理时间较长。",
        @"使用 Metal 运行 8 路并行神经网络。PYF1 档案也能在 CPU 上解压。",
        @"使用 CPU 运行 8 路并行神经网络。PYF1 档案也能用 Metal 解压。",
        @"在线预测与并行处理。适合大量文件的快速编码与解码。",
        @"快速拟合每幅图的颜色与纹理。参数随档案保存，解码无需训练。",
        @"每个条带独立挑选预测器，适合色块和纹理混合的插画。",
        @"比较颜色顺序与扫描方向，保存最小码流。解码只执行一次。",
        @"自动检测图像特征，使用动态字典或基底加逐像素修正。保存前核验全部颜色及透明度。",
        @"按已知邻色建立动态字典。解码时自动重建，不需要外部字典文件。",
        @"并行分析相邻笔触和颜色关系，平衡彩稿大小与处理速度。",
        @"使用更多邻域信息和更少的分区，偏重体积，适合归档高细节彩稿。",
        @"简化预测模型，用更少计算量处理彩色插画。",
        @"优先节省空间。精细回归档案打开较慢，日常看图推荐 FUS1。",
        @"GPU 三轮拟合，CPU 整数解码。适合希望进一步缩小体积的彩稿。",
        @"Metal 两轮拟合，用四个邻近颜色预测笔触。CPU 整数解码，优先提高速度。",
        @"Metal 两轮拟合，对相近颜色加权。CPU 整数解码，兼顾体积与速度。",
        @"仅使用 CPU。稀疏采样拟合，查表预测色彩，适合批量压缩。",
        @"JPEG XL 极速。优先缩短压缩时间，文件可能较大。生成的 SHC 需 Studio 1.5 或更高版本打开。",
        @"JPEG XL 快速。兼顾压缩速度和文件大小。生成的 SHC 需 Studio 1.5 或更高版本打开。",
        @"JPEG XL 高压缩。花更多时间尝试减小文件。生成的 SHC 需 Studio 1.5 或更高版本打开。",
        @"WebP 无损。单边最多 16383 像素，保留透明处的颜色。生成的 SHC 需 Studio 1.5 或更高版本打开。",
        @"局部试压后，预计体积相差不超过 2% 时选更快的方式。保存前逐像素复核。选用 JPEG XL 或 WebP 时需 Studio 1.5 或更高版本打开。"
    ][_mode.selectedTag];
    _mode.toolTip=_archive ? _hint.stringValue : [_mode.selectedItem.toolTip stringByAppendingFormat:@"\n%@",_hint.stringValue];
    _hint.toolTip=_mode.toolTip;
}
- (void)modeChanged:(id)sender {
    if (_busy) return;
    if (!_archive) _encodeMode=_mode.selectedTag;
    if (_mode.selectedTag<2) _networkMode=_mode.selectedTag;
    else if (_mode.selectedTag==5 || _mode.selectedTag==6) _networkMode=_mode.selectedTag-5;
    [self updateHint];
    if (_archive && _source) [self run:nil action:2];
}
- (void)updateControls {
    BOOL ready=_canvas.picture!=nil;
    _choose.enabled=!_busy; _mode.enabled=!_busy && _forcedMode<0;
    _execute.enabled=ready && !_busy;
    _less.enabled=_more.enabled=_real.enabled=_fit.enabled=ready;
    _reveal.hidden=_saved==nil; _reveal.enabled=!_busy;
    _help.hidden=!ready; _placeholder.hidden=_types.hidden=ready || _busy;
    _canvas.showDropTarget=!ready && !_busy;
    if (_busy) [_spinner startAnimation:nil]; else [_spinner stopAnimation:nil];
}
- (BOOL)canOpen { return _window && !_busy && !_window.attachedSheet; }
- (BOOL)canBrowse {
    return !_terminating && !_window.attachedSheet && (!_busy||_previewing) && _rail.urls.count>1;
}
- (void)selectSibling:(NSInteger)i {
    if(![self canBrowse] || i<0 || i>=(NSInteger)_rail.urls.count)return;
    NSURL *next=_rail.urls[i];[_rail show:i];
    if(_busy){
        // Only keep the most recent request during a burst of key repeats.
        _requested=next;
        [self layoutWindow];return;
    }
    if(![_source.path isEqualToString:next.path])[self displayFile:next];
}
- (void)nextPicture:(id)sender {[self selectSibling:_rail.current+1];}
- (void)prevPicture:(id)sender {[self selectSibling:_rail.current-1];}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
    if(item.action==@selector(nextPicture:))return [self canBrowse] && _rail.current+1<(NSInteger)_rail.urls.count;
    if(item.action==@selector(prevPicture:))return [self canBrowse] && _rail.current>0;
    if (item.action==@selector(open:)||item.action==@selector(imageLimits:)) return [self canOpen];
    if (item.action==@selector(save:)) return [self canOpen] && _execute.enabled;
    return _canvas.picture!=nil;
}
- (void)open:(id)sender {
    if (![self canOpen]) return;
    NSOpenPanel *panel=NSOpenPanel.openPanel;
    panel.canChooseDirectories=NO; panel.allowsMultipleSelection=NO; panel.prompt=@"打开";
    panel.allowedContentTypes=[imageTypes() arrayByAddingObject:archiveType()];
    panel.message=[imageNames() stringByAppendingString:@"、SHC"];
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result==NSModalResponseOK) [self loadFile:panel.URL];
    }];
}
- (void)loadFile:(NSURL *)url {
    if (_busy || !supported(url)) return;
    const NSUInteger ticket=++_directoryTicket;
    _requested=nil;_shelf.hidden=YES;_rail.paused=YES;[_rail reset:@[] at:-1];
    [self displayFile:url];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{@autoreleasepool{
        NSArray<NSURL*> *siblings=siblingImages(url);
        NSInteger index=[siblings indexOfObjectPassingTest:^BOOL(NSURL *item,NSUInteger,BOOL *){
            return [item.lastPathComponent isEqualToString:url.lastPathComponent];
        }];
        dispatch_async(dispatch_get_main_queue(),^{
            if(ticket!=self->_directoryTicket||index==NSNotFound||siblings.count<2)return;
            self->_shelf.hidden=NO;[self layoutWindow];
            [self->_rail reset:siblings at:index];[self layoutWindow];
            [self->_rail requestVisible];
        });
    }});
}
- (void)displayFile:(NSURL*)url {
    _source=url; _saved=nil;
    _archive=[url.pathExtension.lowercaseString isEqualToString:@"shc"];
    _forcedMode=-1; _fastArchive=NO;
    _fileHead.stringValue=_archive ? @"SHC" : @"原图";
    _file.stringValue=url.lastPathComponent; _file.toolTip=url.path;
    _window.title=[NSString stringWithFormat:@"%@ — %@",url.lastPathComponent,appName];
    _size.stringValue=@""; _pixels.stringValue=@"正在读取…";
    if(_shelf.hidden)_canvas.picture=nil;
    _fitting=YES;
    [self configureModes]; [self run:nil action:2];
}
- (void)save:(id)sender {
    if (![self canOpen] || !_execute.enabled) return;
    NSSavePanel *panel=NSSavePanel.savePanel;
    panel.canCreateDirectories=YES; panel.extensionHidden=NO; panel.canSelectHiddenExtension=NO;
    panel.allowedContentTypes=@[_archive ? UTTypePNG : archiveType()];
    panel.prompt=_archive ? @"还原" : @"压缩"; panel.directoryURL=_source.URLByDeletingLastPathComponent;
    NSString *base=_source.lastPathComponent.stringByDeletingPathExtension;
    panel.nameFieldStringValue=[base stringByAppendingString:_archive ? @"-restored.png" : @".shc"];
    panel.message=@"请选择新的文件名，已有文件将保留。";
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result==NSModalResponseOK) [self run:panel.URL action:self->_archive ? 1 : 0];
    }];
}
- (void)reveal:(id)sender {
    if (_saved) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[_saved]];
}
- (void)report:(NSString *)text status:(NSString *)status error:(BOOL)failed {
    _status.textColor=ink(failed ? 0xa64337 : 0x365965); _status.stringValue=status;
    _report.string=text ?: @""; [_report scrollRangeToVisible:NSMakeRange(0,0)];
    _report.toolTip=text;
}
- (void)run:(NSURL *)destination action:(int)action {
    if (_busy || !_source || (action!=2 && !destination)) return;
    const auto started=std::chrono::steady_clock::now();
    BOOL preview=action==2;
    _busy=YES; _previewing=preview;_rail.paused=YES; _saved=nil;
    [self report:preview ? @"正在读取图像数据。" : @"正在本机处理，可以继续缩放和查看画面。"
          status:preview ? @"正在生成预览…" : (_archive ? @"正在解压…" : @"正在压缩…") error:NO];
    [self updateControls]; [self layoutWindow];
    int selected=_archive && _forcedMode>=0 ? 1 : (int)_mode.selectedTag;
    NSURL *source=_source;
    BOOL archive=_archive;
    dispatch_async(_worker, ^{ @autoreleasepool {
        NSString *inputBytes=preview ? fileSize(source) : nil;
        char message[8192]={};
        int rc=1;
        NSImage *image=nil;
        NSBitmapImageRep *thumb=nil;
        @try {
            if (preview) {
                PreviewPair pair;
                rc=sh_preview(source.fileSystemRepresentation,selected,copyPair,&pair,message,sizeof(message));
                PreviewFrame& frame=pair.full;
                thumb=pair.thumbnail.bitmap;
                if (!rc && frame.bitmap) {
                    // NSImage retains the rep. The main-queue block retains the image.
                    image=[[NSImage alloc] initWithSize:frame.bitmap.size];
                    [image addRepresentation:frame.bitmap];
                }
                if (!rc && !image) {
                    rc=1; snprintf(message,sizeof(message),"无法分配预览图像内存。");
                }
            } else if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
                snprintf(message,sizeof(message),"目标文件已存在。请另选文件名，原文件已保留。");
            } else {
                rc=sh_run(source.fileSystemRepresentation,destination.fileSystemRepresentation,
                          selected,action,message,sizeof(message));
            }
        } @catch (NSException *ex) {
            rc=1; image=nil;
            snprintf(message,sizeof(message),"%s",ex.reason.UTF8String ?: "文件读取失败。");
        }
        message[sizeof(message)-1]=0;
        NSString *detail=[NSString stringWithUTF8String:message];
        if (!detail.length) detail=rc ? @"请检查文件格式和读写权限。" : @"已完成。";
        if (!rc && preview && !archive) detail=[detail stringByAppendingString:@"\n\n保留解码后的颜色、透明度与尺寸。EXIF 朝向、ICC 和原文件编码不写入 SHC。"];
        if (!rc && !preview) detail=[detail stringByAppendingFormat:@"\n\n%@  ·  %@",destination.lastPathComponent,fileSize(destination)];
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_busy=NO;self->_previewing=NO;
            NSURL *pending=self->_requested;self->_requested=nil;
            if(pending && !self->_terminating && ![pending.path isEqualToString:source.path]){
                [self displayFile:pending];return;
            }
            if (archive && preview && !rc) {
                // The codec returns the validated magic at the start of its report.
                // Reading it here avoids opening the source a second time.
                NSDictionary *cpu=@{@"CHR1":@2, @"DEN1":@3, @"SHC1":@4, @"CXM1":@4,
                                    @"TUR1":@7, @"FIT1":@8, @"PRI1":@9, @"PRO1":@10,
                                    @"FUS1":@11, @"DIC1":@12, @"QCH1":@13, @"MGD1":@17, @"VIV1":@18, @"HUE1":@19, @"SPD1":@20,
                                    @"JXL1":@21, @"WBP1":@24};
                NSString *inner=[detail hasPrefix:@"SRA1 · "]?[detail substringFromIndex:@"SRA1 · ".length]:detail;
                NSString *magic=inner.length>=4 ? [inner substringToIndex:4] : @"";
                NSNumber *forced=cpu[magic];
                if ([magic isEqualToString:@"QCH1"]) {
                    if ([detail containsString:@"精细回归"]) forced=@14;
                    if ([detail containsString:@"快速回归"]) forced=@15;
                } else if ([magic isEqualToString:@"JXL1"]) {
                    if ([detail containsString:@"JPEG XL · e3"]) forced=@22;
                    if ([detail containsString:@"JPEG XL · e7"]) forced=@23;
                }
                self->_forcedMode=forced ? forced.integerValue : -1;
                self->_fastArchive=[magic isEqualToString:@"PYF1"];
                [self configureModes];
            }
            if (preview) {
                self->_size.stringValue=[NSString stringWithFormat:@"%@    ·    %@",source.pathExtension.uppercaseString,inputBytes];
                self->_canvas.picture=image;
                if(thumb)[self->_rail remember:thumb forURL:source];
                self->_pixels.stringValue=image ? [NSString stringWithFormat:@"%.0f × %.0f  像素",image.size.width,image.size.height] : @"无法预览";
                self->_fitting=YES;
            } else if (!rc) self->_saved=destination;
            NSString *title=rc ? @"处理失败" : preview ? @"预览就绪" : (archive ? @"已还原 PNG" : @"已保存 SHC");
            [self report:detail status:title error:rc!=0];
            [self updateControls]; [self layoutWindow];
            if (preview) [self resizePicture:YES];
            // Optional local smoke-test telemetry. Never log paths, names or pixel data.
            if (preview && !rc && image && std::getenv("SHC_TIMING")) {
                [self->_window displayIfNeeded];
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
                std::fprintf(stderr,"SHC preview %s %dx%d display-ready %.2f ms\n",
                    archive?[detail substringToIndex:4].UTF8String:"RGB",
                    int(image.size.width),int(image.size.height),ms);
                std::fflush(stderr);
            }
            if(!self->_terminating){self->_rail.paused=NO;[self->_rail requestVisible];}
            if (self->_terminating) {
                self->_terminating=NO;
                [NSApp replyToApplicationShouldTerminate:rc==0];
            }
        });
    }});
}
@end

int main(int argc, const char *argv[]) {
    if (argc>=2) {
        if (!strcmp(argv[1],"--cli")) return sh_cli(argc-1, argv+1);
        if (!strcmp(argv[1],"--image-types-json")) {
            @autoreleasepool {
                NSArray *names=[imageTypes() valueForKey:@"identifier"];
                NSData *json=[NSJSONSerialization dataWithJSONObject:names options:0 error:nil];
                if(!json.length || !names.count)return 1;
                return fwrite(json.bytes,1,json.length,stdout)==json.length?0:1;
            }
        }
        if (!strcmp(argv[1],"--formats") || !strcmp(argv[1],"--limits") || !strcmp(argv[1],"--help") || !strcmp(argv[1],"-h") || !strcmp(argv[1],"--version"))
            return sh_cli(argc, argv);
    }
    @autoreleasepool {
        NSApplication *app=[NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        __attribute__((objc_precise_lifetime)) Studio *delegate=[Studio new];
        app.delegate=delegate;
        [app run];
    }
    return 0;
}
