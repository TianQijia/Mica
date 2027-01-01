#import "Jobs.h"
#include <atomic>
#include <mutex>
using namespace mica::gsc;

namespace {
// The object identity is the generation. No callback holds a window or a
// pointer to a borrowed engine event. Keep at most the most recent update.
struct Ticket {
    std::atomic<bool> cancelled{false};
    std::mutex mutex;
    ProgressEvent latest;
    bool dirty=false;
    // ImageIO still has to materialize the pixels after the engine returns.
    // Only forward preview success when the display object is ready.
    std::optional<ProgressEvent> previewSuccess;
    Usage usage{};
    void push(const ProgressEvent& e) {
        std::lock_guard<std::mutex> lock(mutex);
        // A lane can start before the first named stage. Keep the last
        // overall snapshot even when its UI tick hasn't happened yet.
        if(e.activityOnly && e.state==TaskState::running){
            latest.kind=e.kind;
            latest.cpu=e.cpu;latest.gpu=e.gpu;
            latest.activityOnly=true;
        }else latest=e;
        dirty=true;
    }
    std::optional<ProgressEvent> take() {
        std::lock_guard<std::mutex> lock(mutex);
        if(!std::exchange(dirty,false))return {};
        return latest;
    }
};
static NSTextField *caption(CGFloat font,NSFontWeight weight) {
    NSTextField *s=[NSTextField labelWithString:@""];
    s.font=[NSFont systemFontOfSize:font weight:weight];
    s.lineBreakMode=NSLineBreakByTruncatingMiddle;
    s.maximumNumberOfLines=1;
    return s;
}
static NSString *text(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()]?:@"";
}
static NSString *elapsedClock(uint64_t tenths) {
    const auto sec=tenths/10;
    if(sec>=3600)
        return [NSString stringWithFormat:@"%llu:%02llu:%02llu.%llu",sec/3600,sec/60%60,sec%60,tenths%10];
    return [NSString stringWithFormat:@"%02llu:%02llu.%llu",sec/60,sec%60,tenths%10];
}
static NSString *stage(Phase p) {
    switch(p){
        case Phase::scanning:return @"扫描";
        case Phase::reading:return @"读取";
        case Phase::encoding:return @"编码";
        case Phase::decoding:return @"解码";
        case Phase::verifying:return @"校验";
        case Phase::writing:return @"写入";
        case Phase::publishing:return @"保存";
    }
}
static void showLane(const LaneProgress& lane,NSTextField *label,NSTextField *counts,CGFloat y) {
    label.hidden=counts.hidden=!lane.total || lane.backend==Backend::automatic;
    if(label.hidden)return;
    NSString *device=lane.backend==Backend::cpu?@"CPU":
        [NSString stringWithFormat:@"GPU · %s",backendName(lane.backend)];
    label.frame=NSMakeRect(19,y,150,18);
    counts.frame=NSMakeRect(171,y,198,18);
    label.stringValue=[NSString stringWithFormat:@"%@    %@",device,lane.active?stage(lane.phase):@"空闲"];
    label.textColor=lane.active?NSColor.labelColor:NSColor.secondaryLabelColor;
    counts.stringValue=lane.active?
        [NSString stringWithFormat:@"%llu 项进行中  ·  已完成 %llu 项",lane.active,lane.completed]:
        [NSString stringWithFormat:@"已完成 %llu 项",lane.completed];
}
}

@implementation MCJobs {
    std::shared_ptr<Ticket> _ticket;
    NSGlassEffectView *_glass;
    NSProgressIndicator *_bar,*_unknown;
    NSButton *_cancel;
    NSTextField *_label,*_count,*_file,*_clock;
    NSTimeInterval _elapsed;
    uint64_t _shownTenths;
    NSTextField *_cpu,*_cpuCount,*_gpu,*_gpuCount;
    NSTimer *_timer;
    dispatch_queue_t _queue;
    BOOL _interruptible;
    NSString *_subject;
    Usage _usage;
    ProgressEvent _lastEvent;
}
- (instancetype)init {
    if((self=[super init])){
        _backend=Backend::automatic;_imageLimit=MCDefaultImageLimit;
        _queue=dispatch_queue_create("io.github.tianqijia.mica.operations",DISPATCH_QUEUE_SERIAL);
        _glass=[[NSGlassEffectView alloc]initWithFrame:NSMakeRect(0,0,388,94)];
        _glass.hidden=YES;_glass.cornerRadius=22;
        NSView *v=[[NSView alloc]initWithFrame:_glass.bounds];_glass.contentView=v;
        _label=caption(14,NSFontWeightSemibold);_label.frame=NSMakeRect(19,57,207,22);
        _count=caption(12,NSFontWeightMedium);_count.frame=NSMakeRect(223,59,107,18);
        _count.alignment=NSTextAlignmentRight;
        _file=caption(12,NSFontWeightRegular);_file.frame=NSMakeRect(19,12,226,19);
        _file.textColor=NSColor.secondaryLabelColor;
        _clock=caption(12,NSFontWeightRegular);_clock.frame=NSMakeRect(249,12,120,19);
        _clock.font=[NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
        _clock.alignment=NSTextAlignmentRight;_clock.textColor=NSColor.secondaryLabelColor;
        _clock.identifier=@"taskElapsed";_clock.accessibilityLabel=@"已用时间";
        _label.identifier=@"taskStage";_file.identifier=@"taskFile";
        _unknown=[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(19,34,350,20)];
        _unknown.style=NSProgressIndicatorStyleBar;_unknown.indeterminate=YES;
        _cancel=[NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"xmark.circle.fill" accessibilityDescription:@"取消任务"] target:self action:@selector(cancel)];
        _cancel.frame=NSMakeRect(338,53,32,28);_cancel.bordered=NO;
        _cancel.toolTip=@"取消";_cancel.identifier=@"cancelTask";
        for(NSView *s in @[_label,_file,_clock,_count,_unknown,_cancel]){
            s.autoresizingMask=NSViewMinYMargin;
            [v addSubview:s];
        }
        _cpu=caption(12,NSFontWeightMedium);_gpu=caption(12,NSFontWeightMedium);
        _cpuCount=caption(12,NSFontWeightRegular);_gpuCount=caption(12,NSFontWeightRegular);
        _cpu.identifier=@"cpuStage";_gpu.identifier=@"gpuStage";
        _cpuCount.identifier=@"cpuCount";_gpuCount.identifier=@"gpuCount";
        for(NSTextField *field in @[_cpuCount,_gpuCount]){
            field.font=[NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
            field.alignment=NSTextAlignmentRight;field.textColor=NSColor.secondaryLabelColor;
            field.toolTip=@"本次操作在该后端的任务数。同一文件可能涉及多项任务。";
        }
        for(NSView *s in @[_cpu,_cpuCount,_gpu,_gpuCount])[v addSubview:s];
    }
    return self;
}
- (NSView*)panel {return _glass;}
- (BOOL)busy {return bool(_ticket);}
- (NSTimeInterval)elapsed {return _elapsed;}
- (NSString*)durationText {
    if(_elapsed<0.01)return @"耗时 < 0.01 秒";
    if(_elapsed<60)return [NSString stringWithFormat:@"耗时 %.2f 秒",_elapsed];
    return [@"耗时 " stringByAppendingString:elapsedClock(uint64_t(_elapsed*10))];
}
- (void)showElapsed:(NSTimeInterval)elapsed {
    _elapsed=elapsed;
    const auto tenths=uint64_t(elapsed*10);
    if(_shownTenths==tenths)return;
    _shownTenths=tenths;
    _clock.stringValue=[@"已用 " stringByAppendingString:elapsedClock(tenths)];
}
- (BOOL)interruptible {return _interruptible;}
- (Usage)usage {return _usage;}
- (ProgressEvent)lastEvent {return _lastEvent;}
- (void)cancel {
    if(!_ticket || _ticket->cancelled.exchange(true))return;
    _cancel.enabled=NO;_file.stringValue=@"正在取消…";
    if(self.onCancel)self.onCancel();
}
- (void)invalidate {
    if(_ticket)_ticket->cancelled=true;
    _ticket.reset(); [_timer invalidate];_timer=nil;
    [_unknown stopAnimation:nil];_glass.hidden=YES;
}
- (void)refreshLanes {
    showLane(_lastEvent.gpu,_gpu,_gpuCount,12);
    showLane(_lastEvent.cpu,_cpu,_cpuCount,_gpu.hidden?12:34);
    NSRect f=_glass.frame;
    CGFloat height=94+(_cpu.hidden?0:22)+(_gpu.hidden?0:22);
    if(height!=NSHeight(f)){
        f.origin.y=round(NSMidY(f)-height/2);
        f.size.height=height;
        _glass.frame=f;
    }
}
- (void)refresh {
    if(!_ticket)return;
    auto update=_ticket->take();
    if(!update)return;
    _lastEvent=*update;
    const auto& e=*update;
    [self refreshLanes];
    if(!e.label.empty())_label.stringValue=text(e.label);
    if(!_ticket->cancelled)_file.stringValue=e.name.empty()?_subject:text(e.name);
    _bar.hidden=!e.determinate;_unknown.hidden=e.determinate;
    if(e.determinate) {
        [_unknown stopAnimation:nil];
        [NSAnimationContext beginGrouping];
        NSAnimationContext.currentContext.duration=0;
        NSAnimationContext.currentContext.allowsImplicitAnimation=NO;
        _bar.doubleValue=e.percent;
        [NSAnimationContext endGrouping];
        _count.stringValue=e.unit==Unit::items && e.total ?
            [NSString stringWithFormat:@"%llu/%llu  ·  %u%%",e.completed,e.total,e.percent] :
            [NSString stringWithFormat:@"%u%%",e.percent];
    } else {
        [_unknown startAnimation:nil];_count.stringValue=@"";
    }
}
- (void)start:(NSString*)name preview:(BOOL)preview work:(MCWork)work done:(MCFinished)done {
    [self invalidate];
    // Measure the user's wait, including the queue and publication. The
    // clock can advance while the engine is still processing one batch.
    const NSTimeInterval start=NSProcessInfo.processInfo.systemUptime;
    _shownTenths=UINT64_MAX;[self showElapsed:0];
    const auto token=std::make_shared<Ticket>();
    _ticket=token;_interruptible=preview;_lastEvent={};_usage={};
    [self refreshLanes];
    // AppKit can otherwise animate backwards from the prior task's 100%.
    [_bar removeFromSuperview];
    _bar=[[NSProgressIndicator alloc]initWithFrame:_unknown.frame];
    _bar.style=NSProgressIndicatorStyleBar;_bar.minValue=0;_bar.maxValue=100;
    _bar.indeterminate=NO;_bar.autoresizingMask=NSViewMinYMargin;
    [_glass.contentView addSubview:_bar];
    _subject=name?:@"";
    _label.stringValue=@"正在准备…";_count.stringValue=@"";_file.stringValue=_subject;
    _cancel.enabled=YES;_bar.hidden=YES;_unknown.hidden=NO;[_unknown startAnimation:nil];
    _glass.hidden=preview;
    __weak MCJobs *weak=self;
    _timer=[NSTimer timerWithTimeInterval:1.0/24 repeats:YES block:^(NSTimer* timer){
        MCJobs *job=weak;
        if(!job || job->_ticket!=token){[timer invalidate];return;}
        [job showElapsed:NSProcessInfo.processInfo.systemUptime-start];
        if(job.elapsed>0.14)job->_glass.hidden=NO;
        [job refresh];
    }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
    const Backend backend=self.backend;
    const size_t limit=self.imageLimit;
#ifdef MC_GUI_TEST
    void (^observer)(const ProgressEvent&)=[self.observeWorkerEvent copy];
#endif
    dispatch_async(_queue,^{@autoreleasepool{
        ReadOptions opt;opt.backend=backend;opt.jobs=4;opt.usage=&token->usage;
        opt.maxBytes=limit;
        opt.onProgress=[=](const ProgressEvent& e){
            if(preview && e.state==TaskState::succeeded){
                std::lock_guard<std::mutex> lock(token->mutex);
                token->previewSuccess=e;
                return;
            }
            token->push(e);
#ifdef MC_GUI_TEST
            if(observer && e.state==TaskState::running)observer(e);
#endif
        };
        opt.cancelled=[token]{return token->cancelled.load();};
        id result=nil;NSString *error=nil;BOOL cancelled=NO;
        try {
            if(preview)opt.checkpoint();
            result=work(opt);
            if(preview)opt.checkpoint();
        }catch(const Cancelled&){cancelled=YES;}
        catch(const BudgetError&){error=@"超出内存预算，已停止本次操作。";}
        catch(const std::exception& e){error=[NSString stringWithUTF8String:e.what()]?:@"无法完成操作。";}
        catch(...){error=@"无法完成操作。";}
        if(cancelled || error)result=nil;
        // Retire the display object before allowing a newer worker allocation.
        dispatch_sync(dispatch_get_main_queue(),^{
            MCJobs *job=weak;
            if(!job || job->_ticket!=token)return;
            [job showElapsed:NSProcessInfo.processInfo.systemUptime-start];
            const bool dropped=cancelled || (preview && token->cancelled.load());
            if(!dropped && !error && token->previewSuccess)token->push(*token->previewSuccess);
            [job refresh];
            job->_usage=token->usage;
            [job invalidate];
            if(done)done(dropped?nil:result,dropped?nil:error,dropped);
        });
    }});
}
- (void)dealloc { [_timer invalidate];if(_ticket)_ticket->cancelled=true; }
@end
