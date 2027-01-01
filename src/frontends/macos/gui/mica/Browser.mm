#import "Browser.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface MCMember ()
@property(copy) NSString *name;
@property(weak) MCMember *parent;
@property(strong) NSMutableArray<MCMember *> *children, *folders;
@property uint64_t total, stored;
@property NSUInteger markedBelow, catalogIndex;
@end
@implementation MCMember
@end

// The archive path is an opaque UTF-8 key. Never standardize, fold case or
// use a host filesystem URL to decide which item will be extracted.
static NSData *pathKey(NSString *path) {
    return [path dataUsingEncoding:NSUTF8StringEncoding];
}
static NSString *sizeText(uint64_t n) {
    return [NSByteCountFormatter stringFromByteCount:(int64_t)n countStyle:NSByteCountFormatterCountStyleFile];
}
static NSImage *typeIcon(MCMember *m) {
    if (m.directory) return [NSImage imageNamed:NSImageNameFolder];
    static NSCache<NSString *,NSImage *> *icons;
    if (!icons) { icons=[NSCache new]; icons.countLimit=96; }
    NSString *ext=m.name.pathExtension.lowercaseString;
    NSImage *icon=[icons objectForKey:ext];
    if (!icon) {
        UTType *type=ext.length ? [UTType typeWithFilenameExtension:ext] : nil;
        icon=[NSWorkspace.sharedWorkspace iconForContentType:type ?: UTTypeData];
        if (icon) [icons setObject:icon forKey:ext];
    }
    return icon;
}
static NSColor *selectionFill(BOOL sidebar) {
    if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast)
        return [NSColor.controlAccentColor colorWithAlphaComponent:0.4];
    NSAppearanceName mode=[NSAppearance.currentDrawingAppearance bestMatchFromAppearancesWithNames:
        @[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]];
    if ([mode isEqualToString:NSAppearanceNameDarkAqua])
        return [NSColor.controlAccentColor colorWithAlphaComponent:sidebar?0.46:0.30];
    return sidebar ? [NSColor colorWithSRGBRed:171./255 green:209./255 blue:250./255 alpha:0.88]
                   : [NSColor colorWithSRGBRed:211./255 green:231./255 blue:252./255 alpha:1];
}
static CGFloat sizeColumn(CGFloat width, NSInteger mode) {
    if (width<290) return 0;
    return mode==2 || width<490 ? 96 : 128;
}
static CGFloat storedColumn(CGFloat width, NSInteger mode) {
    return width>=490 && mode!=2 ? 128 : 0;
}
static NSTextField *label(CGFloat pt) {
    NSTextField *v=[NSTextField labelWithString:@""];
    v.font=[NSFont systemFontOfSize:pt];
    v.lineBreakMode=NSLineBreakByTruncatingMiddle;
    v.maximumNumberOfLines=1;
    return v;
}
static NSScrollView *scroller(NSView *document) {
    NSScrollView *s=[[NSScrollView alloc] initWithFrame:document.frame];
    s.drawsBackground=NO;
    s.borderType=NSNoBorder;
    s.hasVerticalScroller=YES;
    s.automaticallyAdjustsContentInsets=NO;
    s.autohidesScrollers=YES;
    s.documentView=document;
    return s;
}

@interface MCBrowser () <NSOutlineViewDelegate, NSOutlineViewDataSource, NSCollectionViewDataSource>
- (void)sortBy:(NSButton *)sender;
- (void)focusIndex:(NSInteger)index extend:(BOOL)extend;
- (void)openFocused;
- (void)moveBy:(NSInteger)offset extend:(BOOL)extend;
- (void)changeMark:(MCMember *)member;
@end

@interface MCDirectoryRow : NSTableRowView
@end
@implementation MCDirectoryRow
- (void)drawSelectionInRect:(NSRect)rect {
    [selectionFill(YES) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:8 yRadius:8] fill];
}
- (NSBackgroundStyle)interiorBackgroundStyle { return NSBackgroundStyleNormal; }
@end

// A fixed grid calculates only the rows intersecting the clip view. List
// and compact presentations are one-column grids over the same entries.
@interface MCMemberLayout : NSCollectionViewLayout
@property NSInteger mode, columns;
@property CGFloat width, step;
@end
@implementation MCMemberLayout
- (void)prepareLayout {
    [super prepareLayout];
    _width=MAX(1,self.collectionView.enclosingScrollView.contentSize.width);
    _columns=_mode==1 ? MAX(1,(NSInteger)(_width/138)) : 1;
    _step=_mode==1 ? 116 : _mode==2 ? 26 : 36;
}
- (BOOL)shouldInvalidateLayoutForBoundsChange:(NSRect)bounds {
    return bounds.size.width!=_width;
}
- (NSSize)collectionViewContentSize {
    NSInteger n=self.collectionView.numberOfSections?[self.collectionView numberOfItemsInSection:0]:0;
    NSInteger columns=MAX(1,_columns);
    return NSMakeSize(_width,8+_step*((n+columns-1)/columns));
}
- (NSCollectionViewLayoutAttributes *)layoutAttributesForItemAtIndexPath:(NSIndexPath *)path {
    NSInteger columns=MAX(1,_columns), col=path.item%columns;
    CGFloat x=floor(_width*col/columns);
    NSCollectionViewLayoutAttributes *a=[NSCollectionViewLayoutAttributes layoutAttributesForItemWithIndexPath:path];
    a.frame=NSMakeRect(x,4+_step*(path.item/columns),floor(_width*(col+1)/columns)-x,_step);
    return a;
}
- (NSArray *)layoutAttributesForElementsInRect:(NSRect)rect {
    if (_step<=0 || !self.collectionView.numberOfSections) return @[];
    NSInteger first=MAX(0,(NSInteger)floor((NSMinY(rect)-4)/_step))*_columns;
    NSInteger last=MIN([self.collectionView numberOfItemsInSection:0],(NSInteger)ceil((NSMaxY(rect)-4)/_step)*_columns);
    NSMutableArray *items=[NSMutableArray array];
    for (NSInteger i=first;i<last;++i)
        [items addObject:[self layoutAttributesForItemAtIndexPath:[NSIndexPath indexPathForItem:i inSection:0]]];
    return items;
}
@end

@interface MCMemberCollection : NSCollectionView
@property(weak) MCBrowser *owner;
@end
@implementation MCMemberCollection
- (BOOL)acceptsFirstResponder { return YES; }
- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSIndexPath *path=[self indexPathForItemAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (!path) return;
    [_owner focusIndex:path.item extend:(event.modifierFlags & NSEventModifierFlagShift)!=0];
    if (event.modifierFlags & NSEventModifierFlagCommand) [_owner changeMark:_owner.focused];
    else if (event.clickCount==2) [_owner openFocused];
}
- (void)selectAll:(id)sender { [_owner selectAllVisible]; }
- (void)keyDown:(NSEvent *)event {
    NSString *key=event.charactersIgnoringModifiers;
    if (!key.length) { [super keyDown:event]; return; }
    BOOL extend=(event.modifierFlags & NSEventModifierFlagShift)!=0;
    NSInteger step=MAX(1,((MCMemberLayout *)self.collectionViewLayout).columns);
    switch ([key characterAtIndex:0]) {
        case NSUpArrowFunctionKey: [_owner moveBy:-step extend:extend]; break;
        case NSDownArrowFunctionKey: [_owner moveBy:step extend:extend]; break;
        case NSLeftArrowFunctionKey: [_owner moveBy:-1 extend:extend]; break;
        case NSRightArrowFunctionKey: [_owner moveBy:1 extend:extend]; break;
        case ' ': [_owner openFocused]; break;
        case '\r': case NSEnterCharacter:
            if (_owner.focused.directory) [_owner openFocused];
            else [_owner changeMark:_owner.focused];
            break;
        case 'x': case 'X': [_owner changeMark:_owner.focused]; break;
        case 'a': case 'A':
            if (event.modifierFlags & NSEventModifierFlagCommand) [_owner selectAllVisible];
            else [super keyDown:event];
            break;
        default: [super keyDown:event];
    }
}
@end

@interface MCMemberCell : NSView
@property(weak) MCBrowser *owner;
@property(strong) MCMember *member;
@property NSInteger mode;
- (void)refreshMark:(NSControlStateValue)state focused:(BOOL)focused;
- (void)configure:(MCMember *)member mode:(NSInteger)mode fullPath:(BOOL)full;
@end
@implementation MCMemberCell {
    NSImageView *_icon;
    NSTextField *_name, *_original, *_stored;
    NSButton *_check;
    BOOL _checked, _focused;
}
- (instancetype)initWithFrame:(NSRect)rect {
    if ((self=[super initWithFrame:rect])) {
        _icon=[NSImageView new]; _icon.imageScaling=NSImageScaleProportionallyUpOrDown;
        _name=label(14); _original=label(14); _stored=label(14);
        _check=[NSButton buttonWithTitle:@"" target:self action:@selector(toggle:)];
        _check.bordered=NO; _check.imagePosition=NSImageOnly;
        _check.imageScaling=NSImageScaleProportionallyUpOrDown;
        for (NSView *v in @[_icon,_name,_original,_stored,_check]) [self addSubview:v];
    }
    return self;
}
- (BOOL)isFlipped { return YES; }
// File labels and icons share the row action. The mark is an independent button.
- (NSView *)hitTest:(NSPoint)point {
    NSView *target=[super hitTest:point];
    return !target || target==_check ? target : self;
}
- (void)mouseDown:(NSEvent *)event {
    [self.enclosingScrollView.documentView mouseDown:event];
}
- (void)toggle:(id)sender {
    [self.window makeFirstResponder:self.enclosingScrollView.documentView];
    [_owner changeMark:_member];
}
- (void)refreshMark:(NSControlStateValue)state focused:(BOOL)focused {
    _checked=state==NSControlStateValueOn; _focused=focused;
    NSString *symbol=_checked?@"checkmark.circle.fill":state==NSControlStateValueMixed?@"minus.circle.fill":@"circle";
    NSImage *image=[NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    _check.image=[image imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:16 weight:NSFontWeightRegular]];
    _check.contentTintColor=state==NSControlStateValueOff?NSColor.tertiaryLabelColor:NSColor.controlAccentColor;
    _check.toolTip=_checked?@"取消选择":@"选择提取";
    _check.accessibilityLabel=[NSString stringWithFormat:@"%@ %@",_check.toolTip,_member.path];
    self.needsDisplay=YES;
}
- (void)configure:(MCMember *)member mode:(NSInteger)mode fullPath:(BOOL)full {
    _member=member; _mode=mode;
    _name.stringValue=full?member.path:member.name;
    _name.font=[NSFont systemFontOfSize:mode==0?14:13];
    _name.alignment=mode==1?NSTextAlignmentCenter:NSTextAlignmentLeft;
    _icon.image=typeIcon(member);
    _original.stringValue=sizeText(member.total);
    _stored.stringValue=sizeText(member.stored);
    _original.font=_stored.font=[NSFont monospacedDigitSystemFontOfSize:mode==0?14:12 weight:NSFontWeightRegular];
    _stored.toolTip=@"共享批次的存储大小按原始大小分摊";
    self.toolTip=[NSString stringWithFormat:@"%@\n原始大小 %@ · 存储大小 %@（共享批次按比例分摊）",member.path,_original.stringValue,_stored.stringValue];
    self.needsLayout=YES;
}
- (void)layout {
    [super layout];
    CGFloat w=NSWidth(self.bounds),h=NSHeight(self.bounds);
    BOOL gallery=_mode==1, compact=_mode==2;
    CGFloat orig=sizeColumn(w,_mode), stored=storedColumn(w,_mode);
    _original.hidden=gallery || !orig; _stored.hidden=gallery || !stored;
    CGFloat cy=floor(h/2);
    _check.frame=NSMakeRect(compact?7:12,gallery?8:cy-11,22,22);
    if (gallery) {
        _icon.frame=NSMakeRect(floor(w/2)-31,12,62,62);
        _name.frame=NSMakeRect(10,82,MAX(0,w-20),20);
    } else {
        CGFloat start=compact?54:84, icon=compact?17:22;
        _icon.frame=NSMakeRect(compact?31:50,floor(cy-icon/2),icon,icon);
        _name.frame=NSMakeRect(start,cy-9,MAX(0,w-orig-stored-start-12),19);
        _original.frame=NSMakeRect(w-orig-stored+8,cy-9,MAX(0,orig-16),19);
        _stored.frame=NSMakeRect(w-stored+8,cy-9,MAX(0,stored-16),19);
    }
}
- (void)drawRect:(NSRect)rect {
    BOOL gallery=_mode==1;
    NSRect bounds=NSInsetRect(self.bounds,6,gallery?4:0.5);
    NSBezierPath *path=[NSBezierPath bezierPathWithRoundedRect:bounds xRadius:8 yRadius:8];
    if (_checked) { [selectionFill(NO) setFill]; [path fill]; }
    else if (!gallery) {
        [NSColor.separatorColor setFill];
        NSRectFill(NSMakeRect(10,NSHeight(self.bounds)-0.5,MAX(0,NSWidth(self.bounds)-20),0.5));
    }
    if (_focused) {
        [[NSColor.controlAccentColor colorWithAlphaComponent:0.72] setStroke];
        path.lineWidth=1; [path stroke];
    }
}
@end

@interface MCMemberItem : NSCollectionViewItem
@end
@implementation MCMemberItem
- (void)loadView { self.view=[[MCMemberCell alloc] initWithFrame:NSMakeRect(0,0,200,36)]; }
@end

@interface MCBrowserBody : NSView
@property(strong) MCMemberCollection *grid;
@property(strong) MCMemberLayout *gridLayout;
@property(strong) NSTextField *empty;
- (instancetype)initWithOwner:(MCBrowser *)owner;
- (void)showSort:(NSInteger)column reversed:(BOOL)reversed;
@end
@implementation MCBrowserBody {
    NSScrollView *_scroll;
    NSArray<NSButton *> *_headings;
}
- (BOOL)isFlipped { return YES; }
- (instancetype)initWithOwner:(MCBrowser *)owner {
    if ((self=[super initWithFrame:NSMakeRect(0,0,556,364)])) {
        _grid=[[MCMemberCollection alloc] initWithFrame:self.bounds];
        _grid.owner=owner;
        _grid.autoresizingMask=NSViewWidthSizable;
        _grid.backgroundColors=@[NSColor.textBackgroundColor];
        _grid.accessibilityLabel=@"归档项目";

        _gridLayout=[MCMemberLayout new];
        _grid.collectionViewLayout=_gridLayout;
        [_grid registerClass:MCMemberItem.class forItemWithIdentifier:@"member"];
        _grid.dataSource=owner;
        _scroll=scroller(_grid);
        [self addSubview:_scroll];
        _empty=label(14); _empty.textColor=NSColor.secondaryLabelColor;
        _empty.alignment=NSTextAlignmentCenter;
        [self addSubview:_empty];
        NSMutableArray *titles=[NSMutableArray array];
        for (NSString *s in @[@"名称",@"原始大小",@"存储大小"]) {
            NSButton *b=[NSButton buttonWithTitle:s target:owner action:@selector(sortBy:)];
            b.bordered=NO; b.alignment=NSTextAlignmentLeft; b.tag=titles.count;
            b.font=[NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
            b.imagePosition=NSImageRight;
            b.toolTip=b.tag==2?@"按存储大小排序，共享批次按原始大小分摊":[@"排序 · " stringByAppendingString:s];
            [titles addObject:b]; [self addSubview:b];
        }
        _headings=titles;
    }
    return self;
}
- (void)showSort:(NSInteger)column reversed:(BOOL)reversed {
    for (NSButton *b in _headings) {
        NSImage *arrow=[NSImage imageWithSystemSymbolName:reversed?@"chevron.down":@"chevron.up"
                               accessibilityDescription:reversed?@"降序":@"升序"];
        b.image=column==b.tag?[arrow imageWithSymbolConfiguration:
            [NSImageSymbolConfiguration configurationWithPointSize:9 weight:NSFontWeightMedium]]:nil;
    }
}
- (void)layout {
    [super layout];
    CGFloat w=NSWidth(self.bounds),h=NSHeight(self.bounds);
    NSInteger mode=_gridLayout.mode;
    CGFloat top=mode==1?0:mode==2?26:32;
    _scroll.frame=NSMakeRect(0,top,w,MAX(0,h-top));
    _empty.frame=NSMakeRect(0,MAX(top,(h+top)/2-10),w,20);
    w=_scroll.contentSize.width;
    CGFloat orig=sizeColumn(w,mode), stored=storedColumn(w,mode), left=mode==2?31:42;
    _headings[0].frame=NSMakeRect(left,0,MAX(0,w-orig-stored-left),top);
    _headings[1].frame=NSMakeRect(w-orig-stored+8,0,MAX(0,orig-8),top);
    _headings[2].frame=NSMakeRect(w-stored+8,0,MAX(0,stored-8),top);
    _headings[0].hidden=!top; _headings[1].hidden=!top || !orig; _headings[2].hidden=!top || !stored;
    if (_gridLayout.width!=w) [_gridLayout invalidateLayout];
    self.needsDisplay=YES;
}
- (void)drawRect:(NSRect)rect {
    [NSColor.textBackgroundColor setFill]; NSRectFill(self.bounds);
    CGFloat h=NSMinY(_scroll.frame);
    if (h>0) {
        [NSColor.separatorColor setFill];
        NSRectFill(NSMakeRect(8,h-0.5,MAX(0,NSWidth(self.bounds)-16),0.5));
        for (NSInteger i=1;i<3;i++) if (!_headings[i].hidden)
            NSRectFill(NSMakeRect(NSMinX(_headings[i].frame)-8,8,0.5,h-16));
    }
}
@end

@interface MCLocation : NSObject
@property(strong) MCMember *folder, *focus;
@property(copy) NSString *query;
@property BOOL review;
@property NSPoint offset;
@end
@implementation MCLocation
@end

@implementation MCBrowser {
    NSOutlineView *_tree;
    NSView *_sidebar;
    MCBrowserBody *_panel;
    MCMember *_root, *_folder, *_focused;
    NSInteger _focusIndex, _anchorIndex;
    NSDictionary<NSData *,MCMember *> *_membersByKey;
    NSArray<MCMember *> *_members, *_visibleMembers;
    NSMutableIndexSet *_marked;
    NSArray<NSString *> *_paths;
    uint64_t _bytes;
    NSString *_filter;
    NSMutableArray<MCLocation *> *_back, *_forward;
    NSInteger _sort;
    BOOL _reversed, _review, _syncTree;
}
- (instancetype)init {
    if ((self=[super init])) {
        _tree=[[NSOutlineView alloc] initWithFrame:NSMakeRect(0,0,144,320)];
        _tree.style=NSTableViewStylePlain;
        _tree.backgroundColor=NSColor.clearColor;
        _tree.headerView=nil; _tree.rowHeight=28;
        _tree.intercellSpacing=NSZeroSize;
        _tree.indentationPerLevel=12; _tree.autoresizesOutlineColumn=NO;
        _tree.focusRingType=NSFocusRingTypeNone;
        _tree.accessibilityLabel=@"归档目录";
        NSTableColumn *column=[[NSTableColumn alloc] initWithIdentifier:@"folder"];
        column.minWidth=10; column.width=144; column.resizingMask=NSTableColumnAutoresizingMask;
        [_tree addTableColumn:column]; _tree.outlineTableColumn=column;
        _tree.columnAutoresizingStyle=NSTableViewUniformColumnAutoresizingStyle;
        _tree.dataSource=self; _tree.delegate=self;
        NSScrollView *scroll=scroller(_tree);
        _sidebar=[[NSView alloc] initWithFrame:NSMakeRect(0,0,160,328)];
        scroll.frame=NSInsetRect(_sidebar.bounds,8,4);
        scroll.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
        [_sidebar addSubview:scroll];
        _panel=[[MCBrowserBody alloc] initWithOwner:self];
        _back=[NSMutableArray array]; _forward=[NSMutableArray array];
        _marked=[NSMutableIndexSet indexSet];
        _filter=@""; _visibleMembers=@[];
    }
    return self;
}
- (NSView *)sidebar { return _sidebar; }
- (NSView *)body { return _panel; }
- (MCMember *)focused { return _focused; }
- (NSArray<MCMember *> *)visibleMembers { return _visibleMembers; }
- (NSString *)filter { return _filter; }
- (NSString *)title { return _review?@"已选项目":_folder.name ?: @""; }
- (BOOL)canGoBack { return _back.count>0; }
- (BOOL)canGoForward { return _forward.count>0; }
- (NSString *)summary {
    if (_marked.count)
        return [NSString stringWithFormat:@"已选 %lu 项 · %@",(unsigned long)_marked.count,sizeText(_bytes)];
    if (_filter.length || _review)
        return [NSString stringWithFormat:@"%lu 项",(unsigned long)_visibleMembers.count];
    return [NSString stringWithFormat:@"%lu 项 · %@",(unsigned long)_visibleMembers.count,sizeText(_folder.total)];
}
- (NSArray<NSString *> *)selection {
    if (!_paths) _paths=_marked.count?[[[_members objectsAtIndexes:_marked] valueForKey:@"path"] copy]:@[];
    return _paths;
}
- (void)notify { if (self.onChange) self.onChange(); }
- (void)loadMembers:(NSArray<MCMember *> *)members archiveName:(NSString *)name {
    _syncTree=YES;
    [_back removeAllObjects]; [_forward removeAllObjects]; [_marked removeAllIndexes];
    _paths=nil; _bytes=0; _focused=nil; _focusIndex=_anchorIndex=NSNotFound; _filter=@""; _review=NO;
    _sort=0; _reversed=NO;
    _members=[members copy];
    _root=[MCMember new]; _root.catalogIndex=NSNotFound; _root.path=@""; _root.directory=YES; _root.name=name;
    _root.children=[NSMutableArray array]; _root.folders=[NSMutableArray array];
    _folder=_root;
    NSMutableDictionary *keys=[NSMutableDictionary dictionaryWithCapacity:members.count+1];
    keys[pathKey(@"")]=_root;
    NSUInteger index=0;
    for (MCMember *m in members) {
        m.catalogIndex=index++;
        keys[pathKey(m.path)]=m;
        m.name=m.path.lastPathComponent;
        m.total=m.originalBytes; m.stored=m.storedBytes; m.markedBelow=0;
        if (m.directory) { m.children=[NSMutableArray array]; m.folders=[NSMutableArray array]; }
    }
    _membersByKey=keys;
    for (MCMember *m in members) {
        NSRange slash=[m.path rangeOfString:@"/" options:NSBackwardsSearch|NSLiteralSearch];
        m.parent=slash.location==NSNotFound?_root:keys[pathKey([m.path substringToIndex:slash.location])];
        [m.parent.children addObject:m];
        if (m.directory) [m.parent.folders addObject:m];
        else for (MCMember *p=m.parent;p;p=p.parent) {
            p.total+=m.originalBytes; p.stored+=m.storedBytes;
        }
    }
    [_tree reloadData]; [_tree expandItem:_root];
    _syncTree=NO;
    [self refresh];
}
- (NSInteger)outlineView:(NSOutlineView *)view numberOfChildrenOfItem:(MCMember *)item {
    return item?item.folders.count:(_root?1:0);
}
- (id)outlineView:(NSOutlineView *)view child:(NSInteger)index ofItem:(MCMember *)item {
    return item?item.folders[index]:_root;
}
- (BOOL)outlineView:(NSOutlineView *)view isItemExpandable:(MCMember *)item {
    return item.folders.count>0;
}
- (NSTableRowView *)outlineView:(NSOutlineView *)view rowViewForItem:(MCMember *)item {
    MCDirectoryRow *row=[view makeViewWithIdentifier:@"dirRow" owner:nil];
    if (!row) { row=[MCDirectoryRow new]; row.identifier=@"dirRow"; }
    return row;
}
- (NSView *)outlineView:(NSOutlineView *)view viewForTableColumn:(NSTableColumn *)col item:(MCMember *)item {
    NSTableCellView *cell=[view makeViewWithIdentifier:@"dirCell" owner:nil];
    if (!cell) {
        cell=[[NSTableCellView alloc] initWithFrame:NSMakeRect(0,0,120,28)];
        cell.identifier=@"dirCell";
        NSImageView *icon=[[NSImageView alloc] initWithFrame:NSMakeRect(0,4,20,20)];
        [cell addSubview:icon]; cell.imageView=icon;
        NSTextField *name=label(14);
        name.frame=NSMakeRect(26,5,94,19); name.autoresizingMask=NSViewWidthSizable;
        [cell addSubview:name]; cell.textField=name;
    }
    cell.toolTip=item==_root?item.name:item.path;
    cell.textField.stringValue=item.name;
    cell.textField.font=[NSFont systemFontOfSize:14 weight:item==_root?NSFontWeightSemibold:NSFontWeightMedium];
    cell.imageView.image=item==_root?[NSImage imageWithSystemSymbolName:@"shippingbox.fill" accessibilityDescription:@"归档"]:typeIcon(item);
    cell.imageView.contentTintColor=item==_root?NSColor.systemBrownColor:nil;
    return cell;
}
- (void)outlineViewSelectionDidChange:(NSNotification *)note {
    if (_syncTree || _tree.selectedRow<0) return;
    MCMember *folder=[_tree itemAtRow:_tree.selectedRow];
    if (folder) [self enterDirectory:folder.path];
}
- (void)syncDirectory {
    _syncTree=YES;
    if (_review || _filter.length) [_tree deselectAll:nil];
    else {
        NSMutableArray *parents=[NSMutableArray array];
        for (MCMember *p=_folder.parent;p;p=p.parent) [parents addObject:p];
        for (MCMember *p in parents.reverseObjectEnumerator) [_tree expandItem:p];
        NSInteger row=[_tree rowForItem:_folder];
        if (row>=0) {
            [_tree selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
            [_tree scrollRowToVisible:row];
        }
    }
    _syncTree=NO;
}

- (NSInteger)collectionView:(NSCollectionView *)view numberOfItemsInSection:(NSInteger)section {
    return _visibleMembers.count;
}
- (NSControlStateValue)markFor:(MCMember *)m {
    for (MCMember *p=m;p && p!=_root;p=p.parent) if ([_marked containsIndex:p.catalogIndex]) return NSControlStateValueOn;
    return m.markedBelow?NSControlStateValueMixed:NSControlStateValueOff;
}
- (NSCollectionViewItem *)collectionView:(NSCollectionView *)view itemForRepresentedObjectAtIndexPath:(NSIndexPath *)indexPath {
    MCMemberItem *item=[view makeItemWithIdentifier:@"member" forIndexPath:indexPath];
    MCMemberCell *cell=(MCMemberCell *)item.view;
    MCMember *m=_visibleMembers[indexPath.item];
    cell.owner=self;
    [cell configure:m mode:_panel.gridLayout.mode fullPath:_filter.length || _review];
    [cell refreshMark:[self markFor:m] focused:m==_focused];
    return item;
}
- (void)redrawVisible {
    for (MCMemberItem *item in _panel.grid.visibleItems) {
        MCMemberCell *cell=(MCMemberCell *)item.view;
        [cell refreshMark:[self markFor:cell.member] focused:cell.member==_focused];
    }
    [self notify];
}
- (void)sortBy:(NSButton *)sender {
    _reversed=_sort==sender.tag?!_reversed:NO;
    _sort=sender.tag;
    [self refresh];
    [self revealFocus];
}
- (void)refresh {
    NSArray<MCMember *> *source=_review?[_members objectsAtIndexes:_marked]:_filter.length?_members:_folder.children;
    if (_filter.length) {
        source=[source filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(MCMember *m,NSDictionary *){
            return [m.path localizedStandardContainsString:self->_filter];
        }]];
    }
    BOOL full=_review || _filter.length;
    _visibleMembers=[source sortedArrayUsingComparator:^NSComparisonResult(MCMember *a,MCMember *b){
        if (a.directory!=b.directory) return a.directory?NSOrderedAscending:NSOrderedDescending;
        if (self->_reversed) { MCMember *temp=a; a=b; b=temp; }
        if (self->_sort==1 && a.total!=b.total) return a.total<b.total?NSOrderedAscending:NSOrderedDescending;
        if (self->_sort==2 && a.stored!=b.stored) return a.stored<b.stored?NSOrderedAscending:NSOrderedDescending;
        return [(full?a.path:a.name) localizedStandardCompare:(full?b.path:b.name)];
    }] ?: @[];
    _focusIndex=_focused?(NSInteger)[_visibleMembers indexOfObjectIdenticalTo:_focused]:NSNotFound;
    if (_focusIndex==NSNotFound) _focused=nil;
    _anchorIndex=_focusIndex;
    [self syncDirectory];
    _panel.empty.stringValue=_filter.length?@"没有匹配的项目":_review?@"未选择项目":@"文件夹为空";
    _panel.empty.hidden=_visibleMembers.count>0;
    [_panel showSort:_sort reversed:_reversed];
    [_panel.grid reloadData];
    [_panel.grid scrollPoint:NSZeroPoint];
    [self notify];
}
- (void)revealFocus {
    if (_focused) [_panel.grid scrollToItemsAtIndexPaths:
        [NSSet setWithObject:[NSIndexPath indexPathForItem:_focusIndex inSection:0]]
        scrollPosition:NSCollectionViewScrollPositionNearestHorizontalEdge];
}
- (MCLocation *)location {
    MCLocation *page=[MCLocation new];
    page.folder=_folder; page.query=_filter; page.review=_review; page.focus=_focused;
    page.offset=_panel.grid.visibleRect.origin;
    return page;
}
- (void)restoreFrom:(NSMutableArray<MCLocation *> *)from pushTo:(NSMutableArray<MCLocation *> *)to {
    MCLocation *page=from.lastObject;
    if (!page) return;
    [to addObject:[self location]]; [from removeLastObject];
    _folder=page.folder; _filter=page.query; _review=page.review; _focused=page.focus;
    [self refresh];
    [_panel.grid scrollPoint:page.offset];
}
- (void)goBack { [self restoreFrom:_back pushTo:_forward]; }
- (void)goForward { [self restoreFrom:_forward pushTo:_back]; }
- (void)enterDirectory:(NSString *)path {
    MCMember *folder=_membersByKey[pathKey(path ?: @"")];
    if (!folder.directory || (_folder==folder && !_review && !_filter.length)) return;
    [_back addObject:[self location]]; [_forward removeAllObjects];
    _folder=folder; _review=NO; _filter=@""; _focused=nil;
    [self refresh];
}
- (void)showSelection {
    if (_review) { [self goBack]; return; }
    if (!_marked.count) return;
    [_back addObject:[self location]]; [_forward removeAllObjects];
    _review=YES; _filter=@""; [self refresh];
}
- (void)setFilter:(NSString *)query {
    if ([_filter isEqualToString:query ?: @""]) return;
    _filter=[query copy] ?: @"";
    [self refresh];
}
- (void)setViewMode:(NSInteger)mode {
    if (_panel.gridLayout.mode==mode || mode<0 || mode>2) return;
    _panel.gridLayout.mode=mode;
    [_panel.gridLayout invalidateLayout];
    _panel.needsLayout=YES;
    [_panel.grid reloadData];
    [self revealFocus];
    [self notify];
}
- (void)openFocused {
    if (_focused.directory) [self enterDirectory:_focused.path];
    else if (_focused && self.onPreview) self.onPreview(_focused);
}
- (void)moveBy:(NSInteger)offset extend:(BOOL)extend {
    NSInteger n=_visibleMembers.count;
    if (!n) return;
    NSInteger index=_focused?_focusIndex+offset:0;
    [self focusIndex:MAX(0,MIN(n-1,index)) extend:extend];
    [self revealFocus];
}
- (void)focusIndex:(NSInteger)index extend:(BOOL)extend {
    if (index<0 || index>=(NSInteger)_visibleMembers.count) return;
    _focused=_visibleMembers[index]; _focusIndex=index;
    if (extend && _anchorIndex!=NSNotFound) {
        for (NSInteger i=MIN(index,_anchorIndex);i<=MAX(index,_anchorIndex);i++)
            [self include:_visibleMembers[i]];
    } else _anchorIndex=index;
    [self redrawVisible];
}

// Only roots live in _marked. A covered child can be unchecked without
// dropping siblings by expanding just the branch from its selected parent.
- (void)markRoot:(MCMember *)member selected:(BOOL)selected {
    if (selected) { [_marked addIndex:member.catalogIndex]; _bytes+=member.total; }
    else { [_marked removeIndex:member.catalogIndex]; _bytes-=member.total; }
    for (MCMember *p=member.parent;p;p=p.parent) {
        if (selected) ++p.markedBelow;
        else --p.markedBelow;
    }
    _paths=nil;
}
- (void)include:(MCMember *)member {
    if ([self markFor:member]==NSControlStateValueOn) return;
    if (member.markedBelow) {
        NSMutableArray *todo=[NSMutableArray arrayWithObject:member];
        while (todo.count) {
            MCMember *dir=todo.lastObject;
            [todo removeLastObject];
            for (MCMember *m in dir.children) {
                if ([_marked containsIndex:m.catalogIndex]) [self markRoot:m selected:NO];
                else if (m.markedBelow) [todo addObject:m];
            }
        }
    }
    [self markRoot:member selected:YES];
}
- (void)changeMark:(MCMember *)member {
    if (!member) return;
    MCMember *cover=member;
    while (cover && cover!=_root && ![_marked containsIndex:cover.catalogIndex]) cover=cover.parent;
    if (cover && cover!=_root) {
        [self markRoot:cover selected:NO];
        for (MCMember *node=member;node!=cover;node=node.parent)
            for (MCMember *sibling in node.parent.children)
                if (sibling!=node) [self markRoot:sibling selected:YES];
    } else [self include:member];
    if (_review && !_marked.count) [self goBack];
    else if (_review) [self refresh];
    else [self redrawVisible];
}
- (void)togglePath:(NSString *)path {
    if (path.length) [self changeMark:_membersByKey[pathKey(path)]];
}
- (void)clearSelection {
    for (MCMember *m in [_members objectsAtIndexes:_marked])
        for (MCMember *p=m.parent;p;p=p.parent) p.markedBelow=0;
    [_marked removeAllIndexes]; _paths=nil; _bytes=0;
    if (_review) [self goBack]; else [self redrawVisible];
}
- (void)selectAllVisible {
    for (MCMember *m in _visibleMembers) [self include:m];
    [self redrawVisible];
}
@end
