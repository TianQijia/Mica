#import "Preview.h"
#import "PrimaryButton.h"
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#include "../../../../engine/common/image_limits.hpp"
#include <cmath>
#include <memory>
#include <type_traits>

namespace {
using namespace mica::gsc;

template<class T>
auto owned(T value) {
    check(value != nullptr, "无法读取预览图像。");
    return std::unique_ptr<std::remove_pointer_t<T>, decltype(&CFRelease)>(value, CFRelease);
}

// Direct pixels are owned, top-down RGB(A)8, including any row padding.
// Keep the vector alive via the provider instead of copying an entire frame.
auto displayRaster(const Preview& p, CGDataProviderRef data, size_t length) {
    const size_t w = p.width, h = p.height, c = p.channels, row = p.stride;
    check(shlimit::dimensions(w,h) && (c == 3 || c == 4) && row >= w*c && row <= length/h,
          "预览像素尺寸或行距无效。");
    auto color = owned(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    CGBitmapInfo flags = CGBitmapInfo(c == 4 ? kCGImageAlphaLast : kCGImageAlphaNone);
    return owned(CGImageCreate(w,h,8,8*c,row,color.get(),flags,data,nullptr,true,kCGRenderingIntentDefault));
}

// TIFF/JPEG orientation, PNG tRNS and embedded profiles belong to ImageIO.
// Force decoding now, on the worker. Never hand a file URL to the decoder.
auto displayOriginal(CGDataProviderRef data, size_t available, size_t& charge) {
    NSDictionary *uncached = @{(__bridge NSString *)kCGImageSourceShouldCache:@NO};
    auto source = owned(CGImageSourceCreateWithDataProvider(data,(__bridge CFDictionaryRef)uncached));
    check(CGImageSourceGetCount(source.get()) && CGImageSourceGetStatus(source.get()) == kCGImageStatusComplete,
          "预览原件不完整。");
    auto properties = owned(CGImageSourceCopyPropertiesAtIndex(source.get(),0,(__bridge CFDictionaryRef)uncached));
    NSDictionary *fields = (__bridge NSDictionary *)properties.get();
    const size_t w = [fields[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedLongLongValue];
    const size_t h = [fields[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedLongLongValue];
    check(shlimit::dimensions(w,h), "预览原件尺寸无效。");
    // Reserve up to four 32-bit channels before allowing ImageIO to allocate.
    if (w*h > available/16 || !shlimit::fits(w,h,charge))
        throw BudgetError("原件和预览像素超过可用内存预算。");
    NSDictionary *decode = @{
        (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways:@YES,
        (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform:@YES,
        (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize:@(std::max(w,h)),
        (__bridge NSString *)kCGImageSourceShouldCacheImmediately:@YES
    };
    auto raster = owned(CGImageSourceCreateThumbnailAtIndex(source.get(),0,(__bridge CFDictionaryRef)decode));
    const size_t dw = CGImageGetWidth(raster.get()), dh = CGImageGetHeight(raster.get());
    check(CGImageSourceGetStatusAtIndex(source.get(),0) == kCGImageStatusComplete &&
          ((dw == w && dh == h) || (dw == h && dh == w)), "预览图像未能完整解码。");
    const size_t row = CGImageGetBytesPerRow(raster.get());
    if (!row || row > available/dh) throw BudgetError("解码后的图像行距超过可用内存预算。");
    charge += row*dh;
    return raster;
}

NSImage *convertMemory(Bytes&& payload, const Preview *pixels, size_t maxBytes, size_t *cost) {
    if (cost) *cost = 0;
    try {
        @try {
            const size_t length = payload.size();
            size_t charge = payload.capacity();
            check(length, "图像内容为空。");
            if (charge > maxBytes || length > size_t(NSIntegerMax)) throw BudgetError("预览超过内存预算。");
            auto bytes = std::make_unique<Bytes>(std::move(payload));
            auto provider = owned(CGDataProviderCreateWithData(bytes.get(),bytes->data(),length,
                [](void *owner,const void *,size_t) { delete static_cast<Bytes *>(owner); }));
            bytes.release(); // The provider now owns the vector, including on failure below.
            auto raster = pixels ? displayRaster(*pixels,provider.get(),length)
                                 : displayOriginal(provider.get(),maxBytes-charge,charge);
            NSSize size = NSMakeSize(CGImageGetWidth(raster.get()),CGImageGetHeight(raster.get()));
            NSImage *result = [[NSImage alloc] initWithCGImage:raster.get() size:size];
            check(result != nil, "无法创建预览图像。");
            result.cacheMode = NSImageCacheNever;
            if (cost) *cost = charge;
            return result;
        } @catch (NSException *) {
            throw std::runtime_error("系统无法显示这张图片。");
        }
    } catch (const std::bad_alloc&) {
        throw BudgetError("没有足够的内存来显示图片。");
    }
}

} // namespace

NSImage *MCDisplayImage(mica::gsc::Preview&& image, size_t maxBytes, size_t *cost) {
    if (cost) *cost = 0;
    if (!image.pixels() && !image.originalVerified) throw std::runtime_error("预览原件未经校验。");
    return convertMemory(std::move(image.data),image.pixels() ? &image : nullptr,maxBytes,cost);
}

NSImage *MCDisplaySource(mica::gsc::Bytes&& bytes, size_t maxBytes, size_t *cost) {
    return convertMemory(std::move(bytes),nullptr,maxBytes,cost);
}

namespace {
NSGlassEffectView *plate(NSView *parent, CGFloat height) {
    auto view = [[NSGlassEffectView alloc] initWithFrame:NSMakeRect(0,0,height,height)];
    view.cornerRadius = height/2;
    NSView *content = [[NSView alloc] initWithFrame:view.bounds];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    content.wantsLayer = YES;
    content.layer.cornerRadius = height/2;
    view.contentView = content;
    [parent addSubview:view];
    return view;
}

NSTextField *caption(NSView *parent) {
    NSTextField *field = [NSTextField labelWithString:@""];
    field.font = [NSFont systemFontOfSize:14 weight:NSFontWeightMedium];
    field.lineBreakMode = NSLineBreakByTruncatingMiddle;
    field.maximumNumberOfLines = 1;
    field.alignment = NSTextAlignmentCenter;
    [parent addSubview:field];
    return field;
}

NSBox *separator(NSView *parent, NSRect frame) {
    NSBox *box = [[NSBox alloc] initWithFrame:frame];
    box.boxType = NSBoxSeparator;
    [parent addSubview:box];
    return box;
}
} // namespace

@implementation MCPreview {
    NSGlassEffectView *_namePlate, *_actions, *_previous, *_next, *_bar;
    NSTextField *_name, *_format;
    NSButton *_smaller, *_larger, *_percentage, *_export;
    NSBox *_divider;
    // Zoom is always physical display pixels per source pixel. Pan uses points.
    CGFloat _zoom;
    BOOL _fitting, _dragging;
    NSPoint _pan, _lastMouse;
}

- (NSButton *)button:(NSString *)symbol title:(NSString *)title in:(NSView *)parent
               frame:(NSRect)frame action:(SEL)action {
    NSButton *button = [NSButton buttonWithTitle:@"" target:self action:action];
    button.bordered = NO;
    button.contentTintColor = NSColor.labelColor;
    button.frame = frame;
    button.toolTip = title;
    button.accessibilityLabel = title;
    if (symbol) {
        button.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:title];
        button.symbolConfiguration = [NSImageSymbolConfiguration configurationWithPointSize:16 weight:NSFontWeightMedium];
        button.imagePosition = NSImageOnly;
    }
    [parent addSubview:button];
    return button;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.wantsLayer = YES;
    self.accessibilityLabel = @"图片预览";
    _namePlate = plate(self,30);
    [self button:@"arrow.backward" title:@"返回（Esc）" in:_namePlate.contentView
          frame:NSMakeRect(3,0,30,30) action:@selector(closePreview:)];
    _name = caption(_namePlate.contentView);
    _actions = plate(self,30);
    [self button:@"info.circle" title:@"显示信息（⌘I）" in:_actions.contentView
          frame:NSMakeRect(3,0,36,30) action:@selector(showInfo:)];
    separator(_actions.contentView,NSMakeRect(41,6,1,18));
    [self button:@"ellipsis" title:@"更多" in:_actions.contentView
          frame:NSMakeRect(43,0,34,30) action:@selector(more:)];
    _previous = plate(self,32);
    [self button:@"chevron.left" title:@"上一张（←）" in:_previous.contentView
          frame:_previous.bounds action:@selector(previous:)];
    _next = plate(self,32);
    [self button:@"chevron.right" title:@"下一张（→）" in:_next.contentView
          frame:_next.bounds action:@selector(next:)];
    _previous.hidden = _next.hidden = YES;
    _bar = plate(self,44);
    NSView *bar = _bar.contentView;
    _smaller = [self button:@"minus.magnifyingglass" title:@"缩小（⌘−）" in:bar
                      frame:NSMakeRect(12,7,32,30) action:@selector(zoomOut:)];
    _percentage = [self button:nil title:@"适应窗口（⌘0）或实际大小（⌘1）" in:bar
                         frame:NSMakeRect(44,7,56,30) action:@selector(toggleSize:)];
    _percentage.font = [NSFont monospacedDigitSystemFontOfSize:14 weight:NSFontWeightMedium];
    _larger = [self button:@"plus.magnifyingglass" title:@"放大（⌘+）" in:bar
                     frame:NSMakeRect(100,7,32,30) action:@selector(zoomIn:)];
    _divider = separator(bar,NSMakeRect(142,11,1,22));
    _format = caption(bar);
    _export = [MCPrimaryButton new];
    _export.target = self;
    _export.action = @selector(exportFile:);
    _export.image = [NSImage imageWithSystemSymbolName:@"square.and.arrow.down" accessibilityDescription:@"导出原件"];
    _export.font = [NSFont systemFontOfSize:14 weight:NSFontWeightSemibold];
    [bar addSubview:_export];
    self.exportTitle = @"导出原件";
    self.canExport = NO;
    [self fit];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self selector:@selector(contrastChanged:)
        name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification object:nil];
    return self;
}

- (void)contrastChanged:(NSNotification *)notification { self.needsLayout = YES; }
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    self.needsLayout = YES;
}
- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    self.needsLayout = YES;
    self.needsDisplay = YES;
}

- (void)layout {
    [super layout];
    const CGFloat w = NSWidth(self.bounds), h = NSHeight(self.bounds);
    const CGFloat titleW = MIN(MAX(34,w-194), MAX(44,ceil(_name.intrinsicContentSize.width)+62));
    _namePlate.frame = NSMakeRect(90,h-40,titleW,30);
    _name.frame = NSMakeRect(34,5,MAX(0,titleW-45),20);
    _actions.frame = NSMakeRect(w-92,h-40,80,30);
    _previous.frame = NSMakeRect(12,floor(h/2)-16,32,32);
    _next.frame = NSMakeRect(w-44,floor(h/2)-16,32,32);
    const CGFloat formatW = w < 370 || !_format.stringValue.length ? 0 :
        std::clamp(ceil(_format.intrinsicContentSize.width)+24,66.,94.);
    _format.hidden = _divider.hidden = !formatW;
    _format.frame = NSMakeRect(145,12,MAX(0,formatW-4),20);
    const CGFloat actionW = MAX(114,ceil([_export.title sizeWithAttributes:@{NSFontAttributeName:_export.font}].width)+52);
    const CGFloat barW = 143+formatW+actionW+12;
    _export.frame = NSMakeRect(143+formatW,7,actionW,30);
    _bar.frame = NSMakeRect(floor((w-barW)/2),16,barW,44);

    NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
    const BOOL contrast = workspace.accessibilityDisplayShouldIncreaseContrast;
    const BOOL solid = contrast || workspace.accessibilityDisplayShouldReduceTransparency;
    const BOOL dark = [[self.effectiveAppearance bestMatchFromAppearancesWithNames:
        @[NSAppearanceNameDarkAqua,NSAppearanceNameAqua]] isEqual:NSAppearanceNameDarkAqua];
    NSColor *opaque = dark || contrast ? NSColor.windowBackgroundColor :
        [NSColor colorWithSRGBRed:226./255 green:233./255 blue:243./255 alpha:1];
    for (NSGlassEffectView *view in @[_namePlate,_actions,_previous,_next,_bar]) {
        CALayer *layer = view.contentView.layer;
        layer.backgroundColor = solid ? opaque.CGColor : nil;
        layer.borderColor = NSColor.labelColor.CGColor;
        layer.borderWidth = contrast ? 1.5 : 0;
    }
    [self updateGeometry];
}

- (void)setFileTitle:(NSString *)value {
    _fileTitle = [value copy] ?: @"";
    _name.stringValue = _fileTitle;
    _name.toolTip = _fileTitle;
    self.needsLayout = YES;
}
- (void)setFormatTitle:(NSString *)value {
    _formatTitle = [value copy] ?: @"";
    _format.stringValue = _formatTitle;
    _format.toolTip = _formatTitle;
    self.needsLayout = YES;
}
- (void)setExportTitle:(NSString *)value {
    _exportTitle = [value copy] ?: @"";
    _export.title = _export.toolTip = _export.accessibilityLabel = _exportTitle;
    self.needsLayout = YES;
}
- (void)setCanExport:(BOOL)value { _canExport = _export.enabled = value; }
- (void)setHasPrevious:(BOOL)value { _hasPrevious = value; _previous.hidden = !value; }
- (void)setHasNext:(BOOL)value { _hasNext = value; _next.hidden = !value; }
- (void)setImage:(NSImage *)value {
    _dragging = NO;
    _image = value;
    [self fit];
}
- (void)clear { self.image = nil; }

- (CGFloat)backing { return MAX(1,self.window.backingScaleFactor); }
- (CGFloat)fittedZoom {
    if (!_image || NSIsEmptyRect(self.bounds) || _image.size.width <= 0 || _image.size.height <= 0) return 1;
    return self.backing*MIN(NSWidth(self.bounds)/_image.size.width,NSHeight(self.bounds)/_image.size.height);
}

- (NSRect)imageRect {
    const CGFloat scale = self.backing, factor = _zoom/scale;
    const CGFloat w = _image.size.width*factor, h = _image.size.height*factor;
    // Align the origin to the backing grid to avoid interpolating at 1:1.
    return NSMakeRect(round((NSMidX(self.bounds)+_pan.x-w/2)*scale)/scale,
                      round((NSMidY(self.bounds)+_pan.y-h/2)*scale)/scale,w,h);
}

- (void)updateGeometry {
    const CGFloat fit = self.fittedZoom;
    if (_fitting) _zoom = fit;
    const NSRect rect = self.imageRect;
    const CGFloat x = MAX(0,(NSWidth(rect)-NSWidth(self.bounds))/2);
    const CGFloat y = MAX(0,(NSHeight(rect)-NSHeight(self.bounds))/2);
    _pan.x = std::clamp(_pan.x,-x,x);
    _pan.y = std::clamp(_pan.y,-y,y);
    _percentage.enabled = _image != nil;
    _smaller.enabled = _image && _zoom > MIN(fit,.01);
    _larger.enabled = _image && _zoom < MAX(fit,64.);
    NSString *value = !_image ? @"—" : _zoom < .01 ? @"<1%" : [NSString stringWithFormat:@"%.0f%%",_zoom*100];
    if (![_percentage.title isEqual:value]) {
        _percentage.title = value;
        _percentage.accessibilityValue = value;
    }
    [self.window invalidateCursorRectsForView:self];
    self.needsDisplay = YES;
}

- (void)fit {
    _fitting = YES;
    _pan = NSZeroPoint;
    [self updateGeometry];
}
- (void)actualSize {
    _fitting = NO;
    _pan = NSZeroPoint;
    _zoom = 1;
    [self updateGeometry];
}
- (void)zoomBy:(CGFloat)factor at:(NSPoint)anchor {
    if (!_image || !std::isfinite(factor) || factor <= 0) return;
    const CGFloat fit = self.fittedZoom;
    const CGFloat zoom = std::clamp(_zoom*factor,MIN(fit,.01),MAX(fit,64.));
    const CGFloat ratio = zoom/_zoom;
    const CGFloat x = anchor.x-NSMidX(self.bounds), y = anchor.y-NSMidY(self.bounds);
    _pan = NSMakePoint(x-(x-_pan.x)*ratio,y-(y-_pan.y)*ratio);
    _fitting = NO;
    _zoom = zoom;
    [self updateGeometry];
}
- (void)zoomIn:(id)sender { [self zoomBy:1.25 at:NSMakePoint(NSMidX(self.bounds),NSMidY(self.bounds))]; }
- (void)zoomOut:(id)sender { [self zoomBy:.8 at:NSMakePoint(NSMidX(self.bounds),NSMidY(self.bounds))]; }
- (void)toggleSize:(id)sender { if (_fitting) [self actualSize]; else [self fit]; }
- (void)fitImage:(id)sender { [self fit]; }
- (void)actualImage:(id)sender { [self actualSize]; }

- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)dirty {
    [NSColor.controlBackgroundColor setFill];
    NSRectFill(dirty);
    if (!_image) return;
    NSGraphicsContext.currentContext.imageInterpolation = _zoom >= 1 ? NSImageInterpolationNone : NSImageInterpolationHigh;
    [_image drawInRect:self.imageRect fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
               fraction:1 respectFlipped:YES hints:nil];
}

- (BOOL)canPan {
    const NSRect rect = self.imageRect;
    return _image && (NSWidth(rect) > NSWidth(self.bounds)+.01 || NSHeight(rect) > NSHeight(self.bounds)+.01);
}
- (void)resetCursorRects {
    if (self.canPan) [self addCursorRect:self.bounds cursor:_dragging ? NSCursor.closedHandCursor : NSCursor.openHandCursor];
}
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    _lastMouse = [self convertPoint:event.locationInWindow fromView:nil];
    if (event.clickCount == 2 && _image) { [self toggleSize:nil]; return; }
    if (!self.canPan || _lastMouse.y > NSHeight(self.bounds)-44) {
        [self.window performWindowDragWithEvent:event];
        return;
    }
    _dragging = YES;
    [self.window invalidateCursorRectsForView:self];
}
- (void)mouseDragged:(NSEvent *)event {
    if (!_dragging) return;
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _pan.x += pt.x-_lastMouse.x;
    _pan.y += pt.y-_lastMouse.y;
    _lastMouse = pt;
    [self updateGeometry];
}
- (void)mouseUp:(NSEvent *)event {
    _dragging = NO;
    [self.window invalidateCursorRectsForView:self];
}
- (void)magnifyWithEvent:(NSEvent *)event {
    [self zoomBy:1+event.magnification at:[self convertPoint:event.locationInWindow fromView:nil]];
}
- (void)smartMagnifyWithEvent:(NSEvent *)event { if (_image) [self toggleSize:nil]; }
- (void)scrollWheel:(NSEvent *)event {
    if (!_image) return;
    if ((event.modifierFlags & NSEventModifierFlagCommand) || !event.hasPreciseScrollingDeltas) {
        [self zoomBy:std::exp(event.scrollingDeltaY*(event.hasPreciseScrollingDeltas ? .008 : .08))
                  at:[self convertPoint:event.locationInWindow fromView:nil]];
    } else if (self.canPan) {
        _pan.x += event.scrollingDeltaX;
        _pan.y -= event.scrollingDeltaY;
        [self updateGeometry];
    }
}
- (void)swipeWithEvent:(NSEvent *)event {
    if (event.deltaX > 0) [self previous:nil];
    if (event.deltaX < 0) [self next:nil];
}

- (void)closePreview:(id)sender { if (_onClose) _onClose(); }
- (void)cancelOperation:(id)sender { [self closePreview:sender]; }
- (void)showInfo:(id)sender { if (_onInfo) _onInfo(); }
- (void)previous:(id)sender { if (_hasPrevious && _onPrevious) _onPrevious(); }
- (void)next:(id)sender { if (_hasNext && _onNext) _onNext(); }
- (void)exportFile:(id)sender { if (_canExport && _onExport) _onExport(); }
- (void)more:(NSButton *)sender {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"预览"];
    menu.autoenablesItems = NO;
    NSMenuItem *fit = [menu addItemWithTitle:@"适应窗口" action:@selector(fitImage:) keyEquivalent:@"0"];
    NSMenuItem *actual = [menu addItemWithTitle:@"实际大小（100%）" action:@selector(actualImage:) keyEquivalent:@"1"];
    fit.target = actual.target = self;
    fit.enabled = actual.enabled = _image != nil;
    if (_image && _fitting) fit.state = NSControlStateValueOn;
    if (_image && !_fitting && _zoom == 1) actual.state = NSControlStateValueOn;
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"返回" action:@selector(closePreview:) keyEquivalent:@"\033"].target = self;
    menu.itemArray.lastObject.keyEquivalentModifierMask = 0;
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,-4) inView:sender];
}

- (BOOL)handleKey:(NSEvent *)event {
    if (self.hiddenOrHasHiddenAncestor || self.window.attachedSheet || event.charactersIgnoringModifiers.length != 1)
        return NO;
    if (event.modifierFlags & (NSEventModifierFlagOption | NSEventModifierFlagControl)) return NO;
    const BOOL command = event.modifierFlags & NSEventModifierFlagCommand;
    const unichar key = [event.charactersIgnoringModifiers.lowercaseString characterAtIndex:0];
    if (command) {
        if (key == 'i') { [self showInfo:nil]; return YES; }
        if (key == 'e') { [self exportFile:nil]; return YES; }
    } else {
        switch (key) {
            case 27: case ' ': [self closePreview:nil]; return YES;
            case NSLeftArrowFunctionKey: case NSUpArrowFunctionKey: [self previous:nil]; return YES;
            case NSRightArrowFunctionKey: case NSDownArrowFunctionKey: [self next:nil]; return YES;
        }
    }
    if (!_image) return NO;
    switch (key) {
        case '+': case '=': [self zoomIn:nil]; return YES;
        case '-': [self zoomOut:nil]; return YES;
        case '0': [self fit]; return YES;
        case '1': [self actualSize]; return YES;
        default: return NO;
    }
}
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if ((event.modifierFlags & NSEventModifierFlagCommand) && [self handleKey:event]) return YES;
    return [super performKeyEquivalent:event];
}
- (void)keyDown:(NSEvent *)event {
    if (![self handleKey:event]) [super keyDown:event];
}
@end
