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
        [self snapshot:@"00-home"];
        MCTestComponents(input(@"input"));fprintf(stderr,"PASS AppKit components\n");
        [self openURLs:@[input(@"legacy.gsa")]];[self settle];
        check(_mode==Mode::archive && _index.has_value(),"GSA list");
        [_browser enterDirectory:@"images"];
        [self snapshot:@"A1-all"];
        [_browser togglePath:@"images/a.png"];[self snapshot:@"A1-one"];[_browser togglePath:@"images/rgb.tiff"];
        check(_browser.selection.count==2,"selection");
        [self snapshot:@"A1"];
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
        [self previewMember:a];[self previewMember:b];[self previewMember:a];[self settle];
        check(_preview.image.size.width==257&&_member==a,"stale preview");
        [self snapshot:@"B2"];
        [self closePreview];check(!_preview.image&&!_displayBytes,"retained canvas");
        [self openURLs:@[input(@"photo.jpg.gsc")]];[self settle];
        check(_mode==Mode::inspect&&!_verified&&!_info.width&&!_preview.image,"read-only unknown geometry");
        [self snapshot:@"GSC-info"];
        [_verify performClick:nil];[self settle];check(_verified,"image verify");
        [_look performClick:nil];[self settle];check(_preview.image!=nil,"image preview");
        [self snapshot:@"B2-JPEG"];[self closePreview];publish(@"photo.jpg");
        same(input(@"input/images/photo.jpg"),dest(@"photo.jpg"));
        [self openURLs:@[input(@"pixels.gsc")]];[self settle];
        check(!_info.hasOriginal(),"pixel-only frame");publish(@"pixels.png");
        [self newPack:nil];[self dropped:@[input(@"input/docs"),input(@"input/images"),input(@"input/other.txt")]];
        [self snapshot:@"A3"];publish(@"created.gsa");
        [self openURLs:@[dest(@"created.gsa")]];[self settle];publish(@"restored");
        same(input(@"input/images/rgb.tiff"),dest(@"restored/images/rgb.tiff"));
        [self newImages:nil];[self dropped:@[input(@"input/images/a.png")]];[self settle];
        check(self.compact && _composer.image && _cache.totalBytes,"source thumbnail");
        [self snapshot:@"C4"];publish(@"single.gsc");
        [self addURLs:@[input(@"input/images/b.png"),input(@"input/images/photo.jpg")]];[self settle];
        [self forward:nil];[self settle];check(!self.compact && _composer.image,"source navigation");
        [self snapshot:@"A4"];publish(@"queued");
        check(fs::exists(filePath(dest(@"queued/b.gsc"))),"batch output");
        [self openURLs:@[dest(@"single.gsc")]];[self settle];publish(@"source.png");
        same(input(@"input/images/a.png"),dest(@"source.png"));
        if(fs::exists(filePath(input(@"old.shc")))){
            [self openURLs:@[input(@"old.shc")]];[self settle];check(_legacy,"legacy SHC");
            [self look:nil];[self settle];check(_preview.image!=nil,"SHC preview");[self closePreview];publish(@"old.png");
            [self openURLs:@[input(@"old.shpack")]];[self settle];check(_legacy,"legacy archive");publish(@"old");
            same(input(@"input/images/a.png"),dest(@"old/images/a.png"));
        }
        fprintf(stderr,"PASS GUI actions, current and legacy exports, single and batch publication\n");
        if(fs::exists(filePath(input(@"Kodak.gsc")))){
            [self openURLs:@[input(@"Kodak.gsc")]];[self settle];
            [_look performClick:nil];[self settle];[self snapshot:@"B2-photo"];[self closePreview];
            [self openURLs:@[input(@"Kodak.png"),input(@"input/images/a.png"),input(@"input/images/rgb.tiff")]];
            [self settle];[self snapshot:@"A4-photo"];
            check(_cache.totalBytes>0,"expected thumbnail cache");
            [self handlePressure];check(!_cache.totalBytes&&!_composer.image,"pressure eviction");
        }
        if(fs::exists(filePath(input(@"many")))){
            [self newPack:nil];[self addURLs:@[input(@"many")]];
            [self publish:dest(@"progress.gsa") selection:@[]];
            unsigned ticks=0; BOOL captured=NO;
            while(_jobs.busy && ticks++<4000){
                [self tick:.004];
                const auto event=_jobs.lastEvent;
                if(!captured && _jobs.busy && event.determinate && event.percent>0 && event.percent<100) {
                    fprintf(stderr,"progress %u%% %llu/%llu %s\n",event.percent,event.completed,event.total,event.label.c_str());
                    [self snapshot:@"progress"];captured=YES;
                }
            }
            [self settle];check(_jobs.lastEvent.published && _jobs.lastEvent.percent==100,"progress final");
            fprintf(stderr,"PASS progress ticks=%u visible=%d\n",ticks,captured);
        }
        [self exerciseLifetime:root output:out];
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
