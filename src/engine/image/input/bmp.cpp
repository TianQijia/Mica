// BI_RGB decoding and reversible BMP container recipes.
#include "readers.hpp"
#include <zlib.h>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace shp {
namespace {
using namespace input;
struct Bitmap {
    unsigned width=0,height=0,channels=0;
    size_t total=0,header=0,stride=0,pad=0,bottom=0;
    bool topDown=false;
    size_t row(unsigned y) const {return header+stride*(topDown ? y : height-1-y);}
};
bool bitmapHeader(const B* b,size_t available,Bitmap& m) {
    if(available<54 || b[0]!='B' || b[1]!='M') return false;
    m.total=le(b+2);
    m.header=le(b+10);
    const unsigned dib=le(b+14);
    if((dib!=40 && dib!=52 && dib!=56 && dib!=108 && dib!=124) ||
       m.header<14+dib || m.header>available || m.total>maxBytes ||
       m.header>m.total || b[26]!=1 || b[27] || b[29] || le(b+30)!=0 ||
       (b[28]!=24 && b[28]!=32)) return false;
    m.width=le(b+18);
    unsigned signHeight=le(b+22);
    m.topDown=signHeight>=0x80000000u;
    m.height=m.topDown ? 0u-signHeight : signHeight;
    dimensions(m.width,m.height,m.total);
    m.channels=b[28]/8;
    size_t bytes=m.width*m.channels;
    m.stride=(bytes+3)&~size_t(3);
    m.pad=m.stride-bytes;
    m.bottom=m.header+m.height*m.stride;
    return m.bottom<=m.total && m.header+m.total-m.bottom<=4u*1024*1024 &&
           (le(b+34)==0 || le(b+34)==m.height*m.stride);
}
uint32_t checksum(const Bytes& b) {
    return uint32_t(crc32(0,b.data(),uInt(b.size())));
}
} // namespace

bool input::bitmapPixels(const Bytes& file,Raster& im) {
    Bitmap m;
    if(!bitmapHeader(file.data(),file.size(),m) || file.size()!=m.total) return false;
    im.allocate(m.width,m.height);
    for(unsigned y=0;y<m.height;++y) {
        const auto* q=file.data()+m.row(y);
        auto* rgba=im.rgba.data()+size_t(y)*im.w*4;
        for(unsigned x=0;x<m.width;++x,q+=m.channels,rgba+=4) {
            rgba[0]=q[2];rgba[1]=q[1];rgba[2]=q[0];
            // BI_RGB has an unused high byte. Preserve nonuniform bytes on
            // the fallback path instead of guessing whether it means alpha.
            if(m.channels==4 && q[3]!=0 && q[3]!=255) {
                Bytes().swap(im.rgba);im.w=im.h=0;
                return false;
            }
            rgba[3]=255;
        }
    }
    return true;
}

// 8 bytes of fixed fields, then the original prefix, trailer and optional
// nonzero row padding. Pixel bytes are regenerated exclusively from RGB8.
Bytes bmpRestore(const Picture& image,const Bytes& recipe) {
    try {
        require(recipe.size()>=8 && recipe.size()<=5u*1024*1024 &&
                recipe[0]=='B' && recipe[1]==1 && recipe[2]<=1 &&
                (recipe[3]==0 || recipe[3]==255));
        Bitmap m;
        require(bitmapHeader(recipe.data()+8,recipe.size()-8,m));
        require(image.w==m.width && image.h==m.height &&
                image.rgb.size()==size_t(image.w)*image.h*3);
        const size_t extras=8+m.header+(m.total-m.bottom);
        require((m.channels==4 || recipe[3]==0) && (!recipe[2] || m.pad) &&
                recipe.size()==extras+(recipe[2]?m.pad*m.height:0));
        Bytes file(m.total);
        std::memcpy(file.data(),recipe.data()+8,m.header);
        std::memcpy(file.data()+m.bottom,recipe.data()+8+m.header,m.total-m.bottom);
        for(unsigned y=0;y<m.height;++y) {
            auto* q=file.data()+m.row(y);
            auto* rgb=image.rgb.data()+size_t(y)*m.width*3;
            for(unsigned x=0;x<m.width;++x,q+=m.channels,rgb+=3) {
                q[0]=rgb[2];q[1]=rgb[1];q[2]=rgb[0];
                if(m.channels==4) q[3]=recipe[3];
            }
            if(recipe[2]) std::memcpy(q,recipe.data()+extras+y*m.pad,m.pad);
        }
        require(le(recipe.data()+4)==checksum(file));
        return file;
    } catch(...) {throw std::runtime_error("BMP 配方或还原字节校验失败");}
}
bool bmpRecipe(const Bytes& file,Picture& image,Bytes& recipe) {
    if(&file==&image.rgb || &file==&recipe || &image.rgb==&recipe) return false;
    image={};
    recipe.clear();
    try {
        Bitmap m;
        if(!bitmapHeader(file.data(),file.size(),m) || file.size()!=m.total) return false;
        const B spare=m.channels==4 ? file[m.header+3] : 0;
        if(spare!=0 && spare!=255) return false;
        Picture candidate{m.width,m.height,Bytes(size_t(m.width)*m.height*3)};
        Bytes pads;
        pads.reserve(m.pad*m.height);
        for(unsigned y=0;y<m.height;++y) {
            const B* q=file.data()+m.row(y);
            B* rgb=candidate.rgb.data()+size_t(y)*m.width*3;
            for(unsigned x=0;x<m.width;++x,q+=m.channels,rgb+=3) {
                rgb[0]=q[2];rgb[1]=q[1];rgb[2]=q[0];
                if(m.channels==4 && q[3]!=spare) return false;
            }
            if(m.pad) pads.insert(pads.end(),q,q+m.pad);
        }
        bool keep=std::any_of(pads.begin(),pads.end(),[](B v){return v!=0;});
        Bytes r{'B',1,uint8_t(keep),spare};
        uint32_t sum=checksum(file);
        for(int i=0;i<4;++i) r.push_back(uint8_t(sum>>(8*i)));
        r.insert(r.end(),file.begin(),file.begin()+m.header);
        r.insert(r.end(),file.begin()+m.bottom,file.end());
        if(keep) r.insert(r.end(),pads.begin(),pads.end());
        if(bmpRestore(candidate,r)!=file) return false;
        image=std::move(candidate);
        recipe=std::move(r);
        return true;
    } catch(...) {return false;}
}
} // namespace shp
