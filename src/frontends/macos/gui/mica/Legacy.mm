#import "Legacy.h"
#include "archive/container/catalog.hpp"
#include "archive/container/shpack.hpp"
#include "file_io.hpp"
#include "image/input/convert.hpp"
#include "image/services/sra.hpp"
#include "image_limits.hpp"
#include "shc.h"
#include <fstream>

using namespace mica::gsc;

namespace {
std::filesystem::path localPath(NSURL *url) {
    const char *path=url.isFileURL?url.fileSystemRepresentation:nullptr;
    if (!path || !*path) throw Error("请选择本机文件。");
    return std::filesystem::path(path);
}

void checkSHC(int code) {
    switch (code) {
        case SHC_OK: return;
        case SHC_OUT_OF_MEMORY: throw BudgetError("SHC 解码超出内存预算。");
        case SHC_UNSUPPORTED: throw Error("不支持这种 SHC 编码。");
        case SHC_FILE_CHECKSUM: throw Error("SHC 文件校验失败。");
        case SHC_PIXEL_CHECKSUM: throw Error("SHC 像素校验失败。");
        default: throw Error("SHC 文件损坏或尺寸无效。");
    }
}

// shc_info needs the complete immutable stream to check the container CRC.
// Keep the same bytes alive for shc_decode and never reopen by path between them.
struct LegacyImage {
    Bytes source;
    unsigned width=0,height=0;
    bool alpha=false;
    LegacyImage(NSURL *url,const ReadOptions& options) {
        options.checkpoint();
        std::ifstream input(localPath(url),std::ios::binary|std::ios::ate);
        const std::streamoff n=input.tellg();
        if (n<=0 || n>std::streamoff(shp::maxImageSourceBytes))
            throw Error("无法读取 SHC 文件，或文件超过 512 MiB。");
        if (size_t(n)>shlimit::budgetBytes()/2) throw BudgetError("SHC 文件超出内存预算。");
        source.resize(size_t(n));
        input.seekg(0);
        for (size_t pos=0;pos<source.size();) {
            options.checkpoint();
            const size_t length=std::min<size_t>(source.size()-pos,1u<<20);
            if (!input.read(reinterpret_cast<char *>(source.data()+pos),length))
                throw Error("SHC 文件读取不完整。");
            pos+=length;
        }
        options.checkpoint();
        checkSHC(shc_info(source.data(),source.size(),&width,&height));
        alpha=shalpha::matches(source.data(),source.size());
        options.checkpoint();
    }
    Preview decode(const ReadOptions& options,bool preview) const {
        if (!shlimit::fits(width,height,source.size())) throw BudgetError("SHC 解码超出内存预算。");
        const unsigned channels=alpha?4:3;
        const size_t length=size_t(width)*height*channels;
        if (preview) options.requireBytes(length);
        options.checkpoint();
        Preview p{Bytes(length),width,height,channels,width*channels,false};
        const auto decoder=alpha?shc_decode_rgba:shc_decode;
        checkSHC(decoder(source.data(),source.size(),p.data.data(),p.data.size(),options.jobs));
        options.checkpoint();
        return p;
    }
};

void writePNG(Preview image,NSURL *destination,const ReadOptions& options) {
    Bytes alpha;
    if (image.channels==4) {
        const size_t count=size_t(image.width)*image.height;
        alpha.resize(count);
        // Compact straight RGBA in place, retaining RGB even where alpha is zero.
        for (size_t i=0;i<count;++i) {
            if ((i&65535)==0) options.checkpoint();
            alpha[i]=image.data[4*i+3];
            std::memmove(image.data.data()+3*i,image.data.data()+4*i,3);
        }
        image.data.resize(3*count);
    }
    options.checkpoint();
    const auto png=shp::encodePng(image.width,image.height,image.data,alpha);
    options.checkpoint();
    if (!shp::verifyPng(png,image.width,image.height,image.data,alpha))
        throw Error("PNG 回读校验失败。");
    options.checkpoint();
    shfile::writeNew(localPath(destination),png);
}
} // namespace

NSArray<MCMember *> *MCLegacyList(NSURL *url,const ReadOptions& options) {
    options.checkpoint();
    NSMutableArray<MCMember *> *members=[NSMutableArray array];
    shp::visitDirectory(localPath(url),[&](const shp::DirectoryInfo&){ options.checkpoint(); },
        [&](const shp::EntryView& row,const shp::Details&){
            options.checkpoint();
            NSString *path=[[NSString alloc] initWithBytes:row.name.data() length:row.name.size()
                                                 encoding:NSUTF8StringEncoding];
            if (!path.length) throw Error("归档中的路径无效。");
            MCMember *member=[MCMember new];
            member.path=path;
            member.directory=row.kind=="dir";
            member.originalBytes=row.size;
            member.storedBytes=row.stored;
            [members addObject:member];
        });
    options.checkpoint();
    return [members copy];
}

Inspection MCLegacyInspect(NSURL *url) {
    LegacyImage image(url,{});
    Inspection result;
    result.record="SHC";
    result.packed=U(image.source.size());
    result.width=image.width; result.height=image.height;
    result.original=image.width*image.height*(image.alpha?4:3);
    return result;
}

Preview MCLegacyPreview(NSURL *url,const ReadOptions& options) {
    return LegacyImage(url,options).decode(options,true);
}

void MCLegacyRestore(NSURL *url,BOOL archive,NSURL *destination,
                     NSArray<NSString *> *selection,const ReadOptions& options) {
    options.checkpoint();
    if (!archive) {
        auto image=LegacyImage(url,options).decode(options,false);
        if (destination) writePNG(std::move(image),destination,options);
        return;
    }
    const auto source=localPath(url);
    if (!destination) {
        shp::verify(source,options.jobs);
        options.checkpoint();
        return;
    }
    if (selection.count>1) throw Error("旧版 SHPACK1 每次可提取一个文件或文件夹。清空选择可提取整个归档。");
    if ((selection.count || options.requireSelection) && !selection.firstObject.length)
        throw Error("所选条目已失效，请重新选择。");
    std::string member;
    if (selection.count) {
        NSData *utf8=[selection.firstObject dataUsingEncoding:NSUTF8StringEncoding];
        if (!utf8.length) throw Error("所选路径无效。");
        member.assign(static_cast<const char *>(utf8.bytes),utf8.length);
    }
    // Legacy unpack is synchronous. Keep its result private until cancellation
    // has been checked again, then publish by renaming on the same volume.
    shfile::Stage stage(localPath(destination));
    const auto output=stage.dir/"restored";
    options.checkpoint();
    shp::unpack(source,output,member,options.jobs);
    options.checkpoint();
    stage.commit(output);
}
