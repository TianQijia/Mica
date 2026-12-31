// Mica Archive — GUI reads archive metadata and writes files only through bundled shpack.
#import <Cocoa/Cocoa.h>
#include <cstdio>
#include "../../../../engine/archive/container/jobs.hpp"
#include "../../../../engine/common/image_limits.hpp"
#include "../../../../engine/image/services/score_menu.hpp"
#include <unistd.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

static NSString *const Name = @"Mica Archive";
static NSString *const StorageNote = @"存储大小不含共享索引开销。";
static NSString *const ExtendedNote = @"IMG1 是包内记录。修正数据用于逐字节还原原文件。";
static NSString *const PackTip = @"点「优化」可重新压缩并另存。";
static NSString *const CodecVersion = @"新增编码需 Archive 1.6 解压。";
static NSString *const LibraryVersion = @"JXL1 和 WBP1 需用 Archive 1.4 或更新版本解压。";
static UTType *packageType() {
    return [UTType typeWithIdentifier:@"com.shihui.shpack.archive"] ?:
           [UTType typeWithFilenameExtension:@"shpack"];
}
static NSColor *ink(unsigned code) {
    return [NSColor colorWithSRGBRed:(code>>16)/255. green:((code>>8)&255)/255. blue:(code&255)/255. alpha:1];
}
static NSFont *song(CGFloat size) {
    return [NSFont fontWithName:@"STSongti-SC-Bold" size:size] ?:
           [NSFont systemFontOfSize:size weight:NSFontWeightSemibold];
}
static NSFont *font(CGFloat size) { return [NSFont systemFontOfSize:size]; }
static NSFont *digits(CGFloat size) {
    return [NSFont monospacedDigitSystemFontOfSize:size weight:NSFontWeightMedium];
}
static NSString *bytes(NSNumber *n) {
    if (!n) return @"—";
    double value = n.doubleValue;
    if (value < 1024) return [NSString stringWithFormat:@"%@ B",n];
    NSArray *units = @[@"KiB",@"MiB",@"GiB",@"TiB",@"PiB"];
    for (NSString *unit in units) {
        value /= 1024;
        if (value < 1024 || unit == units.lastObject)
            return [NSString stringWithFormat:@"%.2f %@",value,unit];
    }
    return @"—";
}
static NSString *ratio(NSNumber *source, NSNumber *stored) {
    if (!source.doubleValue) return @"—";
    double percent = 100. - 100.*stored.doubleValue/source.doubleValue;
    if ([source isEqualToNumber:stored]) return @"体积不变";
    if (fabs(percent)<.05) return percent<0 ? @"增加 <0.1%" : @"节省 <0.1%";
    if (percent >= 99.95 && stored.doubleValue>0) return @"节省 >99.9%";
    return [NSString stringWithFormat:@"%@ %.1f%%", percent<0 ? @"增加":@"节省",fabs(percent)];
}
static NSString *optimizationReport(NSNumber *oldSize, NSNumber *newSize) {
    if ([oldSize isEqualToNumber:newSize])
        return [NSString stringWithFormat:@"未找到更小的方案，副本与原包大小相同（%@）。",bytes(oldSize)];
    NSString *change = ratio(oldSize,newSize);
    if ([newSize compare:oldSize]==NSOrderedAscending) {
        NSNumber *saved = @(oldSize.unsignedLongLongValue-newSize.unsignedLongLongValue);
        change = [NSString stringWithFormat:@"%@（%@）",change,bytes(saved)];
    }
    return [NSString stringWithFormat:@"原包 %@  →  新包 %@  ·  %@",bytes(oldSize),bytes(newSize),change];
}
static NSString *method(NSString *kind) {
    static NSDictionary *names = @{@"dir":@"文件夹", @"store":@"原样存储", @"zstd":@"Zstandard",
       @"alias":@"重复引用", @"layers":@"图层合成", @"tiles":@"跨图词典", @"SHC-JGR1":@"JPEG 九宫格",
       @"SHC-JXL1":@"JXL1 · JPEG XL", @"SHC-WBP1":@"WBP1 · WebP", @"SHC-SHC1":@"SHC1 · CXM"};
    return names[kind] ?: kind;
}
static NSString *clean(NSString *s) {
    return [[s componentsSeparatedByCharactersInSet:NSCharacterSet.controlCharacterSet]
            componentsJoinedByString:@" "];
}
static NSString *dependencies(NSDictionary *entry, NSDictionary *index) {
    NSArray *refs = entry[@"parents"];
    if (!refs.count) return [entry[@"kind"] isEqual:@"dir"] ? @"提取时会包含此目录下的所有文件。" : @"独立存储，可单独还原。";
    NSMutableArray *items = [NSMutableArray array];
    for (NSNumber *k in refs) {
        NSDictionary *parent = index[k];
        [items addObject:parent ? clean(parent[@"path"]) : [NSString stringWithFormat:@"#%@",k]];
    }
    return [items componentsJoinedByString:@"\n\n"];
}
static BOOL number(id x) { return [x isKindOfClass:NSNumber.class] && [x doubleValue]>=0; }
// Validate before handing any strings or numeric values to AppKit.
static NSDictionary *parseInfo(NSData *data) {
    NSDictionary *result = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![result isKindOfClass:NSDictionary.class] || ![result[@"version"] isEqual:@1] ||
        !number(result[@"original"]) || !number(result[@"packed"]) ||
        ![result[@"entries"] isKindOfClass:NSArray.class]) return nil;
    NSMutableDictionary *index = [NSMutableDictionary dictionary];
    for (NSDictionary *e in result[@"entries"]) {
        if (![e isKindOfClass:NSDictionary.class] || !number(e[@"id"]) || index[e[@"id"]] ||
            ![e[@"path"] isKindOfClass:NSString.class] || ![e[@"path"] length] ||
            ![e[@"kind"] isKindOfClass:NSString.class] || !number(e[@"size"]) || !number(e[@"stored"]) ||
            (e[@"width"] && !number(e[@"width"])) || (e[@"height"] && !number(e[@"height"])) ||
            ![e[@"parents"] isKindOfClass:NSArray.class]) return nil;
        if (e[@"codec"] && ![e[@"codec"] isKindOfClass:NSString.class]) return nil;
        for (NSString *k in @[@"colorBytes",@"alphaBytes",@"repairBytes",@"pngWidth",@"pngHeight"])
            if(e[k] && !number(e[k]))return nil;
        for (id parent in e[@"parents"]) if (!number(parent)) return nil;
        if (e[@"layers"] && ![e[@"layers"] isKindOfClass:NSArray.class]) return nil;
        for (NSArray *l in e[@"layers"]) {
            if (![l isKindOfClass:NSArray.class] || l.count!=7) return nil;
            for (id x in l) if (!number(x)) return nil;
        }
        index[e[@"id"]] = e;
    }
    return @{@"info":result, @"index":index};
}

typedef void (^Report)(NSArray<NSString *> *);
static BOOL acceptProgress(NSString *line, Report report) {
    if (!report || ![line hasPrefix:@"SHP_PROGRESS\t"]) return NO;
    NSArray<NSString *> *v = [line componentsSeparatedByString:@"\t"];
    if (v.count!=6 || !v[4].length) return NO;
    NSCharacterSet *bad = [NSCharacterSet decimalDigitCharacterSet].invertedSet;
    for (NSUInteger i=1;i<=3;i++) {
        if (!v[i].length || v[i].length>18 || [v[i] rangeOfCharacterFromSet:bad].location!=NSNotFound) return NO;
    }
    if (v[1].integerValue>100) return NO;
    report(v);
    return YES;
}
// getline preserves UTF-8 across arbitrary pipe boundaries. Consume stderr on a
// dedicated queue, keeping only the diagnostic text when a child emits progress.
static NSString *diagnostics(NSFileHandle *handle, Report report) {
    int fd = dup(handle.fileDescriptor);
    FILE *stream = fd<0 ? nullptr : fdopen(fd,"r");
    if (!stream) {
        if (fd>=0) close(fd);
        NSData *data = [handle readDataToEndOfFileAndReturnError:nil];
        return data ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : nil;
    }
    NSMutableString *errors = [NSMutableString string];
    size_t capacity = 0;
    char *line = nullptr;
    ssize_t len;
    while ((len=getline(&line,&capacity,stream))>=0) {
        @autoreleasepool {
            while (len && (line[len-1]=='\n' || line[len-1]=='\r')) --len;
            NSString *str = [[NSString alloc] initWithBytes:line length:len encoding:NSUTF8StringEncoding];
            if (str.length && !acceptProgress(str,report)) {
                [errors appendFormat:@"%@\n",str];
                if (errors.length>8192) [errors deleteCharactersInRange:NSMakeRange(0,errors.length-8192)];
            }
        }
    }
    free(line);
    fclose(stream);
    return errors;
}
static NSString *summaryLine(NSData *data) {
    if (!data.length) return @"";
    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    text = [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet].lastObject ?: @"";
}

// Pump both pipes concurrently. An archive with many paths can exceed the pipe buffer.
static NSString *invoke(NSArray<NSString *> *args, NSData **output, Report report) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
                          URLByAppendingPathComponent:@"shpack"];
    task.arguments = args;
    NSMutableDictionary *env = [NSProcessInfo.processInfo.environment mutableCopy];
    if (report) env[@"SHPACK_PROGRESS"] = @"1"; else [env removeObjectForKey:@"SHPACK_PROGRESS"];
    task.environment = env;
    NSPipe *out = [NSPipe pipe], *err = [NSPipe pipe];
    task.standardOutput = out;
    task.standardError = err;
    task.standardInput = NSFileHandle.fileHandleWithNullDevice;
    NSError *error = nil;
    if (![task launchAndReturnError:&error]) return error.localizedDescription ?: @"找不到归档程序。";
    dispatch_group_t group = dispatch_group_create();
    __block NSData *stdoutData;
    __block NSString *stderrText;
    auto q = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0);
    dispatch_group_async(group,q,^{ stdoutData = [out.fileHandleForReading readDataToEndOfFileAndReturnError:nil]; });
    dispatch_group_async(group,q,^{ stderrText = diagnostics(err.fileHandleForReading,report); });
    [task waitUntilExit];
    dispatch_group_wait(group,DISPATCH_TIME_FOREVER);
    if (task.terminationStatus || task.terminationReason != NSTaskTerminationReasonExit) {
        NSString *msg = [stderrText stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (!msg.length) return [NSString stringWithFormat:@"归档程序退出，状态码 %d。",task.terminationStatus];
        return msg.length > 1500 ? [@"…" stringByAppendingString:[msg substringFromIndex:msg.length-1500]] : msg;
    }
    if (output) *output = stdoutData;
    return nil;
}

static NSTextField *label(NSView *parent, NSString *value, NSFont *face, unsigned color) {
    NSTextField *t = [NSTextField labelWithString:value];
    t.font = face;
    t.textColor = ink(color);
    t.lineBreakMode = NSLineBreakByTruncatingMiddle;
    t.maximumNumberOfLines = 1;
    [parent addSubview:t];
    return t;
}
// Ask the same backend that will pack the files. The CLI can be built
// without Metal, or with Metal training but no GPU Zstandard trials.
static NSSet<NSString *> *gpuFeatures(void) {
    static NSSet<NSString *> *features;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSData *data = nil;
        if (!invoke(@[@"--gpu-features"],&data,nil)) {
            NSString *list = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
            if (list) features = [NSSet setWithArray:[list componentsSeparatedByCharactersInSet:
                                                     NSCharacterSet.whitespaceAndNewlineCharacterSet]];
        }
    });
    return features;
}
enum PackMode : NSInteger { Fast, Smart, Maximum, ModeCount };
static NSString *const InvalidBudget = @"额外试压时间须为 1 至 86400 之间的整数秒。";
@interface PackOptions : NSView
@property(nonatomic,strong) NSPopUpButton *menuButton, *codecButton;
@property(nonatomic,strong) NSTextField *codecTitle, *scoreHeader, *scoreLegendLabel, *modeHint;
@property(nonatomic,strong) NSButton *gpu, *gpuBlocks, *independent;
@property(nonatomic,strong) NSTextField *gpuHint, *skipCodec;
@property(nonatomic,strong) NSTextField *formats, *notice, *original, *scope;
@property(nonatomic,strong) NSTextField *budget, *budgetTitle, *unit, *limit;
@property(nonatomic) BOOL optimizing;
- (instancetype)initForOptimization:(BOOL)optimizing;
- (void)changed:(id)sender;
- (BOOL)validBudget;
- (NSArray<NSString *> *)flags;
@end
@implementation PackOptions
- (instancetype)initForOptimization:(BOOL)optimizing {
    self = [super initWithFrame:NSMakeRect(0,0,472,322)];
    if (!self) return nil;
    _optimizing = optimizing;
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    NSFont *heading = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    NSString *title = optimizing ? @"优化方式" : @"打包方式";
    label(self,title,heading,0x294e4d).frame = NSMakeRect(8,286,64,24);
    _menuButton = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(72,282,119,33) pullsDown:NO];
    _menuButton.accessibilityLabel = title;
    static_assert(ModeCount==std::size(shmode::presets));
    for(auto title:shmode::presets)[_menuButton addItemWithTitle:@(title)];
    [_menuButton selectItemAtIndex:Smart];
    _menuButton.target = self;
    _menuButton.action = @selector(changed:);
    [self addSubview:_menuButton];
    _codecTitle = label(self,@"像素编码",heading,0x294e4d);
    _modeHint=label(self,@"",font(12),0x415958);
    _modeHint.frame=NSMakeRect(203,286,258,22);
    _codecTitle.frame = NSMakeRect(8,234,64,24);
    _codecButton = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(72,230,385,33) pullsDown:NO];
    _codecButton.accessibilityLabel = _codecTitle.stringValue;
    _codecButton.usesItemFromMenu=YES;
    _scoreHeader=label(self,@"",font(12),0x526d68);
    _scoreHeader.attributedStringValue=scoreRow(@"FUS1 = 100 · 越高越好",-1);
    _scoreHeader.frame=NSMakeRect(84,260,376,20);
    _scoreLegendLabel=label(self,scoreLegend,font(11.5),0x526d68);
    _scoreLegendLabel.frame=NSMakeRect(84,210,376,20);
    _scoreLegendLabel.toolTip=scoreGuide;
    BOOL metal = [gpuFeatures() containsObject:@"gpufit"];
    for(const auto& choice:shmode::choices)
        if(!choice.gpu()||metal)appendScoreMode(_codecButton,choice);
    [_codecButton selectItemWithTag:shmode::Auto];
    _skipCodec = label(self,@"跳过图片重编码",font(13),0x526d68);
    _skipCodec.frame = NSMakeRect(84,234,320,24);
    _codecButton.target = self;
    _codecButton.action = @selector(changed:);
    [self addSubview:_codecButton];
    _formats = label(self,@"",font(12),0x415958);
    _notice = label(self,@"",font(12),0x415958);
    _formats.frame = NSMakeRect(8,187,456,21);
    _notice.frame = NSMakeRect(8,166,456,21);
    _budgetTitle = label(self,@"额外试压总时长",font(12),0x415958);
    _budgetTitle.frame = NSMakeRect(8,132,104,21);
    _budget = [NSTextField textFieldWithString:@"60"];
    _budget.frame = NSMakeRect(104,130,78,25);
    _budget.font = digits(13);
    _budget.alignment = NSTextAlignmentRight;
    _budget.accessibilityLabel = @"额外试压总时长（秒）";
    [self addSubview:_budget];
    _unit = label(self,@"秒（1–86400）",font(12),0x415958);
    _unit.frame = NSMakeRect(192,132,120,21);
    _independent = [NSButton checkboxWithTitle:@"独立 CPU 打包" target:self action:@selector(changed:)];
    _independent.frame = NSMakeRect(314,130,145,25);
    _independent.toolTip = @"不使用跨图引用，允许独立处理图片。";
    [self addSubview:_independent];
    _limit = label(self,@"",font(12),0x526d68);
    _limit.frame = NSMakeRect(8,106,456,21);
    _gpu = [NSButton checkboxWithTitle:@"允许使用 Metal（GPU）" target:self action:@selector(changed:)];
    _gpu.frame = NSMakeRect(5,76,215,25);
    _gpu.state = metal ? NSControlStateValueOn : NSControlStateValueOff;
    [self addSubview:_gpu];
    _gpuBlocks = [NSButton checkboxWithTitle:@"用 Metal 试压 Zstd 数据块" target:self action:@selector(changed:)];
    _gpuBlocks.hidden = ![gpuFeatures() containsObject:@"gpu-zstd"];
    [self addSubview:_gpuBlocks];
    _gpuHint = label(self,@"",font(12),0x526d68);
    _gpuHint.frame = NSMakeRect(8,55,456,21);
    _original = label(self,@"",font(12),0x526d68);
    _original.frame = NSMakeRect(8,34,456,21);
    _scope = label(self,optimizing ? @"保留原包及全部条目（含 .DS_Store）。无节省时另存等大副本。"
                                   : @"默认忽略 .DS_Store。分享给旧版用户可选「极致快速」。",font(12),0x526d68);
    _scope.frame = NSMakeRect(8,13,456,21);
    [self changed:nil];
    return self;
}
- (void)changed:(id)sender {
    NSInteger mode = _menuButton.indexOfSelectedItem;
    BOOL fast = mode==Fast;
    NSString *compatibility = fast ? (_optimizing ? @"优化可能保留新版编码。" : @"从原件快速打包可供旧版读取。") : CodecVersion;
    _original.stringValue = [@"保留原文件名，逐字节还原内容。" stringByAppendingString:compatibility];
    _independent.hidden = _optimizing || mode!=Smart;
    if (_independent.hidden) _independent.state=NSControlStateValueOff;
    if (sender==_independent && _independent.state==NSControlStateValueOn) {
        _gpu.state=NSControlStateValueOff;
        sender=_gpu;
    }
    const auto& selected=shmode::get(int(_codecButton.selectedTag));
    if (!fast && selected.gpu() && _gpu.state!=NSControlStateValueOn) {
        if(sender==_gpu)[_codecButton selectItemWithTag:selected.cpuAlternative()];
        else _gpu.state=NSControlStateValueOn;
    }
    if (_gpu.state==NSControlStateValueOn) _independent.state=NSControlStateValueOff;
    const auto& choice=shmode::get(int(_codecButton.selectedTag));
    _scoreHeader.hidden=_scoreLegendLabel.hidden=fast;
    _modeHint.stringValue = fast ? @"只压缩文件数据块" :
        choice.id!=shmode::Auto ? @"手选像素编码优先" :
        mode==Smart ? @"抽样选择编解码合计最快的方案" : @"双路选优，尝试更小的码流";
    _gpu.hidden = fast || ![gpuFeatures() containsObject:@"gpufit"];
    _gpuBlocks.frame = NSMakeRect(fast?5:223,76,238,25);
    _gpuBlocks.enabled = fast || _gpu.state==NSControlStateValueOn;
    if (!_gpuBlocks.enabled) _gpuBlocks.state = NSControlStateValueOff;
    _codecButton.hidden = fast;
    _skipCodec.hidden = !fast;
    if (fast) {
        _gpuHint.stringValue = _gpuBlocks.state==NSControlStateValueOn
            ? @"跳过像素编码和跨图差值，Metal 仅试压普通数据块。"
            : @"使用 CPU，跳过图片重编码和跨图差值。";
    } else if (_gpu.state!=NSControlStateValueOn) {
        _gpuHint.stringValue = @"当前仅使用 CPU，不尝试 GPU 训练。";
    } else if (choice.trained()) {
        _gpuHint.stringValue=[NSString stringWithFormat:@"%@ 用 Metal 逐图训练，CPU 负责编码和解码。",@(choice.brief)];
    } else if(choice.gpu()){
        _gpuHint.stringValue=@"Metal 运行神经网络。归档可以在 CPU 上解压。";
    } else if (_codecButton.indexOfSelectedItem>0) {
        _gpuHint.stringValue = @"所选像素编码使用 CPU，Metal 可辅助计算跨图差值。";
    } else {
        _gpuHint.stringValue = mode==Smart ? @"HUE1、VIV1 用 Metal 训练，其他四项用 CPU。解码均用 CPU。"
                                            : @"自动选优时，符合条件的图片可用 Metal 训练或计算跨图差值。";
    }
    _codecButton.enabled = mode!=Fast;
    _codecTitle.textColor = ink(_codecButton.enabled ? 0x294e4d : 0x72837e);
    _codecButton.toolTip = mode==Fast ? @"「极致快速」跳过图片重编码。"
        : _codecButton.selectedItem.toolTip;
    if (mode==Fast)
        _formats.stringValue = _optimizing ? @"仅处理存储后变大的条目和普通数据块，不额外重编码 JPEG XL、WebP 等。"
                                         : @"JPEG XL、WebP 等图片按普通文件压缩，跳过图片重编码。";
    else if (_codecButton.indexOfSelectedItem>0)
        _formats.stringValue = @"仅对适合重编码的图片尝试所选编码。JPEG 不会再次有损压缩。";
    else
        _formats.stringValue = mode==Maximum ? @"双路比较 FUS1 与 QCH1，预算内可再试 JPEG XL、WebP 等。"
            : _gpu.state==NSControlStateValueOn ? @"候选为 SPD1、FUS1、DIC1、HUE1、VIV1 和 TUR1。"
                                                 : @"仅 CPU 时比较 SPD1、FUS1、DIC1 和 TUR1。";
    _notice.stringValue = mode!=Fast ? @"计入还原数据后，若 SHC 无法节省空间，改用原文件或普通压缩。"
        : (_optimizing ? @"优先缩短优化时间，完成后仍会校验整个归档。" : @"优先缩短打包时间，归档可能比「智能均衡」更大。");
    _budget.enabled = mode==Maximum;
    _budgetTitle.textColor = _unit.textColor = ink(_budget.enabled ? 0x294e4d : 0x72837e);
    _limit.stringValue = _budget.enabled
        ? @"仅限制额外试压。已开始的单张图或数据块、基本归档与校验仍会完成。"
        : @"仅「极致压图」可设置额外试压时长。";
}
- (BOOL)validBudget {
    if (_menuButton.indexOfSelectedItem!=Maximum) return YES;
    NSString *value = _budget.stringValue;
    NSCharacterSet *bad = [NSCharacterSet characterSetWithCharactersInString:@"0123456789"].invertedSet;
    return value.length && [value rangeOfCharacterFromSet:bad].location==NSNotFound &&
           value.integerValue>=1 && value.integerValue<=86400;
}
- (NSArray<NSString *> *)flags {
    NSMutableArray *args = [NSMutableArray array];
    NSInteger mode = _menuButton.indexOfSelectedItem;
    const BOOL blocks = !_gpuBlocks.hidden && _gpuBlocks.enabled && _gpuBlocks.state==NSControlStateValueOn;
    if (blocks) [args addObject:@"--gpu-zstd"];
    else if (mode==Fast || _gpu.state!=NSControlStateValueOn) [args addObject:@"--cpu"];
    if (!_optimizing && mode==Smart && _independent.state==NSControlStateValueOn)
        [args addObject:@"--independent"];
    if (mode==Maximum) [args addObjectsFromArray:@[@"--max",@"--budget",@(_budget.integerValue).stringValue]];
    if (mode==Fast) [args addObject:@"--fast"];
    else if (_codecButton.indexOfSelectedItem>0)
        [args addObjectsFromArray:@[@"--codec",_codecButton.selectedItem.representedObject]];
    return args;
}
@end

static void rounded(NSRect r, CGFloat radius, unsigned color) {
    [ink(color) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] fill];
}
// Draw directly from the same value used by the numeric label. The native
// indicator otherwise animates behind the label during short multi-file jobs.
@interface ArchiveMeter : NSView
@property(nonatomic) double doubleValue;
@end
@implementation ArchiveMeter
- (BOOL)isAccessibilityElement { return YES; }
- (NSString *)accessibilityRole { return NSAccessibilityProgressIndicatorRole; }
- (id)accessibilityValue { return @(_doubleValue); }
- (id)accessibilityMinValue { return @0; }
- (id)accessibilityMaxValue { return @100; }
- (void)setDoubleValue:(double)v { _doubleValue = MIN(100., MAX(0.,v)); self.needsDisplay = YES; }
- (void)drawRect:(NSRect)dirty {
    NSRect track = NSMakeRect(0,4,NSWidth(self.bounds),9);
    rounded(track,4.5,0xdde6df);
    track.size.width *= _doubleValue / 100.;
    if(track.size.width>0)rounded(track,MIN(4.5,track.size.width/2),0x287366);
}
@end
static void textAt(NSString *s, NSFont *face, unsigned color, NSRect r, NSTextAlignment align=NSTextAlignmentLeft) {
    NSMutableParagraphStyle *p = [NSMutableParagraphStyle new];
    p.alignment = align;
    p.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [s drawInRect:r withAttributes:@{NSFontAttributeName:face, NSForegroundColorAttributeName:ink(color),
                                      NSParagraphStyleAttributeName:p}];
}
static NSImage *symbol(NSString *name, CGFloat size, unsigned color) {
    NSImage *s = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    NSImageSymbolConfiguration *config = [NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightMedium];
    return [s imageWithSymbolConfiguration:[config configurationByApplyingConfiguration:
            [NSImageSymbolConfiguration configurationWithPaletteColors:@[ink(color)]]]];
}

// Derive a map from the archive index without decompressing image content.
static unsigned tint(NSUInteger n) {
    static const unsigned palette[] = {0x316b65,0xb0644b,0x4d6d91,0x947741,0x755687,0x4f796e,0x98516e};
    return palette[n % 7];
}
static NSImage *layoutMap(NSDictionary *entry) {
    CGFloat w = [entry[@"width"] doubleValue], h = [entry[@"height"] doubleValue];
    CGFloat scale = MIN(212./w,104./h);
    NSArray *layers = entry[@"layers"];
    NSSize map = NSMakeSize(214.,ceil(h*scale)+2);
    return [NSImage imageWithSize:map flipped:YES drawingHandler:^BOOL(NSRect bounds) {
        const CGFloat left = (map.width-w*scale)/2;
        rounded(NSMakeRect(left,1,w*scale,h*scale),0,0xe5e6e2);
        NSUInteger order = 0;
        for (NSArray *l in layers) {
            NSRect rect = NSMakeRect(left+[l[3] doubleValue]*scale,1+[l[4] doubleValue]*scale,
                                     [l[5] doubleValue]*scale,[l[6] doubleValue]*scale);
            if (rect.size.width>3 && rect.size.height>3) rect = NSInsetRect(rect,.4,.4);
            rounded(rect,0,tint(order++));
            NSString *number = [NSString stringWithFormat:@"%lu",(unsigned long)order];
            if (rect.size.width>number.length*8+5 && rect.size.height>16) {
                textAt(number,digits(11),0xffffff,NSMakeRect(NSMinX(rect),NSMidY(rect)-7,NSWidth(rect),15),
                       NSTextAlignmentCenter);
            }
        }
        return YES;
    }];
}

@interface Control : NSButton
@property BOOL primary;
@property(copy) NSString *glyph;
@end
@implementation Control
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty {
    BOOL primary = self.primary, down = self.cell.isHighlighted;
    unsigned foreground = primary ? 0xffffff : self.enabled ? 0x285656 : 0x99a6a4;
    NSRect r = NSInsetRect(self.bounds,1,1);
    rounded(r,8,primary ? (!self.enabled ? 0xb3c4c1 : down ? 0x153b40 : 0x27585b) : 0xcbd7d2);
    if (!primary) rounded(NSInsetRect(r,1,1),7,down ? 0xe0eeea : 0xffffff);
    NSImage *icon = symbol(self.glyph,13,foreground);
    CGFloat w = [self.title sizeWithAttributes:@{NSFontAttributeName:self.font}].width;
    CGFloat start = floor((r.size.width-w-23)*.5);
    [icon drawInRect:NSMakeRect(start, NSMidY(r)-8,17,16) fromRect:NSZeroRect
           operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    textAt(self.title,self.font,foreground,NSMakeRect(start+23,NSMidY(r)-9,w+4,22));
}
- (void)drawFocusRingMask {
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,1,1) xRadius:8 yRadius:8] fill];
}
@end

static Control *button(NSView *view, id target, SEL action, NSString *title, NSString *glyph, BOOL primary=NO) {
    Control *b = [Control new];
    b.title = title; b.glyph = glyph; b.primary = primary;
    b.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    b.target = target; b.action = action; b.bordered = NO;
    [b setButtonType:NSButtonTypeMomentaryPushIn];
    [view addSubview:b];
    return b;
}

static constexpr CGFloat top = 78, infoH = 86, side = 270, foot = 65, toolsH = 52;
@interface Surface : NSView
@property BOOL loaded;
@property(copy) NSString *operation;
@property BOOL hover;
@end
@implementation Surface
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)dirty {
    const CGFloat w = NSWidth(self.bounds), h = NSHeight(self.bounds);
    rounded(self.bounds,0,0xfaf9f5);
    rounded(NSMakeRect(0,top-1,w,1),0,0xdde2dc);
    rounded(NSMakeRect(0,h-foot,w,1),0,0xdde2dc);
    NSImage *mark = [NSImage imageNamed:@"Mica"];
    [mark drawInRect:NSMakeRect(20,16,45,45) fromRect:NSZeroRect
        operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    textAt(Name,song(24),0x233f41,NSMakeRect(75,11,233,35));
    textAt(@"S H P A C K",digits(10.5),0x6d8580,NSMakeRect(77,48,190,17));
    if (_loaded) {
        rounded(NSMakeRect(0,top,w,infoH),0,0xeaf0eb);
        rounded(NSMakeRect(0,top+infoH,w-side,h-top-infoH-foot),0,0xffffff);
        rounded(NSMakeRect(w-side,top+infoH,1,h-top-infoH-foot),0,0xdce3de);
        rounded(NSMakeRect(0,top+infoH+toolsH,w-side-1,29),0,0xf3f5f1);
        for (int i=0; i<3; ++i) {
            CGFloat x = w-418+i*137;
            rounded(NSMakeRect(x,top+22,1,42),0,0xd1ddd6);
            textAt(@[@"原始大小",@"归档大小",@"体积变化"][i],font(11.5),0x677e77,NSMakeRect(x+18,top+19,116,18));
        }
        CGFloat x = w-side+20;
        textAt(@"条目详情",song(20),0x244849,NSMakeRect(x,top+infoH+14,220,30));
        rounded(NSMakeRect(x,top+infoH+50,side-40,1),0,0xdce3de);
    } else {
        NSRect pad = NSMakeRect(23,top+22,w-46,h-top-foot-44);
        rounded(pad,16,_hover ? 0xeaf3ef : 0xf2f3ec);
        [ink(_hover ? 0x41726a : 0xc0cec5) setStroke];
        NSBezierPath *border = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(pad,1,1) xRadius:16 yRadius:16];
        CGFloat dashes[] = {7,6}; [border setLineDash:dashes count:2 phase:0]; [border stroke];
        CGFloat x = NSMidX(pad), y = NSMidY(pad);
        // A paper folio with the same mark as the app bundle.
        rounded(NSMakeRect(x-63,y-109,126,78),9,0x9dbbb2);
        rounded(NSMakeRect(x-63,y-117,57,17),7,0x9dbbb2);
        rounded(NSMakeRect(x-53,y-100,105,58),5,0xfffffd);
        for (int i=0;i<2;i++) rounded(NSMakeRect(x-41,y-91+i*7,64-i*19,2),1,0xd5e3dc);
        rounded(NSMakeRect(x-67,y-77,134,60),9,0x326460);
        [mark drawInRect:NSMakeRect(x-19,y-66,38,38) fromRect:NSZeroRect
            operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        textAt(_operation.length ? @"正在创建归档" : @"把文件或文件夹拖到这里",song(25),0x1d3e40,NSMakeRect(40,y+8,w-80,42),NSTextAlignmentCenter);
        textAt(_operation.length ? _operation : @"多选项目可一起打包，拖入 .shpack 可查看内容",font(14),0x58736e,
               NSMakeRect(40,y+54,w-80,28),NSTextAlignmentCenter);
    }
    if (_hover && _loaded) {
        [ink(0x337c77) setStroke];
        NSBezierPath *border = [NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds,2,2)];
        border.lineWidth = 4; [border stroke];
    }
}
@end

@interface ArchiveWindow : NSWindow
@property(copy) BOOL (^drop)(NSArray<NSURL *> *,BOOL);
@end
@implementation ArchiveWindow
- (BOOL)offer:(id<NSDraggingInfo>)drag commit:(BOOL)commit {
    NSArray *urls = [drag.draggingPasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    return urls.count && self.drop(urls,commit);
}
- (void)highlight:(BOOL)on {
    Surface *page = (Surface *)self.contentView;
    page.hover = on; page.needsDisplay = YES;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)drag {
    BOOL allowed = [self offer:drag commit:NO];
    [self highlight:allowed];
    return allowed ? NSDragOperationCopy : NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)drag { [self highlight:NO]; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)drag {
    [self highlight:NO];
    return [self offer:drag commit:YES];
}
@end

@interface ArchiveUI : NSObject <NSApplicationDelegate,NSWindowDelegate,NSTableViewDataSource,NSTableViewDelegate,NSSearchFieldDelegate,NSMenuItemValidation,NSOpenSavePanelDelegate> {
    ArchiveWindow *_window;
    Surface *_page;
    NSScrollView *_list, *_details;
    NSTextView *_detail;
    NSTableView *_table;
    NSSearchField *_search;
    NSTextField *_title, *_caption, *_metrics[3], *_headers[4], *_count, *_status;
    Control *_open, *_pack, *_optimize, *_verify, *_one, *_all, *_reveal;
    NSProgressIndicator *_spinner;
    ArchiveMeter *_bar;
    NSTextField *_phase, *_filename, *_fraction, *_percent, *_summary;
    NSTimer *_meterTimer;
    NSArray<NSString *> *_pending;
    NSString *_fileCounts;
    NSTimeInterval _meterStart;
    NSInteger _elapsedSeconds;
    BOOL _progress;
    NSURL *_archive, *_result;
    NSDictionary *_info, *_index;
    NSArray<NSDictionary *> *_rows;
    BOOL _busy;
    NSInteger _jobCount;
#ifdef SHPACK_UI_TEST
    NSString *_failure;
    BOOL _captureLive, _capturedLive;
#endif
}
- (BOOL)canStart;
@end

@implementation ArchiveUI
- (void)chooseJobs:(NSMenuItem *)item {
    if (!self.canStart) return;
    _jobCount = item.tag;
    for (NSMenuItem *option in item.menu.itemArray)
        option.state = option==item ? NSControlStateValueOn : NSControlStateValueOff;
}
- (void)menu {
    NSMenu *main = [NSMenu new];
    NSMenu *app = [NSMenu new];
    [main addItemWithTitle:Name action:NULL keyEquivalent:@""].submenu = app;
    [app addItemWithTitle:@"关于Mica Archive" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:@"隐藏Mica Archive" action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:@"退出Mica Archive" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu *file = [[NSMenu alloc] initWithTitle:@"文件"];
    [main addItemWithTitle:@"文件" action:NULL keyEquivalent:@""].submenu = file;
    [file addItemWithTitle:@"新建归档…" action:@selector(create:) keyEquivalent:@"n"].target = self;
    [file addItemWithTitle:@"打开归档…" action:@selector(open:) keyEquivalent:@"o"].target = self;
    [file addItem:NSMenuItem.separatorItem];
    [file addItemWithTitle:@"优化归档…" action:@selector(optimize:) keyEquivalent:@""].target = self;
    [file addItemWithTitle:@"校验归档" action:@selector(verify:) keyEquivalent:@"k"].target = self;
    [file addItemWithTitle:@"提取此项…" action:@selector(extract:) keyEquivalent:@"e"].target = self;
    [file addItemWithTitle:@"全部解压…" action:@selector(unpack:) keyEquivalent:@"u"].target = self;
    [file addItem:NSMenuItem.separatorItem];
    [file addItemWithTitle:@"关闭窗口" action:@selector(performClose:) keyEquivalent:@"w"];
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"编辑"];
    [main addItemWithTitle:@"编辑" action:NULL keyEquivalent:@""].submenu = edit;
    [edit addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
    [edit addItemWithTitle:@"搜索归档" action:@selector(find:) keyEquivalent:@"f"].target = self;
    NSMenu *jobsMenu = [[NSMenu alloc] initWithTitle:@"并发任务"];
    [main addItemWithTitle:@"并发任务" action:NULL keyEquivalent:@""].submenu = jobsMenu;
    for (NSInteger n=0; n<=NSInteger(shjobs::limit); ++n) {
        NSString *title = n ? @(n).stringValue : [NSString stringWithFormat:@"自动 (%u)",shjobs::automatic()];
        NSMenuItem *option = [jobsMenu addItemWithTitle:title action:@selector(chooseJobs:) keyEquivalent:@""];
        option.tag=n;
        option.target=self;
        option.state = n==_jobCount ? NSControlStateValueOn : NSControlStateValueOff;
    }
    NSMenu *help = [[NSMenu alloc] initWithTitle:@"帮助"];
    [main addItemWithTitle:@"帮助" action:NULL keyEquivalent:@""].submenu = help;
    [help addItemWithTitle:@"包内格式说明…" action:@selector(codecHelp:) keyEquivalent:@""].target=self;
    [help addItemWithTitle:@"图像尺寸与内存预算…" action:@selector(imageLimitHelp:) keyEquivalent:@""].target=self;
    NSApp.mainMenu = main;
}
- (void)imageLimitHelp:(id)sender {
    NSAlert *help=[NSAlert new];
    help.messageText=@"图像尺寸与内存预算";
    NSString *limit=[NSString stringWithUTF8String:shlimit::summary().c_str()];
    help.informativeText=[limit stringByAppendingString:@"\n\n单图和归档共用动态限制。可用内存充足时支持 16K。每次处理图片前会检查文件大小和预计工作内存，必要时减少并行任务。\n\n内存不足时，打包保留原文件。已压缩的大图可在释放内存后重试解压。"];
    [help addButtonWithTitle:@"知道了"];
    [help beginSheetModalForWindow:_window completionHandler:nil];
}
- (void)codecHelp:(id)sender {
    NSAlert *help=[NSAlert new];
    help.messageText=@"归档里的图片如何保存";
    help.informativeText=[NSString stringWithFormat:
      @"新建或优化归档时，手动选择的像素编码只用于适合重编码的静态图片。「自动」按文件选择方案。如果原样存储或用 Zstandard 压缩更省空间，归档会采用更小的方案。\n\n"
      @"JXL1 使用无损 JPEG XL。E1 优先速度，E3 平衡速度与体积，E7 花更多时间尝试缩小体积。WBP1 使用无损 WebP。%@%@\n\n"
      @"MGD1、VIV1、HUE1 由 Metal 训练。PYM1 和 PYF1 可选 GPU 或 CPU。所有归档都可用 CPU 解码。极致快速跳过图片重编码，智能均衡抽样比较 SPD1、FUS1、DIC1、HUE1、VIV1 和 TUR1，按编解码总耗时选最快的一项，极致压图从双路选优开始。\n\n"
      @"归档专用记录\nIMG1 把像素码流、可选透明度和原文件修正数据装在一起。RGBA 表示透明 PNG 的还原配方。选中文件，可在详情查看内部编码。\n\n"
      @"JPG1 保存原 JPEG 系数，JGR1 引用九张 JPEG 母图。图层合成与跨图词典会复用其他图片。\n\n"
      @"相同文件可以共用一份数据。解压时逐字节还原文件，核对原文件的 SHA-256。",LibraryVersion,CodecVersion];
    [help addButtonWithTitle:@"知道了"];
    [help beginSheetModalForWindow:_window completionHandler:nil];
}
- (void)applicationWillFinishLaunching:(NSNotification *)note {
    [self menu];
    _window = [[ArchiveWindow alloc] initWithContentRect:NSMakeRect(0,0,1060,656)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskResizable|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.title = Name;
    _window.contentMinSize = NSMakeSize(910,510);
    _window.releasedWhenClosed = NO;
    _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    _window.delegate = self;
    _page = [[Surface alloc] initWithFrame:_window.contentView.bounds];
    _window.contentView = _page;
    [_window registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    __weak ArchiveUI *weak = self;
    _window.drop = ^BOOL(NSArray *urls,BOOL commit) {
        ArchiveUI *owner = weak;
        if (!owner || !owner.canStart) return NO;
        if (commit) [owner receive:urls];
        return YES;
    };
    _open = button(_page,self,@selector(open:),@"打开归档",@"folder");
    _pack = button(_page,self,@selector(create:),@"新建归档",@"plus",YES);
    _optimize = button(_page,self,@selector(optimize:),@"优化",@"arrow.down.right.and.arrow.up.left");
    _optimize.toolTip = @"重新压缩当前归档并另存新包，保留原包和包内所有文件";
    _verify = button(_page,self,@selector(verify:),@"校验",@"checkmark.shield");
    _one = button(_page,self,@selector(extract:),@"提取此项",@"doc.badge.arrow.up");
    _all = button(_page,self,@selector(unpack:),@"全部解压",@"tray.and.arrow.down",YES);
    _reveal = button(_page,self,@selector(reveal:),@"在访达中显示",@"magnifyingglass");
    _reveal.toolTip = @"显示刚生成的文件或目录";
    _status = label(_page,@"支持文件、文件夹及 .shpack 归档",font(13),0x4e6e67);
    _spinner = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    _spinner.style = NSProgressIndicatorStyleSpinning;
    _spinner.displayedWhenStopped = NO;
    [_page addSubview:_spinner];
    _bar = [[ArchiveMeter alloc] initWithFrame:NSZeroRect];
    _bar.accessibilityLabel = @"归档进度";
    [_page addSubview:_bar];
    _phase = label(_page,@"",[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],0x244848);
    _filename = label(_page,@"",font(12.5),0x526d69);
    _fraction = label(_page,@"",digits(12.5),0x4b6c66);
    _percent = label(_page,@"",digits(16),0x1f6257);
    _fraction.alignment = _percent.alignment = NSTextAlignmentRight;
    _summary = label(_page,@"",font(11.5),0x526d68);
    _summary.lineBreakMode = NSLineBreakByTruncatingTail;
    _title = label(_page,@"",song(21),0x1b4244);
    _caption = label(_page,@"",font(12),0x506e65);
    for (int i=0;i<3;++i) _metrics[i] = label(_page,@"",digits(15.5),0x214b4a);
    _count = label(_page,@"",[NSFont systemFontOfSize:14 weight:NSFontWeightSemibold],0x29484a);
    _search = [NSSearchField new];
    _search.placeholderString = @"搜索路径或存储方式";
    _search.delegate = self;
    [_page addSubview:_search];
    _list = [NSScrollView new];
    _list.hasVerticalScroller = YES;
    _list.autohidesScrollers = YES;
    _list.borderType = NSNoBorder;
    _table = [[NSTableView alloc] initWithFrame:NSMakeRect(0,0,732,250)];
    _table.delegate = self;
    _table.dataSource = self;
    _table.rowHeight = 30;
    _table.headerView = nil;
    _table.intercellSpacing = NSMakeSize(9,3);
    _table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleRegular;
    _table.usesAlternatingRowBackgroundColors = YES;
    _table.style = NSTableViewStylePlain;
    _table.allowsColumnReordering = NO;
    _table.allowsColumnResizing = NO;
    _table.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle;
    for (int i=0;i<4;++i) {
        NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@[@"path",@"size",@"stored",@"kind"][i]];
        col.title = @[@"归档路径",@"原始大小",@"存储大小",@"存储方式"][i];
        _headers[i] = label(_page,col.title,font(12),0x54716a);
        if (i==2) _headers[i].toolTip = StorageNote;
        col.width = i ? 98 : 360;
        col.minWidth = i ? 96 : 140;
        if (i) col.resizingMask = NSTableColumnNoResizing;
        [_table addTableColumn:col];
    }
    _list.documentView = _table;
    [_page addSubview:_list];
    _details = [NSScrollView new];
    _details.hasVerticalScroller = YES;
    _details.autohidesScrollers = YES;
    _details.drawsBackground = NO;
    _detail = [[NSTextView alloc] initWithFrame:NSMakeRect(0,0,side-36,200)];
    _detail.editable = NO;
    _detail.selectable = YES;
    _detail.drawsBackground = NO;
    _detail.textContainer.lineFragmentPadding = 0;
    _detail.textContainer.widthTracksTextView = YES;
    _detail.verticallyResizable = YES;
    _detail.autoresizingMask = NSViewWidthSizable;
    _detail.maxSize = NSMakeSize(CGFLOAT_MAX,CGFLOAT_MAX);
    _details.documentView = _detail;
    [_page addSubview:_details];
    [self layout];
    [self update];
    [_window center];
}
- (void)layout {
    if (!_page) return;
    const CGFloat w = NSWidth(_page.bounds), h = NSHeight(_page.bounds), split = w-side;
    _open.frame = NSMakeRect(w-270,20,119,38);
    _pack.frame = NSMakeRect(w-142,20,119,38);
    _optimize.frame = NSMakeRect(w-371,20,92,38);
    _title.frame = NSMakeRect(24,top+13,w-466,34);
    _caption.frame = NSMakeRect(25,top+50,w-466,22);
    for (int i=0;i<3;++i) _metrics[i].frame = NSMakeRect(w-400+137*i,top+40,119,28);
    _count.frame = NSMakeRect(22,top+infoH+16,split-272,22);
    _search.frame = NSMakeRect(split-247,top+infoH+12,228,28);
    CGFloat y = top+infoH+toolsH;
    _list.frame = NSMakeRect(0,y+29,split-1,h-foot-y-29);
    [_table sizeToFit];
    for (int i=0;i<4;i++) {
        NSRect r = [_table rectOfColumn:i];
        _headers[i].frame = NSMakeRect(NSMinX(r)+(i ? 5:15),y+6,90,20);
        _headers[i].hidden = !_archive;
    }
    _details.frame = NSMakeRect(split+20,y+15,side-34,h-foot-y-24);
    _detail.minSize = NSMakeSize(0,_details.contentSize.height);
    [_detail setFrameSize:NSMakeSize(_details.contentSize.width,MAX(_detail.frame.size.height,_details.contentSize.height))];
    y = h-foot+14;
    _spinner.frame = NSMakeRect(22,y+9,18,18);
    _status.frame = NSMakeRect(_busy ? 50:23,y+(_summary.hidden?9:-3),w-584,24);
    _summary.frame = NSMakeRect(23,y+19,w-556,22);
    _phase.frame = NSMakeRect(22,y-3,165,21);
    _filename.frame = NSMakeRect(197,y-3,w-475,21);
    _fraction.frame = NSMakeRect(w-263,y-3,168,21);
    _percent.frame = NSMakeRect(w-90,y-6,66,25);
    _bar.frame = NSMakeRect(23,y+20,w-46,17);
    _reveal.frame = NSMakeRect(w-523,y,140,37);
    _verify.frame = NSMakeRect(w-357,y,84,37);
    _one.frame = NSMakeRect(w-265,y,114,37);
    _all.frame = NSMakeRect(w-143,y,120,37);
}
- (void)windowDidResize:(NSNotification *)note { [self layout]; }
- (BOOL)canStart { return !_busy && !_window.attachedSheet; }
- (NSDictionary *)selected {
    NSInteger i = _table.selectedRow;
    return i>=0 && i<(NSInteger)_rows.count ? _rows[i] : nil;
}
- (void)update {
    BOOL loaded = _archive!=nil;
    _page.loaded = loaded;
    _page.needsDisplay = YES;
    for (NSView *v in @[_title,_caption,_metrics[0],_metrics[1],_metrics[2],_list,_details,_search,_count,_one,_all,_verify,_optimize]) v.hidden = !loaded;
    _reveal.hidden = !_result;
    for (NSView *v in @[_bar,_phase,_filename,_fraction,_percent]) v.hidden = !_progress;
    _status.hidden = _progress;
    _summary.hidden = _busy || !_summary.stringValue.length;
    if (_progress) _one.hidden = _all.hidden = _verify.hidden = YES;
    _open.enabled = _pack.enabled = _verify.enabled = _all.enabled = _search.enabled = !_busy;
    _optimize.enabled = loaded && !_busy;
    _one.enabled = (!_busy && self.selected);
    if (_busy && !_progress) [_spinner startAnimation:nil]; else [_spinner stopAnimation:nil];
    [self layout];
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
    if (!self.canStart) return NO;
    if (item.action==@selector(chooseJobs:)) return YES;
    if (item.action==@selector(imageLimitHelp:) || item.action==@selector(codecHelp:)) return YES;
    if (item.action==@selector(create:) || item.action==@selector(open:)) return YES;
    return _archive && (item.action!=@selector(extract:) || self.selected);
}
- (void)show:(NSString *)message error:(BOOL)failed {
    _status.stringValue = message;
    _status.toolTip = message;
    _status.textColor = ink(failed ? 0xa23a30 : 0x335f59);
}
- (void)problem:(NSString *)message {
    [self show:@"操作未完成" error:YES];
#ifdef SHPACK_UI_TEST
    _failure = [message copy];
    fprintf(stderr,"GUI: %s\n",message.UTF8String);
#else
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"操作未完成";
    alert.informativeText = message;
    [alert addButtonWithTitle:@"好"];
    [alert beginSheetModalForWindow:_window completionHandler:nil];
#endif
}
- (void)present:(NSDictionary *)data url:(NSURL *)url {
    _archive = url;
    _window.representedURL = url;
    _window.title = url.lastPathComponent;
    _title.stringValue = clean(url.lastPathComponent);
    _title.toolTip = url.path;
    _info = data[@"info"]; _index = data[@"index"];
    NSUInteger dirs = 0, refs = 0;
    for (NSDictionary *e in _info[@"entries"]) {
        dirs += [e[@"kind"] isEqual:@"dir"];
        refs += [e[@"parents"] count]>0;
    }
    _caption.stringValue = [NSString stringWithFormat:@"%lu 个文件  ·  %lu 个文件夹  ·  %lu 个引用条目",
        (unsigned long)(_index.count-dirs),(unsigned long)dirs,(unsigned long)refs];
    _metrics[0].stringValue = bytes(_info[@"original"]);
    _metrics[1].stringValue = bytes(_info[@"packed"]);
    _metrics[2].stringValue = ratio(_info[@"original"],_info[@"packed"]);
    _metrics[2].textColor = ink([_info[@"original"] compare:_info[@"packed"]]==NSOrderedAscending ? 0xa34a38:0x1c7360);
    _search.stringValue = @"";
    [self filter];
    [self update];
}
- (void)find:(id)sender { [_window makeFirstResponder:_search]; }
- (void)controlTextDidChange:(NSNotification *)n { [self filter]; }
- (void)filter {
    NSString *needle = [_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    _rows = _info[@"entries"];
    if (needle.length) {
        _rows = [_rows filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSDictionary *e,NSDictionary *bindings) {
            return [e[@"path"] localizedCaseInsensitiveContainsString:needle] ||
                [e[@"kind"] localizedCaseInsensitiveContainsString:needle] ||
                [e[@"codec"] localizedCaseInsensitiveContainsString:needle] ||
                [method(e[@"kind"]) localizedCaseInsensitiveContainsString:needle];
        }]];
    }
    _count.stringValue = [NSString stringWithFormat:needle.length ? @"找到 %lu 个条目" : @"归档内容  ·  %lu 项",(unsigned long)_rows.count];
    [_table reloadData];
    if (_rows.count) {
        [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
        [_table scrollRowToVisible:0];
    }
    [self tableViewSelectionDidChange:[NSNotification notificationWithName:NSTableViewSelectionDidChangeNotification object:_table]];
}
- (NSInteger)numberOfRowsInTableView:(NSTableView *)table { return _rows.count; }
- (NSView *)tableView:(NSTableView *)view viewForTableColumn:(NSTableColumn *)col row:(NSInteger)row {
    NSString *key = col.identifier;
    NSDictionary *e = _rows[row];
    BOOL file = [key isEqual:@"path"], size = [key isEqual:@"size"] || [key isEqual:@"stored"];
    BOOL dir = [e[@"kind"] isEqual:@"dir"];
    NSString *value = file ? clean(e[key]) : size ? (dir ? @"—" : bytes(e[key])) : method(e[key]);
    if (!size && !file && e[@"codec"] && ([value isEqual:@"SHC-RGBA"] || [value isEqual:@"SHC-IMG1"]))
        value=[NSString stringWithFormat:@"%@ · %@",[value substringFromIndex:4],e[@"codec"]];
    NSTableCellView *cell = [view makeViewWithIdentifier:key owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0,0,col.width,30)];
        cell.identifier = key;
        if (file) {
            NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(10,6,19,18)];
            [cell addSubview:icon]; cell.imageView = icon;
        }
        CGFloat pad = file ? 36:0;
        cell.textField = label(cell,@"",size ? digits(12):font(13),0x304548);
        cell.textField.frame = NSMakeRect(pad,5,col.width-pad,21);
        cell.textField.autoresizingMask = NSViewWidthSizable;
    }
    if (file) {
        NSString *icon = dir ? @"folder" : [e[@"kind"] isEqual:@"alias"] ? @"link" :
            [e[@"kind"] isEqual:@"layers"] ? @"square.3.layers.3d" : ([e[@"width"] intValue] || [e[@"pngWidth"] intValue] || [e[@"kind"] hasPrefix:@"SHC-"]) ? @"photo":@"doc";
        cell.imageView.image = symbol(icon,14,dir ? 0x397879:0x57746b);
    }
    cell.textField.stringValue = value;
    BOOL grew = [e[@"stored"] compare:e[@"size"]]==NSOrderedDescending;
    BOOL stored = [key isEqual:@"stored"];
    cell.textField.textColor = stored && grew ? ink(0xa34435) : NSColor.labelColor;
    if (!size && !file && [e[@"kind"] isEqual:@"SHC-IMG1"]) {
        cell.toolTip = grew ? [ExtendedNote stringByAppendingString:PackTip] : ExtendedNote;
    } else if (stored && !dir) {
        cell.toolTip = [NSString stringWithFormat:@"%@ B\n%@",e[key],StorageNote];
    } else {
        cell.toolTip = size && !dir ? [NSString stringWithFormat:@"%@ B",e[key]] : value;
    }
    return cell;
}
- (void)tableViewSelectionDidChange:(NSNotification *)n {
    NSDictionary *e = self.selected;
    _one.enabled = !_busy && e;
    NSMutableAttributedString *text = [NSMutableAttributedString new];
    void (^line)(NSString *, NSFont *, unsigned, CGFloat) = ^(NSString *s,NSFont *f,unsigned rgb,CGFloat gap){
        NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
        style.lineBreakMode = NSLineBreakByCharWrapping;
        style.paragraphSpacing = gap;
        style.lineSpacing = 2;
        [text appendAttributedString:[[NSAttributedString alloc] initWithString:[s stringByAppendingString:@"\n"]
            attributes:@{NSFontAttributeName:f,NSForegroundColorAttributeName:ink(rgb),NSParagraphStyleAttributeName:style}]];
    };
    if (e) {
        line(clean(e[@"path"]),[NSFont systemFontOfSize:14 weight:NSFontWeightSemibold],0x244745,8);
        NSString *kind = method(e[@"kind"]);
        if ([e[@"width"] intValue]) kind = [NSString stringWithFormat:@"%@  ·  %@ × %@",kind,e[@"width"],e[@"height"]];
        line(kind,font(12),0x58706e,9);
        if (e[@"codec"] && ([e[@"kind"] isEqual:@"SHC-IMG1"] || e[@"jxlEffort"])){
            NSString *codec = e[@"jxlEffort"] ? [NSString stringWithFormat:@"JPEG XL · e%@", e[@"jxlEffort"]] : e[@"codec"];
            line([NSString stringWithFormat:@"像素编码  ·  %@",codec],font(12.5),0x225e57,4);
            if(e[@"colorBytes"] && e[@"repairBytes"]){
                line([NSString stringWithFormat:@"颜色码流 %@  ·  透明度 %@",bytes(e[@"colorBytes"]),bytes(e[@"alphaBytes"])],font(12),0x546f70,4);
                line([NSString stringWithFormat:@"原文件修正数据 %@",bytes(e[@"repairBytes"])],font(12),0x546f70,10);
            }
        }
        if ([e[@"kind"] isEqual:@"SHC-JPG1"])
            line(@"JPG1 记录原 JPEG 的量化系数和码表，内部使用 JER1，无需再次有损压缩。",font(12),0x355858,8);
        if ([e[@"kind"] isEqual:@"SHC-JGR1"])
            line(@"JGR1 引用九张 JPEG 母图，重建原有系数与文件字节。",font(12),0x355858,8);
        if ([e[@"codec"] isEqual:@"JXL1"] || [e[@"codec"] isEqual:@"WBP1"] ||
            [e[@"kind"] isEqual:@"SHC-JXL1"] || [e[@"kind"] isEqual:@"SHC-WBP1"])
            line(LibraryVersion,font(12),0x355858,8);
        else if (e[@"codec"] && ![@[@"FUS1",@"MGD1",@"SPD1",@"JER1"] containsObject:e[@"codec"]])
            line(CodecVersion,font(12),0x355858,8);
        if (![e[@"kind"] isEqual:@"dir"]) {
            line(@"原始大小  →  存储大小",font(11.5),0x65827c,5);
            line([NSString stringWithFormat:@"%@  →  %@",bytes(e[@"size"]),bytes(e[@"stored"])],digits(13),0x284443,4);
            BOOL grew = [e[@"stored"] compare:e[@"size"]]==NSOrderedDescending;
            NSString *change = ratio(e[@"size"],e[@"stored"]);
            if (grew) {
                NSNumber *extra = @([e[@"stored"] unsignedLongLongValue]-[e[@"size"] unsignedLongLongValue]);
                change = [NSString stringWithFormat:@"%@  ·  多 %@",change,bytes(extra)];
            }
            line(change,font(12),grew ? 0xa34435 : 0x2d7566,6);
            line(StorageNote,font(11.5),0x637672,13);
            if ([e[@"kind"] isEqual:@"SHC-RGBA"] && e[@"codec"]) {
                line([NSString stringWithFormat:@"颜色使用 %@，透明度单独无损保存。",e[@"codec"]],font(12),0x355858,10);
            }
            if ([e[@"kind"] isEqual:@"store"]) {
                line(@"这个文件按原始字节保存，可以单独提取。",font(12.5),0x355858,7);
                NSString *ext = [e[@"path"] pathExtension].lowercaseString;
                if ([ext isEqual:@"mp4"])
                    line(@"MP4 通常已压缩。普通压缩没有收益时，保留原始视频流。",font(12),0x546f70,9);
                else if (e[@"pngWidth"] && e[@"pngHeight"]) {
                    const auto w=[e[@"pngWidth"] unsignedLongLongValue],h=[e[@"pngHeight"] unsignedLongLongValue];
                    const auto n=[e[@"size"] unsignedLongLongValue];
                    NSString *message;
                    if (n>512ull*1024*1024) message=@"原文件超过 512 MiB，按普通文件保存。";
                    else if (!shlimit::fits(w,h,n)) message=[NSString stringWithUTF8String:shlimit::reason(w,h,n).c_str()];
                    else message=[NSString stringWithFormat:@"%@ × %@ 在当前内存预算内。点「优化」可尝试无损重编码，若无收益则保留原数据。",e[@"pngWidth"],e[@"pngHeight"]];
                    line(message,font(12),0x546f70,9);
                }
                else if ([ext isEqual:@"png"])
                    line(@"可能原因包括快速打包、当时内存不足，或计入还原数据后没有节省。",font(12),0x546f70,9);
                else
                    line(@"文件可能已压缩。若没有空间收益，直接保存能避免额外的解压开销。",font(12),0x546f70,9);
            }
            if ([e[@"kind"] isEqual:@"SHC-IMG1"]) {
                line(ExtendedNote,font(12.5),0x355858,7);
                if (grew) {
                    line(@"像素和修正数据合计超过原文件大小。",font(12),0xa34435,5);
                    line(PackTip,font(12),0x355858,11);
                }
            }
        }
        NSUInteger refs = [e[@"parents"] count];
        NSArray *layers = e[@"layers"];
        if (layers.count && [e[@"width"] intValue] && [e[@"height"] intValue]) {
            BOOL tiles = [e[@"kind"] isEqual:@"tiles"];
            line([NSString stringWithFormat:@"%@  ·  %lu 项依赖  ·  %lu %@",
                tiles ? @"拼块分布" : @"图层分布",(unsigned long)refs,(unsigned long)layers.count,
                tiles ? @"块" : @"层"],[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],0x284443,6);
            NSTextAttachment *map = [[NSTextAttachment alloc] initWithData:nil ofType:nil];
            map.image = layoutMap(e);
            map.bounds = NSMakeRect(0,0,map.image.size.width,map.image.size.height);
            [text appendAttributedString:[NSAttributedString attributedStringWithAttachment:map]];
            line(@"",font(3),0x355858,5);
            line(@"按放置顺序编号，提取时自动还原。",font(12),0x65827c,9);
            NSUInteger i = 0;
            for (NSArray *l in layers) {
                NSString *file = _index[l[0]][@"path"];
                line([NSString stringWithFormat:@"%lu   %@",(unsigned long)i+1, file ? clean(file):l[0]],
                     [NSFont systemFontOfSize:13 weight:NSFontWeightMedium],tint(i),3);
                if (tiles) line([NSString stringWithFormat:@"选自 (%@, %@)",l[1],l[2]],font(11.5),0x637672,3);
                line([NSString stringWithFormat:@"放在 (%@, %@)  ·  %@ × %@",l[3],l[4],l[5],l[6]],font(11.5),0x637672,12);
                ++i;
            }
        } else {
            line(refs ? [NSString stringWithFormat:@"依赖条目  ·  %lu",(unsigned long)refs] : @"提取说明",
                 [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],0x284443,7);
            if (refs) line(@"单项提取时会自动读取以下内容。",font(12),0x65827c,10);
            line(dependencies(e,_index),font(13),0x355858,3);
        }
    } else line(@"没有选中的条目",font(13),0x607b75,0);
    [_detail.textStorage setAttributedString:text];
    [_detail scrollRangeToVisible:NSMakeRange(0,0)];
}

// One coalescing slot avoids flooding the main queue with hundreds of
// thousands of updates from an archive containing tiny files.
- (void)pollProgress {
    NSArray<NSString *> *event;
    @synchronized(self) { event = _pending; _pending = nil; }
    if (!_progress) return;
    NSInteger seconds = (NSInteger)(NSProcessInfo.processInfo.systemUptime - _meterStart);
    if (event) _fileCounts = [NSString stringWithFormat:@"%@ / %@",event[2],event[3]];
    if (event || seconds != _elapsedSeconds) {
        _elapsedSeconds = seconds;
        _fraction.stringValue = [NSString stringWithFormat:@"%@  ·  %ld:%02ld",_fileCounts,
                                 (long)(seconds/60),(long)(seconds%60)];
    }
    if (!event) return;
    _bar.doubleValue = event[1].integerValue;
    _percent.stringValue = [event[1] stringByAppendingString:@"%"];
    _phase.stringValue = event[4];
    _phase.toolTip = event[4];
    _filename.stringValue = clean(event[5]);
    _filename.toolTip = _filename.stringValue;
#ifdef SHPACK_UI_TEST
    if (_captureLive && !_capturedLive && _bar.doubleValue>=38 && _bar.doubleValue<100 && _filename.stringValue.length) {
        _capturedLive = YES;
        [self snapshot:@"live-progress.png"];
    }
#endif
}
- (void)beginProgress:(NSString *)title {
    _progress = YES;
    _meterStart = NSProcessInfo.processInfo.systemUptime;
    _elapsedSeconds = 0;
    _fileCounts = @"正在准备";
    _bar.doubleValue = 0;
    _phase.stringValue = title; _phase.toolTip = title;
    _filename.stringValue = @""; _filename.toolTip = nil;
    _fraction.stringValue = @"正在准备…";
    _percent.stringValue = @"0%";
    _meterTimer = [NSTimer timerWithTimeInterval:.04 repeats:YES block:^(NSTimer *t) { [self pollProgress]; }];
    [NSRunLoop.mainRunLoop addTimer:_meterTimer forMode:NSRunLoopCommonModes];
}
- (void)endProgress {
    [_meterTimer invalidate]; _meterTimer = nil;
    [self pollProgress];
    _progress = NO;
}
- (void)run:(NSArray<NSString *> *)args title:(NSString *)title inspect:(NSURL *)newFile
     result:(NSURL *)result success:(NSString *)success {
    if (_busy) return;
    if (args.count) {
        NSMutableArray *command = [args mutableCopy];
        [command insertObject:@"--jobs" atIndex:1];
        [command insertObject:@(_jobCount ? _jobCount : NSInteger(shjobs::automatic())).stringValue atIndex:2];
        args = command;
    }
    _busy = YES;
    _result = nil;
    _summary.stringValue = @""; _summary.toolTip = nil;
    _page.operation = args && newFile ? clean(newFile.lastPathComponent) : nil;
    if (args) [self beginProgress:title];
    [self show:title error:NO];
    [self update];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        @autoreleasepool {
            NSString *failure = nil;
            NSDictionary *parsed = nil;
            NSString *message = @"";
            if (args) {
                NSData *out = nil;
                failure = invoke(args,&out,^(NSArray<NSString *> *row) {
                    @synchronized(self) { self->_pending = row; }
                });
                if (!failure && [args.firstObject isEqual:@"pack"]) message = summaryLine(out);
            }
            if (!failure && newFile) {
                NSData *data = nil;
                failure = invoke(@[@"info",newFile.path],&data,nil);
                if (!failure && !(parsed = data ? parseInfo(data) : nil)) failure = @"无法读取归档目录，请检查格式版本。";
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                [self endProgress];
                self->_busy = NO;
                self->_page.operation = nil;
                if (failure) {
                    [self update];
                    [self problem:failure];
                    return;
                }
                self->_result = result;
                NSString *report = [args.firstObject isEqual:@"optimize"]
                    ? optimizationReport(self->_info[@"packed"],parsed[@"info"][@"packed"]) : message;
                self->_summary.stringValue = report;
                self->_summary.toolTip = report;
                if (parsed) [self present:parsed url:newFile];
                [self show:success error:NO];
                [self update];
            });
        }
    });
}
- (void)inspect:(NSURL *)file {
    [self run:nil title:@"正在读取归档…" inspect:file result:file success:@"归档目录已载入"];
}
- (void)verify:(id)sender {
    if (!self.canStart || !_archive) return;
    [self run:@[@"verify",_archive.path] title:@"正在逐项校验…" inspect:nil result:_archive success:@"归档校验通过"];
}
- (void)optimizeTo:(NSURL *)out options:(PackOptions *)options {
    if (_busy || !_archive || !out) return;
    if (!options.validBudget) { [self problem:InvalidBudget]; return; }
    NSMutableArray *args = [NSMutableArray arrayWithObjects:@"optimize",_archive.path,out.path,nil];
    [args addObjectsFromArray:options.flags];
    [self run:args title:@"正在优化归档…" inspect:out result:out success:@"优化完成，已另存并打开新包"];
}
- (void)optimize:(id)sender {
    if (!self.canStart || !_archive) return;
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.delegate = self;
    panel.title = @"优化归档";
    panel.prompt = @"优化并另存";
    panel.allowedContentTypes = @[packageType()];
    panel.canCreateDirectories = YES;
    panel.directoryURL = _archive.URLByDeletingLastPathComponent;
    NSString *base = _archive.lastPathComponent.stringByDeletingPathExtension;
    panel.nameFieldStringValue = [base stringByAppendingString:@"-optimized.shpack"];
    PackOptions *options = [[PackOptions alloc] initForOptimization:YES];
    panel.accessoryView = options;
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response==NSModalResponseOK) [self optimizeTo:panel.URL options:options];
    }];
}
- (void)reveal:(id)sender {
    if (_result) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[_result]];
}
- (void)pack:(NSArray<NSURL *> *)inputs output:(NSURL *)out options:(PackOptions *)options {
    if (!options.validBudget) { [self problem:InvalidBudget]; return; }
    NSMutableArray *args = [NSMutableArray arrayWithObject:@"pack"];
    [args addObjectsFromArray:options.flags];
    [args addObject:out.path];
    for (NSURL *url in inputs) [args addObject:url.path];
    NSString *title = [NSString stringWithFormat:@"正在%@打包…",options.menuButton.title];
    [self run:args title:title inspect:out result:out success:@"归档已创建"];
}
- (BOOL)panel:(id)sender validateURL:(NSURL *)url error:(NSError **)outError {
    id options = [sender isKindOfClass:NSSavePanel.class] ? [(NSSavePanel *)sender accessoryView] : nil;
    BOOL invalid = [options isKindOfClass:PackOptions.class] && ![options validBudget];
    if (!invalid && ![NSFileManager.defaultManager fileExistsAtPath:url.path]) return YES;
    if (outError) *outError = [NSError errorWithDomain:@"io.github.tianqijia.mica.archive" code:invalid ? 2 : 1
        userInfo:@{NSLocalizedDescriptionKey:invalid ? InvalidBudget : @"同名项目已存在，请换一个名称。"}];
    return NO;
}
- (void)save:(NSArray<NSURL *> *)urls {
    if (!urls.count || _busy) return;
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.delegate = self;
    panel.title = @"新建归档";
    panel.prompt = @"开始打包";
    panel.allowedContentTypes = @[packageType()];
    panel.canCreateDirectories = YES;
    NSURL *first = urls.firstObject;
    panel.directoryURL = first.URLByDeletingLastPathComponent;
    NSString *base = urls.count==1 ? (first.hasDirectoryPath ? first.lastPathComponent : first.lastPathComponent.stringByDeletingPathExtension) : @"Collection";
    panel.nameFieldStringValue = [base stringByAppendingPathExtension:@"shpack"];
    PackOptions *options = [[PackOptions alloc] initForOptimization:NO];
    panel.accessoryView = options;
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response==NSModalResponseOK) [self pack:urls output:panel.URL options:options];
    }];
}
- (void)open:(id)sender {
    if (!self.canStart) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.title = @"打开归档";
    p.allowedContentTypes = @[packageType()];
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response==NSModalResponseOK) [self inspect:p.URL];
    }];
}
- (void)create:(id)sender {
    if (!self.canStart) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.title = @"选择要归档的文件或文件夹";
    p.prompt = @"下一步";
    p.canChooseDirectories = YES;
    p.canChooseFiles = YES;
    p.allowsMultipleSelection = YES;
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response==NSModalResponseOK) dispatch_async(dispatch_get_main_queue(),^{ [self save:p.URLs]; });
    }];
}
- (void)receive:(NSArray<NSURL *> *)urls {
    [_window makeKeyAndOrderFront:nil];
    NSURL *u = urls.firstObject;
    if (urls.count==1 && [u.pathExtension.lowercaseString isEqual:@"shpack"] && !u.hasDirectoryPath)
        [self inspect:u];
    else [self save:urls];
}
- (void)extractTo:(NSURL *)parent entry:(NSString *)entry {
    NSString *base = _archive.lastPathComponent.stringByDeletingPathExtension;
    if (!base.length || [base isEqual:@"."] || [base isEqual:@".."]) base = @"Unpacked";
    if (entry) base = [base stringByAppendingString:@"-extracted"];
    NSURL *out = [parent URLByAppendingPathComponent:base isDirectory:YES];
    for (NSUInteger n=2;[NSFileManager.defaultManager fileExistsAtPath:out.path];n++) {
        if (n>10000) { [self problem:@"目标目录中重名文件过多，请选择其他位置。"]; return; }
        out = [parent URLByAppendingPathComponent:[NSString stringWithFormat:@"%@ %lu",base,(unsigned long)n] isDirectory:YES];
    }
    NSMutableArray *args = [NSMutableArray arrayWithObjects:@"unpack",_archive.path,out.path,nil];
    if (entry) [args addObject:entry];
    [self run:args title:entry ? @"正在提取所选条目…":@"正在全部解压…" inspect:nil result:out
        success:[@"已保存到 " stringByAppendingString:clean(out.lastPathComponent)]];
}
- (void)destination:(NSString *)entry {
    if (!self.canStart || !_archive) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.title = @"选择保存位置";
    p.message = @"将在所选位置新建文件夹，保留归档中的相对路径。重名时自动添加编号。";
    p.prompt = entry ? @"提取此项" : @"全部解压";
    p.directoryURL = _archive.URLByDeletingLastPathComponent;
    p.canChooseDirectories = YES;
    p.canChooseFiles = NO;
    p.canCreateDirectories = YES;
    [p beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response==NSModalResponseOK) [self extractTo:p.URL entry:entry];
    }];
}
- (void)extract:(id)sender { if (self.selected) [self destination:self.selected[@"path"]]; }
- (void)unpack:(id)sender { [self destination:nil]; }
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{ gpuFeatures(); });
    [_window makeKeyAndOrderFront:nil]; [NSApp activate];
}
- (void)application:(NSApplication *)application openFiles:(NSArray<NSString *> *)filenames {
    if (!filenames.count || !self.canStart) { [application replyToOpenOrPrint:NSApplicationDelegateReplyFailure]; return; }
    NSMutableArray *urls = [NSMutableArray array];
    for (NSString *name in filenames) [urls addObject:[NSURL fileURLWithPath:name]];
    [self receive:urls];
    [application replyToOpenOrPrint:NSApplicationDelegateReplySuccess];
}
- (BOOL)windowShouldClose:(NSWindow *)window {
    if (_busy) NSBeep();
    return !_busy;
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    return [self windowShouldClose:_window] ? NSTerminateNow : NSTerminateCancel;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return YES; }

#ifdef SHPACK_UI_TEST
- (BOOL)wait {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:240];
    while (_busy && end.timeIntervalSinceNow>0) {
        @autoreleasepool { [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.015]]; }
    }
    return !_busy && !_failure;
}
- (void)snapshot:(NSString *)name {
    NSString *dir = NSProcessInfo.processInfo.environment[@"SHPACK_UI_SNAPSHOTS"];
    if (!dir) return;
    [_window display];
    if (!_captureLive) [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    [_page layoutSubtreeIfNeeded];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
        pixelsWide:NSWidth(_page.bounds) pixelsHigh:NSHeight(_page.bounds) bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    [_page cacheDisplayInRect:_page.bounds toBitmapImageRep:rep];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[dir stringByAppendingPathComponent:name] atomically:YES];
}
- (int)test:(NSURL *)archive {
#define CHECK_OK(expr) do { if (!(expr)) { fprintf(stderr,"line %d: %s failed\n",__LINE__,#expr);return 1; } } while(0)
    CHECK_OK(_verify.hidden && _optimize.hidden && !_pack.hidden && _window.drop(@[],NO));
    // Optional read-only UI probe for a real archive. It must not run the
    // extraction test suite or create any mock entries for this capture.
    NSString *needle=NSProcessInfo.processInfo.environment[@"SHPACK_UI_SELECT"];
    if (archive && needle.length) {
        CHECK_OK(_window.drop(@[archive],YES) && self.wait && [_archive isEqual:archive]);
        [_window setContentSize:NSMakeSize(1080,745)]; [self layout];
        _search.stringValue=needle; [self filter];
        CHECK_OK(_rows.count && self.selected);
        [self snapshot:@"selection.png"];
        puts("OK  inspected matching entry in the supplied archive");
        return 0;
    }
    NSMenu *parallel = [NSApp.mainMenu itemWithTitle:@"并发任务"].submenu;
    CHECK_OK(parallel.numberOfItems==NSInteger(shjobs::limit)+1 && !_jobCount);
    NSMenuItem *two = [parallel itemWithTag:2];
    CHECK_OK(two && two.action==@selector(chooseJobs:) && [self validateMenuItem:two]);
    [self chooseJobs:two];
    CHECK_OK(_jobCount==2 && two.state==NSControlStateValueOn);
    [self snapshot:@"empty.png"];
    for (NSString *kind in @[@"SHC-JPG1",@"SHC-IMG1",@"SHC-RGBA",@"SHC-FUS1",@"SHC-MGD1",@"SHC-SPD1",@"SHC-VIV1"])
        CHECK_OK([method(kind) isEqual:kind]);
    CHECK_OK([method(@"SHC-JXL1") containsString:@"JPEG XL"] && [method(@"SHC-WBP1") containsString:@"WebP"]);
    PackOptions *options = [[PackOptions alloc] initForOptimization:NO];
    PackOptions *optimizer = [[PackOptions alloc] initForOptimization:YES];
    const BOOL metal = [gpuFeatures() containsObject:@"gpufit"];
    NSMutableArray *codecs=[NSMutableArray array];
    for(auto& choice:shmode::choices)if(!choice.gpu()||metal)[codecs addObject:@(choice.command)];
    CHECK_OK(codecs.count==(metal?26u:21u));
    for (PackOptions *p in @[options,optimizer]) {
        CHECK_OK(p.menuButton.numberOfItems==ModeCount && p.menuButton.indexOfSelectedItem==Smart);
        CHECK_OK(p.codecButton.numberOfItems==(NSInteger)codecs.count && p.codecButton.indexOfSelectedItem==0);
        CHECK_OK(p.codecButton.enabled && p.codecButton.action==@selector(changed:));
        CHECK_OK([p.modeHint.stringValue containsString:@"编解码合计最快"]);
        CHECK_OK(NSMinY(p.menuButton.frame)>=NSMaxY(p.codecButton.frame) && NSMaxX(p.codecTitle.frame)<=NSMinX(p.codecButton.frame));
        CHECK_OK(NSContainsRect(p.bounds,p.codecButton.frame) && [p.original.stringValue containsString:CodecVersion]);
        CHECK_OK((p.gpu.state==NSControlStateValueOn)==metal && p.validBudget && p.budget.integerValue==60);
        CHECK_OK(metal ? !p.flags.count : [p.flags isEqual:@[@"--cpu"]]);
        CHECK_OK(p.gpu.action==@selector(changed:) && p.gpuBlocks.state==NSControlStateValueOff);
        CHECK_OK([p.scope.stringValue containsString:@".DS_Store"]);
        CHECK_OK([p.scope.stringValue containsString:p.optimizing ? @"保留原包" : @"默认忽略"]);
        for (int mode=0;mode<ModeCount;mode++) {
            [p.menuButton selectItemAtIndex:mode];
            [p changed:nil];
            for (NSView *v in p.subviews) if ([v isKindOfClass:NSTextField.class])
                CHECK_OK(v.intrinsicContentSize.width <= v.frame.size.width);
            CHECK_OK(p.codecButton.enabled==(mode!=Fast));
            CHECK_OK(p.independent.hidden==(p.optimizing || mode!=Smart));
            if(mode==Smart) {
                for(auto id:shmode::balanced) {
                    CHECK_OK([p.formats.stringValue containsString:[@(shmode::get(id).brief) componentsSeparatedByString:@" "].firstObject]==(metal||!shmode::get(id).gpu()));
                }
            }else CHECK_OK([p.formats.stringValue containsString:@"JPEG"] && [p.formats.stringValue containsString:@"WebP"]);
            CHECK_OK([p.original.stringValue containsString:@"保留原文件名"] && [p.original.stringValue containsString:@"逐字节还原"]);
            CHECK_OK([p.original.stringValue containsString:mode==Fast ?
                (p.optimizing ? @"保留新版编码" : @"旧版读取") : CodecVersion]);
            CHECK_OK(p.budget.enabled==(mode==Maximum));
            if (mode!=Fast) CHECK_OK([p.notice.stringValue containsString:@"改用原文件或普通压缩"]);
            if (mode==Maximum) {
                CHECK_OK([p.limit.stringValue containsString:@"仍会完成"]);
                for (NSString *bad in @[@"",@"0",@"-1",@"1.5",@"86401",@"十",@"10秒"]) {
                    p.budget.stringValue = bad;
                    CHECK_OK(!p.validBudget);
                }
                for (NSString *good in @[@"1",@"86400",@"60"]) {
                    p.budget.stringValue = good;
                    CHECK_OK(p.validBudget);
                    NSArray *budgetFlags = metal ? @[@"--max",@"--budget",good] : @[@"--cpu",@"--max",@"--budget",good];
                    CHECK_OK([p.flags isEqual:budgetFlags]);
                }
            }
            [p setFrameOrigin:NSMakePoint(294,200)];
            p.wantsLayer = YES;
            p.layer.backgroundColor = NSColor.whiteColor.CGColor;
            [_page addSubview:p];
            [self snapshot:[(p.optimizing ? @"optimize-" : @"pack-") stringByAppendingString:@[@"fast.png",@"smart.png",@"max.png"][mode]]];
            if (mode==Smart) {
                [p.codecButton selectItemWithTag:p.optimizing ? shmode::Webp : shmode::Jxl3];
                [p changed:nil];
                [self snapshot:p.optimizing ? @"optimize-webp.png" : @"pack-jxl.png"];
                [p.codecButton selectItemAtIndex:0];
                [p changed:nil];
            }
            [p removeFromSuperview];
        }
        NSArray *expected = @[@[@"--fast"],@[],@[@"--max",@"--budget",@"60"]];
        for (int i=0;i<2*ModeCount;i++) {
            [p.menuButton selectItemAtIndex:i%ModeCount];
            [p changed:nil];
            p.gpu.state = metal && i<ModeCount ? NSControlStateValueOn : NSControlStateValueOff;
            [p changed:p.gpu];
            NSMutableArray *wanted = [expected[i%ModeCount] mutableCopy];
            if (!metal || i>=ModeCount || i%ModeCount==Fast) [wanted insertObject:@"--cpu" atIndex:0];
            CHECK_OK([p.flags isEqual:wanted]);
            for (NSUInteger k=1;k<codecs.count;k++) {
                p.gpu.state=metal && i<ModeCount ? NSControlStateValueOn : NSControlStateValueOff;
                [p.codecButton selectItemAtIndex:k];
                const auto& spec=shmode::get(int(p.codecButton.selectedTag));
                CHECK_OK([p.codecButton.selectedItem.representedObject isEqual:codecs[k]]);
                CHECK_OK([p.codecButton.title hasPrefix:@"◆"]==shscores::table[spec.id].front);
                CHECK_OK([p.codecButton.title hasPrefix:@"*"]==shscores::table[spec.id].sample);
                CHECK_OK(p.codecButton.selectedItem.accessibilityLabel.length>0);
                [p changed:p.codecButton];
                CHECK_OK(p.codecButton.intrinsicContentSize.width<=NSWidth(p.codecButton.frame));
                CHECK_OK(p.formats.intrinsicContentSize.width<=NSWidth(p.formats.frame));
                CHECK_OK(p.gpuHint.intrinsicContentSize.width<=NSWidth(p.gpuHint.frame));
                if (i%ModeCount==Fast) {
                    CHECK_OK(p.gpu.hidden && p.codecButton.hidden && !p.skipCodec.hidden && [p.flags isEqual:wanted]);
                    if (!p.gpuBlocks.hidden) {
                        p.gpuBlocks.state = NSControlStateValueOn;
                        [p changed:p.gpuBlocks];
                        CHECK_OK(([p.flags isEqual:@[@"--gpu-zstd",@"--fast"]]));
                        p.gpuBlocks.state = NSControlStateValueOff;
                        [p changed:p.gpuBlocks];
                    }
                } else if (spec.gpu()) {
                    CHECK_OK(p.gpu.state==NSControlStateValueOn && ![p.flags containsObject:@"--cpu"]);
                    CHECK_OK(([p.flags isEqual:[expected[i%ModeCount] arrayByAddingObjectsFromArray:@[@"--codec",codecs[k]]]]));
                    p.gpu.state = NSControlStateValueOff;
                    [p changed:p.gpu];
                    CHECK_OK(p.codecButton.selectedTag==spec.cpuAlternative() && [p.flags containsObject:@"--cpu"]);
                } else {
                    CHECK_OK(p.codecButton.enabled && [p.formats.stringValue containsString:@"适合重编码"]);
                    CHECK_OK([p.codecButton.title containsString:@"CPU"] && [p.gpuHint.stringValue containsString:@"CPU"]);
                    CHECK_OK(([p.flags isEqual:[wanted arrayByAddingObjectsFromArray:@[@"--codec",codecs[k]]]]));
                }
            }
            [p.codecButton selectItemAtIndex:0];
            [p changed:nil];
        }
    }
    puts("OK  pack and optimize modes, budget, CPU codecs, Metal training and optional Zstd trials");
    NSDictionary *demo = @{@"version":@1,@"original":@39851264,@"packed":@22305079,@"entries":@[
        @{@"id":@0,@"path":@"画册", @"size":@0,@"stored":@0,@"kind":@"dir",@"parents":@[]},
        @{@"id":@1,@"path":@"画册/06-山川.webp",@"size":@1645506,@"stored":@1430283,@"kind":@"SHC-FUS1",@"parents":@[],@"width":@1088,@"height":@1632},
        @{@"id":@2,@"path":@"画册/画册-九宫格.webp",@"size":@13500000,@"stored":@940,@"kind":@"layers",@"parents":@[@1],@"width":@3264,@"height":@4896},
        @{@"id":@3,@"path":@"水彩/Garden.webp",@"size":@1208918,@"stored":@1077795,@"kind":@"SHC-MGD1",@"parents":@[]},
        @{@"id":@4,@"path":@"图集说明.md",@"size":@2904,@"stored":@1025,@"kind":@"zstd",@"parents":@[]},
        @{@"id":@5,@"path":@"示例/透明图.png",@"size":@102400,@"stored":@153600,@"kind":@"SHC-IMG1",@"codec":@"MGD1",@"colorBytes":@54272,@"alphaBytes":@0,@"repairBytes":@99292,@"parents":@[],@"width":@900,@"height":@600},
        @{@"id":@6,@"path":@"示例/插画.png",@"size":@102400,@"stored":@90112,@"kind":@"SHC-IMG1",@"codec":@"TUR1",@"parents":@[],@"width":@900,@"height":@600},
        @{@"id":@7,@"path":@"示例/天空.bmp",@"size":@102400,@"stored":@65536,@"kind":@"SHC-JXL1",@"codec":@"JXL1",@"parents":@[]},
        @{@"id":@8,@"path":@"示例/月亮.png",@"size":@102400,@"stored":@51200,@"kind":@"SHC-RGBA",@"codec":@"WBP1",@"parents":@[]}
    ]};
    NSDictionary *data = parseInfo([NSJSONSerialization dataWithJSONObject:demo options:0 error:nil]);
    CHECK_OK(data && !parseInfo([NSData data]));
    [self present:data url:[NSURL fileURLWithPath:@"/测试/Portfolio.shpack"]];
    CHECK_OK(!_optimize.hidden && _optimize.enabled && _optimize.action==@selector(optimize:));
    CHECK_OK(symbol(_optimize.glyph,13,0x285656));
    CHECK_OK([optimizationReport(@2048,@1024) containsString:@"节省 50.0%（1.00 KiB）"]);
    CHECK_OK([optimizationReport(@1024,@1024) containsString:@"大小相同"]);
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO];
    CHECK_OK([_detail.string containsString:@"山川"] && _one.enabled && _rows.count==9);
    [self snapshot:@"index.png"];
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:6] byExtendingSelection:NO];
    CHECK_OK([_detail.string containsString:ExtendedNote] && ![_detail.string containsString:PackTip]);
    CHECK_OK([_detail.string containsString:CodecVersion]);
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:5] byExtendingSelection:NO];
    CHECK_OK([_detail.string containsString:StorageNote] && [_detail.string containsString:PackTip]);
    CHECK_OK([_detail.string containsString:@"多 50.00 KiB"] && [_detail.string containsString:@"增加 50.0%"]);
    CHECK_OK([_detail.string containsString:@"MGD1"] && [_detail.string containsString:@"原文件修正数据"]);
    [self snapshot:@"img1.png"];
    for (NSString *codec in @[@"JXL1",@"WBP1"]) {
        _search.stringValue = codec;
        [self filter];
        CHECK_OK(_rows.count==1 && [_detail.string containsString:LibraryVersion]);
        NSTableCellView *cell = (NSTableCellView *)[self tableView:_table viewForTableColumn:_table.tableColumns.lastObject row:0];
        CHECK_OK([cell.textField.stringValue containsString:codec]);
        CHECK_OK(cell.textField.intrinsicContentSize.width<=NSWidth(cell.textField.frame));
    }
    _search.stringValue = @"";
    [self filter];
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO];
    // A short protocol fixture exercises split multibyte UTF-8 and the error channel.
    NSPipe *pipe = [NSPipe pipe];
    NSData *record = [@"SHP_PROGRESS\t0\t0\t18\t分析文件\t\nSHP_PROGRESS\t61\t11\t18\t可逆重编码\t画册/06-山川.webp\n错误正文\n"
                       dataUsingEncoding:NSUTF8StringEncoding];
    for (NSUInteger i=0;i<record.length;i+=11)
        [pipe.fileHandleForWriting writeData:[record subdataWithRange:NSMakeRange(i,MIN(11,record.length-i))]];
    [pipe.fileHandleForWriting closeFile];
    _busy = YES; [self beginProgress:@"正在准备"]; [self update];
    __block int messages = 0;
    NSString *log = diagnostics(pipe.fileHandleForReading,^(NSArray *event) { self->_pending = event; messages++; });
    // The 40 ms UI timer can coalesce while codecs saturate the cores.
    // Wait for the actual update instead of assuming a fixed wakeup time.
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:2];
    while (_bar.doubleValue!=61 && deadline.timeIntervalSinceNow>0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.015]];
    CHECK_OK(messages==2 && [log isEqual:@"错误正文\n"] && !_bar.hidden && _bar.doubleValue==61 && !_optimize.enabled);
    CHECK_OK([_percent.stringValue isEqual:@"61%"] && [_fraction.stringValue containsString:@"11 / 18"]);
    CHECK_OK([_filename.stringValue hasSuffix:@"山川.webp"] && [_phase.stringValue isEqual:@"可逆重编码"]);
    [self snapshot:@"progress.png"];
    [self endProgress]; _busy = NO;
    _summary.stringValue = summaryLine([@"SHPACK1\nSHC 重编码 12 张 · 另 5 张采用更小的普通存储方式\n" dataUsingEncoding:NSUTF8StringEncoding]);
    [self show:@"归档已创建" error:NO];
    _result = _archive;
    [self update];
    CHECK_OK(_bar.hidden && !_meterTimer && [_summary.stringValue hasPrefix:@"SHC 重编码"]);
    [self snapshot:@"summary.png"];
    puts("OK  progress percentage, stages, counts, Unicode paths, diagnostic separation and cleanup");
    _search.stringValue = @"山川";
    [self filter];
    CHECK_OK(_rows.count==1 && [self.selected[@"id"] intValue]==1);
    _search.stringValue = @"未匹配";
    [self filter];
    CHECK_OK(!_rows.count && !_one.enabled);
    [_window setContentSize:_window.contentMinSize]; [self layout];
    CHECK_OK(NSMaxX(_status.frame)<NSMinX(_reveal.frame) && NSMaxX(_title.frame)<NSMinX(_metrics[0].frame));
    CHECK_OK(NSMaxX(_optimize.frame)<NSMinX(_open.frame) && NSMinX(_optimize.frame)>280);
    _summary.stringValue = optimizationReport(@1800000000,@1500000000);
    [self show:@"优化完成，已另存并打开新包" error:NO];
    CHECK_OK(_summary.intrinsicContentSize.width<=NSWidth(_summary.frame));
    [self snapshot:@"optimized-min.png"];
    puts("OK  layout, file filter, dependencies, selection");
    if (!archive) return 0;
    CHECK_OK(_window.drop(@[archive],YES) && _busy && !_all.enabled);
    CHECK_OK(self.wait && [_archive isEqual:archive] && _rows.count);
    NSUInteger row = 0;
    for (NSDictionary *entry in _rows) {
        if ([entry[@"layers"] count]) {
            [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
            [_table scrollRowToVisible:row];
            CHECK_OK([_detail.string containsString:@"放在"]);
            break;
        }
        ++row;
    }
    [_window setContentSize:NSMakeSize(1060,740)]; [self layout];
    [self snapshot:@"sample.png"];
    _captureLive = YES;
    [self verify:nil];
    CHECK_OK(!_bar.hidden && _progress && _busy);
    CHECK_OK(self.wait && [_status.stringValue containsString:@"通过"]);
    CHECK_OK(_bar.hidden && _bar.doubleValue==100 && !_meterTimer);
    NSURL *testRoot = [NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES];
    testRoot = [testRoot URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
    NSFileManager *fm = NSFileManager.defaultManager;
    CHECK_OK([fm createDirectoryAtURL:testRoot withIntermediateDirectories:NO attributes:nil error:nil]);
    @try {
        NSString *key = self.selected[@"path"];
        for (NSDictionary *e in _rows) if ([e[@"parents"] count]) {key=e[@"path"];break;}
        [self extractTo:testRoot entry:key];
        CHECK_OK(!_bar.hidden && _progress && _busy);
        CHECK_OK(self.wait && [fm fileExistsAtPath:[_result URLByAppendingPathComponent:key].path]);
        CHECK_OK(_bar.hidden && _bar.doubleValue==100 && !_meterTimer);
        [self extractTo:testRoot entry:nil];
        CHECK_OK(!_bar.hidden && _progress && _busy);
        CHECK_OK(self.wait && [fm fileExistsAtPath:[_result URLByAppendingPathComponent:key].path]);
        CHECK_OK(_bar.hidden && _bar.doubleValue==100 && !_meterTimer);
        NSURL *text = [testRoot URLByAppendingPathComponent:@"多选测试 1.md"];
        NSURL *file = [testRoot URLByAppendingPathComponent:@"多选测试 2.txt"];
        CHECK_OK([@"一" writeToURL:text atomically:NO encoding:NSUTF8StringEncoding error:nil]);
        CHECK_OK([@"二" writeToURL:file atomically:NO encoding:NSUTF8StringEncoding error:nil]);
        for (int i=0;i<2*ModeCount;++i) {
            NSURL *out = [testRoot URLByAppendingPathComponent:[NSString stringWithFormat:@"选择-%d.shpack",i]];
            [options.menuButton selectItemAtIndex:i%ModeCount];
            [options changed:nil];
            options.gpu.state = metal && i<ModeCount ? NSControlStateValueOn : NSControlStateValueOff;
            options.budget.stringValue = @"1";
            if (i==ModeCount+Smart) {
                options.independent.state=NSControlStateValueOn;
                [options changed:options.independent];
                CHECK_OK([options.flags containsObject:@"--cpu"] && [options.flags containsObject:@"--independent"]);
            }
            [self pack:@[text,file] output:out options:options];
            CHECK_OK(_busy && !_bar.hidden && _meterTimer);
            CHECK_OK(self.wait && _rows.count==2 && [fm fileExistsAtPath:out.path]);
            CHECK_OK(_bar.hidden && _bar.doubleValue==100 && !_meterTimer && _summary.stringValue.length);
        }
        for (int i=0;i<2*ModeCount;++i) {
            NSURL *old = _archive;
            NSData *original = [NSData dataWithContentsOfURL:old];
            NSURL *out = [testRoot URLByAppendingPathComponent:[NSString stringWithFormat:@"另存优化-%d.shpack",i]];
            CHECK_OK(![self panel:self validateURL:old error:nil] && [self panel:self validateURL:out error:nil]);
            [optimizer.menuButton selectItemAtIndex:i%ModeCount];
            [optimizer changed:nil];
            optimizer.gpu.state = metal && i<ModeCount ? NSControlStateValueOn : NSControlStateValueOff;
            optimizer.budget.stringValue = @"1";
            [self optimizeTo:out options:optimizer];
            CHECK_OK(_busy && !_bar.hidden && !_optimize.enabled && _meterTimer);
            CHECK_OK(self.wait && _rows.count==2 && [_archive isEqual:out] && [_result isEqual:out]);
            CHECK_OK(_bar.hidden && _bar.doubleValue==100 && _optimize.enabled && !_meterTimer);
            CHECK_OK([original isEqual:[NSData dataWithContentsOfURL:old]] && [_info[@"packed"] unsignedLongLongValue]<=original.length);
            CHECK_OK([_status.stringValue containsString:@"优化完成"] && [_summary.stringValue containsString:@"原包"]);
        }
    } @finally { [fm removeItemAtURL:testRoot error:nil]; }
    puts("OK  bundled shpack info, 100% completion for verify, unpack, extract, six pack and six optimize combinations");
    return 0;
}
#endif
@end
int main(int argc,const char **argv) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        ArchiveUI *owner = [ArchiveUI new];
        app.delegate = owner;
#ifdef SHPACK_UI_TEST
        [app setActivationPolicy:NSApplicationActivationPolicyProhibited];
        [owner applicationWillFinishLaunching:[NSNotification notificationWithName:NSApplicationWillFinishLaunchingNotification object:app]];
        return [owner test:argc>1 ? [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]] : nil];
#else
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        [app run];
        return 0;
#endif
    }
}
