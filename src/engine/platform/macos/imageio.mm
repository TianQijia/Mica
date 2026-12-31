#include "../system_image.hpp"
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include <cstring>

namespace shp::system_image {
namespace {
using B=uint8_t;
template<typename Ref> struct Owner {
    Ref p;
    explicit Owner(Ref q):p(q){require(p);}
    Owner(const Owner&)=delete;
    ~Owner(){CFRelease(p);}
};

void readImageIO(const Bytes& f,Raster& im) {
    const auto* src=f.data();
    Owner<CFDataRef> data(CFDataCreateWithBytesNoCopy(nullptr,src,CFIndex(f.size()),kCFAllocatorNull));
    Owner<CGImageSourceRef> source(CGImageSourceCreateWithData(data.p,nullptr));
    require(CGImageSourceGetStatus(source.p)==kCGImageStatusComplete);
    require(CGImageSourceGetCount(source.p)==1,multi);
    Owner<CFDictionaryRef> map(CGImageSourceCopyPropertiesAtIndex(source.p,0,nullptr));
    auto props=(__bridge NSDictionary*)map.p;
    auto value=[&](CFStringRef key){return props[(__bridge NSString*)key];};
    unsigned bits=[value(kCGImagePropertyDepth) unsignedIntValue];
    require(bits && bits<=8 && ![value(kCGImagePropertyIsFloat) boolValue],depth);
    unsigned width=[value(kCGImagePropertyPixelWidth) unsignedIntValue];
    unsigned height=[value(kCGImagePropertyPixelHeight) unsignedIntValue];
    dimensions(width,height,f.size());
    for(CFStringRef type : {kCGImageAuxiliaryDataTypeDepth,kCGImageAuxiliaryDataTypeDisparity,
                            kCGImageAuxiliaryDataTypeHDRGainMap,kCGImageAuxiliaryDataTypeISOGainMap,
                            kCGImageAuxiliaryDataTypePortraitEffectsMatte}) {
        if(auto aux=CGImageSourceCopyAuxiliaryDataInfoAtIndex(source.p,0,type)) {
            CFRelease(aux);
            throw multi;
        }
    }
    NSDictionary* options=@{(__bridge NSString*)kCGImageSourceShouldAllowFloat:@YES,
                            (__bridge NSString*)kCGImageSourceShouldCacheImmediately:@YES};
    Owner<CGImageRef> image(CGImageSourceCreateImageAtIndex(source.p,0,(__bridge CFDictionaryRef)options));
    require(CGImageSourceGetStatusAtIndex(source.p,0)==kCGImageStatusComplete);
    require(CGImageGetBitsPerComponent(image.p)<=8 && !(CGImageGetBitmapInfo(image.p)&kCGBitmapFloatComponents),depth);
    require(CGImageGetWidth(image.p)==width && CGImageGetHeight(image.p)==height);
    const auto alpha=CGImageGetAlphaInfo(image.p);
    // An opaque ImageIO fallback must not silently drop a declared alpha plane.
    if(im.hasStraightAlpha)
        require(alpha==kCGImageAlphaFirst || alpha==kCGImageAlphaLast ||
                alpha==kCGImageAlphaPremultipliedFirst || alpha==kCGImageAlphaPremultipliedLast,
                "系统无法完整读取 HEIF / AVIF 透明通道，请保留原件");
    im.allocate(width,height);
    const auto order=CGImageGetBitmapInfo(image.p)&kCGBitmapByteOrderMask;
    if(CGImageGetBitsPerPixel(image.p)==32 && alpha==kCGImageAlphaLast &&
       (order==kCGBitmapByteOrderDefault || order==kCGBitmapByteOrder32Big) &&
       CGColorSpaceGetModel(CGImageGetColorSpace(image.p))==kCGColorSpaceModelRGB) {
        // Straight RGBA from the source, before compositing or color conversion.
        Owner<CFDataRef> raw(CGDataProviderCopyData(CGImageGetDataProvider(image.p)));
        const size_t stride=CGImageGetBytesPerRow(image.p);
        const B* samples=CFDataGetBytePtr(raw.p);
        require(samples && stride>=width*4 && stride<=size_t(CFDataGetLength(raw.p))/height);
        for(unsigned y=0;y<height;++y)
            std::memcpy(im.rgba.data()+size_t(y)*width*4,samples+y*stride,width*4);
        return;
    }
    Owner<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    const uint32_t mode=uint32_t(kCGImageAlphaPremultipliedLast)|uint32_t(kCGBitmapByteOrder32Big);
    Owner<CGContextRef> ctx(CGBitmapContextCreate(im.rgba.data(),width,height,8,width*4,space.p,mode));
    CGContextSetBlendMode(ctx.p,kCGBlendModeCopy);
    CGContextSetInterpolationQuality(ctx.p,kCGInterpolationNone);
    CGContextDrawImage(ctx.p,CGRectMake(0,0,width,height),image.p);
    CGContextFlush(ctx.p);
    // Premultiplied system images cannot prove preservation of transparent RGB.
    for(size_t k=3;k<im.rgba.size();k+=4)
        require(im.rgba[k]==255,"系统图像含透明像素，保留原件");
}
} // namespace

void decode(const Bytes& file,Raster& im) {
    @autoreleasepool {
        @try {readImageIO(file,im);}
        @catch(NSException*) {throw "系统图像解码失败";}
    }
}
} // namespace shp::system_image
