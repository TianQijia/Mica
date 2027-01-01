#import "Composer.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace {
NSTextField *label(NSString *text, CGFloat size, NSFontWeight weight = NSFontWeightRegular) {
    NSTextField *field = [NSTextField labelWithString:text];
    field.font = [NSFont systemFontOfSize:size weight:weight];
    field.lineBreakMode = NSLineBreakByTruncatingMiddle;
    field.maximumNumberOfLines = 1;
    return field;
}

NSImage *symbol(NSString *name, CGFloat size) {
    NSImage *icon = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    return [icon imageWithSymbolConfiguration:
        [NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightRegular]];
}

NSImage *fileIcon(NSURL *url, BOOL folder) {
    if (folder) return [NSImage imageNamed:NSImageNameFolder];
    UTType *type = url.pathExtension.length ? [UTType typeWithFilenameExtension:url.pathExtension] : nil;
    return [NSWorkspace.sharedWorkspace iconForContentType:type ?: UTTypeData];
}

NSString *sizeLabel(long long bytes) {
    if (bytes == 0) return @"0 B";
    return bytes < 0 ? @"—" : [NSByteCountFormatter stringFromByteCount:bytes countStyle:NSByteCountFormatterCountStyleFile];
}

// Size only the regular files the archive will include. A failed enumeration
// leaves the total unknown, never a misleading partial sum.
long long directoryBytes(NSURL *root, NSProgress *task) {
    NSArray *keys = @[NSURLIsDirectoryKey, NSURLIsRegularFileKey, NSURLFileSizeKey];
    __block BOOL failed = NO;
    NSDirectoryEnumerator<NSURL *> *entries = [NSFileManager.defaultManager
        enumeratorAtURL:root includingPropertiesForKeys:keys options:0
        errorHandler:^BOOL(NSURL *, NSError *) { failed = YES; return NO; }];
    long long total = 0;
    for (NSURL *file in entries) @autoreleasepool {
        if (task.cancelled) return -1;
        NSDictionary *values = [file resourceValuesForKeys:keys error:nil];
        if ([values[NSURLIsDirectoryKey] boolValue] || [file.lastPathComponent.lowercaseString isEqual:@".ds_store"]) continue;
        NSNumber *size = values[NSURLFileSizeKey];
        if (![values[NSURLIsRegularFileKey] boolValue] || ![size isKindOfClass:NSNumber.class] ||
            size.longLongValue < 0 || size.longLongValue > LLONG_MAX - total) return -1;
        total += size.longLongValue;
    }
    return !entries || failed ? -1 : total;
}

CGFloat sizeColumn(CGFloat width) { return MIN(166, width * .37); }
} // namespace

@interface MCComposer () <NSTableViewDelegate, NSTableViewDataSource>
- (void)layoutBody;
@end

@interface MCComposerBody : NSView
@property(nonatomic, weak) MCComposer *owner;
@end

@implementation MCComposerBody
- (BOOL)isFlipped { return YES; }
- (void)layout { [super layout]; [self.owner layoutBody]; }
- (void)drawRect:(NSRect)dirty {
    [NSColor.textBackgroundColor setFill];
    NSRectFill(self.bounds);
}
@end

@interface MCSourceTable : NSTableView
@property(nonatomic, weak) MCComposer *owner;
@end

@implementation MCSourceTable
- (void)keyDown:(NSEvent *)event {
    NSString *key = event.charactersIgnoringModifiers;
    if ([key isEqual:@"\177"] || [key isEqual:@"\uf728"]) {
        [self.owner removeFocused];
    } else if ([key isEqual:@" "] && self.owner.image && self.owner.onPreview) {
        self.owner.onPreview();
    } else {
        [super keyDown:event];
    }
}
@end

@interface MCSourceRow : NSTableRowView
@property(nonatomic) BOOL inSidebar;
@end

@implementation MCSourceRow
- (NSBackgroundStyle)interiorBackgroundStyle { return NSBackgroundStyleNormal; }
- (void)drawSelectionInRect:(NSRect)dirty {
    BOOL dark = [[NSAppearance.currentDrawingAppearance bestMatchFromAppearancesWithNames:
        @[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
    CGFloat alpha = self.inSidebar ? .31 : .17;
    if (dark || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast) alpha += .14;
    [[NSColor.controlAccentColor colorWithAlphaComponent:alpha] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,0,1) xRadius:8 yRadius:8] fill];
}
@end

@interface MCSourceCell : NSTableCellView
@property(nonatomic, strong) NSTextField *sizeLabel;
@property(nonatomic, strong) NSButton *remove;
@property(nonatomic) BOOL inSidebar;
@end

@implementation MCSourceCell
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        NSImageView *icon = [NSImageView new];
        icon.imageScaling = NSImageScaleProportionallyUpOrDown;
        [self addSubview:icon];
        self.imageView = icon;
        NSTextField *name = label(@"",14,NSFontWeightMedium);
        [self addSubview:name];
        self.textField = name;
        _sizeLabel = label(@"",14);
        [self addSubview:_sizeLabel];
        _remove = [NSButton buttonWithImage:symbol(@"minus.circle",16) target:nil action:NULL];
        _remove.bordered = NO;
        _remove.contentTintColor = NSColor.secondaryLabelColor;
        _remove.toolTip = @"从清单移除";
        [self addSubview:_remove];
    }
    return self;
}
- (void)layout {
    [super layout];
    CGFloat w = NSWidth(self.bounds), y = NSMidY(self.bounds);
    CGFloat x = self.inSidebar ? 9 : 16;
    CGFloat icon = self.inSidebar ? 20 : 24;
    self.imageView.frame = NSMakeRect(x,y-icon/2,icon,icon);
    self.remove.frame = NSMakeRect(w-29,y-13,26,26);
    CGFloat end = self.remove.hidden ? w-8 : w-33;
    if (!self.inSidebar) {
        CGFloat left = w-sizeColumn(w);
        self.sizeLabel.frame = NSMakeRect(left,y-10,MAX(0,end-left),20);
        end = left-8;
    }
    x += icon+8;
    self.textField.frame = NSMakeRect(x,y-10,MAX(0,end-x),20);
}
- (void)drawRect:(NSRect)rect {
    [super drawRect:rect];
    if (!self.inSidebar) {
        [NSColor.separatorColor setFill];
        NSRectFill(NSMakeRect(0, self.isFlipped ? NSHeight(self.bounds)-.5 : 0, NSWidth(self.bounds), .5));
    }
}
@end

@interface MCSourceDrop : NSButton
@property(nonatomic, weak) MCComposer *owner;
@property(nonatomic) BOOL highlightedDrop;
@end

@implementation MCSourceDrop
- (void)drawRect:(NSRect)dirty {
    BOOL active = self.highlightedDrop || self.highlighted;
    NSColor *color = active ? NSColor.controlAccentColor : NSColor.secondaryLabelColor;
    NSBezierPath *box = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,1,1)
                                                     xRadius:16 yRadius:16];
    [[NSColor.controlAccentColor colorWithAlphaComponent:active ? .1 : .025] setFill];
    [box fill];
    [(active ? color : NSColor.tertiaryLabelColor) setStroke];
    CGFloat dash[] = {5,4};
    [box setLineDash:dash count:2 phase:0];
    [box stroke];
    if (self.imagePosition != NSImageAbove) {
        [super drawRect:dirty];
        return;
    }
    // NSButtonCell pins the symbol to the top of a tall button. Center the
    // symbol and caption together without shrinking the clickable drop target.
    NSImageSymbolConfiguration *tint = [NSImageSymbolConfiguration configurationWithPaletteColors:@[color]];
    NSImage *icon = [self.image imageWithSymbolConfiguration:
        [self.image.symbolConfiguration configurationByApplyingConfiguration:tint]];
    NSDictionary *attrs = @{NSFontAttributeName:self.font, NSForegroundColorAttributeName:color};
    NSSize text = [self.title sizeWithAttributes:attrs], image = icon.size;
    CGFloat gap = 8, x = NSMidX(box.bounds);
    CGFloat y = round(NSMidY(box.bounds) - (image.height + gap + text.height)/2);
    CGFloat iconY = self.isFlipped ? y : y + text.height + gap;
    CGFloat textY = self.isFlipped ? y + image.height + gap : y;
    [icon drawInRect:NSMakeRect(round(x-image.width/2),round(iconY),image.width,image.height)
             fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    [self.title drawAtPoint:NSMakePoint(round(x-text.width/2),round(textY)) withAttributes:attrs];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    self.highlightedDrop = self.owner.onDrop && (sender.draggingSourceOperationMask & NSDragOperationCopy);
    self.needsDisplay = YES;
    return self.highlightedDrop ? NSDragOperationCopy : NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    self.highlightedDrop = NO;
    self.needsDisplay = YES;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    [self draggingExited:sender];
    NSArray *urls = [sender.draggingPasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    if (!urls.count || !self.owner.onDrop) return NO;
    self.owner.onDrop(urls);
    return YES;
}
@end

@interface MCSourceImage : NSImageView
@property(nonatomic, weak) MCComposer *owner;
@end

@implementation MCSourceImage
- (void)mouseDown:(NSEvent *)event {
    if (event.clickCount == 2 && self.owner.image && self.owner.onPreview) self.owner.onPreview();
    else [super mouseDown:event];
}
@end

@implementation MCComposer {
    BOOL _images, _syncing;
    MCSourceTable *_queue, *_list;
    NSScrollView *_scroll;
    MCSourceDrop *_drop;
    MCSourceImage *_photo;
    NSTextField *_nameHeader, *_sizeHeader, *_name, *_details, *_modeLabel, *_speedLabel;
    NSBox *_headerRule, *_settings, *_rule;
    NSPopUpButton *_mode, *_speed;
    NSMutableDictionary<NSURL *, NSNumber *> *_bytes;
    NSMutableSet<NSURL *> *_folders;
    NSProgress *_scan;
    dispatch_queue_t _worker;
}

- (MCSourceTable *)tableInScroll:(NSScrollView *)scroll {
    MCSourceTable *table = [[MCSourceTable alloc] initWithFrame:scroll.contentView.bounds];
    table.owner = self;
    table.style = NSTableViewStylePlain;
    table.backgroundColor = NSColor.clearColor;
    table.headerView = nil;
    table.intercellSpacing = NSZeroSize;
    table.allowsMultipleSelection = NO;
    table.allowsEmptySelection = NO;
    table.autoresizingMask = NSViewWidthSizable;
    NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"file"];
    column.resizingMask = NSTableColumnAutoresizingMask;
    column.minWidth = 0;
    column.width = MAX(1, NSWidth(scroll.contentView.bounds));
    [table addTableColumn:column];
    table.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    table.focusRingType = NSFocusRingTypeNone;
    table.delegate = self;
    table.dataSource = self;
    scroll.drawsBackground = NO;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.automaticallyAdjustsContentInsets = NO;
    scroll.documentView = table;
    return table;
}

- (instancetype)init {
    if ((self = [super init])) {
        _worker = dispatch_queue_create("mica.composer.sizes", DISPATCH_QUEUE_SERIAL);
        _sidebar = [[NSView alloc] initWithFrame:NSMakeRect(0,0,160,400)];
        NSScrollView *items = [[NSScrollView alloc] initWithFrame:NSInsetRect(_sidebar.bounds,8,5)];
        items.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [_sidebar addSubview:items];
        _queue = [self tableInScroll:items];
        _queue.target = self;
        _queue.doubleAction = @selector(preview:);
        MCComposerBody *body = [MCComposerBody new];
        body.clipsToBounds = YES;
        body.owner = self;
        _body = body;
        _scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(10,32,500,38)];
        _list = [self tableInScroll:_scroll];
        _list.rowHeight = 38;
        _list.allowsEmptySelection = YES;
        _list.accessibilityLabel = @"待归档文件";
        _nameHeader = label(@"名称",13,NSFontWeightMedium);
        _sizeHeader = label(@"大小",13,NSFontWeightMedium);
        _nameHeader.textColor = _sizeHeader.textColor = NSColor.secondaryLabelColor;
        _headerRule = [NSBox new];
        _headerRule.boxType = NSBoxSeparator;
        _drop = [MCSourceDrop new];
        _drop.owner = self;
        _drop.bordered = NO;
        _drop.target = self;
        _drop.action = @selector(add:);
        _drop.font = [NSFont systemFontOfSize:14 weight:NSFontWeightMedium];
        _drop.contentTintColor = NSColor.secondaryLabelColor;
        _photo = [MCSourceImage new];
        _photo.owner = self;
        _photo.imageScaling = NSImageScaleProportionallyUpOrDown;
        _photo.toolTip = @"双击预览";
        _photo.wantsLayer = YES;
        _name = label(@"",24,NSFontWeightBold);
        _details = label(@"",15);
        _details.textColor = NSColor.secondaryLabelColor;
        _name.alignment = _details.alignment = NSTextAlignmentCenter;
        _settings = [NSBox new];
        _settings.boxType = NSBoxCustom;
        _settings.titlePosition = NSNoTitle;
        _settings.cornerRadius = 12;
        _settings.borderWidth = 1;
        _settings.borderColor = NSColor.separatorColor;
        _settings.fillColor = NSColor.controlBackgroundColor;
        _rule = [NSBox new];
        _rule.boxType = NSBoxSeparator;
        _modeLabel = label(@"模式",15,NSFontWeightMedium);
        _speedLabel = label(@"速度",15,NSFontWeightMedium);
        _mode = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        _speed = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        [_mode addItemsWithTitles:@[@"保留原件",@"仅保留像素"]];
        [_speed addItemsWithTitles:@[@"标准",@"快速"]];
        _mode.accessibilityLabel = @"模式";
        _speed.accessibilityLabel = @"速度";
        for (NSPopUpButton *button in @[_mode,_speed]) {
            button.bordered = NO;
            button.font = [NSFont systemFontOfSize:15];
            button.alignment = NSTextAlignmentRight;
            button.target = self;
            button.action = @selector(options:);
        }
        for (NSView *v in @[_scroll,_nameHeader,_sizeHeader,_headerRule,_drop,_photo,
                            _name,_details,_settings,_rule,_modeLabel,_speedLabel,_mode,_speed]) {
            [_body addSubview:v];
        }
        [self resetForImages:NO];
    }
    return self;
}

- (void)dealloc { [_scan cancel]; }

- (void)setOnDrop:(void (^)(NSArray<NSURL *> *))onDrop {
    _onDrop = [onDrop copy];
    if (_onDrop) [_drop registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    else [_drop unregisterDraggedTypes];
}

- (NSString *)title {
    return _images ? (_focused.lastPathComponent ?: @"创建 GSC") : @"新建归档";
}

- (NSString *)summary {
    NSString *count = [NSString stringWithFormat:_images ? @"%lu 张图片" : @"%lu 项", (unsigned long)_sources.count];
    if (!_sources.count) return count;
    long long total = 0;
    for (NSURL *url in _sources) {
        NSNumber *n = _bytes[url];
        if (!n) return [count stringByAppendingString:@" · 正在计算大小"];
        if (n.longLongValue < 0 || n.longLongValue > LLONG_MAX-total) return count;
        total += n.longLongValue;
    }
    return [NSString stringWithFormat:@"%@ · %@",count,sizeLabel(total)];
}

- (void)resetForImages:(BOOL)images {
    [_scan cancel];
    _images = images;
    _bytes = [NSMutableDictionary dictionary];
    _folders = [NSMutableSet set];
    _sources = @[];
    _focused = nil;
    _pixelMode = _fastMode = NO;
    self.image = nil;
    _queue.rowHeight = images ? 32 : 28;
    _queue.accessibilityLabel = images ? @"图片队列" : @"归档来源";
    _drop.title = images ? @"拖入图片" : @"拖入文件或文件夹";
    _drop.accessibilityLabel = images ? @"添加图片" : @"添加文件或文件夹";
    [self refresh:YES];
}

- (void)addURLs:(NSArray<NSURL *> *)urls {
    NSMutableArray<NSURL *> *sources = [_sources mutableCopy];
    NSMutableSet *paths = [NSMutableSet setWithArray:[sources valueForKey:@"path"]];
    for (NSURL *url in urls) {
        if (!url.isFileURL || !url.path.length || [paths containsObject:url.path]) continue;
        [paths addObject:url.path];
        [sources addObject:url];
        NSDictionary *attrs = [NSFileManager.defaultManager attributesOfItemAtPath:url.path error:nil];
        if ([attrs.fileType isEqual:NSFileTypeDirectory]) [_folders addObject:url];
        else _bytes[url] = attrs[NSFileSize] ?: @(-1);
    }
    if (sources.count == _sources.count) return;
    _sources = [sources copy];
    if (_images && !_focused) _focused = _sources.firstObject;
    if (_pixelMode && !self.canUsePixels) {
        _pixelMode = NO;
        if (_onOptions) _onOptions(NO, _fastMode);
    }
    [self measureFolders];
    [self refresh:YES];
}

- (void)measureFolders {
    [_scan cancel];
    NSMutableSet *unknown = [_folders mutableCopy];
    [unknown minusSet:[NSSet setWithArray:_bytes.allKeys]];
    if (!unknown.count) return;
    NSProgress *scan = [NSProgress progressWithTotalUnitCount:unknown.count];
    _scan = scan;
    __weak MCComposer *weakSelf = self;
    dispatch_async(_worker, ^{
        NSMutableDictionary *sizes = [NSMutableDictionary dictionary];
        for (NSURL *url in unknown) {
            if (scan.cancelled) return;
            sizes[url] = @(directoryBytes(url,scan));
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            MCComposer *owner = weakSelf;
            if (!owner || scan.cancelled) return;
            [owner->_bytes addEntriesFromDictionary:sizes];
            [owner refresh:YES];
        });
    });
}

- (void)removeAtIndex:(NSUInteger)index {
    if (index >= _sources.count) return;
    NSMutableArray *items = [_sources mutableCopy];
    NSURL *url = items[index];
    [items removeObjectAtIndex:index];
    _sources = [items copy];
    [_bytes removeObjectForKey:url];
    [_folders removeObject:url];
    if ([_focused isEqual:url]) {
        _focused = _sources.count ? _sources[MIN(index,_sources.count-1)] : nil;
        self.image = nil;
    }
    if (!_sources.count && _pixelMode) {
        _pixelMode = NO;
        if (_onOptions) _onOptions(NO, _fastMode);
    }
    [self measureFolders];
    [self refresh:YES];
}

- (void)removeFocused {
    if (_focused) [self removeAtIndex:[_sources indexOfObject:_focused]];
}

- (void)moveBy:(NSInteger)delta {
    if (!_sources.count) return;
    NSInteger index = _focused ? (NSInteger)[_sources indexOfObject:_focused] : -1;
    NSInteger target = MAX(0,MIN((NSInteger)_sources.count-1,index + delta));
    [self focus:_sources[target]];
}

- (void)focus:(NSURL *)url {
    if (url == _focused || [url isEqual:_focused]) return;
    _focused = url;
    self.image = nil;
    [self refresh:NO];
}

- (BOOL)canUsePixels {
    if (!_images || !_sources.count) return NO;
    for (NSURL *url in _sources) if (![url.pathExtension.lowercaseString isEqual:@"png"]) return NO;
    return YES;
}

- (void)setCompactMode:(BOOL)value {
    if (_compactMode == value) return;
    _compactMode = value;
    _body.needsLayout = YES;
}
- (void)setPixelMode:(BOOL)value { _pixelMode = value && self.canUsePixels; [_mode selectItemAtIndex:_pixelMode]; }
- (void)setFastMode:(BOOL)value { _fastMode = value; [_speed selectItemAtIndex:_fastMode]; }

- (void)setImage:(NSImage *)image {
    if (_image == image) return;
    _image = image;
    _photo.image = image;
    _body.needsLayout = YES;
}

- (void)options:(NSPopUpButton *)sender {
    self.pixelMode = _mode.indexOfSelectedItem == 1;
    self.fastMode = _speed.indexOfSelectedItem == 1;
    if (_onOptions) _onOptions(_pixelMode, _fastMode);
}

- (void)add:(id)sender { if (_onAdd) _onAdd(); }
- (void)preview:(id)sender { if (_images && _queue.clickedRow >= 0 && _image && _onPreview) _onPreview(); }

- (void)refresh:(BOOL)reload {
    _syncing = YES;
    NSInteger index = _focused ? (NSInteger)[_sources indexOfObject:_focused] : -1;
    for (NSTableView *table in @[_queue,_list]) {
        if (reload) [table reloadData];
        NSInteger row = index + (table == _queue && !_images ? 1 : 0);
        if (row < 0 || row >= table.numberOfRows) {
            [table deselectAll:nil];
        } else {
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
            [table scrollRowToVisible:row];
        }
    }
    _syncing = NO;
    _body.needsLayout = YES;
    if (_onChange) _onChange();
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table {
    if (table == _queue) return _sources.count + (_images ? 0 : 1);
    return _images ? 0 : _sources.count;
}

- (NSTableRowView *)tableView:(NSTableView *)table rowViewForRow:(NSInteger)row {
    MCSourceRow *view = [[MCSourceRow alloc] initWithFrame:NSMakeRect(0,0,144,28)];
    view.inSidebar = table == _queue;
    return view;
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    if (row < 0 || row >= [self numberOfRowsInTableView:table]) return nil;
    BOOL side = table == _queue;
    NSInteger index = row - (side && !_images ? 1 : 0);
    NSURL *url = index < 0 ? nil : _sources[index];
    MCSourceCell *cell = [table makeViewWithIdentifier:@"source" owner:self];
    if (!cell) {
        cell = [[MCSourceCell alloc] initWithFrame:NSMakeRect(0,0,144,28)];
        cell.identifier = @"source";
        cell.inSidebar = side;
        cell.remove.target = self;
        cell.remove.action = @selector(removeRow:);
    }
    cell.textField.stringValue = url.lastPathComponent ?: @"全部文件";
    cell.textField.font = [NSFont systemFontOfSize:side ? 13 : 14 weight:NSFontWeightMedium];
    cell.imageView.image = fileIcon(url, !url || [_folders containsObject:url]);
    cell.toolTip = url.path;
    cell.sizeLabel.hidden = side;
    if (!side && url) {
        NSNumber *bytes = _bytes[url];
        cell.sizeLabel.stringValue = bytes ? sizeLabel(bytes.longLongValue) : @"…";
    }
    cell.remove.hidden = side && !_images;
    cell.remove.accessibilityLabel = [@"移除 " stringByAppendingString:cell.textField.stringValue];
    return cell;
}

- (void)removeRow:(NSButton *)sender {
    NSTableView *table = _images ? _queue : _list;
    NSInteger row = [table rowForView:sender];
    if (row >= 0) [self removeAtIndex:row];
}

- (void)tableViewSelectionDidChange:(NSNotification *)note {
    if (_syncing) return;
    NSTableView *table = note.object;
    if (table.selectedRow < 0) {
        if (table == _list) [self focus:nil];
        return;
    }
    if (table.selectedRow >= [self numberOfRowsInTableView:table]) return;
    NSInteger index = table.selectedRow - (table == _queue && !_images ? 1 : 0);
    [self focus:index < 0 ? nil : _sources[index]];
}

- (void)layoutBody {
    NSScrollView *nav = _queue.enclosingScrollView;
    nav.frame = NSInsetRect(_sidebar.bounds,8,5);
    if (nav.contentSize.width>0) {
        _queue.tableColumns.firstObject.width = nav.contentSize.width;
        [_queue sizeToFit];
    }
    CGFloat w = NSWidth(_body.bounds), h = NSHeight(_body.bounds);
    if (w <= 0 || h <= 0) return;
    BOOL empty = !_sources.count;
    BOOL compact = _images && _compactMode && _sources.count == 1;
    _scroll.hidden = _nameHeader.hidden = _sizeHeader.hidden = _headerRule.hidden = _images || empty;
    _photo.hidden = !_images || empty;
    for (NSView *view in @[_name,_details,_settings,_rule,_modeLabel,_speedLabel,_mode,_speed]) view.hidden = !compact;
    CGFloat listHeight = _images || empty ? 0 : MIN(MAX(0,h-32),_sources.count*38);
    CGFloat spare = h-listHeight-32;
    _drop.hidden = !empty && (_images || spare < 78);
    if (!_drop.hidden) {
        CGFloat room = empty ? h : spare;
        CGFloat height = MIN(164,MAX(0,room-28));
        _drop.frame = NSMakeRect(14,h-(room+height)/2,MAX(0,w-28),height);
        _drop.image = symbol(_images ? @"photo.badge.plus" : @"tray.and.arrow.down", height < 100 ? 20 : 40);
        _drop.imagePosition = height < 100 ? NSImageLeft : NSImageAbove;
    }
    if (empty) return;
    if (!_images) {
        _nameHeader.frame = NSMakeRect(42,6,MAX(0,w-sizeColumn(w)-54),20);
        _sizeHeader.frame = NSMakeRect(w-10-sizeColumn(w-20),6,90,20);
        _headerRule.frame = NSMakeRect(10,31,MAX(0,w-20),1);
        _scroll.frame = NSMakeRect(10,32,MAX(0,w-20),listHeight);
        _list.tableColumns.firstObject.width = MAX(1,_scroll.contentSize.width);
        [_list sizeToFit];
        return;
    }
    _photo.accessibilityLabel = _focused.lastPathComponent;
    _photo.imageFrameStyle = compact ? NSImageFramePhoto : NSImageFrameNone;
    _photo.layer.cornerRadius = compact ? 0 : 3;
    _photo.layer.masksToBounds = !compact;
    if (!compact) {
        _photo.frame = NSMakeRect(12,16,MAX(0,w-24),MAX(0,h-32));
        return;
    }
    CGFloat row = MIN(46,MAX(30,h/6));
    CGFloat photoH = MIN(122,MAX(0,h-2*row-106));
    CGFloat photoW = MIN(186,MAX(0,w-48));
    CGFloat margin = MAX(0,(h-photoH-2*row-84)/3);
    _photo.frame = NSMakeRect((w-photoW)/2,margin,photoW,photoH);
    CGFloat top = NSMaxY(_photo.frame)+10;
    _name.frame = NSMakeRect(24,top,MAX(0,w-48),30);
    _name.stringValue = _focused.lastPathComponent;
    _name.toolTip = _focused.path;
    _details.frame = NSMakeRect(24,top+33,MAX(0,w-48),22);
    NSString *size = sizeLabel(_bytes[_focused].longLongValue);
    NSSize pixels = _image.size;
    _details.stringValue = pixels.width > 0 && pixels.height > 0
        ? [NSString stringWithFormat:@"%.0f × %.0f · %@", pixels.width,pixels.height,size] : size;
    CGFloat x = MAX(24,(w-564)/2), y = h-margin-row*2;
    _settings.frame = NSMakeRect(x,y,MAX(0,w-2*x),row*2);
    _rule.frame = NSMakeRect(x+16,y+row,MAX(0,w-2*x-32),1);
    _modeLabel.frame = NSMakeRect(x+16,y+row/2-11,62,22);
    _speedLabel.frame = NSOffsetRect(_modeLabel.frame,0,row);
    _mode.frame = NSMakeRect(w-x-138,y+row/2-14,126,28);
    _speed.frame = NSOffsetRect(_mode.frame,0,row);
    _mode.enabled = self.canUsePixels;
    [_mode itemAtIndex:1].hidden = !_mode.enabled;
    [_mode selectItemAtIndex:_pixelMode];
    [_speed selectItemAtIndex:_fastMode];
}
@end
