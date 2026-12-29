// The strip is a virtual view, not a row of thousands of image controls.
// Only visible previews enter the cache. Nothing is written to the directory.
static constexpr CGFloat stripWidth=106,cellStep=94;
static void copySmall(int w,int h,const unsigned char *pixels,const unsigned char *alpha,void *ctx){
    if(!pixels||!ctx||w<1||h<1)return;
    const double scale=std::min(1.,144./std::max(w,h));
    const int W=std::max(1,int(w*scale+.5)),H=std::max(1,int(h*scale+.5));
    std::vector<unsigned char> buffer(size_t(W)*H*3);
    std::vector<unsigned char> opacity(alpha?size_t(W)*H:0);
    for(int y=0;y<H;y++)for(int x=0;x<W;x++){
        unsigned sum[3]={},weight=0;
        const int samples=scale<.4?3:1;
        for(int a=0;a<samples;a++)for(int b=0;b<samples;b++){
            const size_t u=(2*(x*samples+a)+1)*w/(2*W*samples);
            const size_t v=(2*(y*samples+b)+1)*h/(2*H*samples);
            const auto* p=pixels+3*(v*w+u);
            const unsigned a8=alpha?alpha[v*w+u]:255;
            weight+=a8;
            for(int c=0;c<3;c++)sum[c]+=p[c]*a8;
        }
        if(alpha)opacity[y*W+x]=weight/(samples*samples);
        for(int c=0;c<3;c++)buffer[3*(y*W+x)+c]=weight?sum[c]/weight:0;
    }
    copyPreview(W,H,buffer.data(),alpha?opacity.data():nullptr,ctx);
}
// Reuse the current decode for the strip. In particular a 16K image must
// not be decoded a second time just to make a 144-pixel thumbnail.
struct PreviewPair {PreviewFrame full,thumbnail;};
static void copyPair(int w,int h,const unsigned char *rgb,const unsigned char *alpha,void *ctx){
    auto& pair=*static_cast<PreviewPair*>(ctx);
    copyPreview(w,h,rgb,alpha,&pair.full);
    copySmall(w,h,rgb,alpha,&pair.thumbnail);
}
@interface SHStrip : NSView
@property(nonatomic,strong) dispatch_queue_t worker;
- (void)remember:(NSBitmapImageRep*)bitmap forURL:(NSURL*)url;
@property(nonatomic,copy) NSArray<NSURL*> *urls;
@property(nonatomic,copy) void (^activate)(NSInteger);
@property(nonatomic) NSInteger current;
@property(nonatomic) BOOL paused;
- (void)reset:(NSArray<NSURL*>*)files at:(NSInteger)index;
- (void)show:(NSInteger)i;
- (void)fitHeight:(CGFloat)height;
- (void)requestVisible;
@end
@implementation SHStrip {
    NSCache<NSString*,NSImage*> *_images;
    NSMutableSet<NSString*> *_rejected;
    NSUInteger _epoch;
    BOOL _loading;
}
- (instancetype)initWithFrame:(NSRect)rect {
    if((self=[super initWithFrame:rect])){
        _images=[NSCache new];_images.countLimit=110;
        _rejected=[NSMutableSet set];_urls=@[];_current=-1;_paused=YES;
        self.accessibilityLabel=@"同目录图片缩略栏";
    }
    return self;
}
- (BOOL)isFlipped {return YES;}
- (BOOL)acceptsFirstMouse:(NSEvent*)e {return YES;}
- (void)reset:(NSArray<NSURL*>*)files at:(NSInteger)i {
    _epoch++;[_images removeAllObjects];[_rejected removeAllObjects];
    self.urls=files;[self fitHeight:self.enclosingScrollView.contentSize.height];
    [self show:i];
}
- (void)fitHeight:(CGFloat)height {
    const CGFloat span=std::max(height,cellStep*_urls.count+12.);
    const CGFloat width=std::max(78.,self.enclosingScrollView.contentSize.width);
    if(self.frame.size.height!=span||self.frame.size.width!=width)
        self.frame=NSMakeRect(0,0,width,span);
}
- (NSRect)slot:(NSInteger)i {return NSMakeRect(5,6+i*cellStep,NSWidth(self.bounds)-10,cellStep-5);}
- (void)show:(NSInteger)i {
    if(i<0||i>=(NSInteger)_urls.count)return;
    self.current=i;
    [self scrollRectToVisible:NSInsetRect([self slot:i],0,-4)];
    self.needsDisplay=YES;
}
- (void)mouseDown:(NSEvent*)e {
    NSPoint pt=[self convertPoint:e.locationInWindow fromView:nil];
    NSInteger i=(NSInteger)floor((pt.y-6)/cellStep);
    if(i>=0 && i<(NSInteger)_urls.count && NSPointInRect(pt,[self slot:i]) && self.activate)self.activate(i);
}
- (void)remember:(NSBitmapImageRep*)bitmap forURL:(NSURL*)url {
    NSImage *thumb=[[NSImage alloc]initWithSize:bitmap.size];
    [thumb addRepresentation:bitmap];
    [_images setObject:thumb forKey:url.path];
    [_rejected removeObject:url.path];
    self.needsDisplay=YES;
}
- (void)requestVisible {
    if(_paused||_loading||_urls.count<2||!self.window)return;
    NSRect area=self.visibleRect;
    NSInteger best=-1,near=NSIntegerMax;
    for(NSInteger i=MAX(0,(NSInteger)floor(NSMinY(area)/cellStep)-1);
        i<(NSInteger)_urls.count && i*cellStep<NSMaxY(area);i++){
        NSString *key=_urls[i].path;
        if([_images objectForKey:key]||[_rejected containsObject:key])continue;
        NSInteger dist=std::abs(i-_current);
        if(dist<near){near=dist;best=i;}
    }
    if(best<0)return;
    _loading=YES;
    NSURL *url=_urls[best]; NSUInteger epoch=_epoch;
    // A small thumbnail can require a full-size decode. Serialize it with
    // foreground codecs to keep only one large transient workspace alive.
    dispatch_async(_worker,^{@autoreleasepool{
        PreviewFrame frame;char status[512]={};
        int rc=sh_preview(url.fileSystemRepresentation,1,copySmall,&frame,status,sizeof(status));
        NSBitmapImageRep *bitmap=rc?nil:frame.bitmap;
        dispatch_async(dispatch_get_main_queue(),^{
            self->_loading=NO;
            if(epoch==self->_epoch){
                if(bitmap)[self remember:bitmap forURL:url];
                else [self->_rejected addObject:url.path];
                [self setNeedsDisplayInRect:[self slot:best]];
            }
            [self requestVisible];
        });
    }});
}
- (void)drawRect:(NSRect)area {
    fill(area,0xf8f7f2);
    fill(NSMakeRect(NSWidth(self.bounds)-1,NSMinY(area),1,NSHeight(area)),0xdcdedb);
    NSMutableParagraphStyle *style=[NSMutableParagraphStyle new];
    style.alignment=NSTextAlignmentCenter;style.lineBreakMode=NSLineBreakByTruncatingMiddle;
    for(NSInteger i=MAX(0,(NSInteger)floor(NSMinY(area)/cellStep)-1);
        i<(NSInteger)_urls.count && i*cellStep<NSMaxY(area);i++){
        NSRect cell=[self slot:i];
        const BOOL active=i==_current;
        NSBezierPath *tile=[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cell,1,1) xRadius:7 yRadius:7];
        [ink(active?0xe2efeb:0xf0efea) setFill];[tile fill];
        if(active){tile.lineWidth=2;[ink(0x305865)setStroke];[tile stroke];}
        NSURL *u=_urls[i];NSImage *img=[_images objectForKey:u.path];
        NSDictionary *attr=@{NSFontAttributeName:[NSFont systemFontOfSize:11 weight:active?NSFontWeightSemibold:NSFontWeightRegular],
                             NSForegroundColorAttributeName:ink(active?0x244a51:0x535e60),NSParagraphStyleAttributeName:style};
        if(img){
            const CGFloat s=std::min((cell.size.width-10.)/img.size.width,60./img.size.height);
            NSRect r=NSMakeRect(NSMidX(cell)-s*img.size.width/2,NSMinY(cell)+35-s*img.size.height/2,
                                s*img.size.width,s*img.size.height);
            [img drawInRect:r fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        }else{
            NSString *placeholder=[_rejected containsObject:u.path]?@"无法预览":u.pathExtension.uppercaseString;
            [placeholder drawInRect:NSMakeRect(cell.origin.x,cell.origin.y+26,cell.size.width,17) withAttributes:attr];
        }
        [u.lastPathComponent.stringByDeletingPathExtension drawInRect:NSMakeRect(cell.origin.x+5,cell.origin.y+68,cell.size.width-10,17) withAttributes:attr];
    }
    [self requestVisible];
}
@end

static NSArray<NSURL*> *siblingImages(NSURL *url) {
    NSArray *files=[NSFileManager.defaultManager contentsOfDirectoryAtURL:url.URLByDeletingLastPathComponent
        includingPropertiesForKeys:@[NSURLIsRegularFileKey,NSURLIsSymbolicLinkKey]
        options:NSDirectoryEnumerationSkipsHiddenFiles|NSDirectoryEnumerationSkipsPackageDescendants error:nil];
    NSMutableArray<NSURL*> *images=[NSMutableArray array];
    for(NSURL *item in files) {
        if(!supported(item))continue;
        NSNumber *regular=nil,*link=nil;
        [item getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [item getResourceValue:&link forKey:NSURLIsSymbolicLinkKey error:nil];
        // Enumeration can return /private/var for a file opened through
        // /var. Retain the user's directory spelling for all thumbnail keys.
        if (regular.boolValue && !link.boolValue)
            [images addObject:[url.URLByDeletingLastPathComponent
                URLByAppendingPathComponent:item.lastPathComponent isDirectory:NO]];
    }
    [images sortUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b){
        return [a.lastPathComponent localizedStandardCompare:b.lastPathComponent];
    }];
    return images;
}

@interface SHWindow : NSWindow
@property(nonatomic,copy) BOOL (^navigate)(NSInteger);
@end
@implementation SHWindow
- (BOOL)performKeyEquivalent:(NSEvent*)event {
    const NSEventModifierFlags forbidden=NSEventModifierFlagCommand|NSEventModifierFlagOption|NSEventModifierFlagControl|NSEventModifierFlagShift;
    if(event.type==NSEventTypeKeyDown && !(event.modifierFlags&forbidden) && !self.attachedSheet
        && self.navigate && event.charactersIgnoringModifiers.length==1) {
        unichar key=[event.charactersIgnoringModifiers characterAtIndex:0];
        if(key==NSDownArrowFunctionKey||key==NSRightArrowFunctionKey)return self.navigate(1);
        if(key==NSUpArrowFunctionKey||key==NSLeftArrowFunctionKey)return self.navigate(-1);
    }
    return [super performKeyEquivalent:event];
}
@end
