#include "archive_output.hpp"
#include "../../engine/archive/container/catalog.hpp"
#include "../../engine/archive/container/validation.hpp"
#include "../../engine/gpu/common/gpu.hpp"
#include <iostream>
#include <set>

namespace shp {
using std::string;

// The GSA1 CLI shares these UTF-8 and digest rendering conventions.
string hex(const std::array<uint8_t,32>& h){
    string r;for(auto b:h){const char* t="0123456789abcdef";r+=t[b>>4];r+=t[b&15];}return r;
}
string quoted(const string &s){
    string r="\"";
    for(unsigned char c:s){
        if(c=='"'||c=='\\')r+='\\';
        require(c>=32);r+=char(c);
    }
    return r+'"';
}

namespace cli {
void listArchive(const std::filesystem::path& source,Listing format){
    const bool tsv=format==Listing::Tsv,json=format==Listing::Json;
    auto& o=std::cout;
    const auto summary=visitDirectory(source,[&](const DirectoryInfo& dir){
        if(tsv)o<<dir.original<<'\t'<<dir.packed<<'\t'<<dir.entries<<'\n';
        if(json)o<<"{\"version\":1,"
#ifdef MICA_UNIFIED
                 <<"\"format\":\"SHPACK1\",\"contentVerified\":false,"
#endif
                 <<"\"original\":"<<dir.original<<",\"packed\":"<<dir.packed<<",\"blocks\":"<<dir.blocks<<",\"entries\":[";
    },[&](const EntryView& e,const Details& d){
        const auto i=e.id;
        if(tsv){
            // checkPath rejects tabs and newlines. Names are always UTF-8.
            o<<e.size<<'\t'<<e.stored<<'\t'<<e.kind<<'\t'<<d.codec<<'\t'<<d.jxlEffort
             <<'\t'<<(e.w?e.w:d.pngW)<<'\t'<<(e.h?e.h:d.pngH)<<'\t'<<e.name<<'\n';
            return;
        }
        std::set<uint32_t> parents;
        if(e.alias)parents.insert(*e.alias);
        for(const auto& l:e.layers)parents.insert(l.parent);
        if(!json){
            o<<"#"<<i<<"  "<<e.kind;
            if(!d.codec.empty()&&e.kind!="SHC-"+d.codec)o<<" ("<<d.codec<<")";
            if(d.jxlEffort)o<<" e"<<d.jxlEffort;
            if(d.pngW)o<<" ("<<d.pngW<<"×"<<d.pngH<<")";
            o<<"  "<<e.size<<" → "<<e.stored<<"  "<<e.name;
            if(!parents.empty()){o<<"  ←";for(auto id:parents)o<<" #"<<id;}
            o<<'\n';return;
        }
        if(i)o<<',';
        o<<"{\"id\":"<<i<<",\"path\":"<<quoted(e.name)<<",\"size\":"<<e.size<<",\"stored\":"<<e.stored
         <<",\"kind\":"<<quoted(e.kind)<<",\"width\":"<<e.w<<",\"height\":"<<e.h
         <<",\"sha256\":"<<quoted(hex(e.hash))<<",\"depth\":"<<e.depth<<",\"parents\":[";
        bool comma=false;
        for(auto id:parents){if(comma)o<<',';o<<id;comma=true;}
        o<<"]";
        if(!d.codec.empty())o<<",\"codec\":"<<quoted(d.codec);
        if(d.jxlEffort)o<<",\"jxlEffort\":"<<d.jxlEffort;
        if(d.colors)o<<",\"colorBytes\":"<<d.colors<<",\"alphaBytes\":"<<d.alpha<<",\"repairBytes\":"<<d.repair;
        if(d.pngW)o<<",\"pngWidth\":"<<d.pngW<<",\"pngHeight\":"<<d.pngH;
        o<<",\"layers\":[";
        for(size_t j=0;j<e.layers.size();j++){
            const auto& l=e.layers[j];if(j)o<<',';
            o<<'['<<l.parent<<','<<l.sx<<','<<l.sy<<','<<l.x<<','<<l.y<<','<<l.w<<','<<l.h<<']';
        }
        o<<"]}";
    });
    if(json)o<<"]}\n";
    else if(!tsv)o<<"共 "<<summary.entries<<" 项 · "<<summary.original<<" → "<<summary.packed<<" B\n";
}

static void reportGpu(const EncodingReport& report,const Options& opt){
    if(opt.gpuZstd)
        std::cout<<"Zstd · GPU 试压 "<<report.zstdTrials<<" 块 · 选用 "<<report.zstdWins<<" 块\n";
    if(report.gpuDiffs||report.gpuFits)
        std::cout<<gpuDevice()<<" · 训练 "<<report.gpuFits<<" 次 ("<<report.gpuTime<<" ms GPU) · 跨图差值 "<<report.gpuDiffs<<" 次\n";
}

void printReport(const PackReport& w,const Options& opts){
    if(opts.maximum)std::cout<<"额外试压 "<<w.encoding.spent<<" s · 预算 "<<opts.seconds<<" s\n";
    reportGpu(w.encoding,opts);
    std::cout<<"SHPACK1 · "<<w.entries<<" 项 · "<<w.original<<" → "<<w.packed<<" B\n";
    for(const auto& s:w.encoding.notes)std::cout<<"原样保留 · "<<s<<"\n";
    for(const auto& [name,n]:w.codecs)std::cout<<name<<" · "<<n<<" 张\n";
    if(opts.fast)std::cout<<"快速打包 · 已跳过普通图片重编码\n";
    else std::cout<<"包内 SHC "<<w.encodedImages<<" 张 · 择优保留 "<<w.smallerPlain<<" 张 · 其他原图 "<<w.kept<<" 张\n";
}

void printReport(const OptimizeReport& result,const Options& opts){
    reportGpu(result.encoding,opts);
    for(const auto& note:result.encoding.notes)std::cout<<"保留原件 · "<<note<<"\n";
    std::cout<<"已优化 "<<result.improved<<" 项 · "<<result.before<<" → "<<result.after<<" B · 节省 "
             <<result.before-result.after<<" B · 全部文件校验通过\n";
    if(opts.maximum)std::cout<<"额外试压 "<<result.encoding.spent<<" s · 预算 "<<opts.seconds<<" s\n";
}
}
}
