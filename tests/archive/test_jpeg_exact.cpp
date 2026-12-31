// The JPEG encoder is used only to generate fixtures for this test.
#include "../../src/engine/archive/formats/jpeg_exact.hpp"
#include <cstdio>
#include <cstdlib>
#include <jpeglib.h>
#include <zlib.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
using namespace shp;

namespace {
void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}

Bytes fixture(unsigned w, unsigned h, int channels, int hs, int vs, int quality,
              unsigned restart, bool optimize, bool progressive=false,
              unsigned left=0, unsigned top=0) {
    jpeg_compress_struct j{};
    jpeg_error_mgr errors{};
    j.err=jpeg_std_error(&errors);
    jpeg_create_compress(&j);
    unsigned char* dst=nullptr;
    unsigned long len=0;
    jpeg_mem_dest(&j,&dst,&len);
    j.image_width=w;
    j.image_height=h;
    j.input_components=channels;
    j.in_color_space=channels==1?JCS_GRAYSCALE:channels==3?JCS_RGB:JCS_CMYK;
    jpeg_set_defaults(&j);
    jpeg_set_quality(&j,quality,TRUE);
    j.comp_info[0].h_samp_factor=hs;
    j.comp_info[0].v_samp_factor=vs;
    j.restart_interval=restart;
    j.optimize_coding=optimize;
    if (progressive) jpeg_simple_progression(&j);
    jpeg_start_compress(&j,TRUE);
    const unsigned char exif[]={'E','x','i','f',0,0,0xff,0xda,0xff,0xd9,0,23};
    jpeg_write_marker(&j,JPEG_APP0+1,exif,sizeof exif);
    jpeg_write_marker(&j,JPEG_COM,exif,sizeof exif);
    Bytes line(w*channels);
    for (unsigned y=0;y<h;++y) {
        for (unsigned i=0;i<line.size();++i) {
            unsigned x=i+left*unsigned(channels), v=y+top;
            line[i]=uint8_t((x*v+17*v+29*x+(x>>3))^(x%11));
        }
        auto p=line.data();
        jpeg_write_scanlines(&j,&p,1);
    }
    jpeg_finish_compress(&j);
    Bytes result(dst,dst+len);
    std::free(dst);
    jpeg_destroy_compress(&j);
    return result;
}

// Encode the complete raster and nine independent tiles from the same
// procedural RGB samples. Their Huffman tables and restart grids differ.
void grid(unsigned w,unsigned h,int hs,int vs,int q,bool opt,bool aligned) {
    auto full=fixture(3*w,3*h,3,hs,vs,q,opt?11:0,opt);
    Bytes files[9],recipe;
    std::vector<const Bytes*> refs;
    for (unsigned i=0;i<9;++i) {
        auto piece=fixture(w,h,3,hs,vs,q,i%3?7:0,!opt,false,w*(i%3),h*(i/3));
        Bytes packed;
        check(packJpeg(piece,packed,true),"JPEG tile packing");
        files[i]=unpackJpeg(packed,piece.size());
        refs.push_back(&files[i]);
    }
    check(jpegGridRecipe(full,refs,recipe)==aligned,"JPEG grid eligibility");
    if (!aligned) return;
    check(recipe.size()<full.size(),"Grid recipe size");
    check(jpegGridRestore(recipe,refs,full.size())==full,"JPEG grid replay");
    auto reject=[&](size_t n) {
        try { (void)jpegGridRestore(recipe,refs,n); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error("Bad grid accepted");
    };
    reject(full.size()+1);
    recipe.back()^=1;
    reject(full.size());
    recipe.back()^=1;
    std::swap(refs[0],refs[1]);
    reject(full.size());
    std::swap(refs[0],refs[1]);
    files[0]=fixture(w,h,3,hs,vs,50,0,true);
    reject(full.size());
    check(!jpegGridRecipe(full,refs,recipe),"Quantization tables must agree");
    refs[0]=nullptr;
    check(!jpegGridRecipe(full,refs,recipe),"Missing JPEG tile");
    refs.pop_back();
    check(!jpegGridRecipe(full,refs,recipe),"Incomplete JPEG grid");
}

void invalid(const Bytes& packed,size_t n) {
    try { (void)unpackJpeg(packed,n); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Malformed encoding not rejected");
}

Bytes test(const Bytes& data) {
    Bytes packed,chosen;
    check(packJpeg(data,packed,true),"Forced baseline was not supported");
    check(unpackJpeg(packed,data.size())==data,"Original bytes differ");
    check(packJpeg(data,chosen)==(packed.size()<data.size()),"Default size selection");
    check(chosen.empty() || packed==chosen,"Nondeterministic output");
    invalid(packed,data.size()+1);
    invalid(packed,data.size()-1);
    auto bad=packed;
    bad.back()^=1;
    invalid(bad,data.size());
    bad.pop_back();
    auto sum=crc32(0,bad.data()+8,uInt(bad.size()-8));
    for (int i=0;i<4;++i) bad[4+i]=uint8_t(sum>>(8*i));
    invalid(bad,data.size());
    return packed;
}
}

int main(int argc,char** argv) {
    size_t n=0,smaller=0;
    struct Sample { int channels,x,y; };
    for (Sample s:{Sample{1,1,1},{3,1,1},{3,2,1},{3,2,2},{3,1,2},{3,4,1},{4,1,1}})
        for (unsigned width:{1u,17u,153u})
            for (int q:{1,75,100})
                for (bool opt:{false,true}) {
                    auto f=fixture(width,width+4,s.channels,s.x,s.y,q,opt?1:7,opt);
                    uint32_t w=0,h=0;
                    check(jpegDimensions(f,w,h) && w==width && h==width+4,"SOF0 dimensions");
                    auto packed=test(f);
                    smaller+=packed.size()<f.size(); ++n;
                }
    std::cout<<n<<" exact JPEG round trips, "<<smaller<<" selected by default\n";
    for (bool opt:{false,true}) for (int q:{70,95})
        for (int x:{1,2}) for (int y:{1,2}) grid(128,112,x,y,q,opt,true);
    grid(127,112,2,2,90,false,false);
    grid(128,111,1,1,90,false,false);
    std::cout<<"16 JPEG grids replayed, 2 unaligned grids rejected\n";
    auto jpeg=fixture(32,33,3,2,2,87,0,false);
    Bytes out;
    auto progressive=fixture(32,33,3,2,2,87,0,false,true);
    // Scheduling only needs the SOF. Progressive scans still take the
    // ordinary archive path when exact coefficient replay is unavailable.
    auto area=[](const Bytes& file){
        std::istringstream stream(std::string(file.begin(),file.end()));
        return jpegFrameArea(stream,file.size());
    };
    check(area(jpeg)==32*33 && area(progressive)==32*33,"JPEG scheduling dimensions");
    check(!area({0xff,0xd8,0xff,0xe1,0xff,0xff}),"Truncated JPEG segment");
    check(!packJpeg(progressive,out,true),"Progressive JPEG should fall back");
    uint32_t w=1,h=2;
    check(!jpegDimensions(progressive,w,h) && !w && !h,"SOF2 rejected");
    check(!jpegDimensions(Bytes{},w,h),"Empty input");
    const Bytes tag{0xff,0xc0};
    auto marker=std::search(jpeg.begin(),jpeg.end(),tag.begin(),tag.end());
    check(marker!=jpeg.end(),"Fixture SOF0 missing");
    Bytes frame(jpeg.begin(),marker+4+3*3+6);
    check(jpegDimensions(frame,w,h) && w==32 && h==33,"Header without scan");
    const auto pos=marker-jpeg.begin();
    frame[pos+5]=frame[pos+7]=0x80;
    frame[pos+6]=frame[pos+8]=0;
    check(!jpegDimensions(frame,w,h),"Excessive pixel count");
    check(!area(frame),"Excessive scheduling dimensions");
    frame[pos+5]=frame[pos+6]=0;
    check(!jpegDimensions(frame,w,h),"Zero height");
    check(!area(frame),"Unknown scheduling dimensions");
    for (size_t i=0;i<jpeg.size();i+=7) {
        Bytes truncated(jpeg.begin(),jpeg.begin()+i);
        check(!packJpeg(truncated,out,true),"Truncation should fall back");
    }
    for (size_t i=0;i<jpeg.size();i+=5) {
        Bytes changed=jpeg;
        changed[i]^=0xa5;
        if (packJpeg(changed,out,true))
            check(unpackJpeg(out,changed.size())==changed,"Input replay error");
    }
    for (int i=1;i<argc;++i) {
        std::ifstream f(argv[i],std::ios::binary);
        check(bool(f),"Can't read input");
        Bytes input((std::istreambuf_iterator<char>(f)),{});
        auto start=std::chrono::steady_clock::now();
        check(packJpeg(input,out,true),"Unsupported test image");
        auto middle=std::chrono::steady_clock::now();
        auto original=unpackJpeg(out,input.size());
        auto end=std::chrono::steady_clock::now();
        check(input==original,"Input file mismatch");
        using Ms=std::chrono::duration<double,std::milli>;
        std::cout<<argv[i]<<": "<<input.size()<<" -> "<<out.size()
                 <<", pack + check "<<Ms(middle-start).count()<<" ms, replay "
                 <<Ms(end-middle).count()<<" ms\n";
    }
}
