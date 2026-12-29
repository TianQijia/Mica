// AppKit integration test. Its own window stays offscreen.
// No accessibility or keystroke injection into a running application.
#define main viewerApplicationMain
#include "app.mm"
#undef main
#include <png.h>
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
    errors+=requireState(menu.selectedTag==11 && menu.numberOfItems==shscores::count+1,"FUS1 default, all modes and header");
    for(NSInteger i=0;i<shscores::count;++i){
        NSMenuItem *item=[menu.menu itemWithTag:i];
        if(!item || item.attributedTitle.size.width>menu.frame.size.width-22 || !item.toolTip.length){
            fprintf(stderr,"Menu row %ld width %.0f in %.0f\n",long(i),item.attributedTitle.size.width,menu.frame.size.width);
            errors++;
        }
    }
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
        [canvas displayIfNeeded];
    } @finally {
        [NSFileManager.defaultManager removeItemAtPath:folder error:nil];
    }
    rail.paused=YES;
    return errors?1:0;
}}
