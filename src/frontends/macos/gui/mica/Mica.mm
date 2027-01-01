#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import "Browser.h"
#import "Composer.h"
#import "Preview.h"
#import "Jobs.h"
#import "PrimaryButton.h"
#import "SourceCache.h"
#import "Legacy.h"
#import "DocumentVersion.h"
#include "gsa1.hpp"
#include "image_source_types.hpp"
#include "file_io.hpp"
#include <fstream>
#ifdef MC_GUI_TEST
#include <mach/mach.h>
#include "mica_components.inl"
#endif
using namespace mica::gsc;
namespace fs=std::filesystem;
namespace {
enum class Mode {home, archive, inspect, bundle, images};
static fs::path filePath(NSURL *url) {
    check(url.isFileURL && url.fileSystemRepresentation,"需要本地文件。");
    return fs::path(url.fileSystemRepresentation);
}
static NSString *str(const std::string& s){return [NSString stringWithUTF8String:s.c_str()]?:@"";}
static NSString *sizeText(uint64_t size) {
    return [NSByteCountFormatter stringFromByteCount:size countStyle:NSByteCountFormatterCountStyleFile];
}
static BOOL sourceType(NSString *name) {
    NSString *ext=name.pathExtension.lowercaseString;
    return [ext isEqual:@"png"] || [ext isEqual:@"bmp"] ||
        image_source::supportedExtension(std::string(".")+(ext.UTF8String?:""));
}
static NSImage *symbol(NSString *name,NSString *desc) {
    return [NSImage imageWithSystemSymbolName:name accessibilityDescription:desc];
}
static NSTextField *label(CGFloat size,NSFontWeight weight) {
    NSTextField *l=[NSTextField labelWithString:@""];
    l.font=[NSFont systemFontOfSize:size weight:weight];
    l.maximumNumberOfLines=1;l.lineBreakMode=NSLineBreakByTruncatingMiddle;
    return l;
}
static NSButton *button(id target,SEL action,NSString *name,NSString *icon,BOOL primary=NO) {
    if(primary && (action==@selector(primary:) || action==@selector(look:))){
        MCPrimaryButton *b=[MCPrimaryButton new];
        b.title=name;b.target=target;b.action=action;b.image=symbol(icon,name);
        b.toolTip=b.accessibilityLabel=name;
        return b;
    }
    NSButton *b=[NSButton buttonWithTitle:primary?name:@"" target:target action:action];
    b.bezelStyle=NSBezelStyleGlass;b.image=symbol(icon,name);
    b.imagePosition=primary?NSImageLeading:NSImageOnly;
    b.symbolConfiguration=[NSImageSymbolConfiguration configurationWithPointSize:primary?14:15 weight:NSFontWeightMedium];
    b.accessibilityLabel=name;b.toolTip=name;b.font=[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    if(primary){
        b.bezelStyle=NSBezelStyleFlexiblePush;
        b.borderShape=NSControlBorderShapeCapsule;
        b.imageHugsTitle=YES;
    }
    return b;
}
static NSMenuItem *item(NSMenu *m,NSString *title,id target,SEL action,NSString *key=@"") {
    NSMenuItem *i=[m addItemWithTitle:title action:action keyEquivalent:key];i.target=target;return i;
}
static void fitView(NSView *host,NSView *content) {
    if(host.subviews.firstObject!=content)host.subviews=content?@[content]:@[];
    content.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    content.frame=host.bounds;
}
static NSString *message(NSString *raw){
    if([raw containsString:@"exists"]||[raw containsString:@"已存在"])return @"目标已存在，请选择新的名称。";
    if([raw containsString:@"checksum"]||[raw containsString:@"SHA-256"])return @"校验未通过，文件内容可能已损坏。";
    return raw;
}
}
@interface MCRoot:NSView
@property(copy) void (^arrange)(void);
@property(copy) void (^drop)(NSArray<NSURL*>*);
@property(copy) void (^space)(void);
@end
@implementation MCRoot
- (BOOL)isFlipped{return YES;}
- (BOOL)acceptsFirstResponder{return YES;}
- (void)layout{[super layout];if(self.arrange)self.arrange();}
- (void)keyDown:(NSEvent*)event {
    if(event.keyCode==49 && self.space){self.space();return;}
    [super keyDown:event];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return [sender.draggingPasteboard canReadObjectForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}] ? NSDragOperationCopy : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender{
    NSArray *urls=[sender.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    if(!urls.count||!self.drop)return NO;
    self.drop(urls);return YES;
}
@end
@interface MCSurface:NSView
@end
@implementation MCSurface
- (BOOL)isFlipped{return YES;}
- (BOOL)mouseDownCanMoveWindow{return YES;}
- (void)drawRect:(NSRect)rect{[NSColor.controlBackgroundColor setFill];NSRectFill(rect);}
@end

@interface MCDesktop:NSObject<NSApplicationDelegate,NSWindowDelegate,NSSearchFieldDelegate>
@end
@implementation MCDesktop {
    NSWindow *_window;
    MCRoot *_root,*_workspace;
    NSVisualEffectView *_material;
    NSView *_side,*_body,*_landing;
    MCSurface *_surface;
    NSBox *_headRule,*_footRule,*_divider;
    NSTextField *_title,*_note,*_hero,*_detail,*_detail2;
    NSButton *_sidebarButton,*_back,*_forward,*_plus,*_more,*_primary,*_footButton,*_open;
    NSMenu *_budgetMenu;
    NSButton *_look,*_verify,*_newPack,*_newImage;
    NSImageView *_badge;
    NSSearchField *_search;
    NSPopUpButton *_options;
    NSSegmentedControl *_viewMode;
    MCBrowser *_browser;
    MCComposer *_composer;
    MCPreview *_preview;
    MCJobs *_jobs;
    MCSourceCache *_cache;
    NSURL *_url,*_sourceFocus,*_published;
    NSArray<NSURL*> *_documents;
    NSArray<MCMember*> *_pictures;
    MCMember *_member;
    Inspection _info;
    std::optional<std::array<Byte,32>> _index;
    Mode _mode;
    BOOL _legacy,_verified,_immersive,_collapsed,_searching,_resetting,_waitingClose,_pendingQuit;
    NSInteger _layoutMode;
    size_t _displayBytes;
    dispatch_source_t _pressure,_watch;
    std::optional<MCDocumentVersion> _documentVersion;
    BOOL _changed;
    NSString *_status,*_duration;
#ifdef MC_GUI_TEST
    NSString *_testError;
    NSURL *_testDestination;
#endif
}
- (void)buildMenus {
    NSMenu *main=[NSMenu new];
    NSMenu *(^menu)(NSString*)=^NSMenu*(NSString *name){
        NSMenu *sub=[[NSMenu alloc]initWithTitle:name];
        [main addItemWithTitle:name action:nil keyEquivalent:@""].submenu=sub;
        return sub;
    };
    NSMenu *app=menu(@"Mica");
    item(app,@"关于 Mica",NSApp,@selector(orderFrontStandardAboutPanel:));
    [app addItem:NSMenuItem.separatorItem];
    item(app,@"隐藏 Mica",NSApp,@selector(hide:),@"h");
    item(app,@"退出 Mica",NSApp,@selector(terminate:),@"q");
    NSMenu *file=menu(@"文件");
    item(file,@"打开…",self,@selector(open:),@"o");
    item(file,@"新建归档",self,@selector(newPack:),@"n");
    item(file,@"转换图片",self,@selector(newImages:),@"N");
    item(file,@"批量导出 GSC 文件夹…",self,@selector(batchExport:));
    item(file,@"添加…",self,@selector(add:),@"+");
    [file addItem:NSMenuItem.separatorItem];
    item(file,@"提取、导出或创建…",self,@selector(primary:),@"e");
    item(file,@"校验",self,@selector(verify:),@"k");
    item(file,@"关闭文档",self,@selector(home:),@"w");
    NSMenu *edit=menu(@"编辑");
    item(edit,@"剪切",nil,@selector(cut:),@"x");item(edit,@"复制",nil,@selector(copy:),@"c");item(edit,@"粘贴",nil,@selector(paste:),@"v");
    item(edit,@"全选",self,@selector(selectAll:),@"a");item(edit,@"查找",self,@selector(find:),@"f");
    item(edit,@"从清单移除",self,@selector(remove:),@"\x7f");
    NSMenu *view=menu(@"显示");
    item(view,@"切换侧栏",self,@selector(sidebar:),@"s");
    item(view,@"预览",self,@selector(look:),@"p");item(view,@"文件信息",self,@selector(showInfo:),@"i");
    _budgetMenu=[self budgetMenu];
    item(view,@"预览内存上限",nil,nullptr).submenu=_budgetMenu;
    item(view,@"取消任务",self,@selector(stop:),@".");
    NSMenu *window=menu(@"窗口");
    item(window,@"最小化",nil,@selector(performMiniaturize:),@"m");
    item(window,@"缩放",nil,@selector(performZoom:),@"");
    NSApp.windowsMenu=window;NSApp.mainMenu=main;
}
- (void)buildWindow {
    _jobs=[MCJobs new];_cache=[MCSourceCache new];
    _window=[[NSWindow alloc]initWithContentRect:NSMakeRect(0,0,884,552)
       styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable|
       NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskFullSizeContentView
       backing:NSBackingStoreBuffered defer:NO];
    _window.titlebarAppearsTransparent=YES;_window.titleVisibility=NSWindowTitleHidden;
    _window.title=@"Mica";_window.minSize=NSMakeSize(550,410);
    _window.releasedWhenClosed=NO;_window.delegate=self;
    _window.movableByWindowBackground=YES;_window.tabbingMode=NSWindowTabbingModeDisallowed;
    _root=[[MCRoot alloc]initWithFrame:_window.contentView.bounds];
    _root.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    _window.contentView=_root;
    [_root registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    _workspace=[[MCRoot alloc]initWithFrame:_root.bounds];
    [_root addSubview:_workspace];
    _material=[NSVisualEffectView new];_material.material=NSVisualEffectMaterialSidebar;
    _material.blendingMode=NSVisualEffectBlendingModeBehindWindow;
    _material.state=NSVisualEffectStateActive;
    NSView *wash=[[NSView alloc]initWithFrame:NSMakeRect(0,0,180,550)];
    wash.wantsLayer=YES;
    wash.layer.backgroundColor=[NSColor colorWithSRGBRed:.32 green:.70 blue:.93 alpha:.16].CGColor;
    wash.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    [_material addSubview:wash];
    _surface=[MCSurface new];_side=[NSView new];_body=[NSView new];
    _body.clipsToBounds=YES;_surface.clipsToBounds=YES;_side.wantsLayer=YES;_side.layer.backgroundColor=[NSColor colorWithSRGBRed:.29 green:.66 blue:.95 alpha:.16].CGColor;_side.layer.masksToBounds=YES;
    _divider=[NSBox new];_headRule=[NSBox new];_footRule=[NSBox new];
    _divider.boxType=_headRule.boxType=_footRule.boxType=NSBoxSeparator;
    _title=label(16,NSFontWeightSemibold);_note=label(12,NSFontWeightRegular);
    _note.textColor=NSColor.secondaryLabelColor;
    _sidebarButton=button(self,@selector(sidebar:),@"切换侧栏",@"sidebar.left");
    _open=button(self,@selector(open:),@"打开文件",@"folder");
    _back=button(self,@selector(back:),@"后退",@"chevron.left");
    _forward=button(self,@selector(forward:),@"前进",@"chevron.right");
    _plus=button(self,@selector(add:),@"添加文件",@"plus");
    _more=button(self,@selector(more:),@"更多操作",@"ellipsis.circle");
    _primary=button(self,@selector(primary:),@"打开",@"folder",YES);
    _footButton=[NSButton buttonWithTitle:@"" target:self action:@selector(foot:)];
    _footButton.bordered=NO;_footButton.alignment=NSTextAlignmentLeft;
    _footButton.font=[NSFont systemFontOfSize:12];_footButton.lineBreakMode=NSLineBreakByTruncatingMiddle;
    _options=[[NSPopUpButton alloc]initWithFrame:NSZeroRect pullsDown:NO];
    _options.target=self;_options.action=@selector(changeOption:);
    _options.controlSize=NSControlSizeSmall;
    _viewMode=[NSSegmentedControl segmentedControlWithImages:@[symbol(@"list.bullet",@"列表"),symbol(@"square.grid.2x2",@"画廊"),symbol(@"list.dash",@"紧凑")]
                trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(changeView:)];
    _viewMode.controlSize=NSControlSizeSmall;
    _search=[[NSSearchField alloc]initWithFrame:NSZeroRect];_search.delegate=self;
    _search.placeholderString=@"搜索归档";
    _browser=[MCBrowser new];_composer=[MCComposer new];
    _preview=[[MCPreview alloc]initWithFrame:_root.bounds];
    for(NSView *v in @[_material,_surface,_side,_body,_divider,_headRule,_footRule,_title,_note,_sidebarButton,_open,_back,_forward,_plus,_more,_primary,_footButton,_options,_viewMode,_search])[_workspace addSubview:v];
    [_root addSubview:_preview];[_root addSubview:_jobs.panel];
    _landing=[[MCSurface alloc]initWithFrame:_root.bounds];
    _badge=[NSImageView new];_badge.imageScaling=NSImageScaleProportionallyUpOrDown;
    _hero=label(24,NSFontWeightBold);_detail=label(14,NSFontWeightMedium);_detail2=label(13,NSFontWeightRegular);
    _hero.alignment=_detail.alignment=_detail2.alignment=NSTextAlignmentCenter;
    _detail.textColor=_detail2.textColor=NSColor.secondaryLabelColor;
    _look=button(self,@selector(look:),@"预览",@"eye",YES);
    _verify=button(self,@selector(verify:),@"校验",@"checkmark.shield",YES);
    _newPack=button(self,@selector(newPack:),@"新建归档",@"archivebox",YES);
    _newImage=button(self,@selector(newImages:),@"转换图片",@"photo.on.rectangle",YES);
    for(NSButton *b in @[_verify,_newPack,_newImage]){
        b.contentTintColor=NSColor.labelColor;b.bezelColor=nil;
    }
    for(NSView *v in @[_badge,_hero,_detail,_detail2,_look,_verify,_newPack,_newImage])[_landing addSubview:v];
    __weak MCDesktop *w=self;
    _root.arrange=^{[w arrange];};_root.space=^{[w look:nil];};
    _root.drop=^(NSArray *urls){[w dropped:urls];};
    _browser.onChange=^{[w refresh];};_browser.onPreview=^(MCMember *m){[w previewMember:m];};
    _composer.onChange=^{[w sourcesChanged];};_composer.onAdd=^{[w add:nil];};
    _composer.onPreview=^{[w look:nil];};_composer.onDrop=^(NSArray *urls){[w dropped:urls];};
    _composer.onOptions=^(BOOL,BOOL){[w refresh];};
    _preview.onClose=^{[w closePreview];};_preview.onInfo=^{[w showInfo:nil];};
    _preview.onPrevious=^{[w back:nil];};_preview.onNext=^{[w forward:nil];};
    _preview.onExport=^{[w primary:nil];};
    _jobs.onCancel=^{[w purgeImages];};
    _pressure=dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE,0,DISPATCH_MEMORYPRESSURE_WARN|DISPATCH_MEMORYPRESSURE_CRITICAL,dispatch_get_main_queue());
    dispatch_source_set_event_handler(_pressure,^{[w handlePressure];});
    dispatch_resume(_pressure);
    [_window center];[self reset:Mode::home];
}
- (BOOL)composing {return _mode==Mode::bundle||_mode==Mode::images;}
- (BOOL)compact {return _mode==Mode::images && _composer.compactMode && _composer.sources.count==1;}
- (BOOL)busy {return _jobs.busy&&!_jobs.interruptible;}
- (void)arrange {
    CGFloat w=NSWidth(_root.bounds),h=NSHeight(_root.bounds);
    _workspace.frame=_preview.frame=_root.bounds;
    NSSize panel=_jobs.panel.frame.size;
    [_jobs.panel setFrameOrigin:NSMakePoint(round((w-panel.width)/2),round((h-panel.height)/2))];
    BOOL canSide=(_mode==Mode::archive||[self composing])&&![self compact];
    CGFloat s=canSide&&!_collapsed&&w>=666?MIN(236,MAX(160,round(w*.221))):0;
    CGFloat c=w-s;
    _material.hidden=_side.hidden=_divider.hidden=s==0;
    _material.frame=NSMakeRect(0,0,s,h);_side.frame=NSMakeRect(0,48,MAX(s,160),h-48);
    _divider.frame=NSMakeRect(s-1,0,1,h);_surface.frame=NSMakeRect(s,0,c,h);
    _body.frame=NSMakeRect(s,48,c,h-84);
    _headRule.frame=NSMakeRect(s,47,c,1);_footRule.frame=NSMakeRect(s,h-36,c,1);
    _sidebarButton.hidden=!canSide||w<666;
    _sidebarButton.frame=NSMakeRect(s?s-47:85,9,34,30);
    CGFloat left=s?s+12:(_sidebarButton.hidden?87:125);
    _back.hidden=_forward.hidden=!(_mode==Mode::archive||(_mode==Mode::images && _composer.sources.count>1)||_documents.count>1);
    if(!_back.hidden){
        _back.frame=NSMakeRect(left,9,32,30);_forward.frame=NSMakeRect(left+36,9,32,30);left+=78;
    }
    CGFloat right=w-14;
    CGFloat pw=MAX(104,[_primary.title sizeWithAttributes:@{NSFontAttributeName:_primary.font}].width+53);
    _primary.frame=NSMakeRect(right-pw,8,pw,32);right-=pw+10;
    _more.frame=NSMakeRect(right-34,9,34,30);right-=43;
    _open.hidden=_mode==Mode::home||c<600;
    if(!_open.hidden){_open.frame=NSMakeRect(right-34,9,34,30);right-=42;}
    _plus.hidden=![self composing]&&_mode!=Mode::archive;
    if(!_plus.hidden){_plus.frame=NSMakeRect(right-34,9,34,30);right-=42;}
    _title.frame=NSMakeRect(left,12,MAX(10,right-left),24);
    _search.hidden=!_searching;_title.hidden=_searching;
    _search.frame=NSMakeRect(left,9,MAX(65,right-left),30);
    _viewMode.hidden=_mode!=Mode::archive;
    _viewMode.frame=NSMakeRect(w-126,h-31,112,26);
    _options.hidden=![self composing]||[self compact];
    _options.frame=NSMakeRect(w-149,h-31,135,26);
    _footButton.frame=_note.frame=NSMakeRect(s+16,h-29,c-(!_options.hidden?180:!_viewMode.hidden?158:32),22);
    CGFloat cx=c*.5,cy=(h-84)*.5;
    _badge.frame=NSMakeRect(cx-53,cy-127,106,106);
    _hero.frame=NSMakeRect(22,cy-12,c-44,34);
    _detail.frame=NSMakeRect(20,cy+27,c-40,21);_detail2.frame=NSMakeRect(20,cy+52,c-40,20);
    _look.frame=_newPack.frame=NSMakeRect(cx-130,cy+88,124,36);
    _verify.frame=_newImage.frame=NSMakeRect(cx+6,cy+88,124,36);
}
- (BOOL)pngOnly {
    if(!_composer.sources.count)return NO;
    for(NSURL *u in _composer.sources)if(![u.pathExtension.lowercaseString isEqual:@"png"])return NO;
    return YES;
}
- (void)refresh {
    if(_resetting)return;
    BOOL archive=_mode==Mode::archive, home=_mode==Mode::home, image=_mode==Mode::inspect;
    BOOL busy=self.busy;
    NSUInteger count=_composer.sources.count, marked=_browser.selection.count;
    _preview.hidden=!_immersive;_workspace.hidden=_immersive;
    _open.enabled=_plus.enabled=_more.enabled=_options.enabled=_viewMode.enabled=!busy;
    _body.hidden=NO;
    _primary.enabled=!busy&&(!self.composing||count);
    NSString *action=@"打开…",*icon=@"folder",*status=@"";
    _title.stringValue=@"Mica";
    if(archive){
        action=marked?[NSString stringWithFormat:@"提取 %lu 项",(unsigned long)marked]:@"全部提取";
        icon=@"square.and.arrow.down";_title.stringValue=_browser.title;
        status=_browser.summary;
        if(![_search.stringValue isEqual:_browser.filter])_search.stringValue=_browser.filter?:@"";
        _plus.image=symbol(@"magnifyingglass",@"查找");_plus.toolTip=@"搜索归档";
        _plus.accessibilityLabel=@"查找";
        _viewMode.selectedSegment=_layoutMode;
    }else if(self.composing){
        BOOL pictures=_mode==Mode::images;
        icon=pictures?@"square.and.arrow.up":@"doc.zipper";
        action=!pictures?@"创建 GSA":count>1?[NSString stringWithFormat:@"创建 %lu 个 GSC",(unsigned long)count]:@"创建 GSC";
        _title.stringValue=_composer.title;
        status=_composer.summary;
        _plus.image=symbol(@"plus",@"添加文件");_plus.toolTip=@"添加文件";_plus.accessibilityLabel=@"添加文件";
        [_options removeAllItems];
        [_options addItemsWithTitles:pictures?@[@"保留原件",@"仅保留像素"]:@[@"标准",@"快速"]];
        if(pictures){_options.autoenablesItems=NO;[_options itemAtIndex:1].enabled=[self pngOnly];}
        [_options selectItemAtIndex:pictures?_composer.pixelMode:_composer.fastMode];
        _options.accessibilityLabel=pictures?@"保留模式":@"归档速度";
    }else if(image){
        icon=@"square.and.arrow.down";action=_info.hasOriginal()?@"导出原件":@"导出 PNG";
        _title.stringValue=_url.lastPathComponent?:@"";
        status=_verified?@"校验通过":@"内容未校验";
    }
    if(home||image){
        _badge.image=home?NSApp.applicationIconImage:symbol(@"photo.stack",@"图像文件");
        _badge.contentTintColor=home?nil:NSColor.systemBlueColor;
        _hero.stringValue=home?@"Mica":(_url.lastPathComponent?:@"");
        _look.hidden=_verify.hidden=home;_newImage.hidden=_newPack.hidden=image;
        _look.enabled=_verify.enabled=_newPack.enabled=_newImage.enabled=!busy;
        if(home){_detail.stringValue=@"拖入归档、图片或文件夹";_detail2.stringValue=@"";}
        else{
            NSMutableArray *fields=[NSMutableArray array];
            [fields addObject:_legacy?@"SHC":_info.hasOriginal()?[str(_info.extension) substringFromIndex:1].uppercaseString:@"PNG · 像素"];
            if(_info.width&&_info.height)[fields addObject:[NSString stringWithFormat:@"%u × %u",_info.width,_info.height]];
            [fields addObject:sizeText(_info.packed)];
            _detail.stringValue=[fields componentsJoinedByString:@"   ·   "];
            _detail2.stringValue=_info.hasOriginal()?[NSString stringWithFormat:@"原件 %@   ·   %@",sizeText(_info.original),status]:status;
            _hero.toolTip=_url.path;
        }
    }
    _primary.title=action;_primary.image=symbol(icon,action);_primary.toolTip=action;_primary.accessibilityLabel=action;
    BOOL review=archive&&marked&&!_published;
    _footButton.hidden=!review&&!_published;
    _footButton.title=_published?[NSString stringWithFormat:@"在访达中显示  %@",_published.lastPathComponent]:status;
    if(_published && _duration)
        _footButton.title=[NSString stringWithFormat:@"%@  ·  %@",_duration,_footButton.title];
    else if(review && _duration && _status)
        _footButton.title=[NSString stringWithFormat:@"%@  ·  %@  ·  %@",_status,_duration,status];
    _footButton.enabled=!busy;
    _footButton.toolTip=_published?_published.path:@"复核已选项目";
    _note.hidden=!_footButton.hidden;
    _note.stringValue=_status?:(image?@"":status);_note.toolTip=_note.stringValue;
    if(_status && _duration && !_published)
        _note.stringValue=[NSString stringWithFormat:@"%@  ·  %@",_status,_duration];
    NSArray *list=archive?(NSArray*)_pictures:image?_documents:_composer.sources;
    id current=archive?(id)_member:image?_url:_composer.focused;
    NSUInteger i=current?[list indexOfObject:current]:NSNotFound;
    _back.enabled=!busy&&(archive&&!_immersive?_browser.canGoBack:i!=NSNotFound&&i>0);
    _forward.enabled=!busy&&(archive&&!_immersive?_browser.canGoForward:i!=NSNotFound&&i+1<list.count);
    _preview.hasPrevious=_back.enabled;_preview.hasNext=_forward.enabled;
    _preview.canExport=!busy&&_mode!=Mode::images;
    [self arrange];_root.needsLayout=YES;
}
- (void)purgeImages {
    [_preview clear];_displayBytes=0;_composer.image=nil;_sourceFocus=nil;[_cache clear];
}
- (void)handlePressure {
    if(_jobs.interruptible)[_jobs invalidate];
    [self purgeImages];_immersive=NO;_member=nil;_pictures=nil;
    _duration=nil;_status=@"已释放预览内存";[self refresh];
}
- (void)stopWatching {
    if(_watch){dispatch_source_cancel(_watch);_watch=nil;}
    _documentVersion.reset();_changed=NO;
}
- (void)watchDocument {
    int fd=open(_url.fileSystemRepresentation,O_EVTONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)return;
    _watch=dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE,fd,
        DISPATCH_VNODE_WRITE|DISPATCH_VNODE_DELETE|DISPATCH_VNODE_RENAME|DISPATCH_VNODE_ATTRIB|
        DISPATCH_VNODE_EXTEND|DISPATCH_VNODE_REVOKE,dispatch_get_main_queue());
    if(!_watch){close(fd);return;}
    __weak MCDesktop *weak=self;
    dispatch_source_set_event_handler(_watch,^{[weak reloadChangedDocument];});
    dispatch_source_set_cancel_handler(_watch,^{close(fd);});
    dispatch_resume(_watch);
}
- (BOOL)reloadChangedDocument {
    if(!_url || !_documentVersion || _waitingClose || _pendingQuit)return NO;
    if(!_changed && MCDocumentVersion::read(_url)==_documentVersion)return NO;
    _changed=YES;_verified=NO;_status=@"源文件已更改";_published=nil;_duration=nil;
    _immersive=NO;[self purgeImages];
    if(self.busy){
        [_jobs cancel];[self refresh];
    }else{
        NSURL *url=_url;
        NSArray *documents=_documents;
        if(MCDocumentVersion::read(url)){
            [self loadURL:url group:documents preview:NO];
        }else{
            [self reset:Mode::home];
            _status=@"源文件已移动或移除，请重新打开。";[self refresh];
        }
    }
    return YES;
}
- (void)windowDidBecomeKey:(NSNotification*)note {[self reloadChangedDocument];}
- (void)reset:(Mode)mode {
    _resetting=YES;[self stopWatching];
    [_jobs invalidate];[self purgeImages];_index.reset();_url=nil;_published=nil;
    _mode=mode;_info={};_legacy=_verified=_immersive=_collapsed=_searching=NO;
    _status=nil;_duration=nil;_pictures=nil;_documents=nil;_member=nil;_search.stringValue=@"";
    [_browser loadMembers:@[] archiveName:@""];
    [_composer resetForImages:mode==Mode::images];_composer.compactMode=YES;
    fitView(_side,mode==Mode::archive?_browser.sidebar:self.composing?_composer.sidebar:nil);
    fitView(_body,mode==Mode::archive?_browser.body:self.composing?_composer.body:_landing);
    _window.title=@"Mica";_window.representedURL=nil;
    _resetting=NO;
    [_window makeFirstResponder:_root];[self refresh];
}
- (void)error:(NSString*)reason {
    _status=message(reason);_published=nil;
    [self refresh];
#ifdef MC_GUI_TEST
    _testError=reason;return;
#else
    NSAlert *a=[NSAlert new];a.messageText=@"未能完成操作";a.informativeText=_status;
    [a addButtonWithTitle:@"好"];[a beginSheetModalForWindow:_window completionHandler:nil];
#endif
}
- (void)run:(NSString*)name preview:(BOOL)isPreview work:(MCWork)work done:(void(^)(id))done {
    if(self.busy){NSBeep();return;}
    if([self reloadChangedDocument])return;
    _status=nil;_published=nil;_duration=nil;
    [_jobs start:name preview:isPreview work:work done:^(id result,NSString *problem,BOOL cancelled){
        if(self->_waitingClose||self->_pendingQuit){
            if(self->_pendingQuit)[NSApp replyToApplicationShouldTerminate:YES];else [self->_window close];
            return;
        }
        if([self reloadChangedDocument])return;
        if(!isPreview)self->_duration=self->_jobs.durationText;
        if(problem||cancelled){
            [self purgeImages];self->_immersive=NO;
            self->_member=nil;self->_pictures=nil;
            [self->_window makeFirstResponder:self->_root];
            if(cancelled)self->_status=@"已取消";
            else if(self->_mode==Mode::images && isPreview) self->_status=message(problem);
            else [self error:problem];
        }else if(done)done(result);
        [self refresh];
    }];
    [self refresh];
}
- (void)home:(id)sender {
    if(self.busy){[_jobs cancel];return;}
    if(_immersive)[self closePreview];
    else if(_mode==Mode::home)[_window performClose:nil];
    else [self reset:Mode::home];
}
- (void)newPack:(id)sender {if(!self.busy)[self reset:Mode::bundle];}
- (void)newImages:(id)sender {if(!self.busy)[self reset:Mode::images];}
- (void)stop:(id)sender {[_jobs cancel];}
- (void)sidebar:(id)sender {_collapsed=!_collapsed;[self refresh];}
- (void)foot:(id)sender {
    if(_published)[NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[_published]];
    else [_browser showSelection];
}
- (void)selectAll:(id)sender {
    if([_window.firstResponder isKindOfClass:NSText.class])[(NSText*)_window.firstResponder selectAll:sender];
    else if(_mode==Mode::archive&&!_immersive&&!self.busy)[_browser selectAllVisible];
}
- (void)remove:(id)sender {if(self.composing&&!self.busy&&!_immersive)[_composer removeFocused];}
- (void)find:(id)sender {
    if(_mode!=Mode::archive||_immersive)return;
    _searching=!_searching;
    if(!_searching)[_browser setFilter:@""];
    [self refresh];[_root layoutSubtreeIfNeeded];
    [_window makeFirstResponder:_searching?(NSView*)_search:_root];
}
- (void)controlTextDidChange:(NSNotification*)note {if(note.object==_search)[_browser setFilter:_search.stringValue];}
- (void)changeView:(id)sender { _layoutMode=_viewMode.selectedSegment;[_browser setViewMode:_layoutMode]; }
- (void)changeOption:(id)sender {
    if(_mode==Mode::images)_composer.pixelMode=_options.indexOfSelectedItem==1&&[self pngOnly];
    else _composer.fastMode=_options.indexOfSelectedItem==1;
    [self refresh];
}
- (void)clearSelection:(id)sender {[_browser clearSelection];}
- (void)toggleFast:(id)sender {_composer.fastMode=!_composer.fastMode;[self refresh];}
- (void)toggleCompact:(id)sender {_composer.compactMode=!_composer.compactMode;[self refresh];}
- (void)setBackend:(NSMenuItem*)sender {
    _jobs.backend=static_cast<Backend>(sender.tag);
    if(_jobs.interruptible)[_jobs invalidate];[self refresh];
}
- (NSMenu*)budgetMenu {
    NSMenu *menu=[NSMenu new];
    for(NSInteger mib:{64,128,192}){
        NSMenuItem *option=item(menu,[NSString stringWithFormat:@"%ld MiB",mib],self,@selector(setBudget:));
        option.tag=mib;
        option.state=(_jobs.imageLimit==(size_t(mib)<<20));
    }
    return menu;
}
- (void)setBudget:(NSMenuItem*)sender {
    if(sender.tag!=64 && sender.tag!=128 && sender.tag!=192)return;
    const size_t bytes=size_t(sender.tag)<<20;
    if(bytes==_jobs.imageLimit)return;
    // Retire the old ticket before changing display, retained bytes or cache.
    // Publishing tasks have their own limits and are not cancelled here.
    if(_jobs.interruptible)[_jobs invalidate];
    _jobs.imageLimit=bytes;
    for(NSMenuItem *option in _budgetMenu.itemArray)option.state=option.tag==sender.tag;
    [_cache setPreviewBudget:bytes];
    _sourceFocus=nil;_composer.image=nil;
    [_preview clear];_displayBytes=0;
    _immersive=NO;_member=nil;_pictures=nil;
    _duration=nil;_status=[NSString stringWithFormat:@"预览上限 %ld MiB",sender.tag];
    [_window makeFirstResponder:_root];[self refresh];
    if(_mode==Mode::images && !self.busy)[self sourcesChanged];
}
- (void)more:(id)sender {
    NSMenu *m=[NSMenu new];
    item(m,@"打开…",self,@selector(open:));item(m,@"新建归档",self,@selector(newPack:));item(m,@"转换图片",self,@selector(newImages:));
    item(m,@"批量导出 GSC 文件夹…",self,@selector(batchExport:));
    if(_mode!=Mode::home)[m addItem:NSMenuItem.separatorItem];
    if(_url)item(m,@"校验",self,@selector(verify:));
    if(_mode==Mode::archive){
        item(m,@"预览",self,@selector(look:)).enabled=_browser.focused!=nil;
        item(m,@"清空勾选",self,@selector(clearSelection:)).enabled=_browser.selection.count>0;
    }
    if(_mode==Mode::images){
        item(m,@"快速编码",self,@selector(toggleFast:)).state=_composer.fastMode;
        item(m,@"单图紧凑布局",self,@selector(toggleCompact:)).state=_composer.compactMode;
    }
    if(self.composing)item(m,@"从清单移除",self,@selector(remove:)).enabled=_composer.focused!=nil;
    NSMenu *backend=[NSMenu new];
    NSInteger i=0;
    for(NSString *title in @[@"自动",@"CPU",@"Metal"]){
        NSMenuItem *option=item(backend,title,self,@selector(setBackend:));
        option.tag=i;option.state=NSInteger(_jobs.backend)==i++;
    }
    item(m,@"计算后端",nil,nullptr).submenu=backend;
    item(m,@"预览内存上限",nil,nullptr).submenu=[self budgetMenu];
    if(_mode!=Mode::home)item(m,@"关闭文档",self,@selector(home:));
    m.autoenablesItems=NO;
    [m popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,-4) inView:_more];
}
- (void)sourcesChanged {
    if(_resetting||!self.composing)return;
    [self refresh];
    if(_mode!=Mode::images||self.busy||_immersive)return;
    NSURL *url=_composer.focused;
    if([url isEqual:_sourceFocus])return;
    if(_jobs.interruptible)[_jobs invalidate];
    _composer.image=nil;_sourceFocus=url;
    if(!url)return;
    MCSourceCache *cache=_cache;
    [self run:url.lastPathComponent preview:YES work:^id(const ReadOptions& opt){
        return [cache thumbnailForURL:url options:opt];
    } done:^(NSImage *image){self->_composer.image=image;}];
}
- (void)addURLs:(NSArray<NSURL*>*)urls {
    if(self.busy||!self.composing||!urls.count)return;
    if(_mode==Mode::images)for(NSURL *url in urls)if(!sourceType(url.lastPathComponent)||url.hasDirectoryPath){
        [self error:@"请添加支持的图片文件。文件夹和文档可使用「新建归档」。"];return;
    }
    _published=nil;_status=nil;_duration=nil;[_composer addURLs:urls];
}
- (void)dropped:(NSArray<NSURL*>*)urls {
    if(self.composing&&!_immersive)[self addURLs:urls];else [self openURLs:urls];
}
- (void)add:(id)sender {
    if(self.busy)return;
    if(_mode==Mode::archive){[self find:sender];return;}
    if(!self.composing||_immersive)return;
    NSOpenPanel *p=[NSOpenPanel openPanel];p.allowsMultipleSelection=YES;
    p.canChooseDirectories=_mode==Mode::bundle;p.prompt=@"添加";
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse r){
        if(r==NSModalResponseOK)[self addURLs:p.URLs];
    }];
}
- (void)open:(id)sender {
    if(self.busy)return;
    NSOpenPanel *p=[NSOpenPanel openPanel];p.allowsMultipleSelection=YES;p.canChooseDirectories=YES;
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse r){
        if(r==NSModalResponseOK)[self openURLs:p.URLs];
    }];
}
- (void)openURLs:(NSArray<NSURL*>*)urls {
    if(!urls.count||self.busy)return;
    NSURL *first=urls.firstObject;
    BOOL photos=YES,records=YES;
    for(NSURL *u in urls){
        NSString *ext=u.pathExtension.lowercaseString;
        photos&=sourceType(u.lastPathComponent)&&!u.hasDirectoryPath;
        records&=([ext isEqual:@"gsc"]||[ext isEqual:@"shc"])&&!u.hasDirectoryPath;
    }
    if(photos){[self reset:Mode::images];[self addURLs:urls];return;}
    if(first.hasDirectoryPath||(!records&&urls.count>1)){
        [self reset:Mode::bundle];[self addURLs:urls];return;
    }
    [self loadURL:first group:records?urls:@[first] preview:NO];
}
- (void)loadURL:(NSURL*)url group:(NSArray<NSURL*>*)group preview:(BOOL)show {
    if(self.busy)return;
    [self reset:Mode::home];
    __block Inspection info{};
    __block std::optional<MCDocumentVersion> version;
    __block std::optional<std::array<Byte,32>> index;
    __block BOOL legacy=NO,archive=NO;
    [self run:url.lastPathComponent preview:NO work:^id(const ReadOptions& opt){
        auto path=filePath(url);
        version=MCDocumentVersion::read(url);
        check(bool(version),"源文件不可读取或不是普通文件。");
        if(auto h=tryInspect(path)){info=*h;return @[];}
        std::ifstream f(shfile::inputPath(path),std::ios::binary);
        std::string tag(4,'\0');f.read(tag.data(),4);
        archive=(tag=="GSA1"||tag=="SHPA");
        legacy=(tag!="GSA1");
        if(!archive){
            check([url.pathExtension.lowercaseString isEqual:@"shc"]||tag.back()=='1',"请选择 GSA、GSC、旧版档案或图片。");
            info=MCLegacyInspect(url);return @[];
        }
        if(legacy)return MCLegacyList(url,opt);
        NSMutableArray *members=[NSMutableArray array];
        auto summary=gsa1::visit(path,[](const gsa1::Summary&){},
          [&](size_t,const gsa1::Member& m){
            @autoreleasepool{
                MCMember *record=[MCMember new];record.path=str(m.name);
                record.directory=m.directory;record.originalBytes=m.size;record.storedBytes=m.stored;
                [members addObject:record];
            }
          },opt);
        index=summary.indexSha256;
        return members;
    } done:^(NSArray *members){
        [self reset:archive?Mode::archive:Mode::inspect];
        self->_url=url;self->_legacy=legacy;self->_info=info;self->_index=index;
        self->_documents=group;self->_documentVersion=version;
        [self watchDocument];
        if([self reloadChangedDocument])return;
        self->_window.title=url.lastPathComponent;self->_window.representedURL=url;
        if(archive){
            [self->_browser loadMembers:members archiveName:url.lastPathComponent];
            [self->_browser setViewMode:self->_layoutMode];
        }
        [self refresh];
        if(!archive&&show)[self look:nil];
    }];
}
- (void)previewMember:(MCMember*)m {
    if(self.busy||_mode!=Mode::archive||!m)return;
    if(m.directory){[_browser enterDirectory:m.path];return;}
    if(_legacy||!sourceType(m.path)){
        [self error:_legacy?@"旧版归档可提取后查看。":@"该条目没有图片预览，可直接提取原件。"];return;
    }
    NSMutableArray *visible=[NSMutableArray array];
    for(MCMember *v in _browser.visibleMembers)if(!v.directory&&sourceType(v.path))[visible addObject:v];
    _pictures=visible;_member=m;[self displayPreview];
}
- (void)look:(id)sender {
    if(self.busy)return;
    if(_immersive){[self closePreview];return;}
    if(_mode==Mode::archive){[self previewMember:_browser.focused];return;}
    if(_mode==Mode::inspect || (_mode==Mode::images&&_composer.focused))[self displayPreview];
}
- (void)displayPreview {
    if(self.busy)return;
    [_preview clear];_displayBytes=0;
    _immersive=YES;
    BOOL archive=_mode==Mode::archive,source=_mode==Mode::images,old=_legacy;
    NSURL *url=source?_composer.focused:_url;
    NSString *path=archive?_member.path:nil;
    NSString *name=path.lastPathComponent?:url.lastPathComponent;
    _preview.fileTitle=name;
    _preview.formatTitle=archive||source?name.pathExtension.uppercaseString:
      _info.hasOriginal()?[str(_info.extension) substringFromIndex:1].uppercaseString:@"PNG";
    _preview.exportTitle=archive?@"提取原件":_info.hasOriginal()?@"导出原件":@"导出 PNG";
    auto index=_index;
    __block size_t cost=0;
    [self refresh];[_window makeFirstResponder:_preview];
    [self run:name preview:YES work:^id(const ReadOptions& opt){
        auto file=filePath(url);
        if(source){
            std::ifstream in(shfile::inputPath(file),std::ios::binary|std::ios::ate);
            auto len=in.tellg();check(len>0,"无法读取源图片。");opt.requireBytes(size_t(len));
            Bytes data(static_cast<size_t>(len));
            in.seekg(0);check(bool(in.read(reinterpret_cast<char*>(data.data()),len)),"读取源图失败。");
            opt.checkpoint();return MCDisplaySource(std::move(data),opt.maxBytes,&cost);
        }
        ReadOptions options=opt;options.expectedIndex=index;options.requireSelection=archive;
        auto p=archive?gsa1::preview(file,path.UTF8String,options):
          old?MCLegacyPreview(url,options):mica::gsc::preview(file,options);
        opt.checkpoint();
        return MCDisplayImage(std::move(p),opt.maxBytes,&cost);
    } done:^(NSImage *image){
        if(cost>self->_jobs.imageLimit){[self handlePressure];return;}
        self->_displayBytes=cost;self->_preview.image=image;
        [self->_preview fit];[self->_window makeFirstResponder:self->_preview];
    }];
}
- (void)closePreview {
    if(self.busy){[_jobs cancel];return;}
    [_jobs invalidate];[_preview clear];_displayBytes=0;_immersive=NO;
    _member=nil;_pictures=nil;[_window makeFirstResponder:_root];
    if(_mode==Mode::images)[self sourcesChanged];[self refresh];
}
- (void)move:(NSInteger)delta {
    if(self.busy)return;
    if(_mode==Mode::archive && !_immersive){
        if(delta<0)[_browser goBack];else [_browser goForward];
        return;
    }
    if(_mode==Mode::images){
        [_composer moveBy:delta];if(_immersive)[self displayPreview];return;
    }
    NSArray *list=_mode==Mode::archive?(NSArray*)_pictures:_documents;
    id current=_mode==Mode::archive?(id)_member:_url;
    if(!current)return;
    NSUInteger i=[list indexOfObject:current];
    if(i==NSNotFound||(delta<0&&!i)||(delta>0&&i+1>=list.count))return;
    if(_mode==Mode::archive){_member=list[i+delta];[self displayPreview];}
    else [self loadURL:list[i+delta] group:list preview:_immersive];
}
- (void)back:(id)sender {[self move:-1];}
- (void)forward:(id)sender {[self move:1];}
- (void)showInfo:(id)sender {
    if(!_url&&!_composer.focused)return;
    NSAlert *a=[NSAlert new];a.messageText=_member.path?:_url.lastPathComponent?:_composer.focused.lastPathComponent;
    NSMutableArray *info=[NSMutableArray array];
    if(_mode==Mode::inspect){
        [info addObject:_detail.stringValue];[info addObject:_detail2.stringValue];
        if(!_info.sha256.empty())[info addObject:[NSString stringWithFormat:@"头部声明的 SHA-256\n%@",str(_info.sha256)]];
    }else if(_member)[info addObject:sizeText(_member.originalBytes)];
    else if(_mode==Mode::archive)[info addObject:_verified?@"整包校验通过":@"内容未校验"];
    if(_displayBytes)[info addObject:[NSString stringWithFormat:@"预览内存 %@",sizeText(_displayBytes)]];
    a.informativeText=[info componentsJoinedByString:@"\n"];
    [a beginSheetModalForWindow:_window completionHandler:nil];
}
- (void)verify:(id)sender {
    if(!_url||self.busy)return;
    NSURL *url=_url;BOOL archive=_mode==Mode::archive,old=_legacy;
    auto index=_index;_verified=NO;
    [self run:url.lastPathComponent preview:NO work:^id(const ReadOptions& opt){
        if(old)MCLegacyRestore(url,archive,nil,@[],opt);
        else if(archive){
            ReadOptions o=opt;o.expectedIndex=index;
            gsa1::restoreSelected(filePath(url),{},{},o);
        }else verifyImage(filePath(url),opt);
        return nil;
    } done:^(id){
        self->_verified=YES;self->_status=archive?@"整包校验通过":@"校验通过";
    }];
}
- (void)exportDirectory:(NSURL*)folder to:(NSURL*)target {
    [self run:folder.lastPathComponent preview:NO work:^id(const ReadOptions& opt){
        unpackDirectory(filePath(folder),filePath(target),opt);
        return nil;
    } done:^(id){self->_published=target;}];
}
- (void)batchExport:(id)sender {
    if(self.busy)return;
    if(_immersive)[self closePreview];
    NSOpenPanel *from=[NSOpenPanel openPanel];
    from.canChooseDirectories=YES;from.canChooseFiles=NO;
    from.title=@"批量导出 GSC";from.prompt=@"选择源文件夹";
    [from beginSheetModalForWindow:_window completionHandler:^(NSModalResponse picked){
        if(picked!=NSModalResponseOK)return;
        NSURL *folder=from.URL;
        NSSavePanel *to=[NSSavePanel savePanel];
        to.title=@"批量导出原件";to.nameFieldLabel=@"新文件夹名称";
        to.nameFieldStringValue=[folder.lastPathComponent stringByAppendingString:@" - 导出"];
        to.directoryURL=folder.URLByDeletingLastPathComponent;
        [to beginSheetModalForWindow:self->_window completionHandler:^(NSModalResponse saved){
            if(saved==NSModalResponseOK)[self exportDirectory:folder to:to.URL];
        }];
    }];
}
- (void)primary:(id)sender {
    if(self.busy || (_immersive&&_mode==Mode::images))return;
    if(_mode==Mode::home){[self open:nil];return;}
    if(self.composing&&!_composer.sources.count)return;
    NSString *name=_url.lastPathComponent.stringByDeletingPathExtension?:@"";
    BOOL batch=_mode==Mode::images&&_composer.sources.count>1;
    if(_mode==Mode::bundle)name=@"归档.gsa";
    if(_mode==Mode::images)name=batch?@"Mica 图像":[_composer.focused.lastPathComponent.stringByDeletingPathExtension stringByAppendingPathExtension:@"gsc"];
    if(_mode==Mode::inspect){
        NSString *suffix=_info.hasOriginal()?str(_info.extension):@".png";
        if(![name.lowercaseString hasSuffix:suffix.lowercaseString])name=[name stringByAppendingString:suffix];
    }
    if(_mode==Mode::archive)name=[name stringByAppendingString:@" - 提取"];
    NSArray *paths=_mode==Mode::archive&&_immersive&&_member?@[_member.path]:_browser.selection;
    if(_legacy&&paths.count>1){[self error:@"旧版归档只支持提取单项或整包。"];return;}
    if(_jobs.interruptible){
        [_jobs invalidate];
        if(_mode==Mode::images)_sourceFocus=nil;
    }
#ifdef MC_GUI_TEST
    if(_testDestination){
        NSURL *choice=_testDestination;_testDestination=nil;
        [self publish:choice selection:paths];return;
    }
#endif
    NSSavePanel *p=[NSSavePanel savePanel];p.nameFieldStringValue=name;
    p.canCreateDirectories=YES;
    if(_mode==Mode::archive||batch){p.nameFieldLabel=@"新文件夹名称";p.prompt=@"创建并保存";}
    p.title=_immersive?_preview.exportTitle:_primary.title;
    auto version=_documentVersion;
    NSURL *source=_url;
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result){
        if(source && (![source isEqual:self->_url] || !(version==self->_documentVersion) || [self reloadChangedDocument]))return;
        if(result==NSModalResponseOK)[self publish:p.URL selection:paths];
        else if(self->_mode==Mode::images&&!self->_composer.image)[self sourcesChanged];
    }];
}
- (void)publish:(NSURL*)destination selection:(NSArray<NSString*>*)paths {
    Mode mode=_mode;BOOL old=_legacy,fast=_composer.fastMode,pixels=_composer.pixelMode;
    NSArray<NSURL*> *sources=_composer.sources;
    NSURL *url=_url;
    auto index=_index;
    [self run:destination.lastPathComponent preview:NO work:^id(const ReadOptions& opt){
        auto out=filePath(destination);
        if(old){MCLegacyRestore(url,mode==Mode::archive,destination,paths,opt);return nil;}
        switch(mode){
            case Mode::archive:{
                gsa1::Selection selected;for(NSString *p in paths)selected.emplace_back(p.UTF8String);
                ReadOptions o=opt;o.expectedIndex=index;o.requireSelection=paths.count>0;
                gsa1::restoreSelected(filePath(url),out,selected,o);break;
            }
            case Mode::inspect:unpackImage(filePath(url),out,opt);break;
            case Mode::bundle:{
                std::vector<std::string> input;
                for(NSURL *u in sources)input.push_back(filePath(u).u8string());
                gsa1::pack(out,input,opt,fast);break;
            }
            case Mode::images:{
                ImageMode keep=pixels?ImageMode::pixels:ImageMode::original;
                std::vector<fs::path> input;for(NSURL *u in sources)input.push_back(filePath(u));
                if(input.size()==1)packImage(input.front(),out,opt,keep,fast);
                else packImages(input,out,opt,keep,fast);
                break;
            }
            case Mode::home:throw Error("没有待处理的文件。");
        }
        return nil;
    } done:^(id){
        self->_published=destination;
        if(self->_immersive)[self closePreview];
    }];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app{return YES;}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
    if(self.busy){_pendingQuit=YES;[_jobs cancel];return NSTerminateLater;}
    [_jobs invalidate];[self purgeImages];return NSTerminateNow;
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    if(self.busy){_waitingClose=YES;[_jobs cancel];return NO;}
    return YES;
}
- (void)windowWillClose:(NSNotification*)note {
    [self stopWatching];[_jobs invalidate];[self purgeImages];[_composer resetForImages:NO];
    if(_pressure){dispatch_source_cancel(_pressure);_pressure=nil;}
}
- (void)applicationWillFinishLaunching:(NSNotification *)note {
#ifdef MC_GUI_TEST
    NSApp.appearance=[NSAppearance appearanceNamed:getenv("MC_LIGHT")?NSAppearanceNameAqua:NSAppearanceNameDarkAqua];
#endif
    [self buildWindow];[self buildMenus];
}
- (void)application:(NSApplication*)app openURLs:(NSArray<NSURL*>*)urls{
    [_window makeKeyAndOrderFront:nil];[self openURLs:urls];
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [_window makeKeyAndOrderFront:nil];[NSApp activate];
#ifdef MC_GUI_TEST
    [self performSelector:@selector(runUITests) withObject:nil afterDelay:0.1];
#else
    NSMutableArray *urls=[NSMutableArray array];
    for(NSString *arg in [NSProcessInfo.processInfo.arguments subarrayWithRange:NSMakeRange(1,NSProcessInfo.processInfo.arguments.count-1)]){
        if([arg hasPrefix:@"-"])continue;
        if([NSFileManager.defaultManager fileExistsAtPath:arg])[urls addObject:[NSURL fileURLWithPath:arg]];
    }
    if(urls.count&&!_url&&!_jobs.busy)[self openURLs:urls];
#endif
}
#ifdef MC_GUI_TEST
#include "mica_gui.inl"
#endif
@end

int main() {
    @autoreleasepool {
        NSApplication *app=NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        __attribute__((objc_precise_lifetime)) MCDesktop *delegate=[MCDesktop new];
        app.delegate=delegate;
        [app run];
        (void)delegate;
    }
    return 0;
}
