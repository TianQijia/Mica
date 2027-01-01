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
    std::optional<ProgressEvent> pending;
    // ImageIO still has to materialize the pixels after the engine returns.
    // Only forward preview success when the display object is ready.
    std::optional<ProgressEvent> previewSuccess;
    Usage usage{};
    void push(const ProgressEvent& e) {
        std::lock_guard<std::mutex> lock(mutex);
        pending=e;
    }
    std::optional<ProgressEvent> take() {
        std::lock_guard<std::mutex> lock(mutex);
        return std::exchange(pending,std::nullopt);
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
}

@implementation MCJobs {
    std::shared_ptr<Ticket> _ticket;
    NSGlassEffectView *_glass;
    NSProgressIndicator *_bar,*_unknown;
    NSButton *_cancel;
    NSTextField *_label,*_count,*_file;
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
        _file=caption(12,NSFontWeightRegular);_file.frame=NSMakeRect(19,12,348,19);
        _file.textColor=NSColor.secondaryLabelColor;
        _bar=[[NSProgressIndicator alloc]initWithFrame:NSMakeRect(19,34,350,20)];
        _bar.style=NSProgressIndicatorStyleBar;_bar.minValue=0;_bar.maxValue=100;
        _bar.indeterminate=NO;
        _unknown=[[NSProgressIndicator alloc] initWithFrame:_bar.frame];
        _unknown.style=NSProgressIndicatorStyleBar;_unknown.indeterminate=YES;
        _cancel=[NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"xmark.circle.fill" accessibilityDescription:@"取消任务"] target:self action:@selector(cancel)];
        _cancel.frame=NSMakeRect(338,53,32,28);_cancel.bordered=NO;
        _cancel.toolTip=@"取消";_cancel.identifier=@"cancelTask";
        for(NSView *s in @[_label,_file,_count,_bar,_unknown,_cancel])[v addSubview:s];
    }
    return self;
}
- (NSView*)panel {return _glass;}
- (BOOL)busy {return bool(_ticket);}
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
- (void)refresh {
    if(!_ticket)return;
    auto update=_ticket->take();
    if(!update)return;
    _lastEvent=*update;
    const auto& e=*update;
    _label.stringValue=text(e.label);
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
    const auto token=std::make_shared<Ticket>();
    _ticket=token;_interruptible=preview;_lastEvent={};_usage={};
    _subject=name?:@"";
    _label.stringValue=@"正在准备…";_count.stringValue=@"";_file.stringValue=_subject;
    _cancel.enabled=YES;_bar.hidden=YES;_unknown.hidden=NO;[_unknown startAnimation:nil];
    _glass.hidden=preview;
    __weak MCJobs *weak=self;
    CFTimeInterval start=NSProcessInfo.processInfo.systemUptime;
    _timer=[NSTimer timerWithTimeInterval:1.0/24 repeats:YES block:^(NSTimer* timer){
        MCJobs *job=weak;
        if(!job || job->_ticket!=token){[timer invalidate];return;}
        if(NSProcessInfo.processInfo.systemUptime-start>0.14)job->_glass.hidden=NO;
        [job refresh];
    }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
    const Backend backend=self.backend;
    const size_t limit=self.imageLimit;
#ifdef MC_GUI_TEST
    void (^observer)(Phase)=[self.observeWorkerEvent copy];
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
            if(observer && e.state==TaskState::running)observer(e.phase);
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
