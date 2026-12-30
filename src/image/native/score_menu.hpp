#pragma once
#import <Cocoa/Cocoa.h>
#include <algorithm>
#include <cmath>
#include "scores.hpp"

static NSString *const scoreLegend=@"QOI · M4 · 2,843 张 · ◆ 前沿 · * 13 张抽样";
static NSString *const scoreGuide=
    @"Apple M4 单图实测。每项以 FUS1 为 100，越高越好。打开速度按内存解码计算。"
    @"\n◆ 为 2,843 张图片的体积、编码时间和解码时间帕累托前沿。* 按 13 组各 1 张补测，使用同组 FUS1，不参与全量排名。"
    @"\n单图计入 SHC 封装、校验和透明度。归档还需计入原文件还原数据。";
// The same measured columns are used by the pop-up, its menu and the legend.
// Explicit figure spaces keep the native plain-text fallback readable, too.
static NSAttributedString *scoreRow(NSString *name, NSInteger mode) {
    BOOL heading=mode<0;
    NSFont *font=[NSFont systemFontOfSize:heading ? 11.5 : 13 weight:NSFontWeightMedium];
    NSDictionary *attr=@{NSFontAttributeName:font};
    NSMutableAttributedString *row=[[NSMutableAttributedString alloc] initWithString:name attributes:attr];
    NSFont *digits=[NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightRegular];
    NSDictionary *num=@{NSFontAttributeName:heading ? font : digits};
    CGFloat unit=[@"\u2007" sizeWithAttributes:num].width;
    for (int j=0;j<3;++j) {
        NSString *v=heading ? @[@"省空间",@"压缩速度",@"打开速度"][j] :
            (mode<shscores::count ? [NSString stringWithFormat:@"%d",shscores::table[mode].points[j]] : @"—");
        // Right-align up to four digits while leaving room for the pop-up arrow.
        CGFloat gap=std::max(4.,163+58*j-row.size.width-[v sizeWithAttributes:num].width);
        NSUInteger n=std::max(1.,floor(gap/unit));
        NSString *pad=[@"" stringByPaddingToLength:n withString:@"\u2007" startingAtIndex:0];
        [row appendAttributedString:[[NSAttributedString alloc] initWithString:pad attributes:num]];
        [row addAttribute:NSKernAttributeName value:@(gap-n*unit) range:NSMakeRange(row.length-1,1)];
        [row appendAttributedString:[[NSAttributedString alloc] initWithString:v attributes:num]];
    }
    return row;
}

static NSString *modeTitle(const shmode::Choice& choice,BOOL brief) {
    if(choice.id==shmode::Auto)return @"自动选优";
    NSString *name=brief ? @(choice.brief) : @(choice.label);
    return [NSString stringWithFormat:@"%@ · %@",name,choice.gpu()?@"GPU":@"CPU"];
}
static void appendScoreMode(NSPopUpButton *button,const shmode::Choice& choice){
    const int id=choice.id;
    NSString *title=modeTitle(choice,YES);
    NSString *detail=modeTitle(choice,NO);
    if(id!=shmode::Auto){
        if(shscores::table[id].front)title=[@"◆ " stringByAppendingString:title];
        if(shscores::table[id].sample)title=[@"* " stringByAppendingString:title];
        const auto& s=shscores::table[id].points;
        detail=[NSString stringWithFormat:@"%@　省空间 %d，压缩速度 %d，打开速度 %d%@%@",
                detail,s[0],s[1],s[2],shscores::table[id].front?@" · 前沿":@"",shscores::table[id].sample?@" · 13 张抽样":@""];
    }else detail=@"自动选优，按当前图片试压，没有固定分数。";
    NSAttributedString *row=scoreRow(title,id);
    [button addItemWithTitle:row.string];
    NSMenuItem *item=button.lastItem;
    item.attributedTitle=row;
    item.tag=id;
    item.representedObject=@(choice.command);
    item.accessibilityLabel=detail;
    item.toolTip=[detail stringByAppendingFormat:@"\n%@",scoreGuide];
}
