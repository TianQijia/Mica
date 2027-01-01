#include "internal.hpp"

// GSC1 mode 0 and the identical entropy pages used by the tiled and
// bit-packed image transforms. A page has four independently coded slices.
namespace mica::gsc::cpu {
namespace {
constexpr U chunk=gsc_bytes::chunk, slice=gsc_bytes::slice;
constexpr U scale=gsc_ans::scale, lower=gsc_ans::lower;
struct Range { U base,freq; };
using Pdf=std::array<Range,256>;
struct Entry { U symbol,base,freq; };
using Table=std::array<Entry,scale>;

bool constant(const Byte* p,U n) {
    return n && std::memcmp(p,p+1,n-1)==0;
}

Bytes ansSlice(const Byte* p,U n,const Pdf& pdf) {
    if (!n) return {};
    if (constant(p,n)) return {p[0]};
    if (n<=128) return {p,p+n};
    std::array<U,32> states;
    states.fill(lower);
    // Each state consumes every 32nd symbol. Walk all symbols backwards,
    // so refill words already have the required order in the final slice.
    Bytes result(n);
    U cursor=n;
    for (U i=n;i--;) {
        auto& x=states[i%32];
        auto r=pdf[p[i]];
        if (x>=r.freq*(0x80000000u/scale)) {
            if (cursor<=130) return {p,p+n};
            cursor-=2;
            put16(result.data()+cursor,x);
            x>>=16;
        }
        x=(x/r.freq)*scale+x%r.freq+r.base;
    }
    cursor-=128;
    for (U i=0;i<32;++i) put32(result.data()+cursor+i*4,states[i]);
    result.erase(result.begin(),result.begin()+cursor);
    return result;
}

Bytes entropyPage(const Byte* p,U n) {
    if (constant(p,n)) return {1,p[0]};
    if (n>=gsc_ans::fixedBytes+4) {
        std::array<U,256> weights{};
        for (U i=0;i<n;++i) ++weights[p[i]];
        U total=0;
        for (U& f:weights) {
            f=gsc_ans::weight(f,n/scale);
            total+=f;
        }
        Pdf pdf{};
        Bytes out(gsc_ans::fixedBytes);
        out[0]=2;
        U prefix=0,prev=0;
        for (U i=0;i<256;++i) if (weights[i]) {
            prefix+=weights[i];
            U end=gsc_ans::cumulative(prefix,total);
            out[9+i/8]|=Byte(1u<<(i%8));
            word(out,end-prev);
            pdf[i]={prev,end-prev};
            prev=end;
        }
        for (U i=0;i<4 && out.size()<=n;++i) {
            U at=std::min(n,i*slice);
            auto part=ansSlice(p+at,std::min(slice,n-at),pdf);
            put16(out.data()+1+2*i,U(part.size()));
            out.insert(out.end(),part.begin(),part.end());
        }
        if (out.size()<=n) return out;
    }
    Bytes out{0};
    out.insert(out.end(),p,p+n);
    return out;
}

void decodeAns(Input in,Byte* out,U n,const Table& table) {
    require(in.size>=128 && !(in.size&1) && in.size<n);
    std::array<U,32> x;
    for (auto& s:x) { s=in.u32();require(s>=lower && s<0x80000000u); }
    for (U i=0;i<n;++i) {
        auto& s=x[i%32];
        U slot=s%scale;
        const auto& r=table[slot];
        out[i]=Byte(r.symbol);
        s=(s/scale)*r.freq+slot-r.base;
        if (s<lower) s=(s<<16)|in.u16();
    }
    require(!in.size);
    for (auto s:x) require(s==lower);
}

Bytes lzSlice(const Byte* p,U n) {
    if (!n) return {};
    if (constant(p,n)) return {p[0]};
    if (n<14) return {p,p+n};
    std::array<uint16_t,gsc_lz::bins> dict{};
    std::array<U,32> matches;
    std::array<U,slice/32> flags{};
    Bytes body;
    body.reserve(n);
    std::vector<uint16_t> extensions;
    U pos=0,tokens=0;
    while (pos<n) {
        // Dictionary insertion also includes positions skipped by a match
        // inside the current 32-byte group, as in the canonical writer.
        const U start=pos, stop=std::min(pos+32,n);
        for (U i=pos;i<stop;++i) {
            U old=0;
            if (i+4<=n) {
                const U key=read32(p+i);
                auto& cell=dict[(key*2654435761u)>>21];
                old=cell;
                cell=uint16_t(i+1);
                if (old && read32(p+old-1)!=key) old=0;
            }
            matches[i-start]=old;
        }
        while (pos<stop) {
            U q=matches[pos-start];
            if (q) {
                --q;
                U len=4;
                while (pos+len<n && p[q+len]==p[pos+len]) ++len;
                flags[tokens/32]|=1u<<(tokens%32);
                word(body,(pos-q)|(std::min(15u,len-4)<<12));
                if (len>=19) extensions.push_back(uint16_t(len-19));
                pos+=len;
            } else body.push_back(p[pos++]);
            ++tokens;
        }
        if (4+4*((tokens+31)/32)+body.size()+2*extensions.size()>=n) return {p,p+n};
    }
    Bytes wire;
    word(wire,tokens);word(wire,U(body.size()));
    for (U i=0;i<(tokens+31)/32;++i) dword(wire,flags[i]);
    wire.insert(wire.end(),body.begin(),body.end());
    for (size_t i=extensions.size();i--;) word(wire,extensions[i]);
    return wire;
}

void decodeLz(Input in,Byte* out,U n) {
    require(in.size>=9 && in.size<n);
    U tokens=in.u16(), length=in.u16();
    require(tokens && tokens<=n && length>=tokens && length<=tokens*2);
    const Byte* flags=in.take(4*((tokens+31)/32));
    if (tokens%32) require(!(read32(flags+(tokens/32)*4)>>(tokens%32)));
    Input body{in.take(length),length};
    U pos=0;
    for (U i=0;i<tokens;++i) {
        if (flags[i/8]&(1u<<(i%8))) {
            U code=body.u16(), dist=code&4095, len=(code>>12)+4;
            if (len==19) {
                require(in.size>=2);
                in.size-=2;
                len+=read16(in.p+in.size);
            }
            require(dist && dist<=pos && len<=n-pos);
            for (U j=0;j<len;++j) { out[pos]=out[pos-dist];++pos; }
        } else {
            require(pos<n);
            out[pos++]=Byte(body.byte());
        }
    }
    require(!in.size && !body.size && pos==n);
}

unsigned bitWidth(Wide x) {
    return x>>32 ? 64-gsc_math::leadingZeros(U(x>>32)) : 32-gsc_math::leadingZeros(U(x));
}
void trialNumeric(const Byte* p,U n,U width,Bytes& best) {
    using namespace gsc_lz;
    const U count=n/width, per=slice/width;
    if (count<2 || numericSize(n,width,0)>=best.size()) return;
    const Wide step=getInt(p+width,width)-getInt(p,width);
    Wide ordinary=0,linear=0;
    for (U i=1;i<count;++i) if (i%per) {
        const Wide delta=getInt(p+i*width,width)-getInt(p+(i-1)*width,width);
        ordinary|=zigzag(delta,width);
        linear|=zigzag(delta-step,width);
        if (numericSize(n,width,bitWidth(std::min(ordinary,linear)))>=best.size()) return;
    }
    const U bits=bitWidth(std::min(ordinary,linear));
    const Wide slope=bitWidth(linear)<bitWidth(ordinary)?step:0;
    best.assign(numericSize(n,width,bits),0);
    best[0]=5; best[1]=Byte(width); best[2]=Byte(bits);
    putInt(best.data()+3,slope,width);
    for (U i=0;i<count;i+=per)
        std::memcpy(best.data()+3+(1+i/per)*width,p+i*width,width);
    auto* planes=best.data()+numericHead(n,width);
    for (U i=0;i<count;++i) if (i%per) {
        const Wide code=zigzag(getInt(p+i*width,width)-getInt(p+(i-1)*width,width)-slope,width);
        for (U b=0;b<bits;++b) if ((code>>b)&1)
            planes[4*((i/32)*bits+b)+(i%32)/8]|=Byte(1u<<(i%8));
    }
    std::memcpy(best.data()+best.size()-n%width,p+count*width,n%width);
}

void decodeNumeric(Input in,Byte* dst,U n) {
    using namespace gsc_lz;
    const U width=in.byte(),bits=in.byte();
    require((width==1 || width==2 || width==4 || width==8) && bits<width*8 && n>=2*width);
    require(in.size+3==numericSize(n,width,bits));
    const U count=n/width, per=slice/width;
    Wide step=getInt(in.take(width),width),x=0;
    const Byte* anchors=in.take(width*((count+per-1)/per));
    for (U base=0;base<count;base+=32) {
        const Byte* planes=in.take(bits*4);
        for (U j=0;j<32;++j) {
            Wide delta=0;
            for (U b=0;b<bits;++b) delta|=Wide((read32(planes+4*b)>>j)&1u)<<b;
            U i=base+j;
            if (i>=count || i%per==0) {
                require(!delta);
                if (i>=count) continue;
                x=getInt(anchors+(i/per)*width,width);
            } else x+=step+((delta>>1)^(Wide(0)-(delta&1)));
            putInt(dst+i*width,x,width);
        }
    }
    std::memcpy(dst+count*width,in.take(n%width),n%width);
    require(!in.size);
}

Bytes encodePage(const Byte* data,U n,bool full) {
    auto best=entropyPage(data,n);
    if (!full || n<8 || best.size()==2) return best;
    for (U dist=2;dist<=n/2 && dist+1<best.size();++dist) {
        if (read32(data+dist)!=read32(data) || read32(data+n-dist-4)!=read32(data+n-4)) continue;
        if (!std::memcmp(data,data+dist,n-dist)) {
            best.assign(1,4);
            best.insert(best.end(),data,data+dist);
        }
        break;
    }
    for (U w:{1u,2u,4u,8u}) trialNumeric(data,n,w,best);
    if (best.size()>9) {
        Bytes encoded(9);
        encoded[0]=3;
        for (U i=0;i<4 && encoded.size()<best.size();++i) {
            U at=std::min(n,i*slice);
            auto part=lzSlice(data+at,std::min(slice,n-at));
            put16(encoded.data()+1+2*i,U(part.size()));
            encoded.insert(encoded.end(),part.begin(),part.end());
        }
        if (encoded.size()<best.size()) return encoded;
    }
    return best;
}

void decodePage(Input block,Byte* out,U n) {
    require(block.size>=2 && block.size<=n+1);
    U kind=block.byte();
    if (!kind) {
        require(block.size==n);
        std::memcpy(out,block.p,n);
        return;
    }
    if (kind==1) {
        require(block.size==1);
        std::memset(out,block.p[0],n);
        return;
    }
    if (kind==4) {
        require(block.size>=2 && block.size<=n/2);
        for (U i=0;i<n;++i) out[i]=block.p[i%block.size];
        return;
    }
    require(block.size<n);
    if (kind==5) { decodeNumeric(block,out,n);return; }
    require(kind==2 || kind==3);
    U sizes[4];
    for (U& len:sizes) len=block.u16();
    Table lookup;
    if (kind==2) {
        const Byte* mask=block.take(32);
        U cdf=0,symbols=0;
        for (U s=0;s<256;++s) if (mask[s/8]&(1u<<(s%8))) {
            U freq=block.u16();
            require(freq && freq<=scale-cdf);
            std::fill_n(lookup.begin()+cdf,freq,Entry{s,cdf,freq});
            cdf+=freq;
            ++symbols;
        }
        require(cdf==scale && symbols>=2);
    }
    for (U len:sizes) {
        Input part{block.take(len),len};
        U count=std::min(n,slice);
        if (len==count) std::memcpy(out,part.p,len);
        else if (len==1 && count) std::memset(out,part.p[0],count);
        else if (kind==2) decodeAns(part,out,count,lookup);
        else decodeLz(part,out,count);
        out+=count;
        n-=count;
    }
    require(!block.size && !n);
}
} // namespace

void encodeBlocks(Packet& packet,const Byte* data,U n,bool full,unsigned workers) {
    packet.blocks.resize(gsc_ans::countBlocks(n));
    parallel(packet.blocks.size(),workers,[&](size_t b) {
        U start=U(b)*chunk;
        packet.blocks[b]=encodePage(data+start,std::min(chunk,n-start),full);
    });
}
void decodeBlocks(const Reader& reader,Byte* data,U n,unsigned workers) {
    require(reader.header.blocks==gsc_ans::countBlocks(n));
    parallel(reader.header.blocks,workers,[&](size_t b) {
        U start=U(b)*chunk;
        decodePage(reader.block(U(b)),data+start,std::min(chunk,n-start));
    });
}
} // namespace mica::gsc::cpu
