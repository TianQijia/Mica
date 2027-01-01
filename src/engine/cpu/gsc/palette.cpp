#include "image_ans.hpp"

namespace mica::gsc::cpu {
namespace {
namespace pal = gsc_pal_ans;
using Frequencies=std::array<U,pal::contexts*pal::bins>;
using Codes=std::array<U,pal::bins>;
using Ranges=std::array<ans::Model<pal::bins>,pal::contexts>;
using Table=std::array<ans::Entry,ans::scale>;

// Palette order is lexicographic G, R, B, A. Hidden colour under zero
// alpha stays part of the key. RGB has an implicit opaque alpha byte.
U rankColor(const Byte* p,U c) {
    return U(p[1])<<24|U(p[0])<<16|U(p[2])<<8|(c==4?p[3]:255u);
}
struct Dictionary {
    U keys[512]{};
    uint16_t ids[512]{};
    U slot(U key) const {
        U i=(key*2654435761u)>>23;
        while (ids[i] && keys[i]!=key) i=(i+1)&511;
        return i;
    }
};

Ranges model(const Codes& codes,U k) {
    Ranges ranges{};
    for (U c=0;c<pal::contexts;++c) {
        U weights[256], sum=0, highest=0;
        for (U i=0;i<k;++i) {
            const U code=(codes[i]>>(4*c))&15;
            highest=std::max(highest,code);
            weights[i]=code?1u<<(code-1):0u;
            sum+=weights[i];
        }
        require(highest==15 || (!highest && c));
        if (!sum) continue;
        U total=0;
        for (U i=0;i<k;++i) {
            U mass=weights[i], bias=sum/pal::scale;
            weights[i]=(U(mass!=0)<<23)+(mass>bias?mass-bias:0);
            total+=weights[i];
        }
        U prefix=0,prev=0;
        for (U i=0;i<k;++i) {
            prefix+=weights[i];
            U end=pal::cumulative(prefix,total);
            ranges[c][i]={uint16_t(prev),uint16_t(end-prev)};
            prev=end;
        }
        require(prev==pal::scale);
    }
    return ranges;
}

Bytes writeRegion(const pal::Region& r,const Byte* index,U stride,U k,const Ranges& pdf) {
    ans::Encoder stream(ans::paletteLower);
    const U size=r.w*r.h;
    const Byte* p=index+r.y*stride+r.x;
    bool same=true;
    for (U i=0;i<r.h && same;++i) {
        auto row=p+i*stride;
        same=std::all_of(row,row+r.w,[=](Byte v){return v==p[0];});
    }
    if (same) return {1,p[0]};
    for (U t=r.w+r.h-1;t--;) {
        U first=t<r.w?0:t+1-r.w, end=std::min(t+1,r.h);
        for (U y=end;y-->first;) {
            U x=t-y;
            U key=pal::symbol(p+y*stride+x,x,y,stride,k);
            stream.push(y,pdf[key/256][key%256],0,0,ans::paletteLower);
        }
        if (4*r.h+stream.words.size()*2>=size) {
            Bytes raw{0};
            for (U y=0;y<r.h;++y) raw.insert(raw.end(),p+y*stride,p+y*stride+r.w);
            return raw;
        }
    }
    return stream.finish(r.h,true);
}

void readRegion(Input in,const pal::Region& r,Byte* dst,U stride,U k,
                const std::array<std::vector<ans::Entry>,8>& lookup) {
    const U tag=in.byte(), n=r.w*r.h;
    auto q=dst+r.y*stride+r.x;
    if (!tag) {
        require(in.size==n);
        for (U y=0;y<r.h;++y) std::memcpy(q+y*stride,in.take(r.w),r.w);
    } else if (tag==1) {
        require(in.size==1 && in.p[0]<k);
        for (U y=0;y<r.h;++y) std::memset(q+y*stride,in.p[0],r.w);
    } else {
        require(tag==2 && in.size<n);
        ans::Decoder stream(in,r.h,false,ans::paletteLower);
        for (U t=0;t<r.w+r.h-1;++t) {
            const U first=t<r.w?0:t+1-r.w,end=std::min(t+1,r.h);
            for (U y=first;y<end;++y) {
                const U x=t-y,at=y*stride+x;
                const U l=x?q[at-1]:0, u=y?q[at-stride]:0, ul=x&&y?q[at-stride-1]:0;
                const auto& table=lookup[pal::above(l,u,ul)];
                require(!table.empty());
                U val=stream.pop<true>(y,table.data());
                q[at]=Byte(pal::restore(val,pal::predict(l,u,ul),k));
            }
        }
        stream.finish();
    }
}
} // namespace

bool palette(Packet& packet,const Byte* src,unsigned workers) {
    auto& f=packet.header;
    const U count=f.width*f.height,c=f.channels;
    Dictionary dict;
    U keys[256],k=0;
    for (U i=0;i<count;++i) {
        const U key=rankColor(src+i*c,c), at=dict.slot(key);
        if (dict.ids[at]) continue;
        if (k==256) return false;
        keys[k++]=key;
        dict.keys[at]=key;
        dict.ids[at]=uint16_t(k);
    }
    f.aux=4*k;
    const U bits=f.bits(), n=U((Wide(bits)*count+7)/8);
    if (n+f.aux>=f.size) return false;
    f.mode=Frame::palette;
    std::sort(keys,keys+k);
    for (U i=0;i<k;++i) {
        const U key=keys[i];
        dict.ids[dict.slot(key)]=uint16_t(i+1);
        packet.aux.insert(packet.aux.end(),{Byte(key>>16),Byte(key>>24),Byte(key>>8),Byte(key)});
    }
    if (k==1) return true;
    Bytes indices(count);
    for (U i=0;i<count;++i) indices[i]=Byte(dict.ids[dict.slot(rankColor(src+i*c,c))]-1);
    if (count<=1024) {
        Bytes packed(n);
        for (U i=0;i<count;++i) packed[i*bits/8]|=Byte(indices[i]<<(i*bits%8));
        encodeBlocks(packet,packed.data(),n,false,workers);
        return true;
    }
    f.mode=Frame::indexed;
    Frequencies hist{};
    for (U y=0;y<f.height;++y)
        for (U x=0;x<f.width;++x)
            ++hist[pal::symbol(indices.data()+y*f.width+x,x%pal::side,y%pal::rows,f.width,k)];
    Codes codes{};
    for (U j=0;j<pal::contexts;++j) {
        const auto* p=hist.data()+j*256;
        const auto maximum=*std::max_element(p,p+k);
        for (U i=0;i<k;++i) codes[i]|=pal::quantize(maximum,p[i])<<(4*j);
    }
    for (U i=0;i<k;++i) dword(packet.aux,codes[i]);
    const auto pdf=model(codes,k);
    packet.blocks.resize(wire::regions(f.width,f.height,f.mode));
    parallel(packet.blocks.size(),workers,[&](size_t b) {
        packet.blocks[b]=writeRegion(pal::Region(U(b),f.width,f.height),indices.data(),f.width,k,pdf);
    });
    return true;
}

void unpalette(const Reader& reader,Byte* dst,unsigned workers) {
    const auto& f=reader.header;
    const bool indexed=f.mode==Frame::indexed;
    const U k=f.aux/(indexed?8:4), count=f.width*f.height;
    require(k && k<=count && k<=256);
    const Byte* colors=reader.aux.p;
    U last=0;
    for (U i=0;i<k;++i) {
        const auto* p=colors+4*i;
        U key=rankColor(p,4);
        require((!i || key>last) && (f.channels==4 || p[3]==255));
        last=key;
    }
    Bytes indices(f.symbols());
    if (indexed) {
        Codes codes{};
        for (U i=0;i<k;++i) codes[i]=read32(colors+4*(k+i));
        const auto pdf=model(codes,k);
        std::array<std::vector<ans::Entry>,8> lookup;
        for (U m=0;m<8;++m) {
            for (U i=0;i<k;++i) if (pdf[m][i].freq) {
                if (lookup[m].empty()) lookup[m].resize(ans::scale);
                ans::expand(lookup[m].data(),pdf[m][i],i);
            }
        }
        parallel(f.blocks,workers,[&](size_t b) {
            readRegion(reader.block(U(b)),pal::Region(U(b),f.width,f.height),indices.data(),f.width,k,lookup);
        });
    } else {
        decodeBlocks(reader,indices.data(),f.symbols(),workers);
        U used=(count*f.bits())%8;
        if (used) require(!(indices.back()>>used));
    }
    const U bits=indexed?8:f.bits(), mask=(1u<<bits)-1;
    for (U i=0;i<count;++i) {
        const U index=bits?(indices[i*bits/8]>>(i*bits%8))&mask:0;
        require(index<k);
        std::memcpy(dst+i*f.channels,colors+4*index,f.channels);
    }
}
} // namespace mica::gsc::cpu
