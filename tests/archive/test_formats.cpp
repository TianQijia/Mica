// Exercise byte-preserving recipes in memory. No temporary images on disk.
#include "../../src/engine/archive/formats/formats.hpp"
#include "../../src/engine/common/codec_progress.hpp"
#include <algorithm>
#include <png.h>
#include <webp/encode.h>
#include <chrono>
#include <future>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace shp;
constexpr int w=203, h=139;
#define need(ok) do { if (!(ok)) throw std::runtime_error("test failed: " #ok); } while (0)

Bytes png(const Bytes& pixels, unsigned format, bool fast) {
    png_image im{};
    im.version=PNG_IMAGE_VERSION;
    im.width=w;
    im.height=h;
    im.format=format;
    if (fast) im.flags=PNG_IMAGE_FLAG_FAST;
    size_t length=PNG_IMAGE_PNG_SIZE_MAX(im);
    Bytes out(length);
    need(png_image_write_to_memory(&im,out.data(),&length,0,pixels.data(),0,nullptr));
    out.resize(length);
    return out;
}

Bytes webp(const Bytes& rgba, bool lossless) {
    uint8_t* buffer=nullptr;
    size_t n=lossless ? WebPEncodeLosslessRGBA(rgba.data(),w,h,4*w,&buffer)
                      : WebPEncodeRGBA(rgba.data(),w,h,4*w,85,&buffer);
    need(n>0 && buffer);
    Bytes out(buffer,buffer+n);
    WebPFree(buffer);
    return out;
}

void reject(const Picture& picture, const Bytes& recipe) {
    try { restore(picture,recipe); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("invalid recipe accepted");
}

void synthetic() {
    // Two near-matches can both run to the last block. The start of the
    // later attempt must not be hidden by the first one's high-water mark.
    {
        std::vector<double> seen;
        CodecProgress file([&](const char*,double value){seen.push_back(value);});
        for(unsigned index:{1u,6u}){
            CodecProgress attempt("PNG",index,8,.18,.75);
            reportCodecProgress("PNG",.97);
        }
        need(seen.size()==4 && std::is_sorted(seen.begin(),seen.end()) && seen[2]>seen[1]);
    }
    need(!currentCodecProgress);
    Bytes rgb, rgba;
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        for (int c : {x*y/37, x+y*5, (x^y)*13}) {
            rgb.push_back(uint8_t(c));
            rgba.push_back(uint8_t(c));
        }
        rgba.push_back(255);
    }
    const Bytes tests[]={png(rgb,PNG_FORMAT_RGB,true),png(rgb,PNG_FORMAT_RGB,false),
                         png(rgba,PNG_FORMAT_RGBA,false),webp(rgba,true)};
    auto checkDecoded=[&](const Bytes& file){
        Picture p;
        Bytes recipe,samples=rgba;
        const auto deadline=std::chrono::steady_clock::time_point::max();
        need(identify(file,p,recipe,deadline,&samples));
        need(samples.empty() && p.rgb==rgb && restore(p,recipe)==file);
        // A wrong pixel, including RGB beneath zero alpha, must fail the
        // row-by-row inverse-filter proof before a recipe can be used.
        samples=rgba;
        samples[0]^=1;
        need(!identify(file,p,recipe,deadline,&samples));
        need(p.rgb.empty() && recipe.empty());
    };
    for(int i=0;i<3;++i)checkDecoded(tests[i]);
    auto task=[&](size_t i){
        Picture p;
        Bytes r;
        if (!identify(tests[i],p,r)) throw std::runtime_error("unmatched fixture " + std::to_string(i));
        need(p.w==w && p.h==h && p.rgb==rgb);
        need(r.size()>=11 && r[0]==(i==3?'W':'P') && r[1]==1);
        need(restore(p,r)==tests[i]);
        // The dispatcher must reject a valid payload under a different
        // recipe type, an unknown type or an unknown version.
        Bytes bad=r;
        bad[0]=i==3?'P':'W';
        reject(p,bad);
        bad[0]='?';
        reject(p,bad);
        bad=r;
        bad[1]=2;
        reject(p,bad);
        bad=r;
        bad[2]=255;
        reject(p,bad);
        bad=r;
        bad.pop_back();
        reject(p,bad);
        bad=r;
        bad[7]^=1;
        reject(p,bad);
        p.rgb.pop_back();
        reject(p,r);
        // Both readers must discard a stale result on a signature miss.
        auto wrongSignature=tests[i];
        wrongSignature[0]^=1;
        need(!identify(wrongSignature,p,r));
        need(p.w==0 && p.h==0 && p.rgb.empty() && r.empty());
    };
    std::vector<std::future<void>> jobs;
    for (int i=0; i<8; ++i) jobs.emplace_back(std::async(std::launch::async,task,i%4));
    for (auto& job : jobs) job.get();
    Bytes lossy=webp(rgba,false);
    // Transparent pixels have deliberately nonzero, nonuniform RGB.
    for(size_t i=0;i<rgba.size()/4;++i)
        rgba[4*i+3]=uint8_t((i%4)*85);
    for(bool fast:{false,true}) {
        const auto file=png(rgba,PNG_FORMAT_RGBA,fast);
        checkDecoded(file);
        Picture p;
        Bytes r;
        need(identify(file,p,r) && !r.empty() && r[0]=='A');
        need(p.w==w && p.h==h && p.rgb==rgb);
        need(restore(p,r)==file);
        std::cout << "RGBA8 PNG " << file.size() << " B, alpha recipe " << r.size() << " B\n";
        auto bad=r;
        bad[0]='P';
        reject(p,bad);
        auto count=unsigned(r[14]) | (unsigned(r[15])<<8) | (unsigned(r[16])<<16) | (unsigned(r[17])<<24);
        const size_t alphaLen=22+4*count+h;
        need(alphaLen+4<r.size());
        bad=r;
        bad[alphaLen+4]^=1;
        reject(p,bad);
        bad=r;
        bad[alphaLen+3]=255;
        reject(p,bad);
    }
    Bytes damaged=tests[0];
    damaged.back()^=1;
    for (const auto& b : {webp(rgba,true),lossy,damaged,Bytes{}}) {
        Picture p;
        Bytes r;
        need(!identify(b,p,r) && p.rgb.empty() && r.empty());
    }
    std::cout << "Concurrent RGB/opaque RGBA, fallback, damaged recipes OK" << std::endl;
}

int main(int argc,char** argv) {
    synthetic();
    for (int i=1; i<argc; ++i) {
        std::ifstream in(argv[i],std::ios::binary|std::ios::ate);
        need(in && in.tellg()>0);
        Bytes b(size_t(in.tellg())), r;
        in.seekg(0).read(reinterpret_cast<char*>(b.data()),b.size());
        need(bool(in));
        Picture p;
        using namespace std::chrono;
        auto t=steady_clock::now();
        need(identify(b,p,r)); // includes restore and byte-by-byte comparison
        std::cout<<argv[i]<<": "<<p.w<<"×"<<p.h<<" "<<b.size()<<" B, recipe "<<r.size()
                 <<" B, "<<duration_cast<milliseconds>(steady_clock::now()-t).count()<<" ms"<<std::endl;
    }
}
