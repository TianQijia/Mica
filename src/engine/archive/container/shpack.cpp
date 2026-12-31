// SHPACK1: individually addressable files, independently checksummed blocks,
// a topologically ordered picture graph and an index at the end of the file.
#include "jobs.hpp"
#include "../../common/image_limits.hpp"
#include "../../image/services/choice.hpp"
#include "../../image/services/pixel_codec.hpp"
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <exception>
#include <webp/decode.h>
#include "../layers/layers.hpp"
#include "../layers/tiles.hpp"
#include "../../gpu/common/gpu.hpp"
#include "../../image/input/convert.hpp"
#include "../formats/webp_progress.hpp"
#include "progress.hpp"
#include "../formats/jpeg_exact.hpp"
#include "../../common/file_io.hpp"
#include "archive_hash.hpp"
#include <deque>
#include <charconv>
#include <thread>
#include <chrono>
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
#include "../../gpu/common/gpu_zstd.hpp"
#endif
#ifdef _WIN32
#include "../../gpu/d3d11/gpu_windows.hpp"
#endif
#include <zstd.h>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <stdexcept>
#include <vector>

namespace shp {
namespace fs=std::filesystem;
Progress progress;
using std::string;
using std::vector;
using shfile::Output;
using shfile::Stage;
using u32=uint32_t;
using u64=uint64_t;
static_assert(sizeof(std::streamoff)>=8,"SHPACK requires 64-bit file offsets");
using Clock=std::chrono::steady_clock;
unsigned jobs=shjobs::automatic();
// The main thread owns the index and cache; independent file workers use
// only immutable entries, a separately synchronized archive reader and
// their own codec scratch space. Reservations live until the output is
// verified and written, not just until pixels have been decoded.
class ParallelWork {
    struct Job {u64 bytes;std::function<void()> fn;};
    std::mutex gate;
    std::condition_variable changed;
    std::deque<Job> pending;
    vector<std::thread> workers;
    std::exception_ptr error;
    u64 outstanding=0;
    unsigned active=0;
    bool stopping=false;
    void run(){
        for(;;){
            Job job{};
            {
                std::unique_lock<std::mutex> lock(gate);
                changed.wait(lock,[&]{return stopping||!pending.empty();});
                if(pending.empty())return;
                job=std::move(pending.front());pending.pop_front();
            }
            std::exception_ptr failure;
            try{job.fn();}catch(...){failure=std::current_exception();}
            // Release all captured buffers before waking the submitter.
            job.fn=nullptr;
            {
                std::lock_guard<std::mutex> lock(gate);
                if(failure&&!error)error=failure;
                outstanding-=job.bytes;--active;
            }
            changed.notify_all();
        }
    }
    void stop() noexcept {
        {std::lock_guard<std::mutex> lock(gate);stopping=true;}
        changed.notify_all();
        for(auto& worker:workers)if(worker.joinable())worker.join();
    }
public:
    explicit ParallelWork(unsigned count){
        workers.reserve(count);
        try{for(unsigned i=0;i<count;++i)workers.emplace_back([this]{run();});}
        catch(...){stop();throw;}
    }
    ParallelWork(const ParallelWork&)=delete;
    ParallelWork& operator=(const ParallelWork&)=delete;
    ~ParallelWork(){stop();}
    void submit(u64 bytes,u64 budget,unsigned limit,std::function<void()> fn){
        if(bytes>budget)throw std::runtime_error("并行任务超出可用内存预算");
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock,[&]{return error||(active<limit&&outstanding<=budget-bytes);});
        if(error)std::rethrow_exception(error);
        pending.push_back({bytes,std::move(fn)});outstanding+=bytes;++active;
        lock.unlock();changed.notify_all();
    }
    void wait(){
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock,[&]{return !active;});
        if(error)std::rethrow_exception(error);
    }
};
// File-level workers should not each create eight additional codec threads.
// For the neural codecs this parameter is part of the fixed lane contract,
// not a flexible thread budget: PYF1 requires eight, PYM1/CXM require one.
thread_local unsigned codecThreadCap=8;
unsigned perFileThreads(){return std::clamp(std::thread::hardware_concurrency()/jobs,1u,8u);}
int codecWorkers(int mode){
    const int workers=shpixel::workers(mode);
    return shpixel::neural(mode)?workers:std::min(int(codecThreadCap),workers);
}
unsigned number(const string& arg,unsigned limit){
    unsigned v=0;
    const char* end=arg.data()+arg.size();
    auto r=std::from_chars(arg.data(),end,v);
    if(r.ec!=std::errc()||r.ptr!=end||!v||v>limit)
        throw std::runtime_error("请输入 1 到 "+std::to_string(limit)+" 的整数");
    return v;
}
constexpr size_t MiB=1u<<20, blockCap=2*MiB, indexCap=96*MiB, imageCap=maxImageSourceBytes;
constexpr size_t entryCap=250000, maxDepth=24, maxLayers=256, cacheCap=256*MiB;
constexpr char magic[]="SHPACK1\n", tail[]="SHEND1\r\n";
constexpr u64 footer=8+8+32+8;
[[noreturn]] void fail(const string &s){throw std::runtime_error(s);}
void require(bool ok,const string &s="索引或数据不完整"){if(!ok)fail(s);}
string hex(const Hash& h){
    string r;for(auto b:h){const char* t="0123456789abcdef";r+=t[b>>4];r+=t[b&15];}return r;
}
u32 le(const uint8_t*p){
    return p[0]|u32(p[1])<<8|u32(p[2])<<16|u32(p[3])<<24;
}
void put(Bytes& b,u32 n){for(int i=0;i<4;i++)b.push_back(uint8_t(n>>(8*i)));}
void wide(Bytes& b,u64 n){put(b,n);put(b,n>>32);}
template<class Seq> void append(Bytes& b,const Seq &s){b.insert(b.end(),s.begin(),s.end());}
template<class Seq> void blob(Bytes& b,const Seq &s){require(s.size()<=indexCap);put(b,s.size());append(b,s);}
struct Reader{
    const Bytes& b;size_t pos=0;
    const uint8_t* take(size_t n){
        require(n<=b.size()-pos);auto p=b.data()+pos;pos+=n;return p;
    }
    u32 word(){return le(take(4));}
    u64 big(){u64 a=word();return a|(u64(word())<<32);}
    Hash digest(){Hash h;std::memcpy(h.data(),take(32),32);return h;}
    Bytes bytes(size_t limit){size_t n=word();require(n<=limit);auto p=take(n);return Bytes(p,p+n);}
};
Bytes compressBlock(const Bytes& in,int level){
    Bytes out(ZSTD_compressBound(in.size()));
    auto n=ZSTD_compress(out.data(),out.size(),in.data(),in.size(),level);
    require(!ZSTD_isError(n),"Zstd 编码失败");out.resize(n);return out;
}
Bytes inflateBlock(const Bytes& src,size_t size){
    require(ZSTD_getFrameContentSize(src.data(),src.size())==size,"Zstd 长度不符");
    Bytes b(size);size_t got=ZSTD_decompress(b.data(),size,src.data(),src.size());
    require(!ZSTD_isError(got)&&got==size,"Zstd 解码失败");return b;
}
Bytes readN(std::istream& in,size_t n){
    Bytes b(n);if(n)require(bool(in.read((char*)b.data(),n)),"文件被截断");return b;
}
string quoted(const string &s){
    string r="\"";
    for(unsigned char c:s){
        if(c=='"'||c=='\\')r+='\\';
        require(c>=32);r+=char(c);
    }
    return r+'"';
}
void checkPath(const string& s){
    require(!s.empty()&&s.size()<=4095,"条目名长度异常");
    size_t start=0;
    for(size_t i=0;i<=s.size();i++){
        if(i==s.size()||s[i]=='/'){
            auto part=s.substr(start,i-start);
            require(!part.empty()&&part!="."&&part!=".."&&part.size()<=255,"无效路径分量");
            start=i+1;
        }else{
            unsigned c=(uint8_t)s[i];require(c>=32&&c!=127&&c!=':'&&c!='\\',"文件名含不可移植字符");
            if(c>=128){
                unsigned len=c<0xc2?0:c<0xe0?2:c<0xf0?3:c<=0xf4?4:0;
                require(len&&i+len<=s.size(),"文件名需要 UTF-8");
                u32 cp=c&((1u<<(7-len))-1);
                for(unsigned j=1;j<len;j++){unsigned k=(uint8_t)s[++i];require((k&192)==128);cp=(cp<<6)|(k&63);}
                require(cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff)&&(len!=3||cp>=2048)&&(len!=4||cp>=65536));
            }
        }
    }
}
bool validPixels(u32 w,u32 h){return shlimit::dimensions(w,h);}
void checkMemory(u32 w,u32 h,u64 bytes){
    if(!shlimit::fits(w,h,bytes))fail(shlimit::reason(w,h,bytes));
}
constexpr u64 alphaCap=shlimit::maxPixels+2*MiB;
void framePart(Bytes& data,const Bytes& part,size_t limit){
    require(part.size()<=limit,"SHC 图片数据过大");
    put(data,u32(part.size()));append(data,part);
}
u32 crc(const uint8_t* p,size_t n){return uint32_t(crc32(0,p,uInt(n)));}
// Keep SHPACK1 record IDs stable. Only wire formats get a new ID. CPU/GPU
// variants, QCH1 presets and the dual policy share their actual output tag.
enum Kind:u32{Dir,Plain,Alias,Image,Layers,Tiles,Trained,Jpeg,Extended,JpegGrid,Speed,Jxl,Webp,
              TurboImage,VividImage,HueImage,Dictionary,QuickImage,ChromaImage,DenseImage,
              ContextImage,FittedImage,PrismImage,ProImage,PyramidImage,ParallelImage};
using PixelMode=shmode::Id;
struct PixelReader { Kind kind; PixelMode mode; };
constexpr PixelReader readers[]={
    {Image,shmode::Fusion},{Trained,shmode::Mgd},{Speed,shmode::Speed},
    {Jxl,shmode::Jxl3},{Webp,shmode::Webp},{TurboImage,shmode::Turbo},
    {VividImage,shmode::Vivid},{HueImage,shmode::Hue},{Dictionary,shmode::Dict},
    {QuickImage,shmode::Quick},{ChromaImage,shmode::Chroma},{DenseImage,shmode::Dense},
    {ContextImage,shmode::Context},{FittedImage,shmode::Fitted},{PrismImage,shmode::Prism},
    {ProImage,shmode::Pro},{PyramidImage,shmode::PyramidCPU},{ParallelImage,shmode::FastCPU}
};
PixelMode decoderMode(Kind kind){
    for(const auto& r:readers)if(r.kind==kind)return r.mode;
    fail("未知的图片编码");
}
const char* tagFor(Kind kind){return shpixel::codecs[decoderMode(kind)].magic;}
PixelMode pixelMode(const string& name){
    const int id=shmode::parse(name);
    if(id<0)fail("未知的像素编码："+name+"。请用 shpack --codecs 查看");
    return PixelMode(id);
}
Kind rootKind(const Bytes& b){
    if(b.size()>=4)for(const auto& r:readers)
        if(!memcmp(b.data(),shpixel::codecs[r.mode].magic,4))return r.kind;
    return Plain;
}
// PYM1/PYF1 and CXM share mutable network state. Keep initialization and
// use together even when probing native SHCs on the read-ahead threads.
std::mutex modelGate;
std::unique_lock<std::mutex> prepareModel(PixelMode mode){
    std::unique_lock<std::mutex> lock(modelGate,std::defer_lock);
    if(shpixel::neural(mode)){lock.lock();shpixel::prepare(mode);}
    return lock;
}
bool readImage(const Bytes& b,Picture& p,u32 expectedW=0,u32 expectedH=0){
    const auto kind=rootKind(b);
    const size_t n=b.size();
    if(n<29||kind==Plain||le(&b[n-4])!=crc(b.data(),n-4))return false;
    u32 w=le(&b[8]),h=le(&b[12]);if(!validPixels(w,h))return false;
    if(expectedW&&(w!=expectedW||h!=expectedH))return false;
    const auto mode=decoderMode(kind);
    auto lock=prepareModel(mode);
    p={w,h,Bytes(size_t(3)*w*h)};
    const auto decode=shpixel::codecs[mode].decode;
    return !decode(codecWorkers(mode),b.data(),n-8,w,h,p.rgb.data())&&le(&b[n-8])==crc(p.rgb.data(),p.rgb.size());
}
Bytes encode(const Picture& p,PixelMode mode=shmode::Fusion){
    require(mode!=shmode::Auto,"未指定图片编码");
    auto lock=prepareModel(mode);
    uint8_t* raw=nullptr;size_t n=0;
    const auto& codec=shpixel::codecs[mode];
    int rc=codec.encode(shpixel::preset(mode),codecWorkers(mode),p.w,p.h,p.rgb.data(),&raw,&n);
    std::unique_ptr<uint8_t,decltype(&fus_free)> guard(raw,codec.release);
    if(rc||!raw||!n||n>imageCap-8)return {};
    Bytes b;b.reserve(n+8);b.insert(b.end(),raw,raw+n);
    put(b,crc(p.rgb.data(),p.rgb.size()));put(b,crc(b.data(),b.size()));return b;
}
struct Block{
    u64 offset;u32 size,packed;
    Hash hash;
};
struct Entry{
    string name;
    Kind type=Plain;
    u32 mode=0644,w=0,h=0,link=0,depth=0;
    u64 size=0,stored=0;
    Hash hash{},pixels{};
    Bytes recipe; // empty for native SHC streams
    vector<Tile> layers;
    vector<u32> ids;
    bool image()const{return (type>=Image&&type<=Trained)||(type>=Speed&&type<=ParallelImage);}
    bool composite()const{return type==Layers||type==Tiles;}
};
struct Index{
    vector<Block> blocks;
    vector<Entry> rows;
    u64 original=0,packed=0;
    Bytes serialize()const{
        Bytes b;put(b,blocks.size());
        for(auto &c:blocks){put(b,c.size);put(b,c.packed);append(b,c.hash);}
        put(b,rows.size());
        for(const auto &e:rows){
            blob(b,e.name);put(b,e.type);put(b,e.mode);wide(b,e.size);append(b,e.hash);
            if(e.type==Alias)put(b,e.link);
            if(e.type==Jpeg||e.type==Extended||e.type==JpegGrid){put(b,e.w);put(b,e.h);}
            if(e.type==JpegGrid){
                require(e.layers.size()==9);
                for(const auto &layer:e.layers)put(b,layer.parent);
            }
            if(e.image()){
                put(b,e.w);put(b,e.h);append(b,e.pixels);blob(b,e.recipe);
                put(b,e.layers.size());
                for(const auto &l:e.layers){
                    put(b,l.parent);if(e.type==Tiles){put(b,l.sx);put(b,l.sy);}put(b,l.x);put(b,l.y);put(b,l.w);put(b,l.h);
                }
            }
            put(b,e.ids.size());for(auto id:e.ids)put(b,id);
            require(b.size()<=indexCap,"索引超出上限");
        }
        return b;
    }
    void parse(const Bytes &b,u64 end){
        Reader r{b};
        const u32 count=r.word();require(count<=indexCap/40&&count<=b.size()/40);
        u64 pos=8;
        for(u32 i=0;i<count;i++){
            u32 size=r.word(),stored=r.word();
            require(size&&size<=blockCap&&stored&&stored<=size&&pos<=end&&stored<=end-pos);
            blocks.push_back({pos,size,stored,r.digest()});pos+=stored;
        }
        require(pos==end,"数据区长度不符");
        u32 files=r.word();require(files<=entryCap);
        std::map<string,Kind> known;
        vector<bool> seen(count);
        for(u32 i=0;i<files;i++){
            Entry e;
            auto name=r.bytes(4095);e.name.assign(name.begin(),name.end());checkPath(e.name);
            u32 t=r.word();require(t<=ParallelImage,"未知归档记录，请升级 Mica Archive");e.type=Kind(t);e.mode=r.word();require(e.mode<=0777);
            auto slash=e.name.rfind('/');
            if(slash!=string::npos){
                auto it=known.find(e.name.substr(0,slash));
                require(it!=known.end()&&it->second==Dir,"父目录不存在");
            }
            require(known.emplace(e.name,e.type).second,"文件名重复");
            e.size=r.big();e.hash=r.digest();
            require(e.size<=u64(INT64_MAX)-original,"文件大小溢出");original+=e.size;
            if(e.type==Dir)require(e.size==0&&e.hash==Hash{});
            if(e.type==Alias){
                e.link=r.word();require(e.link<i&&rows[e.link].type!=Alias&&rows[e.link].type!=Dir);
                require(rows[e.link].hash==e.hash&&rows[e.link].size==e.size);
            }
            if(e.type==Jpeg||e.type==Extended||e.type==JpegGrid){
                e.w=r.word();e.h=r.word();
                require(validPixels(e.w,e.h)&&e.size<=imageCap&&e.size>0);
            }
            if(e.type==JpegGrid){
                require(e.w%3==0&&e.h%3==0);
                u64 bytes=0;
                for(u32 j=0;j<9;j++){
                    const auto id=r.word();
                    require(id<i&&rows[id].type==Jpeg&&rows[id].w==e.w/3&&rows[id].h==e.h/3,
                            "JPEG 九宫格母图不匹配");
                    bytes+=rows[id].size;
                    e.layers.push_back({id,0,0,(j%3)*(e.w/3),(j/3)*(e.h/3),e.w/3,e.h/3});
                }
                require(bytes<=192*MiB);e.depth=1;
            }
            if(e.image()){
                e.w=r.word();e.h=r.word();e.pixels=r.digest();e.recipe=r.bytes(5*MiB);
                require(validPixels(e.w,e.h)&&e.size<=imageCap&&e.size>0);
                u32 n=r.word();require(n<=(e.type==Tiles?32768:maxLayers)&&(e.composite()==(n!=0)));
                u64 work=0;
                for(u32 j=0;j<n;j++){
                    u32 parent=r.word(),sx=0,sy=0;
                    if(t==Tiles){sx=r.word();sy=r.word();}
                    Tile l{parent,sx,sy,r.word(),r.word(),r.word(),r.word()};
                    require(l.parent<i&&rows[l.parent].image()&&l.w&&l.h&&l.w<=e.w&&l.h<=e.h&&
                        l.x<=e.w-l.w&&l.y<=e.h-l.h,"图层依赖或绘制范围异常");
                    e.depth=std::max(e.depth,rows[l.parent].depth+1);require(e.depth<=maxDepth);
                    work+=u64(l.w)*l.h;require(work<=std::max<u64>(128000000,u64(e.w)*e.h));
                    e.layers.push_back(l);
                }
            }
            u32 nb=r.word();require(nb<=(b.size()-r.pos)/4);
            u64 len=0;
            for(u32 j=0;j<nb;j++){
                u32 id=r.word();require(id<count);
                e.ids.push_back(id);len+=blocks[id].size;
                if(!seen[id]){seen[id]=true;e.stored+=blocks[id].packed;}
            }
            if(e.type==Plain)require(len==e.size);
            else if(e.type==Jpeg)require(len>=49&&len<=imageCap+24);
            else if(e.type==JpegGrid)require(len>=20&&len<=4*MiB+16);
            else if(e.type==Extended)require(len>=48&&len<=2*imageCap+alphaCap+8*MiB);
            else if(e.image()&&!e.composite())require(len>=29&&len<=imageCap);
            else if(e.composite())require(len==0||len==u64(3)*e.w*e.h);
            else require(!len);
            rows.push_back(std::move(e));
        }
        require(r.pos==b.size()&&std::find(seen.begin(),seen.end(),false)==seen.end());
    }
};

struct Options{
    bool forceShc=false,fast=false,layers=true,dict=true,gpu=true,gpuZstd=false,maximum=false,crossImage=false;
    unsigned seconds=60;
    PixelMode codec=shmode::Auto;
    bool canTrain(u32 w,u32 h)const{return gpu&&u64(w)*h>=65536&&*gpuDevice();}
};
struct Input{
    fs::path file;
    Entry row;
    u64 area=0;
    bool native=false,jpeg=false,recognized=false,knownArea=false;
    u64 reservation()const{
        // Do not infer decoded size from JPEG/HEIF or TIFF file length.
        // Process uncertain dimensions one at a time until parsed.
        return shlimit::estimate(knownArea?area:shlimit::maxPixels,row.size);
    }
    // Admission estimate for results waiting for ordered commit. Charge
    // RGBA plus both source and fallback candidate. Scratch space and
    // unknown dimensions remain covered by the larger OS reservation.
    u64 queueBytes()const{return 4*area+2*row.size;}
    double weight()const{
        const double perPixel=native?3.0:jpeg?4.0:20.0;
        return std::max(double(row.size),perPixel*area);
    }
};
void scan(const fs::path& p,const string& name,vector<Input>& files,const Options& opt){
    // Finder creates these lazily. Never delete them or filter old archives.
    auto leaf=p.filename().u8string();
    for(char& c:leaf)if(c>='A'&&c<='Z')c+=32;
    if(leaf==".ds_store"&&!fs::is_directory(fs::symlink_status(p)))return;
    const auto s=fs::symlink_status(p);
    require(!fs::is_symlink(s),"不跟随符号链接："+p.u8string());
    require(files.size()<entryCap,"文件数超出上限");
    Input f;f.file=p;f.row.name=name;f.row.mode=shfile::sourceMode(p,s);
    if(!name.empty())checkPath(name);
    if(fs::is_directory(s)){
        if(!name.empty()){f.row.type=Dir;files.push_back(f);}
        for(const auto& sub:fs::directory_iterator(p))
            scan(sub.path(),(name.empty()?name:name+"/")+sub.path().filename().u8string(),files,opt);
        return;
    }
    require(fs::is_regular_file(s)&&!name.empty(),"只支持普通文件和目录："+p.u8string());
    f.row.size=fs::file_size(p);
    f.recognized=!opt.fast&&canConvert(name);
    // Fast packs are compatible with earlier readers even if one of the
    // input files happens to be a newer JXL1 or WBP1 stream.
    if(!opt.fast&&f.row.size>=25&&f.row.size<=imageCap){
        std::ifstream in(p,std::ios::binary);
        auto b=readN(in,std::min<u64>(f.row.size,40));
        if(rootKind(b)!=Plain){
            f.native=true;f.area=u64(le(&b[8]))*le(&b[12]);
        }else if(f.recognized&&b[0]==255&&b[1]==216&&b[2]==255){
            f.jpeg=true;
            f.area=jpegFrameArea(in,f.row.size);
        }else if(f.recognized&&b.size()>=26&&b[0]=='B'&&b[1]=='M'){
            const auto dib=le(&b[14]);
            u32 w=0,h=0;
            if(dib==12){ // BITMAPCOREHEADER uses unsigned 16-bit sizes.
                w=b[18]|u32(b[19])<<8;
                h=b[20]|u32(b[21])<<8;
            }else if(dib>=40&&dib<=f.row.size-14){
                w=le(&b[18]);
                const auto raw=le(&b[22]);
                h=(raw&0x80000000u)?0u-raw:raw; // negative for top-down BMP
            }
            if(validPixels(w,h))f.area=u64(w)*h;
        }else if(f.recognized&&!std::memcmp(b.data(),"\211PNG\r\n\032\n",8)){
            f.area=u64(__builtin_bswap32(le(&b[16])))*__builtin_bswap32(le(&b[20]));
        }else if(f.recognized&&!std::memcmp(b.data(),"RIFF",4)&&!std::memcmp(&b[8],"WEBP",4)){
            int w=0,h=0;
            if(WebPGetInfo(b.data(),b.size(),&w,&h)&&validPixels(w,h))f.area=u64(w)*h;
        }
        if(f.area>shlimit::maxPixels)f.area=0;
        f.knownArea=f.area!=0;
    }
    if(f.recognized&&!f.area&&f.row.size&&f.row.size<=imageCap)
        f.area=std::min<u64>(shlimit::maxPixels,f.row.size*4);
    files.push_back(std::move(f));
}
struct Cache{
    std::map<u32,std::shared_ptr<Picture>> images;
    std::deque<u32> fifo;
    size_t used=0;
    void drop(u32 i){
        auto it=images.find(i);
        if(it==images.end())return;
        used-=it->second->rgb.size();images.erase(it);
        fifo.erase(std::remove(fifo.begin(),fifo.end(),i),fifo.end());
    }
    void keep(u32 i,std::shared_ptr<Picture> p){
        if(p->rgb.size()>cacheCap)return;
        if(!images.emplace(i,p).second)return;
        fifo.push_back(i);used+=p->rgb.size();
        trim(cacheCap);
    }
    void trim(size_t limit){
        while(used>limit||fifo.size()>256){
            u32 drop=fifo.front();fifo.pop_front();used-=images.at(drop)->rgb.size();images.erase(drop);
        }
    }
};
// Archive-local SHC frames: JPG1 codes the original quantized coefficients.
// IMG1 carries a verified pixel SHC, optional alpha and a reconstruction stream
// for source encoders that cannot be replayed by a short parameter recipe.
Bytes shcFrame(const char* magic,u32 w,u32 h,const Bytes& source){
    Bytes bytes(magic,magic+4);put(bytes,source.size());put(bytes,w);put(bytes,h);return bytes;
}
void sealFrame(Bytes& b,const Bytes& src){
    put(b,crc(src.data(),src.size()));put(b,crc(b.data(),b.size()));
}
void checkFrame(const Bytes& b,const Entry& e,const char* magic){
    require(b.size()>=24&&!std::memcmp(b.data(),magic,4)&&le(&b[4])==e.size&&le(&b[8])==e.w&&
            le(&b[12])==e.h&&le(&b[b.size()-4])==crc(b.data(),b.size()-4),"SHC 容器校验失败");
}
Bytes readJpg(const Bytes& b,const Entry& e){
    checkFrame(b,e,"JPG1");
    auto out=unpackJpeg(Bytes(b.begin()+16,b.end()-8),e.size);
    u32 w,h;
    require(crc(out.data(),out.size())==le(&b[b.size()-8])&&jpegDimensions(out,w,h)&&w==e.w&&h==e.h,
            "JPEG 复原校验失败");
    return out;
}
Bytes readExtended(const Bytes& b,const Entry& e){
    checkFrame(b,e,"IMG1");
    Reader r{b,16};
    auto encoded=r.bytes(imageCap);Picture p;
    require(readImage(encoded,p,e.w,e.h),"SHC 像素校验失败");
    Bytes().swap(encoded);
    auto alpha=r.bytes(alphaCap);
    if(!alpha.empty())append(p.rgb,inflateBlock(alpha,size_t(e.w)*e.h));
    Bytes().swap(alpha);
    require(r.word()==crc(p.rgb.data(),p.rgb.size()),"颜色与透明度校验失败");
    require(r.pos+8<b.size());
    auto n=b.size()-r.pos-8;
    const auto *frame=b.data()+r.pos;
    require(ZSTD_getFrameContentSize(frame,n)==e.size,"图片修正数据长度错误");
    Bytes out(e.size);
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(),ZSTD_freeDCtx);
    require(bool(ctx),"无法创建还原缓冲区");
    size_t got=ZSTD_decompress_usingDict(ctx.get(),out.data(),out.size(),frame,n,p.rgb.data(),p.rgb.size());
    require(!ZSTD_isError(got)&&got==out.size()&&crc(out.data(),out.size())==le(&b[b.size()-8]),"图片修正校验失败");
    return out;
}

// Small samples only nominate an arrangement. The original JPEG coefficients,
// tables and image headers must reproduce the complete target before reuse.
using Swatch=std::array<uint8_t,3*12*12>;
Swatch sample(const RasterData& im,u32 cols,u32 index){
    Swatch s{};
    const u32 w=im.w/cols,h=im.h/cols;
    for(u32 y=0;y<12;y++)for(u32 x=0;x<12;x++){
        u32 a=index%cols*w+(2*x+1)*w/24,b=index/cols*h+(2*y+1)*h/24;
        std::memcpy(s.data()+3*(12*y+x),im.rgba.data()+4*(b*im.w+a),3);
    }
    return s;
}

// A worker may prepare hashes and compressed ordinary blocks without
// referencing the mutable archive index. The owner accounts for duplicates
// and commits only the selected plan in original order.
struct PreparedPart{Hash key;size_t start,length;Bytes z;};
struct Loaded {
    Bytes file,recipe,alpha,packedJpeg,preencoded;
    Hash fileHash{},pixelHash{};
    vector<PreparedPart> ordinary,encodedParts;
    bool hasFileHash=false,hasOrdinary=false,independentPrepared=false;
    Swatch thumbnail{};vector<Swatch> panels;
    std::shared_ptr<Picture> p;
    bool extended=false,retain=false,stream=false,encodingPrepared=false;
    u32 w=0,h=0;
    string reason;
};

Loaded loadPic(const Input& f,size_t id,bool force,Bytes source={},
               Clock::time_point until=Clock::time_point::min()){
    const auto& name=f.row.name;
    progress.step(id,name,"读取图片",.015);
    Loaded a;
    if(!source.empty())a.file=std::move(source);
    else{
        std::ifstream input(shfile::inputPath(f.file),std::ios::binary);
        a.file=readN(input,f.row.size);require(input.peek()==EOF,"打包时源文件大小改变");
    }
    // Rebuilding VP8L means running an expensive encoder on every extraction.
    // Keep these container bytes directly in speed-aware modes.
    if(!force&&until==Clock::time_point::min()&&a.file.size()>=12&&!memcmp(a.file.data(),"RIFF",4)&&!memcmp(a.file.data()+8,"WEBP",4)){
        a.retain=true;return a;
    }
    a.p=std::make_shared<Picture>();
    progress.step(id,name,"分析图片",.04,true);
    CodecProgress hook([&](const char* stage,double fraction){
        progress.step(id,name,stage,.06+.53*fraction);
    });
    if(f.native){
        const auto width=le(&a.file[8]),height=le(&a.file[12]);
        if(!shlimit::fits(width,height,a.file.size())){
            a.p.reset();a.reason=shlimit::reason(width,height,a.file.size());
        }else if(!readImage(a.file,*a.p)){a.p.reset();a.reason="非受支持的 SHC 码流";}
    }else{
        // Use the exact same acceptance and pixel interpretation as shc pack.
        // A file-specific byte recipe may only be selected after this check.
        RasterData raw;
        if(!imagePixels(a.file,name,raw,a.reason)){
            a.p.reset();
        }else if(f.jpeg&&jpegDimensions(a.file,a.w,a.h)&&packJpeg(a.file,a.packedJpeg,true)){
            require(a.w==raw.w&&a.h==raw.h,"JPEG 画布不一致");
            a.thumbnail=sample(raw,1,0);
            if(a.w%3==0&&a.h%3==0)for(u32 i=0;i<9;i++)a.panels.push_back(sample(raw,3,i));
            a.p.reset();
        }else if(identify(a.file,*a.p,a.recipe,force?Clock::time_point::max():until,force?nullptr:&raw.rgba)||
                 bmpRecipe(a.file,*a.p,a.recipe)){
            require(raw.w==a.p->w&&raw.h==a.p->h,"图片配方尺寸不一致");
            // PNG can consume these exact RGB samples and prove them against
            // each filtered scanline. Other readers still compare both copies.
            for(size_t k=0,j=0;k<raw.rgba.size();k+=4,j+=3)
                if(std::memcmp(a.p->rgb.data()+j,raw.rgba.data()+k,3))fail("配方像素与单图程序不一致");
        }else{
            if(!force){a.p.reset();a.retain=true;return a;}
            // Some formats, such as progressive JPEG and palette PNG, need
            // exact container data in addition to the reconstructed RGB.
            require(validPixels(raw.w,raw.h)&&raw.rgba.size()==u64(raw.w)*raw.h*4);
            a.extended=true;
            a.p->w=raw.w;a.p->h=raw.h;a.p->rgb.resize(size_t(raw.w)*raw.h*3);
            bool transparent=false;
            for(size_t k=0,j=0;k<raw.rgba.size();k+=4,j+=3){
                std::memcpy(a.p->rgb.data()+j,raw.rgba.data()+k,3);
                transparent|=raw.rgba[k+3]!=255;
            }
            if(transparent){
                a.alpha.resize(size_t(raw.w)*raw.h);
                for(size_t k=0;k<a.alpha.size();k++)a.alpha[k]=raw.rgba[k*4+3];
            }
        }
    }
    progress.step(id,name,"准备写入",.60);
    return a;
}
// A recognized image can still be too large for this host. Avoid loading
// the whole source just to discover that it can only be stored as blocks.
// Unknown dimensions still need a probe if the minimum allocation fits.
Loaded preparePicture(const Input& f,size_t id,bool force){
    if((f.knownArea?f.area:1)<=shlimit::pixelLimit(f.row.size)){
        try{return loadPic(f,id,force);}
        catch(const std::bad_alloc&){ /* retry from the beginning in blocks */ }
    }
    Loaded a;
    a.stream=true;
    a.reason="图片超出可用内存，按普通文件分块保存";
    return a;
}
struct Writer:Index{
    Output out;
    Options opt;
    Cache cache;
    std::map<Hash,u32> chunks,whole;
    u64 offset=8;
    size_t encodedImages=0,kept=0,extended=0,smallerPlain=0;
    vector<string> notes;
    // Only optional trials consume this cumulative wall-time allowance.
    // No ticking during I/O, normal coding, validation or UI interaction.
    double spent=0;
    bool canTry()const{return opt.maximum&&spent<opt.seconds;}
    template<typename Trial> Bytes extra(Trial trial){
        auto start=Clock::now();
        auto result=trial();
        spent+=std::chrono::duration<double>(Clock::now()-start).count();
        return result;
    }
    // Calibrate once per recipe family, size class and codec eligibility.
    // Selection is only a hint. The final plan still compares the complete
    // cost, including repair bytes, against ordinary archive storage.
    std::map<unsigned,PixelMode> winners;
    std::mutex winnerGate; // owner calibrates; worker only reads completed classes
    static unsigned balancedKey(const Picture& p,uint8_t family,bool train){
        const u64 area=u64(p.w)*p.h;
        return family*8+4*train+(area>=65536)+(area>=1000000)+(area>=6000000);
    }
    PixelMode balanced(const Picture& p,const Entry& e,uint8_t family){
        const bool train=opt.canTrain(p.w,p.h);
        const unsigned key=balancedKey(p,family,train);
        {
            std::lock_guard<std::mutex> lock(winnerGate);
            auto known=winners.find(key);
            if(known!=winners.end())return known->second;
        }
        const shchoice::Sample sample(p.w,p.h,p.rgb.data());
        Picture patch{sample.w,sample.h,Bytes(sample.data,sample.data+3*size_t(sample.w)*sample.h)};
        // Time a complete, verified round trip on this device. SPD1 is the
        // first trial and wins exact ties. Storage cost is checked separately.
        PixelMode winner=shmode::Speed;
        auto fastest=Clock::duration::max();
        unsigned step=0;
        for(auto mode:shmode::balanced){
            if(shmode::get(mode).gpu()&&!train)continue;
            const string stage=string("抽样 ")+shpixel::codecs[mode].magic;
            progress.step(rows.size(),e.name,stage.c_str(),(e.type==Extended?.68:.72)+.001*++step,true);
            const auto start=Clock::now();
            auto candidate=encode(patch,mode);
            Picture check;
            if(candidate.empty()||!readImage(candidate,check))continue;
            const auto elapsed=Clock::now()-start;
            if(check.rgb==patch.rgb&&elapsed<fastest){fastest=elapsed;winner=mode;}
        }
        {
            std::lock_guard<std::mutex> lock(winnerGate);
            winners.emplace(key,winner);
        }
        return winner;
    }
    Bytes trial(const Picture& p,PixelMode mode,const Entry& e,unsigned index=0,unsigned count=1){
        const double start=e.type==Extended?.69:.73;
        const double span=(e.type==Extended?.08:.17)/count;
        string label=mode==shmode::Dual?"双路选优":shpixel::codecs[mode].magic;
        if(mode>=shmode::Jxl1&&mode<=shmode::Jxl7)label+=" e"+std::to_string(shpixel::preset(mode));
        if(mode>=shmode::Quick&&mode<=shmode::Light)label=shmode::get(mode).label;
        if(count>1)label+=" · 第"+std::to_string(index+1)+"档";
        const string stage="试压 "+label;
        progress.step(rows.size(),e.name,stage.c_str(),start+span*index,true);
        CodecProgress hook([&](const char*,double f){
            const auto detail=stage+" · "+std::to_string(int(f*100))+"%";
            progress.step(rows.size(),e.name,detail.c_str(),start+span*(index+.60*f));
        });
        auto result=encode(p,mode);
        if(result.empty())return {};
        if(shmode::get(mode).trained()){
            auto metric=mode==shmode::Mgd?mgd_metric:mode==shmode::Vivid?viv_metric:hue_metric;
            if(metric(1)>0){gpuFits++;gpuTime+=metric(0);}
        }
        const string verify="复核 "+label;
        progress.step(rows.size(),e.name,verify.c_str(),start+span*(index+.65),true);
        CodecProgress check([&](const char*,double f){
            const auto detail=verify+" · "+std::to_string(int(f*100))+"%";
            progress.step(rows.size(),e.name,detail.c_str(),start+span*(index+.65+.34*f));
        });
        Picture decoded;
        require(readImage(result,decoded)&&decoded.rgb==p.rgb,"SHC 像素回读失败");
        return result;
    }
    Bytes chooseShc(const Picture& p,const Entry& e,uint8_t family=0){
        if(opt.codec!=shmode::Auto)return trial(p,opt.codec,e);
        const bool train=opt.canTrain(p.w,p.h);
        auto first=opt.maximum?shmode::Dual:opt.forceShc?(train?shmode::Mgd:shmode::Fusion):balanced(p,e,family);
        constexpr PixelMode candidates[]={shmode::Speed,shmode::Turbo,shmode::Mgd,shmode::Hue,
            shmode::Vivid,shmode::Jxl3,shmode::Jxl1,shmode::Webp,shmode::Jxl7,shmode::Quick};
        const unsigned count=opt.maximum?1+std::size(candidates)-(train?0:3):(first==shmode::Fusion?1:2);
        auto shc=trial(p,first,e,0,count);
        if(opt.maximum){
            unsigned index=0;
            for(auto alt:candidates){
                if(!canTry())break;
                if(shmode::get(alt).gpu()&&!train)continue;
                ++index;
                auto other=extra([&]{return trial(p,alt,e,index,count);});
                if(!other.empty()&&(shc.empty()||other.size()<shc.size()))shc.swap(other);
            }
        }else if(first!=shmode::Fusion&&(shc.empty()||shc.size()>=e.size)){
            auto cpu=trial(p,shmode::Fusion,e,1,count);
            if(!cpu.empty()&&(shc.empty()||cpu.size()<shc.size()))shc.swap(cpu);
        }
        return shc;
    }
    u32 gpuDiffs=0,gpuFits=0,zstdTrials=0,zstdWins=0;double gpuTime=0;
    void reportGpu()const{
        if(opt.gpuZstd)
            std::cout<<"Zstd · GPU 试压 "<<zstdTrials<<" 块 · 选用 "<<zstdWins<<" 块\n";
        if(gpuDiffs||gpuFits)
            std::cout<<gpuDevice()<<" · 训练 "<<gpuFits<<" 次 ("<<gpuTime<<" ms GPU) · 跨图差值 "<<gpuDiffs<<" 次\n";
    }
    explicit Writer(const fs::path& path,Options opts):out(path),opt(opts){
        out.write((const uint8_t*)magic,8);
    }
    Bytes compressed(const Bytes& in,bool ordinary,bool tryCompress){
        Bytes z;
        if(tryCompress&&in.size()>=24){
            bool attempt=true;
            if(ordinary&&in.size()>=256*1024){
                // Sample three regions to avoid recompressing large media.
                Bytes probe;
                for(size_t p:{size_t(0),in.size()/2-4096,in.size()-8192})
                    probe.insert(probe.end(),in.begin()+p,in.begin()+p+8192);
                attempt=compressBlock(probe,1).size()+64<probe.size();
            }
            if(attempt){
                const int level=opt.fast?1:6;
                z=compressBlock(in,level);
                if(canTry()&&in.size()>=4096&&z.size()<in.size()){
                    auto other=extra([&]{return compressBlock(in,15);});
                    if(other.size()<z.size())z.swap(other);
                }
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
                // Opt-in comparison only. Keep ordinary blocks compatible with
                // every CPU reader and do not pay for a second pass by default.
                if(ordinary&&opt.gpuZstd&&in.size()>=256*1024){
                    Bytes gpu;
                    if(gpuZstd(in,gpu,level)){
                        ++zstdTrials;
                        if(gpu.size()<z.size()&&gpu.size()<in.size()){
                            z.swap(gpu);++zstdWins;
                        }
                    }
                }
#endif
            }
        }
        if(z.size()>=in.size())return {};
        return z;
    }
    void commitChunk(Entry& e,const Hash& h,const uint8_t* p,size_t len,const Bytes& z){
        auto [it,fresh]=chunks.emplace(h,u32(blocks.size()));e.ids.push_back(it->second);
        if(!fresh)return;
        require(blocks.size()<indexCap/40,"块表太大");
        const size_t stored=z.empty()?len:z.size();
        blocks.push_back({offset,u32(len),u32(stored),z.empty()?h:sha(z)});
        out.write(z.empty()?p:z.data(),stored);
        offset+=stored;e.stored+=stored;
    }
    void chunk(Entry& e,const Bytes& in,bool compress=true){
        Hash h=sha(in);
        auto it=chunks.find(h);
        if(it!=chunks.end()){e.ids.push_back(it->second);return;}
        commitChunk(e,h,in.data(),in.size(),compressed(in,e.type==Plain,compress));
    }
    void payload(Entry& e,const Bytes& data,bool compress){
        for(size_t i=0;i<data.size();i+=blockCap)
            chunk(e,Bytes(data.begin()+i,data.begin()+std::min(data.size(),i+blockCap)),compress);
    }
    // Nothing is written while a candidate is being evaluated. The accounting
    // includes shared-block hits and the candidate's uncompressed index fields.
    // Paths, file digests and other common per-file fields cancel in comparisons.
    struct Plan{vector<PreparedPart> parts;u64 cost=0,body=0;};
    // Prepared original blocks are immutable byte ranges from this very
    // source. Recalculate costs against the current dedup table, not the
    // worker's earlier view of the archive.
    Plan plan(const Bytes& data,bool ordinary,bool compress,vector<PreparedPart>* prepared=nullptr){
        Plan result;
        std::set<Hash> fresh;
        for(size_t i=0;i<data.size();i+=blockCap){
            const size_t n=std::min(data.size()-i,blockCap);
            auto* ready=prepared?&prepared->at(i/blockCap):nullptr;
            auto key=ready?ready->key:sha(data.data()+i,n);
            Bytes z;
            result.cost+=4;
            if(!chunks.count(key)&&fresh.insert(key).second){
                z=ready?std::move(ready->z):compressed(Bytes(data.data()+i,data.data()+i+n),ordinary,compress);
                size_t size=z.empty()?n:z.size();
                result.body+=size;
                result.cost+=size+40;
            }
            result.parts.push_back({key,i,n,std::move(z)});
        }
        return result;
    }
    void commitPlan(Entry& e,const Bytes& data,const Plan& chosen){
        for(const auto& part:chosen.parts)
            commitChunk(e,part.key,data.data()+part.start,part.length,part.z);
    }
    void plainInstead(Entry& e,const Bytes& orig,const Plan& base){
        e.type=Plain;e.w=e.h=e.depth=0;e.layers.clear();e.recipe.clear();e.pixels={};
        ++smallerPlain;
        commitPlan(e,orig,base);
    }
    bool selectPayload(Entry& e,const Bytes& data,bool compress,const Bytes& orig,vector<PreparedPart>* prepared=nullptr,
                       vector<PreparedPart>* encoded=nullptr){
        if(opt.forceShc||&data==&orig){
            if(encoded){auto candidate=plan(data,false,compress,encoded);commitPlan(e,data,candidate);}
            else payload(e,data,compress);
            return true;
        }
        auto base=plan(orig,true,true,prepared);
        // Bound the effective storage, even for precompressed data whose
        // correction frame is effectively another copy of the source.
        if(!compress&&data.size()>orig.size()){
            plainInstead(e,orig,base);return false;
        }
        auto image=plan(data,false,compress,encoded);
        u64 extra=e.image()?48+e.recipe.size()+e.layers.size()*(e.type==Tiles?28:20)
                            :e.type==JpegGrid?44:8;
        if(image.body>e.size||image.cost+extra>=base.cost){
            plainInstead(e,orig,base);return false;
        }
        commitPlan(e,data,image);return true;
    }
    bool duplicate(Entry &e){
        auto pair=whole.emplace(e.hash,u32(rows.size()));
        if(pair.second)return false;
        require(rows[pair.first->second].size==e.size,"文件摘要异常");
        e.type=Alias;e.link=pair.first->second;e.ids.clear();return true;
    }
    void plain(Entry& e,const fs::path& p,bool parallel=true){
        std::ifstream input(shfile::inputPath(p),std::ios::binary);require(bool(input),"文件无法读取："+p.u8string());SHA h;
        // Stream independent 2 MiB Zstd jobs even for a single large
        // ordinary file. Only one ordered owner hashes the whole file,
        // resolves deduplication and modifies the archive. The budget also
        // includes raw, compressed and Zstd scratch bytes for every job.
        constexpr u64 reservation=32*MiB;
        const unsigned width=unsigned(std::min<u64>(jobs,shlimit::budgetBytes()/reservation));
        if(parallel&&width>1&&!opt.maximum&&!opt.gpuZstd&&e.size>blockCap){
            struct Pending{Hash key;Bytes data;std::future<Bytes> compressed;};
            std::deque<Pending> queue;
            std::set<Hash> scheduled;
            auto drain=[&]{
                auto& item=queue.front();
                Bytes z=item.compressed.valid()?item.compressed.get():Bytes{};
                commitChunk(e,item.key,item.data.data(),item.data.size(),z);
                scheduled.erase(item.key);queue.pop_front();
            };
            for(u64 pos=0;pos<e.size;){
                if(queue.size()>=width)drain();
                Bytes b=readN(input,std::min<u64>(blockCap,e.size-pos));h.add(b);pos+=b.size();
                auto key=sha(b);
                queue.push_back({key,std::move(b),{}});
                auto& item=queue.back();
                if(!chunks.count(key)&&scheduled.insert(key).second){
                    const Bytes* data=&item.data; // deque preserves references until drained
                    item.compressed=std::async(std::launch::async,[this,data]{return compressed(*data,true,true);});
                }
                progress.step(rows.size(),e.name,"并行压缩数据块",.96*double(pos)/double(e.size));
            }
            while(!queue.empty())drain();
        }else for(u64 pos=0;pos<e.size;){
            Bytes b=readN(input,std::min<u64>(blockCap,e.size-pos));h.add(b);chunk(e,b);pos+=b.size();
            progress.step(rows.size(),e.name,"压缩数据块",.96*double(pos)/double(e.size));
        }
        require(input.peek()==EOF&&!input.bad(),"打包时源文件大小改变");e.hash=h.end();
        duplicate(e);
    }
    struct JpegParent {u32 id;Swatch pixels;Bytes file;};
    std::deque<JpegParent> jpegCache;
    size_t jpegBytes=0;
    void fitCaches(u64 work,u64 budget){
        // A reader has to hold the parents while decoding the current
        // canvas. Do not write dependencies it cannot restore at this budget.
        const u64 room=budget>work?budget-work:0;
        while(!jpegCache.empty()&&jpegBytes+cache.used>room){
            jpegBytes-=jpegCache.front().file.size();jpegCache.pop_front();
        }
        cache.trim(std::min<u64>(cacheCap,room-jpegBytes));
    }
    bool jpegGrid(Entry& e,Loaded& a){
        if(!opt.layers||a.panels.size()!=9||jpegCache.empty())return false;
        vector<const Bytes*> refs;
        vector<Tile> mapping;
        size_t total=0;
        for(u32 i=0;i<9;++i){
            const JpegParent* best=nullptr;
            unsigned distance=0xffffffffu;
            auto& t=a.panels[i];
            for(auto &item:jpegCache){
                const auto& parent=rows.at(item.id);
                if(parent.w*3!=a.w||parent.h*3!=a.h)continue;
                unsigned sum=0;
                for(size_t k=0;k<t.size();k++)sum+=std::abs(int(t[k])-int(item.pixels[k]));
                if(sum<distance){best=&item;distance=sum;}
            }
            if(!best||distance>t.size()*8)return false;
            total+=best->file.size();if(total>192*MiB)return false;
            refs.push_back(&best->file);
            mapping.push_back({best->id,0,0,(i%3)*(a.w/3),(i/3)*(a.h/3),a.w/3,a.h/3});
        }
        progress.step(rows.size(),e.name,"复核 JPEG 九宫格",.74);
        Bytes recipe;
        if(!jpegGridRecipe(a.file,refs,recipe)||recipe.size()+36>=a.packedJpeg.size()+24)return false;
        e.type=JpegGrid;e.layers=std::move(mapping);e.depth=1;selectPayload(e,recipe,false,a.file,a.hasOrdinary?&a.ordinary:nullptr);
        return true;
    }
    Bytes extendedFrame(Loaded& a,const Entry& e,Bytes stream,size_t id){
        auto data=shcFrame("IMG1",e.w,e.h,a.file);
        framePart(data,stream,imageCap);
        Bytes().swap(stream);
        Bytes alpha=a.alpha.empty()?Bytes{}:compressBlock(a.alpha,6);
        framePart(data,alpha,alphaCap);
        if(!alpha.empty())append(a.p->rgb,a.alpha);
        Bytes().swap(alpha);Bytes().swap(a.alpha);
        put(data,crc(a.p->rgb.data(),a.p->rgb.size()));
        progress.step(id,e.name,"保存格式修正数据",.78);
        std::unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),ZSTD_freeCCtx);
        require(bool(ctx),"无法创建编码缓冲区");
        Bytes residual(ZSTD_compressBound(e.size));
        size_t bytes=ZSTD_compress_usingDict(ctx.get(),residual.data(),residual.size(),a.file.data(),
                                 e.size,a.p->rgb.data(),a.p->rgb.size(),5);
        require(!ZSTD_isError(bytes),"图片修正数据编码失败");
        ctx.reset();
        residual.resize(bytes);append(data,residual);sealFrame(data,a.file);
        Bytes().swap(residual);a.p.reset();
        progress.step(id,e.name,"校验原始图片",.9,true);
        {
            CodecProgress verify([&](const char* stage,double f){
                const auto detail=string("校验原始图片 · ")+stage+" · "+std::to_string(int(100*f))+"%";
                progress.step(id,e.name,detail.c_str(),.9+.08*f);
            });
            require(readExtended(data,e)==a.file,"原图回读不一致");
        }
        return data;
    }
    void picture(Entry& e,Loaded& a,u64 pending=0){
        e.hash=a.hasFileHash?a.fileHash:sha(a.file);
        auto* prepared=a.hasOrdinary?&a.ordinary:nullptr;
        if(duplicate(e))return;
        if(a.independentPrepared){
            // The worker already produced and verified the complete frame,
            // including an IMG1 original-byte repair stream when applicable.
            // Only deterministic accounting and writes remain on the owner.
            if(a.preencoded.empty()){
                plainInstead(e,a.file,plan(a.file,true,true,prepared));return;
            }
            e.w=a.w;e.h=a.h;e.pixels=a.pixelHash;e.recipe=std::move(a.recipe);
            e.type=a.extended?Extended:rootKind(a.preencoded);
            require(e.type!=Plain);
            if(selectPayload(e,a.preencoded,false,a.file,prepared,&a.encodedParts)&&a.extended)++extended;
            return;
        }
        if(canTry()&&a.retain&&a.file.size()>=12&&!memcmp(a.file.data(),"RIFF",4)&&
           !memcmp(&a.file[8],"WEBP",4)){
            // Only maximum mode spends optional time replaying VP8L. The
            // main thread owns the budget. Workers never race to consume it.
            Input f;f.row=e;
            const auto start=Clock::now();
            const auto until=start+std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(opt.seconds-spent));
            a=loadPic(f,rows.size(),false,std::move(a.file),until);
            spent+=std::chrono::duration<double>(Clock::now()-start).count();
        }
        // Include optimize and sources whose dimensions were unknown at scan.
        if(a.p||!a.packedJpeg.empty()){
            const u64 area=a.p?u64(a.p->w)*a.p->h:u64(a.w)*a.h;
            fitCaches(pending+shlimit::estimate(area,e.size),shlimit::budgetBytes());
        }
        if(!a.p){
            if(a.retain)++smallerPlain;
            if(!a.packedJpeg.empty()){
                e.type=Jpeg;e.w=a.w;e.h=a.h;
                if(jpegGrid(e,a))return;
                auto jpg=shcFrame("JPG1",e.w,e.h,a.file);
                append(jpg,a.packedJpeg);sealFrame(jpg,a.file);
                if(!selectPayload(e,jpg,false,a.file,prepared))return;
                if(opt.layers&&a.file.size()<=64*MiB){
                    jpegBytes+=a.file.size();
                    jpegCache.push_back({u32(rows.size()),a.thumbnail,std::move(a.file)});
                    while(jpegBytes>64*MiB||jpegCache.size()>128){
                        jpegBytes-=jpegCache.front().file.size();jpegCache.pop_front();
                    }
                }
            }else if(prepared){
                auto base=plan(a.file,true,true,prepared);commitPlan(e,a.file,base);
            }else payload(e,a.file,true);
            return;
        }
        const Picture& p=*a.p;
        require(validPixels(p.w,p.h)&&p.rgb.size()==u64(p.w)*p.h*3);
        progress.step(rows.size(),e.name,"查找跨图依赖",.63);
        e.pixels=sha(p.rgb);e.w=p.w;e.h=p.h;
        if(a.extended){
            e.type=Extended;
            progress.step(rows.size(),e.name,"编码 SHC 像素",.68);
            auto stream=a.encodingPrepared?std::move(a.preencoded):chooseShc(p,e);
            if(stream.empty()){
                plainInstead(e,a.file,plan(a.file,true,true,prepared));
                return;
            }
            auto data=extendedFrame(a,e,std::move(stream),rows.size());
            if(selectPayload(e,data,false,a.file,prepared))++extended;
            return;
        }
        e.recipe=std::move(a.recipe);
        const bool native=e.recipe.empty();
        // Candidate slots are compact. Only the final records use archive IDs.
        vector<const Picture*> refs;vector<u32> originals;
        // Oversized canvases get independent streams. This also avoids
        // reserving a second full canvas just to test a possible predictor.
        for(const auto& [id,im]:cache.images)if(p.rgb.size()<=cacheCap&&rows[id].depth<maxDepth){
            refs.push_back(im.get());originals.push_back(id);
        }
        Bytes delta;
        size_t best=std::numeric_limits<size_t>::max();
        auto consider=[&](Kind kind,Picture pred,vector<Tile> nodes){
            if(nodes.empty())return;
            auto& d=pred.rgb;require(d.size()==p.rgb.size());
            bool changed=false;
            const bool onGpu=opt.gpu&&d.size()>=256*1024&&gpuDelta(p.rgb,d,changed);
            if(onGpu)++gpuDiffs;
            else for(size_t i=0;i<d.size();i++){
                d[i]=uint8_t(p.rgb[i]-d[i]);changed|=d[i]!=0;
            }
            if(!changed)d.clear();
            size_t cost=nodes.size()*(kind==Tiles?28:20)+8;
            for(size_t i=0;i<d.size()&&cost<best;i+=blockCap){
                Bytes part(d.begin()+i,d.begin()+std::min(d.size(),i+blockCap));
                cost+=std::min(part.size(),compressBlock(part,opt.fast?1:6).size())+44;
            }
            if(cost>=best)return;
            u32 depth=0;
            for(auto &l:nodes){
                l.parent=originals.at(l.parent);depth=std::max(depth,rows[l.parent].depth+1);
            }
            e.type=kind;e.layers=std::move(nodes);e.depth=depth;best=cost;delta=std::move(d);
        };
        if(opt.layers&&!refs.empty()){
            auto layers=discover(p,refs);
            if(!layers.empty()){
                vector<Tile> parts;
                for(auto l:layers)parts.push_back({l.parent,0,0,l.x,l.y,l.w,l.h});
                consider(Layers,compose(p.w,p.h,layers,refs),std::move(parts));
            }
        }
        if(opt.dict&&!refs.empty()&&best>2048){
            auto tiles=lookup(p,refs);
            if(!tiles.empty()){
                u64 area=0;
                for(auto t:tiles)area+=u64(t.w)*t.h;
                if(area*8>=u64(p.w)*p.h){
                    auto pred=mosaic(p.w,p.h,tiles,refs);
                    consider(Tiles,std::move(pred),std::move(tiles));
                }
            }
        }
        Bytes shc;
        // Layer residuals of a few KiB already beat any plausible independent
        // coding of a large composite. Avoid re-encoding that entire frame.
        const bool compact=best<2048&&best+e.recipe.size()+128<a.file.size()/4;
        progress.step(rows.size(),e.name,"编码 SHC",.72);
        if(!native&&!compact){
            shc=a.encodingPrepared?std::move(a.preencoded):chooseShc(p,e,e.recipe[0]);
            if(shc.empty()){
                plainInstead(e,a.file,plan(a.file,true,true,prepared));
                return;
            }
        }
        progress.step(rows.size(),e.name,"校验重编码",.91);
        bool useLayer=compact||best<(native?a.file.size():shc.size());
        // A pre-existing SHC can be replaced by a recipe only if the exact SHC
        // bitstream is reproducible, not just the decoded pixels.
        if(native&&useLayer&&(std::memcmp(a.file.data(),"FUS1",4)||encode(p)!=a.file))useLayer=false;
        if(useLayer){
            Bytes().swap(shc);
            // Check only the chosen predictor, with its actual saved order.
            vector<const Picture*> parents;
            vector<Tile> local=e.layers;
            vector<Layer> resized;
            std::map<u32,u32> table;
            for(auto &l:local){
                auto [it,fresh]=table.emplace(l.parent,u32(parents.size()));
                if(fresh)parents.push_back(cache.images.at(l.parent).get());
                l.parent=it->second;
                if(e.type==Layers)resized.push_back({l.parent,l.x,l.y,l.w,l.h});
            }
            auto predicted=e.type==Tiles?mosaic(e.w,e.h,local,parents):compose(e.w,e.h,resized,parents);
            for(size_t k=0;k<delta.size();k++)predicted.rgb[k]+=delta[k];
            require(predicted.rgb==p.rgb,"跨图预测回读失败");
            if(!selectPayload(e,delta,true,a.file,prepared))return;
        }else{
            Bytes().swap(delta);
            const auto &src=native?a.file:shc;
            e.type=rootKind(src);require(e.type!=Plain);e.layers.clear();e.depth=0;
            if(!selectPayload(e,src,false,a.file,prepared))return;
        }
        // Independent archives cannot refer to another canvas. Holding
        // decoded images in a FIFO here only consumes memory/read-ahead slots.
        if(opt.layers||opt.dict)cache.keep(u32(rows.size()),a.p);
    }
    void run(const vector<Input>& files){
        // Preserve topology and deterministic commit order. Only image
        // preparation runs ahead, bounded by both count and estimated bytes.
        std::map<size_t,std::future<Loaded>> tasks;
        // Keep producer cores supplied even if the oldest file takes longer.
        // The queue can hold more than one task per worker, but its completed
        // and pending results share a single byte reservation until commit.
        ParallelWork preparationPool(jobs);
        const unsigned window=jobs==1?1:2*jobs;
        const unsigned forceWidth=(!opt.layers&&!opt.dict&&!opt.gpu)?jobs:std::min(jobs,3u);
        // Keep small inputs pipelined while bounding queue growth independently
        // of jobs. Independent packs have no decoded reference FIFO and can
        // use more of that space for overlapping full-frame work.
        const u64 queueLimit=(opt.layers||opt.dict?96:192)*MiB;
        u64 inflight=0,queued=0;
        size_t next=0;
        for(size_t i=0;i<files.size();i++){
            const auto& f=files[i];Entry e=f.row;
            if(e.type!=Dir)progress.step(i,e.name,"准备打包",.001);
            if(f.area){
                next=std::max(next,i);
                while(next<files.size()&&tasks.size()<window){
                    auto j=next;auto& more=files[j];
                    if(!more.area){++next;continue;}
                    u64 work=more.reservation();
                    const auto budget=shlimit::budgetBytes();
                    // Admit one oversize item alone so the head always advances.
                    // Charge finished futures until the owner takes their data.
                    const auto queueBudget=std::min(queueLimit,budget/8);
                    if(!tasks.empty()&&(!more.knownArea||!files[i].knownArea||
                       queued+more.queueBytes()>queueBudget||
                       inflight+work+cache.used+jpegBytes>budget||
                       (opt.forceShc&&tasks.size()>=forceWidth)))break;
                    if(tasks.empty()&&more.knownArea&&work<=budget)fitCaches(work,budget);
                    inflight+=work;queued+=more.queueBytes();
                    auto task=std::make_shared<std::packaged_task<Loaded()>>([&files,j,this]{
                        codecThreadCap=perFileThreads();
                        auto a=preparePicture(files[j],j,opt.forceShc);
                        // The explicit independent CPU mode requires no
                        // prior-entry decision or shared GPU/trial state.
                        // Do the complete encode and its exact pixel readback
                        // here, but keep cost comparisons and commits ordered.
                        auto mode=opt.codec;
                        if(mode==shmode::Auto&&opt.forceShc&&!opt.gpu)mode=shmode::Fusion;
                        bool adaptive=false;
                        if(mode==shmode::Auto&&!opt.gpu&&!opt.maximum&&!opt.forceShc&&!opt.layers&&!opt.dict&&
                           a.p&&(a.extended||!a.recipe.empty())){
                            // Use only classes already calibrated by the
                            // ordered owner, not timing races among workers.
                            std::lock_guard<std::mutex> lock(winnerGate);
                            auto winner=winners.find(balancedKey(*a.p,a.extended?0:a.recipe[0],false));
                            if(winner!=winners.end()){mode=winner->second;adaptive=true;}
                        }
                        if(jobs>1&&!opt.maximum&&!opt.layers&&!opt.dict&&a.p&&!files[j].native&&
                           (a.extended||!a.recipe.empty())&&mode!=shmode::Auto&&
                           !shmode::get(mode).gpu()&&!shmode::get(mode).trained()&&!shpixel::neural(mode)){
                            codecThreadCap=perFileThreads();
                            const auto& name=files[j].row.name;
                            progress.step(j,name,"并行编码 SHC",.64);
                            CodecProgress hook([&](const char* stage,double f){
                                progress.step(j,name,stage,.64+.24*f);
                            });
                            auto verified=[&](PixelMode m){
                                auto result=encode(*a.p,m);
                                if(!result.empty()){
                                    Picture decoded;
                                    require(readImage(result,decoded)&&decoded.rgb==a.p->rgb,"SHC 像素回读失败");
                                }
                                return result;
                            };
                            a.preencoded=verified(mode);
                            // The calibrated Balanced path uses the same
                            // Fusion fallback and exact candidate comparison.
                            if(adaptive&&mode!=shmode::Fusion&&(a.preencoded.empty()||a.preencoded.size()>=files[j].row.size)){
                                auto fallback=verified(shmode::Fusion);
                                if(!fallback.empty()&&(a.preencoded.empty()||fallback.size()<a.preencoded.size()))a.preencoded.swap(fallback);
                            }
                            a.encodingPrepared=true;
                            a.w=a.p->w;a.h=a.p->h;a.pixelHash=sha(a.p->rgb);
                            if(a.extended&&!a.preencoded.empty()){
                                Entry frame=files[j].row;
                                frame.type=Extended;frame.w=a.w;frame.h=a.h;
                                a.preencoded=extendedFrame(a,frame,std::move(a.preencoded),j);
                            }
                            // Release pixel canvases before waiting for ordered
                            // commit. The worker prepares the candidate block
                            // hashes as well as the source fallback plan.
                            a.p.reset();Bytes().swap(a.alpha);a.independentPrepared=true;
                            for(size_t i=0;i<a.preencoded.size();i+=blockCap){
                                const size_t n=std::min(a.preencoded.size()-i,blockCap);
                                a.encodedParts.push_back({sha(a.preencoded.data()+i,n),i,n,{}});
                            }
                        }
                        if(jobs>1&&!a.stream){
                            a.fileHash=sha(a.file);a.hasFileHash=true;
                            // This is the same ordinary Zstd probe and level as
                            // the serial fallback, not a lossy size heuristic.
                            // GPU and maximum-mode trial accounting stay on the
                            // owner. Native SHC files are stored without Zstd.
                            if(!opt.maximum&&!opt.forceShc&&!opt.gpuZstd&&!files[j].native){
                                std::set<Hash> seen;
                                for(size_t i=0;i<a.file.size();i+=blockCap){
                                    const size_t n=std::min(a.file.size()-i,blockCap);
                                    const auto key=sha(a.file.data()+i,n);
                                    const bool fresh=seen.insert(key).second;
                                    Bytes z;
                                    if(fresh)z=compressed(Bytes(a.file.data()+i,a.file.data()+i+n),true,true);
                                    a.ordinary.push_back({key,i,n,std::move(z)});
                                }
                                a.hasOrdinary=true;
                            }
                        }
                        return a;
                    });
                    tasks.emplace(j,task->get_future());
                    preparationPool.submit(std::min(work,budget),budget,window,[task]{(*task)();});
                    ++next;
                }
                auto a=tasks.at(i).get();tasks.erase(i);
                inflight-=f.reservation();queued-=f.queueBytes();
                if(!a.p&&!a.independentPrepared&&!a.retain&&a.packedJpeg.empty()){
                    ++kept;
                    if(notes.size()<8)notes.push_back(e.name+" · "+a.reason);
                }
                if(a.stream)plain(e,f.file,false);
                else picture(e,a,inflight);
                if(e.image()||e.type==Jpeg||e.type==JpegGrid||e.type==Extended)++encodedImages;
            }else if(e.type!=Dir){
                if(f.recognized)++kept;
                plain(e,f.file);
            }
            if(e.type!=Dir)progress.step(i,e.name,"已打包",1.0);
            original+=e.size;rows.push_back(std::move(e));
        }
        preparationPool.wait();
        finish();out.finish();
    }
    void finish(){
        progress.phase(94,"写入目录索引");
        auto b=serialize();auto z=compressBlock(b,9);require(z.size()<=indexCap);
        Index validation;validation.parse(b,offset);
        out.write(z);Bytes last;wide(last,z.size());wide(last,b.size());append(last,sha(z));
        out.write(last);out.write((const uint8_t*)tail,8);packed=offset+z.size()+footer;
    }
};

struct Archive:Index{
    std::ifstream in;
    std::mutex readGate;
    Cache cache;
    explicit Archive(const fs::path &p):in(shfile::inputPath(p),std::ios::binary|std::ios::ate){
        auto n=in.tellg();require(n>=std::streamoff(8+footer),"归档过短或无法读取");
        packed=u64(n);
        in.seekg(0);auto header=readN(in,8);require(!memcmp(header.data(),magic,8),"非 SHPACK1 文件");
        in.seekg(n-std::streamoff(footer));
        auto f=readN(in,footer);Reader r{f};
        u64 packedSize=r.big(),indexSize=r.big();auto hash=r.digest();
        require(!memcmp(r.take(8),tail,8)&&packedSize<=indexCap&&indexSize<=indexCap&&packedSize<=packed-8-footer);
        auto offset=packed-footer-packedSize;
        in.seekg(offset);auto z=readN(in,packedSize);require(sha(z)==hash,"目录校验失败");
        auto b=inflateBlock(z,indexSize);parse(b,offset);
    }
    Bytes block(u32 id){
        const Block& b=blocks.at(id);
        Bytes raw;
        {
            std::lock_guard<std::mutex> lock(readGate);
            in.seekg(b.offset);raw=readN(in,b.packed);
        }
        require(sha(raw)==b.hash,"数据块校验失败");
        if(b.packed==b.size)return raw;
        return inflateBlock(raw,b.size);
    }
    Bytes payload(const Entry& e){
        // Only materialize a bounded image record. Ordinary files use
        // extract()'s streaming loop even when they exceed 32-bit size_t.
        u64 n=0;for(u32 id:e.ids)n+=blocks[id].size;
        Bytes r;
        require(n<=std::min<u64>(r.max_size(),shlimit::budgetBytes()),"图片数据超出可用内存预算");
        r.reserve(size_t(n));for(u32 id:e.ids)append(r,block(id));return r;
    }
    struct Dependency{
        std::shared_ptr<Picture> image;
        vector<u32> release;
    };
    using Plan=std::map<u32,Dependency>;
    std::shared_ptr<Picture> reconstruct(const Entry& e,const Plan& plan){
        auto p=std::make_shared<Picture>();
        if(!e.composite()){
            auto bytes=payload(e);
            require(rootKind(bytes)==e.type&&readImage(bytes,*p,e.w,e.h),"SHC 数据损坏");
        }else{
            std::map<u32,u32> map;
            vector<const Picture*> refs;
            vector<Tile> parts=e.layers;
            vector<Layer> layers;
            for(auto& l:parts){
                auto [slot,added]=map.emplace(l.parent,u32(refs.size()));
                if(added)refs.push_back(plan.at(l.parent).image.get());
                l.parent=slot->second;
                if(e.type==Layers)layers.push_back({l.parent,l.x,l.y,l.w,l.h});
            }
            *p=e.type==Tiles?mosaic(e.w,e.h,parts,refs):compose(e.w,e.h,layers,refs);
            size_t at=0;
            for(u32 k:e.ids){
                auto d=block(k);require(d.size()<=p->rgb.size()-at);
                for(auto x:d)p->rgb[at++]+=x;
            }
            require(!at||at==p->rgb.size());
        }
        require(p->w==e.w&&p->h==e.h&&sha(p->rgb)==e.pixels,"像素校验失败："+e.name);
        return p;
    }
    std::shared_ptr<Picture> pixels(u32 id){
        auto hit=cache.images.find(id);
        if(hit!=cache.images.end())return hit->second;
        // Index validation guarantees parent < child. Visit consumers in
        // descending order so the first one to name a parent is its last user.
        // A shared ancestor is reconstructed at most once, even on FIFO misses.
        Plan plan;
        plan.try_emplace(id);
        u64 held=0,work=0;
        for(auto it=plan.rbegin();it!=plan.rend();++it){
            const auto k=it->first;
            auto found=cache.images.find(k);
            if(found!=cache.images.end()){
                it->second.image=found->second;
                held+=found->second->rgb.size();
                cache.drop(k);
                continue;
            }
            const auto& e=rows.at(k);
            if(k!=id){
                require(u64(e.w)*e.h<=cacheCap/3,"图层工作集太大");
                work+=u64(e.w)*e.h;
                // At most one cache window of new ancestors per level.
                require(work<=maxDepth*(cacheCap/3),"图层依赖计算超出限制");
            }
            for(const auto& part:e.layers)
                if(plan.try_emplace(part.parent).second)it->second.release.push_back(part.parent);
        }
        // Pinned images and expendable FIFO entries share the same allowance.
        // The current output and its codec scratch space have a separate
        // reservation. Release parents only after the last consumer finishes.
        const auto budget=shlimit::budgetBytes();
        for(auto& [k,node]:plan){
            if(node.image)continue;
            const auto& e=rows[k];
            const auto area=u64(e.w)*e.h, reserve=shlimit::estimate(area,e.size);
            if(reserve>budget)fail(shlimit::reason(e.w,e.h,e.size));
            require(held<=budget-reserve,"图层依赖超出可用内存预算");
            auto next=held;
            for(auto parent:node.release)next-=plan.at(parent).image->rgb.size();
            if(k!=id)next+=area*3;
            require(next<=cacheCap,"图层工作集太大");
            cache.trim(std::min<u64>(cacheCap-held,budget-reserve-held));
            node.image=reconstruct(e,plan);
            for(auto parent:node.release)cache.keep(parent,std::move(plan.at(parent).image));
            held=next;
            cache.trim(cacheCap-held);
        }
        auto result=std::move(plan.at(id).image);
        cache.keep(id,result);
        return result;
    }
    void extract(u32 id,Output* output,bool independent=false,unsigned blockWidth=1){
        const Entry& e=rows[id];
        if(e.type==Alias){extract(e.link,output,independent,blockWidth);return;}
        if(e.type==Dir)return;
        if(e.type==Extended)checkMemory(e.w,e.h,e.size);
        SHA sum;u64 len=0;
        auto emit=[&](const Bytes& b){sum.add(b);len+=b.size();if(output)output->write(b);};
        if(e.image()){
            auto p=independent?reconstruct(e,Plan{}):pixels(id);
            if(e.recipe.empty())emit(!e.composite()?payload(e):encode(*p));
            else if(e.recipe[0]=='B')emit(bmpRestore(*p,e.recipe));
            else emit(restore(*p,e.recipe));
        }else{
            if(e.type==JpegGrid){
                std::map<u32,Bytes> originals;
                vector<const Bytes*> parents;
                for(auto& l:e.layers){
                    auto [it,fresh]=originals.try_emplace(l.parent);
                    if(fresh){
                        const Entry& parent=rows.at(l.parent);
                        it->second=readJpg(payload(parent),parent);
                        require(sha(it->second)==parent.hash,"JPEG 母图校验失败");
                    }
                    parents.push_back(&it->second);
                }
                emit(jpegGridRestore(payload(e),parents,e.size));
            }else if(e.type==Jpeg)emit(readJpg(payload(e),e));
            else if(e.type==Extended)emit(readExtended(payload(e),e));
            else if(blockWidth>1){
                // Read/hash/inflate multiple independent blocks, but feed the
                // whole-file SHA and output in exact source order. A bounded
                // window avoids materializing the entire ordinary file.
                std::deque<std::future<Bytes>> ready;
                auto drain=[&]{
                    emit(ready.front().get());ready.pop_front();
                    progress.step(id,e.name,output?"写入文件":"校验数据块",.95*double(len)/double(e.size));
                };
                for(u32 blockId:e.ids){
                    if(ready.size()>=blockWidth)drain();
                    ready.emplace_back(std::async(std::launch::async,[this,blockId]{return block(blockId);}));
                }
                while(!ready.empty())drain();
            }else for(u32 blockId:e.ids){
                emit(block(blockId));
                progress.step(id,e.name,output?"写入文件":"校验数据块",.95*double(len)/double(e.size));
            }
        }
        require(len==e.size&&sum.end()==e.hash,"原文件字节校验失败："+e.name);
    }
    void unpack(fs::path destination,string selection,bool nested=false){
        const bool verify=destination.empty();
        if(!verify && destination.filename().empty() && destination!=destination.root_path())
            destination=destination.parent_path();
        if(!selection.empty()){
            // The index always uses '/'. Also accept Windows-style selectors.
            std::replace(selection.begin(),selection.end(),'\\','/');
            const auto last=selection.find_last_not_of('/');
            require(last!=string::npos,"找不到指定条目");
            selection.resize(last+1);
        }
        const auto prefix=selection+"/";
        auto selected=[&](const Entry& e){
            return selection.empty()||e.name==selection||e.name.rfind(prefix,0)==0;
        };
        progress.reserve(rows.size(),98);
        for(size_t i=0;i<rows.size();++i){
            const auto& item=rows[i];
            if(item.type!=Dir&&selected(item)){
                double weight=double(item.w)*item.h*(!item.recipe.empty()&&item.recipe[0]=='W'?20.:3.);
                progress.add(i,std::max(double(item.size),weight));
            }
        }
        progress.phase(1,verify?"准备校验":"准备解压");
        std::unique_ptr<Stage> staging;
        if(!verify)staging=std::make_unique<Stage>(destination);
        bool found=false;
        // A leaf image has no future pixel consumer, so reconstruct it
        // without touching the shared FIFO. Aliases to independent leaves
        // can decode directly; only actual layer parents need the cache path.
        vector<bool> referenced(rows.size());
        for(const auto& e:rows){
            for(const auto& layer:e.layers)referenced[layer.parent]=true;
        }
        std::mutex finishGate; // Stage's Windows read-only file list is mutable.
        auto write=[&](u32 id,bool independent,const Bytes* ready=nullptr,unsigned blockWidth=1){
            const auto& e=rows[id];
            CodecProgress hook([&](const char* stage,double f){
                progress.step(id,e.name,stage,.02+.9*f);
            });
            auto finish=[&](Output* fd){
                if(!ready){extract(id,fd,independent,blockWidth);return;}
                require(ready->size()==e.size&&sha(*ready)==e.hash,"重建文件校验失败："+e.name);
                if(fd)fd->write(*ready);
            };
            if(verify)finish(nullptr);
            else{
                const auto path=staging->child(e.name);
                Output out(path);
                finish(&out);
                std::lock_guard<std::mutex> lock(finishGate);
                staging->finishFile(out,path,e.mode);
            }
            progress.step(id,e.name,verify?"校验通过":"文件已还原",1);
        };
        // Declared after staging and the callback: destruction joins every
        // worker before either can disappear, including on corrupt archives.
        ParallelWork work(jobs>1?jobs:0);
        // Every child follows its directory. For a partial extraction build
        // only its directory ancestors, never output image dependencies.
        std::set<string> made;
        size_t count=0;
        for(u32 i=0;i<rows.size();i++){
            const auto& e=rows[i];
            if(!selected(e))continue;
            found=true;
            if(!verify){
                string prefix;
                size_t start=0;
                while(start<e.name.size()){
                    auto end=e.name.find('/',start);
                    if(end==string::npos&&e.type!=Dir)break;
                    prefix=e.name.substr(0,end);
                    if(made.insert(prefix).second)staging->makeDirectory(prefix);
                    if(end==string::npos)break;
                    start=end+1;
                }
            }
            if(e.type==Dir)continue;
            ++count;
            progress.step(i,e.name,verify?"校验文件":e.composite()?"重建图层":"还原文件",.02);
            const u32 targetId=e.type==Alias?e.link:i;
            const auto& target=rows[targetId];
            const bool leaf=target.image()&&!target.composite()&&!referenced[targetId];
            const bool plain=target.type==Plain;
            // Exact JPEG/IMG1 records restore locally without a pixel-cache
            // dependency. JPEG grids keep their original dependent path.
            const bool independentRecord=leaf||target.type==Jpeg||target.type==Extended;
            const u64 budget=shlimit::budgetBytes();
            u64 reserve=plain?4*blockCap:shlimit::estimate(u64(target.w)*target.h,target.size);
            // Index validation bounds payloads, but a hostile stream can be
            // much larger than its declared output. Include actual block
            // lengths in independent reservations as well as the canvas.
            if(independentRecord)for(u32 k:target.ids)reserve+=blocks[k].size;
            if(target.image()||target.type==Extended)checkMemory(target.w,target.h,target.size);
            // For a single large file use block-level parallel work instead
            // of occupying one file worker with a long serial block loop.
            const unsigned blockWidth=unsigned(std::min<u64>(jobs,budget/(4*blockCap)));
            if(plain&&blockWidth>1&&target.ids.size()>=2*blockWidth){
                work.wait();cache.trim(0);
                write(i,false,nullptr,blockWidth);
            }else if(jobs>1&&(plain||independentRecord)&&reserve<=budget){
                // No worker touches cache. Dropping unneeded cached frames
                // on the owner thread leaves room for actual queued work.
                cache.trim(size_t(std::min<u64>(cacheCap,budget-reserve)));
                const unsigned parallel=leaf&&!target.recipe.empty()&&target.recipe[0]=='W'?std::min(jobs,3u):jobs;
                work.submit(reserve,budget-cache.used,parallel,[&,i,leaf]{
                    codecThreadCap=perFileThreads();
                    write(i,leaf);
                });
            }else{
                // Dependency reconstruction may need much larger ancestors.
                // Never overlap it with independent memory reservations.
                work.wait();
                if(jobs>1&&e.image()&&!e.recipe.empty()&&e.recipe[0]!='B'&&reserve<=budget){
                    // Retain the original asynchronous container recovery
                    // for layers/parents, but never decode shared cache
                    // entries from a worker.
                    auto image=pixels(i);
                    cache.trim(size_t(std::min<u64>(cacheCap,budget-reserve)));
                    work.submit(reserve,budget-cache.used,jobs,[&,i,image]{
                        CodecProgress hook([&](const char* stage,double f){
                            progress.step(i,rows[i].name,stage,.1+.85*f);
                        });
                        auto result=restore(*image,rows[i].recipe);
                        write(i,false,&result);
                    });
                }else write(i,false);
            }
        }
        work.wait();
        require(found||selection.empty(),"找不到指定条目");
        progress.phase(99,verify?"完成校验":"保存文件");
        if(staging){
            // Parent entries precede every child, including the ancestors
            // created for a partial extraction. Finish all writes first.
            try{
                for(auto it=rows.rbegin();it!=rows.rend();++it)
                    if(it->type==Dir&&made.count(it->name))
                        require(staging->directoryMode(it->name,it->mode),
                                "目录权限写入失败："+it->name);
                staging->commit(staging->dir);
            }catch(...){
                // A failed publication must still be able to remove read-only trees.
                for(const auto& e:rows)if(e.type==Dir&&made.count(e.name))
                    staging->directoryMode(e.name,0700);
                throw;
            }
        }
        if(nested)return;
        progress.phase(100,verify?"校验通过":"解压完成");
        std::cout<<(verify?"全部内容校验通过":"解压并校验通过")<<" · "<<count<<" 个文件\n";
    }
    string kind(const Entry& e)const{
        if(e.type==Dir)return "dir";
        if(e.type==Jpeg)return "SHC-JPG1";
        if(e.type==JpegGrid)return "SHC-JGR1";
        if(e.type==Extended)return "SHC-IMG1";
        if(e.image()&&!e.composite()&&!e.recipe.empty()&&e.recipe[0]=='A')return "SHC-RGBA";
        if(e.image()&&!e.composite())return string("SHC-")+tagFor(e.type);
        if(e.type==Alias)return "alias";
        if(e.type==Layers)return "layers";
        if(e.type==Tiles)return "tiles";
        for(u32 id:e.ids)if(blocks[id].packed<blocks[id].size)return "zstd";
        return "store";
    }
    struct Details{
        string codec;
        u64 colors=0,alpha=0,repair=0;
        u32 pngW=0,pngH=0,jxlEffort=0;
    };
    // Display-only header probes for legacy archives. Never read a whole
    // picture to populate the table. Decoding still verifies all hashes.
    Bytes peek(const Entry& e,u64 pos,size_t want){
        Bytes out;
        for(auto id:e.ids){
            const auto& b=blocks[id];
            if(pos>=b.size){pos-=b.size;continue;}
            if(b.size!=b.packed)return {}; // no probe for compressed blocks
            const auto length=std::min<size_t>(b.size-pos,want-out.size());
            in.seekg(b.offset+pos);
            append(out,readN(in,length));pos=0;
            if(out.size()==want)break;
        }
        return out;
    }
    Details describe(const Entry& e){
        Details d;
        if(e.image()&&!e.composite())d.codec=tagFor(e.type);
        else if(e.type==Jpeg)d.codec="JER1";
        else if(e.type==Extended){
            auto prefix=peek(e,0,24);
            if(prefix.size()!=24||memcmp(prefix.data(),"IMG1",4))return {};
            auto n=le(&prefix[16]);
            if(n<29||n>imageCap)return {};
            auto next=peek(e,u64(20)+n,4);
            if(next.size()!=4)return {};
            auto a=le(next.data());
            u64 total=0;
            for(auto id:e.ids)total+=blocks[id].size;
            if(total<=u64(36)+n+a||a>alphaCap)return {};
            d.codec=string(prefix.begin()+20,prefix.end());
            if(std::none_of(std::begin(readers),std::end(readers),[&](const PixelReader& r){return d.codec==shpixel::codecs[r.mode].magic;}))return {};
            d.colors=n;d.alpha=a;d.repair=total-36-n-a;
        }else if(e.type==Plain&&e.size>=33&&canConvert(e.name)){
            auto sig=peek(e,0,24);
            if(sig.size()==24&&!memcmp(sig.data(),"\211PNG\r\n\032\n",8)&&!memcmp(&sig[12],"IHDR",4)){
                auto w=__builtin_bswap32(le(&sig[16])),h=__builtin_bswap32(le(&sig[20]));
                if(w&&h){d.pngW=w;d.pngH=h;}
            }
        }
        if(d.codec=="JXL1"){
            auto effort=peek(e,e.type==Extended?24:4,4);
            if(effort.size()==4){
                const auto value=le(effort.data());
                if(value==1||value==3||value==7)d.jxlEffort=value;
            }
        }
        return d;
    }
    void list(bool json,bool tsv=false){
        auto& o=std::cout;
        if(tsv)o<<original<<'\t'<<packed<<'\t'<<rows.size()<<'\n';
        if(json)o<<"{\"version\":1,\"original\":"<<original<<",\"packed\":"<<packed<<",\"blocks\":"<<blocks.size()<<",\"entries\":[";
        for(u32 i=0;i<rows.size();i++){
            const auto& e=rows[i];
            auto d=describe(e);
            if(tsv){
                // checkPath rejects tabs and newlines. Names are always UTF-8.
                o<<e.size<<'\t'<<e.stored<<'\t'<<kind(e)<<'\t'<<d.codec<<'\t'<<d.jxlEffort
                 <<'\t'<<(e.w?e.w:d.pngW)<<'\t'<<(e.h?e.h:d.pngH)<<'\t'<<e.name<<'\n';
                continue;
            }
            std::set<u32> parents;
            if(e.type==Alias)parents.insert(e.link);
            for(auto l:e.layers)parents.insert(l.parent);
            if(!json){
                o<<"#"<<i<<"  "<<kind(e);
                if(!d.codec.empty()&&kind(e)!="SHC-"+d.codec)o<<" ("<<d.codec<<")";
                if(d.jxlEffort)o<<" e"<<d.jxlEffort;
                if(d.pngW)o<<" ("<<d.pngW<<"×"<<d.pngH<<")";
                o<<"  "<<e.size<<" → "<<e.stored<<"  "<<e.name;
                if(!parents.empty()){o<<"  ←";for(auto id:parents)o<<" #"<<id;}
                o<<'\n';continue;
            }
            if(i)o<<',';
            o<<"{\"id\":"<<i<<",\"path\":"<<quoted(e.name)<<",\"size\":"<<e.size<<",\"stored\":"<<e.stored
             <<",\"kind\":"<<quoted(kind(e))<<",\"width\":"<<e.w<<",\"height\":"<<e.h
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
        }
        if(json)o<<"]}\n";
        else if(!tsv)o<<"共 "<<rows.size()<<" 项 · "<<original<<" → "<<packed<<" B\n";
    }
};
void pack(fs::path dest,vector<fs::path> sources,Options opts){
    require(!sources.empty(),"未指定来源");
    progress.phase(0,"扫描目录");
    vector<Input> files;
    for(auto& p:sources){
        p=shfile::absolutePath(p);
        if(p.filename().empty()&&p!=p.root_path())p=p.parent_path();
        require(p!=p.root_path(),"请指定实际的文件夹");
        p=shfile::inputPath(p);
        string name=(sources.size()==1&&fs::is_directory(fs::symlink_status(p)))?"":p.filename().u8string();
        scan(p,name,files,opts);
    }
    std::set<string> names;
    for(auto& f:files)require(names.insert(f.row.name).second,"同级重名："+f.row.name);
    std::sort(files.begin(),files.end(),[](const Input& a,const Input& b){
        if(a.row.type!=b.row.type)return a.row.type<b.row.type;
        if(a.area!=b.area)return a.area<b.area;
        return a.row.name<b.row.name;
    });
    progress.reserve(files.size(),93);
    for(size_t id=0;id<files.size();id++)
        if(files[id].row.type!=Dir)progress.add(id,files[id].weight());
    progress.phase(1,opts.fast?"极致快速":opts.maximum?"极致压图":"打包文件");
    Stage stage(dest);auto file=stage.dir/"bundle";
    Writer w(file,opts);w.run(files);
    Archive check(file);
    require(check.rows.size()==files.size()&&check.original==w.original,"归档索引回读失败");
    progress.phase(95,"校验数据块");
    if(jobs>1&&check.blocks.size()>1&&shlimit::budgetBytes()>=4*blockCap){
        // The packed block table is immutable. The read lock only protects
        // seek/read; SHA-256 and Zstd validation run on separate cores.
        std::atomic<size_t> done{0};
        ParallelWork checks(jobs);
        const u64 budget=shlimit::budgetBytes();
        const size_t stride=std::max<size_t>(1,check.blocks.size()/4);
        for(u32 i=0;i<check.blocks.size();++i)checks.submit(4*blockCap,budget,jobs,[&,i,stride]{
            check.block(i);
            const auto n=++done;
            if(n%stride==0)progress.phase(95+int(n*4/check.blocks.size()),"校验数据块");
        });
        checks.wait();
    }else{
        int last=95;
        for(u32 i=0;i<check.blocks.size();i++){
            check.block(i);
            int pc=95+int((i+1)*4/check.blocks.size());
            if(pc!=last){progress.phase(pc,"校验数据块");last=pc;}
        }
    }
    check.in.close(); // Windows cannot rename an open std::ifstream.
    stage.commit(file);
    progress.phase(100,"打包完成");
    if(opts.maximum)std::cout<<"额外试压 "<<w.spent<<" s · 预算 "<<opts.seconds<<" s\n";
    w.reportGpu();
    std::cout<<"SHPACK1 · "<<files.size()<<" 项 · "<<w.original<<" → "<<w.packed<<" B\n";
    for(auto& s:w.notes)std::cout<<"原样保留 · "<<s<<"\n";
    if(!opts.fast) {
        std::map<string,int> counts;
        for(auto &entry:w.rows)if(entry.image()&&!entry.composite())
            ++counts[tagFor(entry.type)];
        for(auto& [name,n]:counts)std::cout<<name<<" · "<<n<<" 张\n";
    }
    if(opts.fast)std::cout<<"快速打包 · 已跳过普通图片重编码\n";
    else std::cout<<"包内 SHC "<<w.encodedImages<<" 张 · 择优保留 "<<w.smallerPlain<<" 张 · 其他原图 "<<w.kept<<" 张\n";
}
// Rewrite in topological order without extracting a directory or touching
// source paths. Unchanged frames stay compressed, sharing their original
// block mapping. Verify the chosen output with the ordinary decoder.
void optimize(const fs::path& source,const fs::path& dest,Options opts){
    progress.phase(0,"读取原包");
    Archive old(source);
    Stage stage(dest);
    auto file=stage.dir/"bundle";
    Writer w(file,opts);
    vector<u32> remap(old.blocks.size(),UINT32_MAX);
    vector<unsigned> use(old.blocks.size());
    vector<bool> parent(old.rows.size(),false);
    progress.interval(0,53);
    progress.reserve(old.rows.size(),93);
    for(u32 i=0;i<old.rows.size();++i){
        const auto& e=old.rows[i];
        for(auto id:e.ids)++use[id];
        if(e.type==Alias)parent.at(e.link)=true;
        for(auto& layer:e.layers)parent.at(layer.parent)=true;
        if(e.type!=Dir)progress.add(i,double(e.size)*(e.type==Extended?8.:1.));
    }
    size_t improved=0;
    auto retain=[&](Entry& e){
        e.stored=0;
        for(auto& id:e.ids){
            const auto& b=old.blocks[id];
            auto& newId=remap[id];
            if(newId==UINT32_MAX){
                old.in.seekg(b.offset);
                auto bytes=readN(old.in,b.packed);
                require(sha(bytes)==b.hash,"原包数据块损坏："+e.name);
                if(e.type==Plain&&b.size>=256){
                    // Repack ordinary blocks only when we can improve them.
                    auto raw=b.size==b.packed?bytes:inflateBlock(bytes,b.size);
                    auto z=w.compressed(raw,true,true);
                    if(!z.empty()&&z.size()<bytes.size())bytes.swap(z);
                }
                newId=u32(w.blocks.size());
                w.blocks.push_back({w.offset,b.size,u32(bytes.size()),sha(bytes)});
                w.out.write(bytes);w.offset+=bytes.size();e.stored+=bytes.size();
            }
            id=newId;
        }
    };
    for(u32 i=0;i<old.rows.size();++i){
        const auto& orig=old.rows[i];
        Entry e=orig;
        if(e.type!=Dir)progress.step(i,e.name,"检查已有数据",.01);
        bool replaced=false;
        bool independent=!parent[i]&&std::all_of(e.ids.begin(),e.ids.end(),[&](u32 id){return use[id]==1;});
        const bool oversized=orig.stored>orig.size;
        const bool plainImage=orig.type==Plain&&orig.size>=25&&orig.size<=imageCap&&
                              canConvert(e.name)&&shlimit::pixelLimit(orig.size)>0;
        // Only replace independent RGB streams with a byte-exact source
        // recipe. Re-encoding a native .shc would change its original bytes.
        const bool manual=opts.codec!=shmode::Auto;
        if(independent&&!e.recipe.empty()&&e.image()&&!e.composite()&&!oversized&&
           (manual||w.canTry())){
            auto p=old.pixels(i);
            auto data=w.chooseShc(*p,e,e.recipe[0]);
            if(!data.empty()&&data.size()<e.stored){
                e.type=rootKind(data);e.ids.clear();e.stored=0;w.payload(e,data,false);replaced=true;
            }
        }
        // The optional second pass may reuse a healthy independent SHC
        // stream as the baseline; only profitable cross-picture candidates
        // are committed. Existing dependency and alias targets remain safe.
        const bool crossRoot=opts.crossImage&&orig.image()&&!orig.composite()&&!orig.recipe.empty()&&
            shlimit::estimate(u64(orig.w)*orig.h,orig.size)<=shlimit::budgetBytes();
        if(independent&&!replaced&&((orig.type==Extended&&(oversized||!opts.fast))||
            (!opts.fast&&plainImage)||(oversized&&(orig.type==Jpeg||orig.image()))||crossRoot)){
            if(crossRoot)w.fitCaches(shlimit::estimate(u64(orig.w)*orig.h,orig.size),shlimit::budgetBytes());
            Bytes raw;
            if(orig.type==Extended){
                checkMemory(orig.w,orig.h,orig.size);
                raw=readExtended(old.payload(orig),orig);
            }
            else if(orig.type==Plain)raw=old.payload(orig);
            else if(orig.type==Jpeg)raw=readJpg(old.payload(orig),orig);
            else if(!orig.recipe.empty()){
                auto pixels=old.pixels(i);
                raw=orig.recipe[0]=='B'?bmpRestore(*pixels,orig.recipe):restore(*pixels,orig.recipe);
            }
            if(!raw.empty()){
                require(raw.size()==orig.size&&sha(raw)==orig.hash,"原文件字节校验失败："+e.name);
                Entry candidate;
                candidate.name=e.name;candidate.mode=e.mode;candidate.size=e.size;candidate.hash=e.hash;
                const auto start=w.offset;
                const auto count=w.blocks.size();
                if(opts.fast)w.payload(candidate,raw,true);
                else{
                    Input f;f.row=candidate;f.jpeg=raw.size()>3&&raw[0]==255&&raw[1]==216&&raw[2]==255;
                    Loaded a;
                    if(crossRoot){
                        a.file=std::move(raw);a.recipe=orig.recipe;a.p=old.pixels(i);
                        a.preencoded=old.payload(orig);a.encodingPrepared=true;
                        old.cache.trim(0);
                    }else a=loadPic(f,i,false,std::move(raw));
                    if(!a.reason.empty()&&w.notes.size()<8)w.notes.push_back(e.name+" · "+a.reason);
                    w.picture(candidate,a);
                }
                // Roll back an unprofitable trial before anything else can
                // reference it. Previous entries and their IDs never move.
                auto cost=[](const Entry& x)->u64{
                    return x.stored+44*x.ids.size()+(x.image()?48+x.recipe.size():0)+
                        x.layers.size()*(x.type==Tiles?28:20);
                };
                if(cost(candidate)<cost(orig)&&(!crossRoot||candidate.composite())){
                    e=std::move(candidate);replaced=true;
                }else{
                    if(w.offset!=start){
                        w.out.truncate(start);
                        w.offset=start;
                    }
                    w.blocks.resize(count);
                    for(auto it=w.chunks.begin();it!=w.chunks.end();)
                        if(it->second>=count)it=w.chunks.erase(it);else ++it;
                    w.cache.drop(i);
                    if(!w.jpegCache.empty()&&w.jpegCache.back().id==i){
                        w.jpegBytes-=w.jpegCache.back().file.size();w.jpegCache.pop_back();
                    }
                    auto it=w.whole.find(orig.hash);
                    if(it!=w.whole.end()&&it->second==i)w.whole.erase(it);
                }
            }
        }
        if(!replaced)retain(e);
        if(opts.crossImage&&e.image()&&!w.cache.images.count(i)){
            // A retained picture is still a valid parent for later images.
            // Keep shared immutable pixels only within the bounded cache.
            const auto budget=shlimit::budgetBytes();
            const auto reserve=shlimit::estimate(u64(orig.w)*orig.h,orig.size);
            if(orig.image()&&reserve<=budget&&u64(orig.w)*orig.h*3<=cacheCap){
                w.fitCaches(reserve,budget);
                old.cache.trim(0);
                auto image=old.pixels(i);
                old.cache.trim(0);
                w.cache.keep(i,std::move(image));
            }
        }
        if(e.stored<orig.stored)++improved;
        if(e.type!=Dir)progress.step(i,e.name,"完成条目优化",1.);
        w.original+=e.size;w.rows.push_back(std::move(e));
    }
    w.finish();
    // Compare physical file lengths including compressed index and footer.
    // A no-gain run returns an exact copy of the old archive.
    if(w.packed>=old.packed){
        progress.phase(98,"保留原包数据");
        // Keep the same exclusive handle throughout the no-gain rollback.
        w.out.truncate(0);
        old.in.clear();old.in.seekg(0);
        for(u64 pos=0;pos<old.packed;pos+=blockCap)
            w.out.write(readN(old.in,std::min<u64>(old.packed-pos,blockCap)));
        improved=0;
    }
    w.out.finish();
    progress.interval(53,99);
    progress.phase(0,"校验优化结果");
    Archive check(file);
    require(check.packed<=old.packed&&check.rows.size()==old.rows.size()&&check.original==old.original,
        "优化包目录或长度异常");
    for(size_t i=0;i<check.rows.size();++i){
        const auto& a=old.rows[i];const auto& b=check.rows[i];
        require(a.name==b.name&&a.size==b.size&&a.hash==b.hash&&a.mode==b.mode&&
                (a.type==Dir)==(b.type==Dir),"优化前后文件清单不一致");
    }
    check.unpack("","",true);
    check.in.close();
    stage.commit(file);
    progress.interval(0,100);
    progress.phase(100,"优化并校验完成");
    w.reportGpu();
    for(auto& note:w.notes)std::cout<<"保留原件 · "<<note<<"\n";
    std::cout<<"已优化 "<<improved<<" 项 · "<<old.packed<<" → "<<check.packed<<" B · 节省 "
             <<old.packed-check.packed<<" B · 全部文件校验通过\n";
    if(opts.maximum)std::cout<<"额外试压 "<<w.spent<<" s · 预算 "<<opts.seconds<<" s\n";
}

void usage(){
    std::cout<<"Mica Archive 1.7 · .shpack\n"
          "  shpack --formats | --codecs | --limits | --gpu-features\n"
#ifdef _WIN32
          "  shpack --devices   列出 Direct3D 设备。可设置 MICA_GPU=auto|nvidia|amd|intel|cpu|设备编号\n"
#endif
          "  shpack pack [--jobs N] [--codec MODE] [--progress] [--fast|--max [--budget SEC]|--force-shc] [--cpu|--gpu] [--gpu-zstd] [--independent|--no-dict|--dict-only] OUT.shpack PATH...\n"
          "  shpack optimize [--jobs N] IN.shpack OUT.shpack [--cross-image] [--codec MODE] [--fast|--max [--budget SEC]] [--cpu|--gpu] [--progress]\n"
          "  shpack list [--tsv] FILE.shpack\n  shpack info FILE.shpack\n  shpack verify [--jobs N] [--progress] FILE.shpack\n"
          "  shpack unpack [--jobs N] [--progress] FILE.shpack NEWDIR [单个条目或目录]\n"
          "  64 位版本在内存充足时支持 16K。用 --limits 查看实际预算。内存不足时打包保留原文件。\n"
          "  默认智能均衡。--max 极致压图，额外试压预算 1–86400 秒，默认 60 秒。--fast 极致快速。\n"
          "  --codec 可手选编码，详见 --codecs。--fast 不重编码。\n"
          "  智能均衡抽样比较 SPD1、FUS1、DIC1、HUE1、VIV1 和 TUR1，选编解码合计最快的。--max 从双路选优开始。\n"
          "  --jobs N 分配 1–8 个并行归档任务，默认取逻辑处理器数的一半，最少 1、最多 6。计时不含基础编码、校验，单次试压完成后再检查预算。\n"
          "  打包跳过各级 .DS_Store。--force-shc 强制重编码，可能增大。优化保留旧包全部条目并另存。\n"
          "  --independent 先独立并行归档；optimize --cross-image 可另存跨图层和字典优化包，只在整体更小时采用。\n";
}
}
#ifdef _WIN32
int shpack_main(int argc,char** argv){
#else
int main(int argc,char** argv){
#endif
    using namespace shp;
    try{
        if(argc<2||string(argv[1])=="--help"){usage();return 0;}
        string op=argv[1];
#ifdef _WIN32
        if(op=="--devices"&&argc==2){std::cout<<gpuDevices()<<"\n";return 0;}
#endif
        if(op=="--limits"&&argc==2){std::cout<<shlimit::summary()<<"\n";return 0;}
        if(op=="--gpu-features"&&argc==2){
            // The AppKit client asks its bundled CLI which optional paths
            // are built and have a usable device. CPU-only builds return no tokens.
            if(*gpuDevice()){
                for(auto& m:shmode::choices)if(m.gpu())std::cout<<m.command<<" ";
                std::cout<<"delta";
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
                std::cout<<" gpu-zstd";
#endif
            }
            std::cout<<"\n";return 0;
        }
        if(op=="--codecs"&&argc==2){
            std::cout<<"像素编码 · 单图 shc pack 和归档器共用\n";
            for(auto& m:shmode::choices){
                std::cout<<"  "<<m.command<<"  "<<m.label;
                if(m.id!=shmode::Auto)std::cout<<(m.gpu()?" · GPU":" · CPU");
                std::cout<<"\n";
            }
            std::cout<<"  gpu / fastgpu / gpufit 也可写作 metal / fastmetal / metalfit。\n"
                "  新增像素码流需 Archive 1.6。--fast 可生成兼容旧版的普通文件归档。\n"
                "  采用 JXL1 或 WBP1 的包需要 Archive 1.4 或更高版本。\n"
                "归档专用记录 · 解压时按原文件字节恢复\n"
                "  SHC-IMG1  像素码流、可选透明度及原文件修正数据\n"
                "  SHC-RGBA 像素码流及透明 PNG 的 A1 配方\n"
                "  SHC-JPG1 JER1 无损 JPEG 系数流\n"
                "  SHC-JGR1 JPEG 九宫格母图引用\n"
                "  layers / tiles  图层合成或像素块引用\n"
                "普通文件 · store 原样存储，zstd 压缩，alias 重复内容引用\n";
            return 0;
        }
        if(op=="--formats"&&argc==2){
            const auto& names=imageExtensions();
            for(size_t i=0;i<names.size();i++)std::cout<<(i?" ":"")<<names[i];
            std::cout<<"\n";return 0;
        }
        if(op=="--version"&&argc==2){std::cout<<"Mica Archive 1.7\n";return 0;}
        if(op=="pack"||op=="optimize"){
            Options opts;
            bool flags=true,budgetSet=false;
            vector<fs::path> inputs;
            for(int i=2;i<argc;++i){
                string flag=argv[i];
                if(!flags||flag.rfind("--",0)!=0){
                    inputs.emplace_back(fs::u8path(flag));
                    if(op=="pack")flags=false;
                    continue;
                }
                if(flag=="--"){flags=false;continue;}
                if(flag=="--codec"){
                    require(++i<argc,"缺少像素编码");
                    opts.codec=pixelMode(argv[i]);
                    continue;
                }
                if(flag=="--jobs"||flag=="--budget"){
                    require(++i<argc,"缺少数值："+flag);
                    if(flag=="--jobs")jobs=number(argv[i],shjobs::limit);
                    else{opts.seconds=number(argv[i],86400);budgetSet=true;}
                    continue;
                }
                if(flag=="--max"){opts.maximum=true;continue;}
                if(flag=="--fast")opts.fast=true;
                else if(flag=="--force-shc")opts.forceShc=true;
                else if(flag=="--progress")progress.enable();
                else if(flag=="--cpu")opts.gpu=false;
                else if(flag=="--gpu-zstd"){
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
                    opts.gpuZstd=true;
#else
                    fail("此构建未启用 GPU Zstd");
#endif
                }
                else if(flag=="--gpu"){require(*gpuDevice(),"没有可用的 GPU");opts.gpu=true;}
                else if(flag=="--cross-image"){require(op=="optimize","--cross-image 仅用于二次优化");opts.crossImage=true;}
                else if(flag=="--independent")opts.layers=opts.dict=false;
                else if(flag=="--no-dict")opts.dict=false;
                else if(flag=="--dict-only")opts.layers=false;
                else fail("未知选项："+flag);
            }
            require(int(opts.forceShc)+opts.fast+opts.maximum<=1,"仅可选择一种归档模式");
            require(!opts.fast||opts.codec==shmode::Auto,"--fast 不能指定像素编码");
            require(!opts.crossImage||(!opts.fast&&!opts.maximum&&opts.codec==shmode::Auto&&(opts.layers||opts.dict)),
                    "--cross-image 需使用独立的跨图优化档，不与 --fast、--max、--codec 或 --independent 同用");
            require(opts.maximum||!budgetSet,"--budget 需与 --max 同用");
            require(!shmode::get(opts.codec).gpu()||(opts.gpu&&*gpuDevice()),string(shmode::get(opts.codec).command)+" 需要可用的 GPU，不能与 --cpu 同用");
            require(!opts.gpuZstd||(opts.gpu&&*gpuDevice()),"GPU Zstd 需要可用的 GPU");
            if(op=="optimize"){
                require(!opts.forceShc&&inputs.size()==2,"请指定原包和另存的新包，优化不接受强制重编码");
                optimize(inputs[0],inputs[1],opts);return 0;
            }
            require(inputs.size()>=2,"请提供归档文件和源路径");
            auto dest=inputs.front();inputs.erase(inputs.begin());
            pack(dest,inputs,opts);return 0;
        }
        if(op=="unpack"||op=="verify"){
            int i=2;
            while(i<argc&&string(argv[i]).rfind("--",0)==0){
                string flag=argv[i++];
                if(flag=="--progress")progress.enable();
                else if(flag=="--jobs"&&i<argc)jobs=number(argv[i++],shjobs::limit);
                else if(flag=="--")break;
                else fail("未知选项或缺少数值："+flag);
            }
            progress.phase(0,"读取归档目录");
            if(op=="unpack"&&(argc-i==2||argc-i==3)){
                require(*argv[i+1]&&(argc-i==2||*argv[i+2]),"输出目录或条目不能为空");
                Archive(fs::u8path(argv[i])).unpack(fs::u8path(argv[i+1]),argc-i==3?argv[i+2]:"");return 0;
            }
            if(op=="verify"&&argc-i==1){Archive(fs::u8path(argv[i])).unpack("","");return 0;}
        }
        if(argc==3&&(op=="info"||op=="list")){
            Archive(fs::u8path(argv[2])).list(op=="info");return 0;
        }
        if(argc==4&&op=="list"&&string(argv[2])=="--tsv"){
            Archive(fs::u8path(argv[3])).list(false,true);return 0;
        }
        usage();return 2;
    }catch(const std::exception& err){
        progress.finishLine();
        std::cerr<<"Mica Archive · "<<err.what()<<"\n";return 1;
    }
}
