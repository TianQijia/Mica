// AppKit integration test. Its own window stays offscreen.
// No accessibility or keystroke injection into a running application.
#define main viewerApplicationMain
#define sh_preview viewerPreview
#include "../../src/frontends/macos/gui/studio/app.mm"
#undef sh_preview
#undef main
#include <atomic>
#include <png.h>
// Simulate loss of the Metal queue on a foreground decode. CPU previews,
// including the retry and every thumbnail, still use the production decoder.
extern "C" decltype(viewerPreview) sh_preview;
static std::atomic<bool> loseDevice{false};
extern "C" int viewerPreview(const char *path,int mode,
                            void (*accept)(int,int,const unsigned char*,const unsigned char*,void*),
                            void *ctx,char *msg,size_t cap){
    if(mode==shmode::PyramidGPU && loseDevice.exchange(false))return 1;
    return sh_preview(path,mode,accept,ctx,msg,cap);
}
static int requireState(BOOL ok, const char *label){
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",label);return 1;}
    std::printf("PASS: %s\n",label);
    return 0;
}
static BOOL until(BOOL (^condition)(void)){
    const auto start=std::chrono::steady_clock::now();
    while(!condition()){
        if(std::chrono::steady_clock::now()-start>std::chrono::seconds(16))return NO;
        @autoreleasepool{
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
    }
    return YES;
}
int main(int argc,const char** argv){@autoreleasepool {
    if(argc!=3)return 2;
    [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyProhibited];
    Studio *s=[Studio new];[s applicationWillFinishLaunching:[NSNotification notificationWithName:NSApplicationWillFinishLaunchingNotification object:NSApp]];
    SHWindow *window=[s valueForKey:@"window"];
    SHStrip *rail=[s valueForKey:@"rail"];
    NSScrollView *shelf=[s valueForKey:@"shelf"],*viewport=[s valueForKey:@"viewport"];
    NSPopUpButton *menu=[s valueForKey:@"mode"];
    Canvas *canvas=[s valueForKey:@"canvas"];
    int errors=0;
    errors+=requireState(rail.worker==[s valueForKey:@"worker"],
                         "foreground and thumbnail decodes use one memory budget");
    NSMenuItem *help=[NSApp.mainMenu itemWithTitle:@"帮助"];
    NSMenuItem *limits=[help.submenu itemWithTitle:@"图像尺寸与内存预算…"];
    [help.submenu update];
    errors+=requireState(limits && limits.action==@selector(imageLimits:) && limits.enabled,
                         "live image budget help is accessible before opening a file");
    const auto inputTypes=imageTypes();
    for(const auto& ext:shp::imageExtensions()){
        NSString* suffix=[NSString stringWithUTF8String:ext.c_str()];
        NSString* path=[@"/tmp/image." stringByAppendingString:suffix.uppercaseString];
        if(!supported([NSURL fileURLWithPath:path]) ||
           ![inputTypes containsObject:[UTType typeWithFilenameExtension:suffix]]) ++errors;
    }
    errors+=requireState(!errors && !supported([NSURL fileURLWithPath:@"/tmp/image.txt"]),
                         "file panel and folder share the archive image list");
    errors+=requireState([inputTypes containsObject:[UTType typeWithIdentifier:@"public.jpeg-xl"]] &&
                         [inputTypes containsObject:[UTType typeWithIdentifier:@"org.webmproject.webp"]] &&
                         !supported([NSURL fileURLWithPath:@"/tmp/image.webm"]),
                         "JPEG XL and static WebP are image inputs");
    unsigned char color[]={240,19,3,15,83,77,21,33,254};
    unsigned char alpha[]={0,64,255};
    PreviewFrame frame;
    copyPreview(3,1,color,alpha,&frame);
    const unsigned char* px=frame.bitmap.bitmapData;
    errors+=requireState(frame.bitmap.hasAlpha && px && px[0]==240 && px[3]==0 &&
                         px[4]==15 && px[7]==64 && px[11]==255,"straight alpha preview and hidden RGB");
    PreviewPair pair;
    copyPair(3,1,color,alpha,&pair);
    errors+=requireState(pair.full.bitmap.pixelsWide==3 && pair.thumbnail.bitmap.pixelsWide==3 &&
                         pair.full.bitmap.bitmapData[0]==240 && pair.thumbnail.bitmap.bitmapData[3]==0 &&
                         pair.thumbnail.bitmap.bitmapData[4]==15 && pair.thumbnail.bitmap.bitmapData[7]==64,
                         "main preview and strip thumbnail share one decode");
    copySmall(3,1,color,alpha,&frame);
    px=frame.bitmap.bitmapData;
    errors+=requireState(frame.bitmap.hasAlpha && px && px[3]==0 && px[7]==64 && px[11]==255,
                         "straight alpha thumbnail");
    NSTextField *hint=[s valueForKey:@"hint"],*note=[s valueForKey:@"scoreNote"];
    const BOOL hardware=[[s valueForKey:@"hasMetal"] boolValue];
    errors+=requireState(menu.selectedTag==autoMode && menu.numberOfItems==(hardware?27:22) &&
                         [menu.selectedItem.title componentsSeparatedByString:@"—"].count==4 &&
                         [hint.stringValue containsString:@"2%"] && [hint.stringValue containsString:@"逐像素"],
                         "automatic selection is the default and has no fixed scores");
    errors+=requireState(!note.hidden && note.intrinsicContentSize.width<=NSWidth(note.frame) &&
                         ![menu itemAtIndex:0].enabled && [[menu itemAtIndex:0].title containsString:@"打开速度"],
                         "score legend and header fit");
    for(BOOL metal:{YES,NO}){
      [s setValue:@(metal) forKey:@"hasMetal"];
      [s configureModes];[s updateControls];
      errors+=requireState(menu.numberOfItems==(metal?27:22) && menu.enabled,
                           metal?"26 encoder choices with Metal":"21 encoder choices without Metal");
      for(NSInteger i=0;i<=autoMode;++i){
        NSMenuItem *item=[menu.menu itemWithTag:i];
        if(!metal && shmode::get(int(i)).gpu()){
            if(item)++errors;
            continue;
        }
        [menu selectItemWithTag:i];[s modeChanged:nil];
        CGFloat width=NSWidth([menu.cell titleRectForBounds:menu.bounds]);
        if(!item || item.attributedTitle.size.width>width+.5 || !item.toolTip.length ||
           [hint.cell cellSizeForBounds:NSMakeRect(0,0,NSWidth(hint.frame),CGFLOAT_MAX)].height>NSHeight(hint.frame)){
            fprintf(stderr,"Menu row %ld width %.0f in %.0f\n",long(i),item.attributedTitle.size.width,width);
            errors++;
        }
        if(i<shscores::count){
            if([item.title hasPrefix:@"◆"]!=shscores::table[i].front ||
               [item.title hasPrefix:@"*"]!=shscores::table[i].sample ||
               ![item.representedObject isEqual:@(shmode::get(int(i)).command)])++errors;
            for(int score:shscores::table[i].points)
                if(![item.title containsString:[NSString stringWithFormat:@"%d",score]])++errors;
        }
      }
    }
    for (auto mode:{shmode::PyramidGPU,shmode::FastGPU,shmode::Mgd,shmode::Vivid,shmode::Hue}) {
        [s setValue:@(mode) forKey:@"encodeMode"];
        [s setValue:@0 forKey:@"networkMode"];
        [s configureModes];
        errors+=requireState(menu.selectedTag==shmode::get(mode).cpuAlternative() &&
                             [[s valueForKey:@"networkMode"] intValue]==shmode::PyramidCPU &&
                             [hint.stringValue containsString:@"CPU"],"GPU preference has a visible CPU fallback");
    }
    [s setValue:@(hardware) forKey:@"hasMetal"];[s configureModes];
    errors+=requireState(menu.selectedTag==autoMode && [menu.menu itemWithTag:11] &&
                         [[menu.menu itemWithTag:21].title containsString:@"JPEG XL"] &&
                         [[menu.menu itemWithTag:24].title containsString:@"WebP"],
                         "manual FUS1, JPEG XL and WebP choices available alongside automatic selection");
    auto load=^(int arg){
        [s loadFile:[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[arg]]]];
    };
    auto idle=^BOOL{ return ![[s valueForKey:@"busy"] boolValue] && canvas.picture!=nil; };
    load(1);
    errors+=requireState(until(^BOOL{return idle()&&rail.urls.count==10;}),"10 naturally sorted archives");
    errors+=requireState(rail.current==5 && menu.selectedTag==11 && !shelf.hidden,"selected archive with CPU decoding");
    errors+=requireState(NSMaxX(shelf.frame)<=NSMinX(viewport.frame) && NSMinX(shelf.frame)==0 && NSHeight(shelf.frame)>NSWidth(shelf.frame),"one column left of canvas");
    errors+=requireState(NSMinY([rail slot:1])>NSMaxY([rail slot:0]) && NSMinX([rail slot:0])==NSMinX([rail slot:1]),"vertical layout");
    errors+=requireState(until(^BOOL{return [[rail valueForKey:@"images"] objectForKey:rail.urls[5].path]!=nil;}),"visible thumbnail decoded");
    window.navigate(-1);
    errors+=requireState(until(^BOOL{return idle()&&rail.current==4;}),"previous image");
    window.navigate(1);window.navigate(1);window.navigate(1);
    errors+=requireState(until(^BOOL{return idle()&&rail.current==7&&[[[s valueForKey:@"source"] path]isEqual:rail.urls[7].path];}),"rapid navigation coalesces");
    rail.activate(9);
    errors+=requireState(until(^BOOL{return idle()&&rail.current==9;}),"thumbnail jump");
    errors+=requireState(NSIntersectsRect(rail.visibleRect,[rail slot:9]),"selection scrolls into view");
    window.navigate(1);
    errors+=requireState(rail.current==9,"last image stops at boundary");
    load(2);
    errors+=requireState(until(^BOOL{return idle()&&rail.urls.count==8;}),"second folder refreshes");
    NSURL *selectedFile=rail.urls[rail.current];
    NSURL *shownFile=[s valueForKey:@"source"];
    if (![selectedFile.path isEqual:shownFile.path])
        fprintf(stderr,"selection %ld %s / %s\n",long(rail.current),selectedFile.fileSystemRepresentation,shownFile.fileSystemRepresentation);
    errors+=requireState([selectedFile.path isEqual:shownFile.path],"second folder selection");
    NSString* folder=[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    if(![NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:NO
               attributes:nil error:nil]) return 3;
    @try {
        NSString *input=[folder stringByAppendingPathComponent:@"alpha.png"];
        NSString *archive=[folder stringByAppendingPathComponent:@"alpha.shc"];
        NSString *output=[folder stringByAppendingPathComponent:@"decoded.png"];
        const unsigned char rgba[]={240,19,3,0,15,83,77,64,21,33,254,255};
        png_image im{};im.version=PNG_IMAGE_VERSION;im.width=3;im.height=1;im.format=PNG_FORMAT_RGBA;
        char message[1024]={};
        if(!png_image_write_to_file(&im,input.fileSystemRepresentation,0,rgba,0,nullptr) ||
           sh_run(input.fileSystemRepresentation,archive.fileSystemRepresentation,11,0,message,sizeof(message)) ||
           sh_run(archive.fileSystemRepresentation,output.fileSystemRepresentation,1,1,message,sizeof(message))) {
            fprintf(stderr,"Alpha roundtrip failed: %s\n",message);
            return 4;
        }
        [s loadFile:[NSURL fileURLWithPath:archive]];
        errors+=requireState(until(^BOOL{return idle()&&rail.urls.count==3;}),
                             "mixed folder with PNG and SRA1");
        errors+=requireState(menu.selectedTag==11 && canvas.picture.representations.firstObject.hasAlpha,
                             "SRA1 exposes FUS1 and transparency in AppKit");
        errors+=requireState(until(^BOOL{
            if (rail.current<0 || rail.current>=(NSInteger)rail.urls.count) return NO;
            NSURL* selected=rail.urls[rail.current];
            return [selected.lastPathComponent isEqual:archive.lastPathComponent] &&
                   [[rail valueForKey:@"images"] objectForKey:selected.path]!=nil;
        }),
                             "SRA1 thumbnail attached");
        // Exercise the public preview report, including the SRA1 prefix, so
        // e1, e3 and e7 do not collapse into the same JXL1 menu item.
        for(int mode=21;mode<=autoMode;++mode){
            NSString *name=[NSString stringWithFormat:@"preset-%d.shc",mode];
            NSString *path=[folder stringByAppendingPathComponent:name];
            if(sh_run(input.fileSystemRepresentation,path.fileSystemRepresentation,mode,0,message,sizeof(message))){
                fprintf(stderr,"Preset %d failed: %s\n",mode,message);
                ++errors;continue;
            }
            [s loadFile:[NSURL fileURLWithPath:path]];
            BOOL loaded=until(idle);
            NSBitmapImageRep *rep=(NSBitmapImageRep*)canvas.picture.representations.firstObject;
            BOOL expected=mode==autoMode ? menu.selectedTag!=autoMode : menu.selectedTag==mode;
            errors+=requireState(loaded && expected && !menu.enabled && menu.numberOfItems==1 &&
                                 note.hidden && rep.hasAlpha && rep.pixelsWide==3 && rep.pixelsHigh==1 &&
                                 rep.bitmapData && !memcmp(rep.bitmapData,rgba,sizeof(rgba)),
                                 name.UTF8String);
        }
        [s loadFile:[NSURL fileURLWithPath:input]];
        errors+=requireState(until(idle) && menu.enabled && !note.hidden && menu.selectedTag==autoMode,
                             "viewing archives preserves the preferred compression mode");
        // Train on a real image when Metal is available. The tiny fixture
        // also permits testing trained stream tags on a CPU-only host.
        const int w=hardware?40:3,h=hardware?32:1;
        std::vector<unsigned char> pixels(4*w*h);
        for(int i=0;i<w*h;++i){
            pixels[4*i]=i+9;pixels[4*i+1]=i/w;pixels[4*i+2]=i^73;pixels[4*i+3]=(i%4)*85;
        }
        NSString *fixture=[folder stringByAppendingPathComponent:@"network.png"];
        im.width=w;im.height=h;
        if(!png_image_write_to_file(&im,fixture.fileSystemRepresentation,0,pixels.data(),0,nullptr))return 5;
        for(auto mode:{shmode::Mgd,shmode::Vivid,shmode::Hue,shmode::FastGPU,shmode::PyramidGPU}){
            const auto& choice=shmode::get(mode);
            int encoder=hardware||choice.trained()?mode:choice.cpuAlternative();
            NSString *path=[folder stringByAppendingPathComponent:[NSString stringWithFormat:@"%s.shc",choice.command]];
            if(sh_run(fixture.fileSystemRepresentation,path.fileSystemRepresentation,encoder,0,message,sizeof(message))){
                fprintf(stderr,"Cannot create %s: %s\n",choice.command,message);
                ++errors; continue;
            }
            const BOOL simulateLoss=mode==shmode::PyramidGPU;
            loseDevice=simulateLoss;
            [s setValue:@(simulateLoss) forKey:@"hasMetal"];
            [s setValue:@0 forKey:@"networkMode"];
            [s loadFile:[NSURL fileURLWithPath:path]];
            const BOOL loaded=until(idle);
            NSBitmapImageRep *rep=(NSBitmapImageRep*)canvas.picture.representations.firstObject;
            errors+=requireState(loaded && !loseDevice && ![[s valueForKey:@"hasMetal"] boolValue] &&
                menu.numberOfItems==1 && !menu.enabled && [menu.title containsString:@"CPU"] &&
                [menu.title containsString:[@(choice.brief) componentsSeparatedByString:@" "].firstObject] &&
                [hint.stringValue containsString:@"CPU"] && rep.pixelsWide==w && rep.pixelsHigh==h &&
                rep.hasAlpha && rep.bitmapData && !memcmp(rep.bitmapData,pixels.data(),pixels.size()),
                path.lastPathComponent.UTF8String);
        }
        [s loadFile:[NSURL fileURLWithPath:input]];
        errors+=requireState(until(idle) && menu.enabled && menu.numberOfItems==22 && menu.selectedTag==autoMode &&
                             [hint.stringValue containsString:@"Metal 不可用"],"CPU mode persists after a lost device");
        [canvas displayIfNeeded];
    } @finally {
        [NSFileManager.defaultManager removeItemAtPath:folder error:nil];
    }
    rail.paused=YES;
    return errors?1:0;
}}
