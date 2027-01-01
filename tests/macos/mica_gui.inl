// Test-only AppKit driver. Use fresh paths for every run. All disk operations
// go through the actual controller; only modal path selection is injected.
- (void)tick:(double)seconds {
    NSDate *until=[NSDate dateWithTimeIntervalSinceNow:seconds];
    do { @autoreleasepool{
        [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:.003]];
    }}while(until.timeIntervalSinceNow>0);
}
- (void)settle {
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:45];
    while(_jobs.busy && deadline.timeIntervalSinceNow>0)[self tick:.003];
    check(!_jobs.busy,"GUI job timeout");
    if(_testError)throw Error(_testError.UTF8String);
    [_root layoutSubtreeIfNeeded];
}
// Inspect rendered pixels, including a dynamic title update. A white symbol
// alone must not let a dark label on a dark toolbar pass this test.
- (void)checkPrimaryContrast:(NSString*)title {
    [self tick:.05];[_root layoutSubtreeIfNeeded];[_window displayIfNeeded];
    check([_primary.title isEqual:title],"wrong primary scope");
    NSRect frame=[_primary convertRect:_primary.bounds toView:_root];
    NSBitmapImageRep *rep=[_root bitmapImageRepForCachingDisplayInRect:frame];
    [_root cacheDisplayInRect:frame toBitmapImageRep:rep];
    NSInteger w=rep.pixelsWide,h=rep.pixelsHigh;
    NSUInteger blue=0,white=0;
    for(NSInteger y=h/5;y<4*h/5;++y) for(NSInteger x=w*2/5;x<9*w/10;++x){
        NSColor *c=[[rep colorAtX:x y:y] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        if(c.alphaComponent<.9)continue;
        if(c.redComponent>.9 && c.greenComponent>.9 && c.blueComponent>.9)++white;
        if(c.blueComponent-c.redComponent>.40 && c.blueComponent-c.greenComponent>.25)++blue;
    }
    if(white<=10 || blue<=NSUInteger(w*h/10)) {
        fprintf(stderr,"contrast failure title=%s w=%ld h=%ld white=%lu blue=%lu\n",title.UTF8String,w,h,white,blue);
        [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:
             [NSProcessInfo.processInfo.arguments[2] stringByAppendingPathComponent:@"contrast.png"] atomically:YES];
        throw Error("primary text must stay white on blue");
    }
    fprintf(stderr,"PASS primary title=%s white=%lu blue=%lu key=%d\n",title.UTF8String,(unsigned long)white,(unsigned long)blue,_window.keyWindow);
}
// Measure actual symbol and caption ink inside the dashed drop target.
- (void)checkDropStack:(NSString*)name { @autoreleasepool {
    [self snapshot:name];
    NSButton *drop=nil;
    NSString *title=_mode==Mode::images?@"拖入图片":@"拖入文件或文件夹";
    for(NSView *v in _composer.body.subviews)
        if([v isKindOfClass:NSButton.class] && [((NSButton*)v).title isEqual:title])drop=(NSButton*)v;
    check(drop && !drop.hidden && drop.imagePosition==NSImageAbove,"missing vertical drop target");
    NSRect frame=[drop convertRect:drop.bounds toView:_root];
    NSBitmapImageRep *rep=[_root bitmapImageRepForCachingDisplayInRect:frame];
    [_root cacheDisplayInRect:frame toBitmapImageRep:rep];
    NSInteger w=rep.pixelsWide,h=rep.pixelsHigh;
    CGFloat scale=h/NSHeight(frame);
    auto tone=[&](NSInteger x,NSInteger y){
        return [[rep colorAtX:x y:y] colorUsingColorSpace:NSColorSpace.sRGBColorSpace].greenComponent;
    };
    CGFloat bg=tone(w/4,h/2);
    NSRect ink[2]={};
    int band=0;
    for(NSInteger y=4*scale;y<h-4*scale;y++) @autoreleasepool {
        NSInteger left=w,right=-1;
        for(NSInteger x=w/2-90*scale;x<w/2+90*scale;x++)if(fabs(tone(x,y)-bg)>.18){
            left=MIN(left,x);right=x;
        }
        if(right<left)continue;
        if(!NSIsEmptyRect(ink[0]) && y-NSMaxY(ink[0])>=4*scale)band=1;
        ink[band]=NSUnionRect(ink[band],NSMakeRect(left,y,right-left+1,1));
    }
    CGFloat gap=(NSMinY(ink[1])-NSMaxY(ink[0]))/scale;
    CGFloat dx=MAX(fabs(NSMidX(ink[0])-w*.5),fabs(NSMidX(ink[1])-w*.5))/scale;
    CGFloat dy=fabs(NSMidY(NSUnionRect(ink[0],ink[1]))-h*.5)/scale;
    fprintf(stderr,"%s drop offsets=%.1f,%.1f gap=%.1f pt\n",name.UTF8String,dx,dy,gap);
    check(NSHeight(ink[0])>25*scale && NSHeight(ink[1])>9*scale &&
          dx<=3 && dy<=3 && gap>=5 && gap<=16,"drop icon and caption not centered together");
}}
- (void)snapshot:(NSString*)name { @autoreleasepool {
    [self tick:.10];[_root layoutSubtreeIfNeeded];[_window displayIfNeeded];

    NSString *dir=NSProcessInfo.processInfo.arguments[2];
    NSString *file=[dir stringByAppendingPathComponent:[name stringByAppendingString:@".png"]];
    if(getenv("MC_WINDOW_CAPTURE")){
        NSTask *task=[NSTask new];
        task.executableURL=[NSURL fileURLWithPath:@"/usr/sbin/screencapture"];
        task.arguments=@[@"-x",@"-o",[NSString stringWithFormat:@"-l%ld",(long)_window.windowNumber],file];
        if([task launchAndReturnError:nil]){
            [task waitUntilExit];
            if(!task.terminationStatus && [NSFileManager.defaultManager fileExistsAtPath:file])return;
        }
        unsetenv("MC_WINDOW_CAPTURE");
    }
    NSBitmapImageRep *rep=[_root bitmapImageRepForCachingDisplayInRect:_root.bounds];
    [_root cacheDisplayInRect:_root.bounds toBitmapImageRep:rep];
    NSData *png=[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    check([png writeToFile:file atomically:YES],"snapshot");
    fprintf(stderr,"snapshot %s\n",name.UTF8String);
}}
- (NSTextField*)progressField:(NSString*)identifier {
    for(NSView *v in ((NSGlassEffectView*)_jobs.panel).contentView.subviews)
        if([v.identifier isEqual:identifier])return (NSTextField*)v;
    throw Error("missing progress field");
}
- (void)checkLanes:(const ProgressEvent&)event {
    auto checkLane=[&](const LaneProgress& lane,NSString *name,NSString *counts){
        NSTextField *label=[self progressField:name],*amount=[self progressField:counts];
        if(!lane.total){check(label.hidden && amount.hidden,"unused backend is visible");return;}
        NSString *device=lane.backend==Backend::cpu?@"CPU":@"GPU · Metal";
        NSArray *names=@[@"扫描",@"读取",@"编码",@"解码",@"校验",@"写入",@"保存"];
        NSString *phase=lane.active?names[NSInteger(lane.phase)]:@"空闲";
        NSString *done=[NSString stringWithFormat:@"已完成 %llu 项",lane.completed];
        NSString *active=[NSString stringWithFormat:@"%llu 项进行中",lane.active];
        check(!label.hidden && !amount.hidden && [label.stringValue hasPrefix:device] &&
              [label.stringValue hasSuffix:phase] && [amount.stringValue hasSuffix:done] &&
              (lane.active?[amount.stringValue hasPrefix:active]:[amount.stringValue isEqual:done]),
              "CPU/GPU progress diverged from event");
    };
    checkLane(event.cpu,@"cpuStage",@"cpuCount");
    checkLane(event.gpu,@"gpuStage",@"gpuCount");
    NSString *stage=[self progressField:@"taskStage"].stringValue;
    check(stage.length && (event.label.empty() || [stage isEqual:str(event.label)]),"lost overall stage");
    if(!event.name.empty())check([[self progressField:@"taskFile"].stringValue isEqual:str(event.name)],"lost progress path");
    BOOL matches=NO;
    for(NSView *v in ((NSGlassEffectView*)_jobs.panel).contentView.subviews){
        if([v isKindOfClass:NSProgressIndicator.class] && !v.hidden){
            auto bar=(NSProgressIndicator*)v;
            matches=event.determinate?(!bar.indeterminate && bar.doubleValue==event.percent):bar.indeterminate;
        }
    }
    check(matches,"visible progress diverged from core event");
}
- (void)runUITests {
    try {
        NSArray *args=NSProcessInfo.processInfo.arguments;
        check(args.count>=4,"expected fixtures, output and backend");
        NSURL *root=[NSURL fileURLWithPath:args[1] isDirectory:YES],*out=[NSURL fileURLWithPath:args[2] isDirectory:YES];
        check(!fs::exists(filePath(out)) && fs::create_directory(filePath(out)),"use an unused output folder");
        auto input=[&](NSString *name){return [root URLByAppendingPathComponent:name];};
        auto dest=[&](NSString *name){return [out URLByAppendingPathComponent:name];};
        auto same=[&](NSURL *a,NSURL *b){
            NSData *original=[NSData dataWithContentsOfURL:a];
            check(original && [original isEqual:[NSData dataWithContentsOfURL:b]],"file contents differ");
        };
        auto publish=[&](NSString *name){
            _testDestination=dest(name);[_primary performClick:nil];[self settle];
            check(!_testDestination && fs::exists(filePath(dest(name))),"primary action did not publish");
            auto event=_jobs.lastEvent;
            if(!_legacy)check(event.state==TaskState::succeeded && event.percent==100 && event.published,"missing completion");
        };
        _jobs.backend=parseBackend([args[3] UTF8String]);
        // Replace a verified document without changing its path. A prior
        // preview and verification result must never move to the new inode.
        NSURL *slot=dest(@"replaced.gsc");
        auto replace=[&](NSString *file){
            NSData *data=[NSData dataWithContentsOfURL:input(file)];
            check(data.length && [data writeToURL:slot atomically:YES],"cannot create replacement");
        };
        replace(@"a.png.gsc");
        [self openURLs:@[slot]];[self settle];[self verify:nil];[self settle];
        check(_verified&&_info.width==257,"baseline verification");
        [self look:nil];[self settle];check(_preview.image.size.width==257,"baseline preview");
        replace(@"b.png.gsc");
        [self tick:.22];[self settle];
        fprintf(stderr,"replaced.gsc verified=%d width=%u displayed=%zu\n",_verified,_info.width,_displayBytes);
        check(!_verified && !_preview.image && !_displayBytes && _info.width==259,"same-path replacement retained old document");
        [self verify:nil];[self settle];
        check(_verified,"replacement cannot be reverified");
        [self verify:nil];replace(@"a.png.gsc");[self tick:.22];[self settle];
        check(!_verified && !_preview.image && _info.width==257,"late verification contaminated replacement");
        fprintf(stderr,"PASS replacement on disk and while verifying\n");
        [self verify:nil];[self settle];check(_verified,"verify before in-place edit");
        auto oldVersion=_documentVersion;
        std::fstream f(filePath(slot),std::ios::in|std::ios::out|std::ios::binary);
        f.seekg(-1,std::ios::end);char byte=0;f.get(byte);f.seekp(-1,std::ios::end);f.put(byte^1);f.close();
        [self tick:.25];[self settle];
        check(_documentVersion && oldVersion && oldVersion->inode==_documentVersion->inode &&
              oldVersion->length==_documentVersion->length && !_verified && !_preview.image,"same-inode mutation retained verification");
        fprintf(stderr,"PASS same-size in-place change invalidated verification\n");
        [self home:nil];
        if(fs::exists(filePath(input(@"limit.gsc")))){
            [self openURLs:@[input(@"limit.gsc")]];[self settle];
            [self look:nil];[self settle];
            check(_displayBytes>(64u<<20) && _preview.image,"missing large preview");
            fprintf(stderr,"large preview bytes=%zu\n",_displayBytes);
            [self closePreview];
            __block BOOL changed=NO;
            __weak MCDesktop *owner=self;
            _jobs.observeWorkerEvent=^(const ProgressEvent& event){
                if(event.activityOnly || event.phase!=Phase::decoding)return;
                dispatch_async(dispatch_get_main_queue(),^{
                    MCDesktop *controller=owner;
                    if(!controller)return;
                    changed=controller->_jobs.busy && controller->_immersive;
                    [controller setBudget:[controller->_budgetMenu itemWithTag:64]];
                });
            };
            [self look:nil];[self settle];_jobs.observeWorkerEvent=nil;
            check(changed && _jobs.imageLimit==(64u<<20) && !_preview.image && !_displayBytes && !_immersive,
                  "mid-decode budget change retained prior image");
            [self look:nil];
            NSDate *limit=[NSDate dateWithTimeIntervalSinceNow:30];
            while(_jobs.busy && limit.timeIntervalSinceNow>0)[self tick:.003];
            check(_testError && !_displayBytes && !_preview.image && !_cache.totalBytes &&
                  _jobs.lastEvent.state==TaskState::failed && _jobs.lastEvent.percent<100,"64 MiB was not enforced");
            _testError=nil;
            [self setBudget:[_budgetMenu itemWithTag:128]];
            [self look:nil];[self settle];
            check(_preview.image && _displayBytes>(64u<<20),"budget raise did not recover");
            [self setBudget:[_budgetMenu itemWithTag:64]];
            check(!_preview.image&&!_displayBytes&&!_immersive,"lowering budget failed to evict current");
            [self setBudget:[_budgetMenu itemWithTag:192]];
            fprintf(stderr,"PASS 192 -> 64 MiB in-flight cancellation, rejection, 128 MiB recovery, 64 MiB eviction\n");
            [self home:nil];
        }
        [self snapshot:@"00-home"];
        MCTestComponents(input(@"input"));fprintf(stderr,"PASS AppKit components\n");
        [self openURLs:@[input(@"legacy.gsa")]];[self settle];
        check(_mode==Mode::archive && _index.has_value(),"GSA list");
        [_browser enterDirectory:@"images"];
        [self checkPrimaryContrast:@"全部提取"];[self snapshot:@"A1-all"];
        [_browser togglePath:@"images/a.png"];[self checkPrimaryContrast:@"提取 1 项"];[self snapshot:@"A1-one"];[_browser togglePath:@"images/rgb.tiff"];
        check(_browser.selection.count==2,"selection");
        [self checkPrimaryContrast:@"提取 2 项"];[self snapshot:@"A1"];
        [_window setContentSize:NSMakeSize(560,428)];[self snapshot:@"A1-small"];
        [_window setContentSize:NSMakeSize(884,552)];[self tick:.03];
        _viewMode.selectedSegment=1;[self changeView:nil];[self snapshot:@"A1-gallery"];
        _viewMode.selectedSegment=2;[self changeView:nil];[self snapshot:@"A1-compact"];
        _viewMode.selectedSegment=0;[self changeView:nil];
        [_browser togglePath:@"docs/empty"];[self find:nil];
        _search.stringValue=@"not-found";[_browser setFilter:_search.stringValue];
        check(_browser.selection.count==3 && !_browser.visibleMembers.count,"filtered selection");
        [self find:nil];publish(@"selected");
        same(input(@"input/images/a.png"),dest(@"selected/images/a.png"));
        check(fs::is_directory(filePath(dest(@"selected/docs/empty"))) && !fs::exists(filePath(dest(@"selected/images/b.png"))),"selection scope");
        [_browser clearSelection];[self verify:nil];[self settle];
        check(_verified&&!_jobs.lastEvent.published,"archive verify");
        MCMember *a=nil,*b=nil;
        for(MCMember *record in _browser.visibleMembers){
            if([record.path isEqual:@"images/a.png"])a=record;
            if([record.path isEqual:@"images/b.png"])b=record;
        }
        check(a&&b,"preview pair");
        [self previewMember:a];[_jobs cancel];[self settle];
        [_browser togglePath:b.path];publish(@"after-cancel");
        same(input(@"input/images/b.png"),dest(@"after-cancel/images/b.png"));
        check(!_immersive && !_member && !_pictures && !_displayBytes &&
              !fs::exists(filePath(dest(@"after-cancel/images/a.png"))),"cancelled preview overrode selection");
        [_browser clearSelection];
        fprintf(stderr,"PASS list selection after cancelled archive preview\n");
        [self previewMember:a];[self previewMember:b];[self previewMember:a];[self settle];
        check(_preview.image.size.width==257&&_member==a,"stale preview");
        [self snapshot:@"B2"];
        [self closePreview];check(!_preview.image&&!_displayBytes,"retained canvas");
        [self openURLs:@[input(@"photo.jpg.gsc")]];[self settle];
        check(_mode==Mode::inspect&&!_verified&&!_info.width&&!_preview.image,"read-only unknown geometry");
        [self snapshot:@"GSC-info"];
        [_verify performClick:nil];[self settle];check(_verified,"image verify");
        [_look performClick:nil];[self settle];check(_preview.image!=nil,"image preview");
        check(_jobs.lastEvent.state==TaskState::succeeded && _jobs.lastEvent.percent==100,"preview success lost");
        [self snapshot:@"B2-JPEG"];[self closePreview];publish(@"photo.jpg");

        // The engine can verify a JPEG before ImageIO rejects its display budget.
        auto jpeg=filePath(input(@"photo.jpg.gsc"));
        __block BOOL rejected=NO;
        [_jobs start:@"display" preview:YES work:^id(const ReadOptions& opt){
            auto original=mica::gsc::preview(jpeg,opt);
            [NSThread sleepForTimeInterval:.22]; // allow the progress panel to refresh
            return MCDisplayImage(std::move(original),1,nullptr);
        } done:^(id result,NSString *error,BOOL cancelled){rejected=!result && error && !cancelled;}];
        [self settle];
        check(rejected && _jobs.lastEvent.percent<100 && _jobs.lastEvent.state!=TaskState::succeeded,
              "display budget failure reported success");
        fprintf(stderr,"PASS preview completion waits for display decode\n");
        same(input(@"input/images/photo.jpg"),dest(@"photo.jpg"));
        [self openURLs:@[input(@"pixels.gsc")]];[self settle];
        check(!_info.hasOriginal(),"pixel-only frame");publish(@"pixels.png");
        [self newPack:nil];[self checkDropStack:@"A3-empty"];
        [_window setContentSize:NSMakeSize(560,428)];[self checkDropStack:@"A3-empty-small"];
        [_window setContentSize:NSMakeSize(884,552)];
        [self dropped:@[input(@"input/docs"),input(@"input/images"),input(@"input/other.txt")]];
        [self checkPrimaryContrast:@"创建 GSA"];[self checkDropStack:@"A3"];publish(@"created.gsa");
        [self openURLs:@[dest(@"created.gsa")]];[self settle];publish(@"restored");
        same(input(@"input/images/rgb.tiff"),dest(@"restored/images/rgb.tiff"));
        [self newPack:nil];[self dropped:@[input(@"input/images")]];
        check(!_composer.fastMode && _options.indexOfSelectedItem==0,"archive default preset");
        [_options selectItemAtIndex:1];[_options sendAction:_options.action to:_options.target];
        check(_composer.fastMode && _options.indexOfSelectedItem==1,"fast preset not applied");
        publish(@"quick.gsa");[self openURLs:@[dest(@"quick.gsa")]];[self settle];publish(@"quick-output");
        same(input(@"input/images/a.png"),dest(@"quick-output/a.png"));
        same(input(@"input/images/rgb.tiff"),dest(@"quick-output/rgb.tiff"));
        fprintf(stderr,"PASS standard and fast archive controls and round trips\n");
        [self newImages:nil];[self checkDropStack:@"A4-empty"];
        [_window setContentSize:NSMakeSize(560,428)];[self checkDropStack:@"A4-empty-small"];
        [_window setContentSize:NSMakeSize(884,552)];
        [self dropped:@[input(@"input/images/a.png")]];[self settle];
        check(self.compact && _composer.image && _cache.totalBytes,"source thumbnail");
        [self snapshot:@"C4"];publish(@"single.gsc");
        [self addURLs:@[input(@"input/images/b.png"),input(@"input/images/photo.jpg")]];[self settle];
        [self forward:nil];[self settle];check(!self.compact && _composer.image,"source navigation");
        [self checkPrimaryContrast:@"创建 3 个 GSC"];[self snapshot:@"A4"];publish(@"queued");
        check(fs::exists(filePath(dest(@"queued/b.gsc"))),"batch output");
        [self exportDirectory:dest(@"queued") to:dest(@"batch-out")];[self settle];
        check(_jobs.lastEvent.kind==TaskKind::decodeBatch && _jobs.lastEvent.published,"batch export status");
        for(NSString *file in @[@"a.png",@"b.png",@"photo.jpg"])
            same(input([@"input/images" stringByAppendingPathComponent:file]),dest([@"batch-out" stringByAppendingPathComponent:file]));
        [self openURLs:@[dest(@"single.gsc")]];[self settle];publish(@"source.png");
        same(input(@"input/images/a.png"),dest(@"source.png"));
        if(fs::exists(filePath(input(@"old.shc")))){
            [self openURLs:@[input(@"old.shc")]];[self settle];check(_legacy,"legacy SHC");
            [self look:nil];[self settle];check(_preview.image!=nil,"SHC preview");[self closePreview];publish(@"old.png");
            [self openURLs:@[input(@"old.shpack")]];[self settle];check(_legacy,"legacy archive");publish(@"old");
            same(input(@"input/images/a.png"),dest(@"old/images/a.png"));
        }
        [self openURLs:@[input(@"input/images/a.png")]];[self settle];_composer.pixelMode=YES;
        publish(@"only-pixels.gsc");check(!inspect(filePath(dest(@"only-pixels.gsc"))).hasOriginal(),"unexpected original");
        [self openURLs:@[dest(@"only-pixels.gsc")]];[self settle];[self look:nil];[self settle];
        check(_preview.image && [_preview.exportTitle isEqual:@"导出 PNG"],"pixel-only preview/export");
        [self closePreview];
        NSMutableData *broken=[[NSData dataWithContentsOfURL:dest(@"single.gsc")] mutableCopy];
        ((uint8_t*)broken.mutableBytes)[broken.length-1]^=1;
        check([broken writeToURL:dest(@"broken.gsc") atomically:YES],"damage fixture");
        [self openURLs:@[dest(@"broken.gsc")]];[self settle];[self look:nil];
        NSDate *timeout=[NSDate dateWithTimeIntervalSinceNow:30];
        while(_jobs.busy && timeout.timeIntervalSinceNow>0)[self tick:.003];
        check(_testError && !_preview.image && !_verified && !_immersive && !_displayBytes &&
              _jobs.lastEvent.state==TaskState::failed && _jobs.lastEvent.percent<100,"broken preview reached success");
        _testError=nil;
        fprintf(stderr,"PASS GUI actions, current and legacy exports, single and batch publication\n");
        if(fs::exists(filePath(input(@"Kodak.gsc")))){
            [self openURLs:@[input(@"Kodak.gsc")]];[self settle];
            [_look performClick:nil];[self settle];[self snapshot:@"B2-photo"];[self closePreview];
            [self openURLs:@[input(@"Kodak.png"),input(@"input/images/a.png"),input(@"input/images/rgb.tiff")]];
            [self settle];[self snapshot:@"A4-photo"];
            check(_cache.totalBytes>0,"expected thumbnail cache");
            [self handlePressure];check(!_cache.totalBytes&&!_composer.image,"pressure eviction");
            [self setBudget:[_budgetMenu itemWithTag:64]];[self settle];
            check(_cache.totalBytes>0 && _cache.totalBytes<=(8u<<20),"budget did not reduce cache cap");
            [self setBudget:[_budgetMenu itemWithTag:192]];[self settle];
        }
        if(fs::exists(filePath(input(@"many")))){
            [self newPack:nil];[self addURLs:@[input(@"many")]];
            // Optional screenshot barrier. Stop at the first real overlap
            // so a sub-frame activity event is observable even on fast hosts.
            BOOL capture=getenv("MC_CAPTURE_LANES")!=nullptr,cpuOnly=_jobs.backend==Backend::cpu;
            dispatch_semaphore_t resume=dispatch_semaphore_create(0);
            auto verifying=[](const ProgressEvent& e){
                return e.phase==Phase::verifying && e.cpu.active && e.cpu.phase==Phase::verifying;
            };
            __block BOOL held=NO,heldVerify=NO;
            if(capture)_jobs.observeWorkerEvent=^(const ProgressEvent& event){
                if(!held && event.cpu.active && (cpuOnly || event.gpu.active)){
                    held=YES;
                    dispatch_semaphore_wait(resume,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));
                }
                if(!heldVerify && verifying(event)){
                    heldVerify=YES;
                    dispatch_semaphore_wait(resume,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));
                }
            };
            const auto begin=NSProcessInfo.processInfo.systemUptime;
            [self publish:dest(@"progress.gsa") selection:@[]];
            check([[self progressField:@"taskElapsed"].stringValue isEqual:@"已用 00:00.0"],"clock did not reset");
            _jobs.observeWorkerEvent=nil;
            unsigned ticks=0; BOOL captured=NO,lanes=NO;
            NSTimeInterval previousTime=0;
            while(_jobs.busy && ticks++<4000){
                [self tick:.004];
                const auto event=_jobs.lastEvent;
                if(_jobs.busy){
                    check(_jobs.elapsed>=previousTime,"clock went backwards");
                    previousTime=_jobs.elapsed;
                    [self checkLanes:event];
                    if(capture && !lanes && event.cpu.active && (cpuOnly || event.gpu.active)){
                        [self snapshot:@"progress-lanes"];
                        lanes=YES;
                        fprintf(stderr,"PASS active CPU=%llu GPU=%llu (%s) overall=%u%% %s\n",
                            event.cpu.active,event.gpu.active,backendKey(event.gpu.backend),event.percent,event.label.c_str());
                        dispatch_semaphore_signal(resume);
                    }
                }
                if(!captured && _jobs.busy && event.determinate && event.percent>0 && event.percent<100 &&
                   (!capture || verifying(event))) {
                    fprintf(stderr,"progress %u%% %llu/%llu %s\n",event.percent,event.completed,event.total,event.label.c_str());
                    if(capture){
                        const auto stamp=[self progressField:@"taskElapsed"].stringValue;
                        [self tick:.3];
                        check(![stamp isEqual:[self progressField:@"taskElapsed"].stringValue] &&
                              event.percent==_jobs.lastEvent.percent,"elapsed time changed backend progress");
                    }
                    [self snapshot:@"progress"];
                    if(capture)dispatch_semaphore_signal(resume);
                    captured=YES;
                }
            }
            [self settle];check(_jobs.lastEvent.published && _jobs.lastEvent.percent==100,"progress final");
            const auto finished=_jobs.elapsed;
            check(finished>0 && fabs(NSProcessInfo.processInfo.systemUptime-begin-finished)<.25 &&
                  [_footButton.title containsString:_jobs.durationText],"completion time");
            [self snapshot:@"elapsed-done"];
            check(finished==_jobs.elapsed,"elapsed clock running after success");
            fprintf(stderr,"PASS measured clock %.3f s and final time label\n",finished);
            const auto final=_jobs.lastEvent;
            check(!final.cpu.active && !final.gpu.active && final.cpu.completed &&
                  (!cpuOnly || !final.gpu.total) && (!capture || lanes),"unexpected terminal lane state");
            fprintf(stderr,"PASS published %u%% CPU=%llu GPU=%llu GPU input=%llu B\n",
                    final.percent,final.cpu.completed,final.gpu.completed,final.gpu.bytes);
            check(ticks>1 && captured,"missing real progress");
            NSURL *abortURL=dest(@"cancel-during-work.gsa");
            [self publish:abortURL selection:@[]];
            check(_jobs.elapsed==0 && !_duration,"new task retained old time");
            check([self progressField:@"cpuStage"].hidden && [self progressField:@"gpuStage"].hidden,
                  "new request retained previous lane state");
            NSDate *end=[NSDate dateWithTimeIntervalSinceNow:40];
            while (_jobs.busy && (!_jobs.lastEvent.determinate || !_jobs.lastEvent.percent) && end.timeIntervalSinceNow>0)[self tick:.003];
            check(_jobs.busy && !_jobs.panel.hidden,"job should still be cancellable");
            NSButton *stop=nil;
            for(NSView *v in ((NSGlassEffectView*)_jobs.panel).contentView.subviews)
                if([v.identifier isEqual:@"cancelTask"])stop=(NSButton*)v;
            check(stop && stop.enabled,"missing cancellation control");
            [stop performClick:nil];[self settle];
            const auto stopped=_jobs.elapsed;
            [self tick:.11];
            check(stopped>0 && stopped==_jobs.elapsed &&
                  [_note.stringValue containsString:_jobs.durationText],"cancel time");
            check(!fs::exists(filePath(abortURL)) && _jobs.lastEvent.state==TaskState::cancelled &&
                  _jobs.lastEvent.percent<100 && !_jobs.lastEvent.published &&
                  !_jobs.lastEvent.cpu.active && !_jobs.lastEvent.gpu.active,"cancelled task published");
            fprintf(stderr,"PASS user cancellation during active work at %u%%, no output\n",_jobs.lastEvent.percent);
            fprintf(stderr,"PASS progress ticks=%u visible=%d\n",ticks,captured);
        }
        [self exerciseLifetime:root output:out];
        [self openURLs:@[input(@"pixels.gsc")]];[self settle];[self look:nil];[self settle];
        check(_preview.image && _displayBytes>0,"missing image before close");
        [_window close];
        check(!_jobs.busy && !_cache.totalBytes && !_preview.image && !_displayBytes,"window retained preview");
        fprintf(stderr,"PASS window close released previews and cache\n");
        fprintf(stderr,"PASS GUI %s\n",backendKey(_jobs.backend));
        fflush(nullptr);exit(0);
    }catch(const std::exception& error){
        fprintf(stderr,"FAIL GUI %s\n",error.what());fflush(nullptr);exit(1);
    }
}
- (void)exerciseLifetime:(NSURL*)root output:(NSURL*)out {
    for(unsigned i=0;i<12;i++) @autoreleasepool {
        [self openURLs:@[[root URLByAppendingPathComponent:@"legacy.gsa"]]];[self settle];
        [_browser enterDirectory:@"images"];
        MCMember *a=_browser.visibleMembers.firstObject;
        [self previewMember:a];[self settle];check(_preview.image!=nil,"cycle A");
        size_t peak=_jobs.usage.peakDeviceBytes;
        [self forward:nil];[self back:nil];[self settle];check(_member==a && _preview.image,"cycle switch");
        [self closePreview];[self previewMember:a];[_jobs cancel];[self settle];
        check(!_preview.image&&!_displayBytes,"cancel retained image");
        [self home:nil];check(!_jobs.busy&&!_cache.totalBytes&&!_composer.image,"document release");
        mach_task_basic_info_data_t info{};mach_msg_type_number_t n=MACH_TASK_BASIC_INFO_COUNT;
        check(task_info(mach_task_self(),MACH_TASK_BASIC_INFO,reinterpret_cast<task_info_t>(&info),&n)==KERN_SUCCESS,"RSS");
        fprintf(stderr,"cycle=%u rss=%llu enginePeak=%zu cacheBytes=%lu\n",i+1,info.resident_size,peak,(unsigned long)_cache.totalBytes);
    }
    [self newPack:nil];
    [self addURLs:@[[root URLByAppendingPathComponent:@"input"]]];
    NSURL *cancelled=[out URLByAppendingPathComponent:@"cancelled.gsa"];
    [self publish:cancelled selection:@[]];check(_jobs.busy && !_jobs.panel.hidden,"progress panel");
    [_jobs cancel];[self settle];
    check(!fs::exists(filePath(cancelled)),"cancelled output exists");
    [self reset:Mode::home];
}
