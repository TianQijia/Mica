#import "PrimaryButton.h"

@implementation MCPrimaryButton
- (instancetype)initWithFrame:(NSRect)frame {
    if((self=[super initWithFrame:frame])){
        self.bordered=NO;
        self.focusRingType=NSFocusRingTypeExterior;
        self.imagePosition=NSImageLeading;
        self.font=[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    }
    return self;
}
- (NSBezierPath*)capsule {
    CGFloat r=NSHeight(self.bounds)/2;
    return [NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:r yRadius:r];
}
- (void)drawFocusRingMask {[[self capsule] fill];}
- (NSRect)focusRingMaskBounds {return self.bounds;}
- (void)drawRect:(NSRect)rect {
    BOOL contrast=NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
    NSColor *blue=[NSColor colorWithSRGBRed:0 green:106./255 blue:238./255 alpha:1];
    if(self.highlighted||contrast)blue=[NSColor colorWithSRGBRed:0 green:.29 blue:.67 alpha:1];
    NSColor *fill=self.enabled?blue:NSColor.quaternaryLabelColor;
    NSColor *ink=self.enabled?NSColor.whiteColor:NSColor.secondaryLabelColor;
    [fill setFill];[[self capsule] fill];
    NSDictionary *attr=@{NSFontAttributeName:self.font,NSForegroundColorAttributeName:ink};
    NSSize text=[self.title sizeWithAttributes:attr];
    CGFloat icon=self.image?16:0, gap=icon?6:0;
    CGFloat x=round((NSWidth(self.bounds)-text.width-icon-gap)/2);
    if(icon){
        NSImageSymbolConfiguration *config=[NSImageSymbolConfiguration configurationWithPaletteColors:@[ink]];
        NSImage *image=[self.image imageWithSymbolConfiguration:config]?:self.image;
        NSSize size=image.size;
        CGFloat scale=icon/MAX(1,MAX(size.width,size.height));
        NSRect box=NSMakeRect(x+(icon-size.width*scale)/2,(NSHeight(self.bounds)-size.height*scale)/2,
                              size.width*scale,size.height*scale);
        [image drawInRect:box fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    }
    [self.title drawAtPoint:NSMakePoint(x+icon+gap,round((NSHeight(self.bounds)-text.height)/2)) withAttributes:attr];
}
@end
