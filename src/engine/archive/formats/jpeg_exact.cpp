#include "../../common/image_limits.hpp"
// JER1 reversibly transcodes the entropy scan of a baseline JPEG. No IDCT,
// requantization, color conversion, or dependence on a particular JPEG library.
#include "jpeg_exact.hpp"
#include <zlib.h>
#include <algorithm>
#include <cstring>
#include <istream>
#include <stdexcept>

namespace shp {
namespace {
using U = uint32_t;
constexpr size_t fileCap=160u<<20, headerCap=4u<<20;
void need(bool ok) {
    if (!ok) throw std::runtime_error("Invalid or unsupported exact JPEG stream");
}
U crc(const Bytes& b, size_t from) {
    return U(crc32(0,b.data()+from,uInt(b.size()-from)));
}
void put(Bytes& b,U n) {
    for (int i=0;i<4;++i) b.push_back(uint8_t(n>>(8*i)));
}
U word(const uint8_t* p) {
    return U(p[0])|(U(p[1])<<8)|(U(p[2])<<16)|(U(p[3])<<24);
}
U be(const uint8_t* p) { return (U(p[0])<<8)|p[1]; }

// Preserve the exact original canonical code assigned to each symbol.
// Decode common short prefixes in one lookup, falling back through length 16.
struct Huffman {
    U first[17]{},count[17]{},index[17]{};
    uint16_t shortCode[512]{},code[256]{};
    uint8_t length[256]{},symbol[256]{};
    bool present=false;
    size_t load(const uint8_t* p,size_t n,bool ac) {
        need(n>=16 && !present);
        U cur=0,total=0;
        for (U l=1;l<=16;++l) {
            first[l]=cur; index[l]=total; count[l]=p[l-1];
            need(cur+count[l]<(1u<<l) && total+count[l]<=256 && 16+total+count[l]<=n);
            for (U i=0;i<count[l];++i,++cur) {
                U s=p[16+total];
                need(!length[s] && (ac ? ((s&15)<=10 && ((s&15)||s==0||s==240)) : s<=11));
                length[s]=uint8_t(l);
                code[s]=uint16_t(cur);
                symbol[total++]=uint8_t(s);
                if (l<=9)
                    std::fill_n(shortCode+(cur<<(9-l)),1u<<(9-l),uint16_t(l*256+s));
            }
            cur<<=1;
        }
        need(total>0);
        present=true;
        return 16+total;
    }
};

struct Channel { U id,h,v,q,dc,ac; };
struct Header {
    Huffman dc[4],ac[4];
    Channel comp[4]{};
    uint8_t tables[4][64]{};
    U width=0,height=0,cols=0,rows=0,components=0,restart=0;
    size_t offset=2;
    Header(const uint8_t* data,size_t n,bool dimensionsOnly=false) {
        need(n>=4 && be(data)==0xffd8);
        bool quant[4]{};
        while (offset<n) {
            need(offset<headerCap && data[offset]==255);
            while (offset<n && data[offset]==255) ++offset;
            need(n-offset>=3);
            U marker=data[offset++];
            size_t len=be(data+offset);
            need(len>=2 && len<=n-offset && offset+len<=headerCap);
            const uint8_t* p=data+offset+2;
            offset+=len;
            len-=2;
            if (marker==0xc0) {
                need(!components && len>=6 && p[0]==8);
                U h=be(p+1),w=be(p+3);
                components=p[5];
                need(shlimit::dimensions(w,h) &&
                     components>0 && components<=4 && len==6+3*components);
                U mh=0,mv=0,blocks=0;
                for (U c=0;c<components;++c) {
                    auto& a=comp[c];
                    a.id=p[6+3*c]; a.h=p[7+3*c]>>4; a.v=p[7+3*c]&15; a.q=p[8+3*c];
                    need(a.h && a.h<=4 && a.v && a.v<=4 && a.q<4);
                    for (U j=0;j<c;++j) need(a.id!=comp[j].id);
                    mh=std::max(mh,a.h); mv=std::max(mv,a.v);
                    blocks+=a.h*a.v;
                }
                need(blocks<=10 && (components!=1 || blocks==1));
                cols=(w+8*mh-1)/(8*mh); rows=(h+8*mv-1)/(8*mv);
                need(uint64_t(cols)*rows*blocks<=2100000);
                width=w; height=h;
                if (dimensionsOnly) return;
            } else if (marker==0xdb) {
                while (len) {
                    need(len>=65 && p[0]<4);
                    quant[p[0]]=true;
                    std::memcpy(tables[p[0]],p+1,64);
                    for (U i=1;i<=64;++i) need(p[i]!=0);
                    p+=65; len-=65;
                }
            } else if (marker==0xc4) {
                while (len) {
                    U tag=*p++;
                    --len;
                    need((tag&~0x13u)==0);
                    size_t used=((tag&16)?ac:dc)[tag&3].load(p,len,tag&16);
                    p+=used; len-=used;
                }
            } else if (marker==0xdd) {
                need(len==2);
                restart=be(p);
            } else if (marker==0xda) {
                need(components && len==4+2*components && p[0]==components &&
                     !p[len-3] && p[len-2]==63 && !p[len-1]);
                for (U i=0;i<components;++i) {
                    auto& a=comp[i];
                    a.dc=p[2+2*i]>>4; a.ac=p[2+2*i]&15;
                    need(p[1+2*i]==a.id && quant[a.q] && a.dc<4 && a.ac<4 &&
                         dc[a.dc].present && ac[a.ac].present);
                }
                return;
            } else need(marker==0xfe || (marker>=0xe0 && marker<=0xef));
        }
        need(false);
    }
};

// Read or replay JPEG bits, including byte stuffing, all-ones end padding
// and restart markers. Unusual encodings fall back to ordinary storage.
struct Scan {
    const Bytes& src;
    Bytes& out;
    size_t pos,limit;
    U bits=0,available=0;
    void fill(U n) {
        while (available<n && pos<src.size()) {
            U byte=src[pos];
            if (byte==255) {
                if (pos+1==src.size() || src[pos+1]) break;
                ++pos;
            }
            ++pos;
            bits=(bits<<8)|byte; available+=8;
        }
    }
    U get(U n) {
        fill(n); need(available>=n); available-=n;
        return (bits>>available)&((1u<<n)-1);
    }
    U read(const Huffman& h) {
        fill(9);
        if (available>=9) {
            U x=h.shortCode[(bits>>(available-9))&511];
            if (x) { available-=x>>8; return x&255; }
        }
        U code=0;
        for (U l=1;l<=16;++l) {
            code=(code<<1)|get(1);
            U off=code-h.first[l];
            if (off<h.count[l]) return h.symbol[h.index[l]+off];
        }
        need(false); return 0;
    }
    void send(U n,U v) {
        bits=(bits<<n)|v; available+=n;
        while (available>=8) {
            available-=8;
            uint8_t b=uint8_t(bits>>available);
            need(out.size()<limit);
            out.push_back(b);
            if (b==255) { need(out.size()<limit); out.push_back(0); }
        }
    }
    void write(const Huffman& h,U s) {
        need(s<=255 && h.length[s]);
        send(h.length[s],h.code[s]);
    }
    void marker(bool packing,U code) {
        if (packing) {
            U n=available;
            need(n<8 && get(n)==(1u<<n)-1 && pos+2<=src.size() && be(src.data()+pos)==code);
            pos+=2;
        } else {
            U n=(8-available)%8;
            send(n,(1u<<n)-1);
            need(out.size()+2<=limit);
            out.push_back(255); out.push_back(uint8_t(code));
        }
        bits=available=0;
    }
};

template<U N> struct Frequencies {
    uint16_t freq[N];
    U total=N;
    Frequencies() { std::fill_n(freq,N,uint16_t(1)); }
    void seen(U v) {
        freq[v]+=4; total+=4;
        if (total>=4096) {
            total=0;
            for (auto& f:freq) { f=uint16_t((f+1)/2); total+=f; }
        }
    }
};

// Byte range coder. Delayed bytes allow a carry into the preceding byte.
template<bool packing> struct Range {
    const Bytes& in;
    Bytes& out;
    size_t pos,limit;
    U range=~U(0),value=0;
    uint64_t low=0;
    uint8_t cached=0;
    size_t pending=1;
    void shift() {
        if constexpr (packing) {
            U carry=U(low>>32);
            if (U(low)<0xff000000u || carry) {
                need(pending<=limit-out.size());
                out.push_back(uint8_t(cached+carry));
                if (pending>1) out.insert(out.end(),pending-1,uint8_t(255+carry));
                cached=uint8_t(low>>24); pending=1;
            } else ++pending;
            low=U(low)<<8;
        } else {
            need(pos<in.size());
            value=(value<<8)|in[pos++];
        }
    }
    void advance(U unit,U start,U freq) {
        if constexpr (packing) low+=unit*start;
        else value-=unit*start;
        range=unit*freq;
        while (range<(1u<<24)) { range<<=8; shift(); }
    }
    U literal(U bits,U v) {
        if (!bits) return 0;
        U unit=range>>bits;
        if constexpr (!packing) { v=value/unit; need(v<(1u<<bits)); }
        advance(unit,v,1);
        return v;
    }
    template<U N> U symbol(Frequencies<N>& m,U s) {
        const U unit=range/m.total;
        U start=0;
        if constexpr (packing) {
            need(s<N);
            for (U i=0;i<s;++i) start+=m.freq[i];
        } else {
            U target=value/unit;
            need(target<m.total);
            s=0;
            while (target>=start+m.freq[s]) { start+=m.freq[s]; ++s; }
        }
        advance(unit,start,m.freq[s]);
        m.seen(s);
        return s;
    }
};

struct Models {
    Frequencies<12> dc[8];
    Frequencies<64> count[16];
    Frequencies<16> run[8][8];
    Frequencies<11> size[8][8][2];
    U lastDC=0;
    std::vector<uint8_t> above;
};

// A zero-run symbol (0xF0) counts as one event. End-of-block is implicit
// whenever the events consume fewer than 63 AC positions, even after ZRL.
struct Event { U run=0,size=0,bits=0; };
template<bool packing>
void block(Scan& s,Range<packing>& coder,const Huffman& dc,const Huffman& ac,
           Models& m,U column,U& left) {
    Event events[64];
    U category=0,amplitude=0,count=0;
    if constexpr (packing) {
        category=s.read(dc); amplitude=s.get(category);
        for (U k=1;k<64;) {
            U token=s.read(ac);
            if (!token) break;
            auto& e=events[count++];
            e.run=token>>4; e.size=token&15; e.bits=s.get(e.size);
            k+=e.run+1; need(k<=64);
        }
    }
    category=coder.symbol(m.dc[m.lastDC],category);
    m.lastDC=std::min(7u,category);
    amplitude=coder.literal(category,amplitude);
    if constexpr (!packing) { s.write(dc,category); s.send(category,amplitude); }
    const U near=(left+m.above[column]+1)/2;
    count=coder.symbol(m.count[std::min(15u,near<8?near:7+near/6)],count);
    m.above[column]=uint8_t(count); left=count;
    U k=1,prior=category;
    for (U i=0;i<count;++i) {
        auto& e=events[i];
        need(k<64 && count-i<=64-k);
        const U band=std::min(7u,(k<4?k-1:3+k/12));
        const U density=std::min(7u,8*(count-i)/(64-k));
        e.run=coder.symbol(m.run[band][density],e.run);
        k+=e.run+1; need(k<=64);
        e.size=coder.symbol(m.size[band][std::min(7u,prior)][e.run!=0],e.size);
        need(e.size || e.run==15);
        prior=e.size;
        e.bits=coder.literal(e.size,e.bits);
        if constexpr (!packing) {
            s.write(ac,(e.run<<4)|e.size);
            s.send(e.size,e.bits);
        }
    }
    if constexpr (!packing) if (k<64) s.write(ac,0);
}

template<bool packing>
void transcode(const Header& hdr,const Bytes& src,Bytes& out,size_t limit) {
    Scan scan{src,out,hdr.offset,limit};
    Range<packing> coder{src,out,16+hdr.offset,limit};
    if constexpr (!packing) {
        need(coder.pos<src.size() && src[coder.pos]==0);
        for (int k=0;k<5;++k) coder.shift();
    }
    Models models[4];
    U left[4][4]{};
    for (U i=0;i<hdr.components;++i)
        models[i].above.resize(hdr.cols*hdr.comp[i].h);
    U mcu=0,rst=0;
    for (U y=0;y<hdr.rows;++y) for (U x=0;x<hdr.cols;++x) {
        if (hdr.restart && mcu && !(mcu%hdr.restart))
            scan.marker(packing,0xffd0+(rst++%8));
        ++mcu;
        for (U i=0;i<hdr.components;++i) {
            const auto& c=hdr.comp[i];
            for (U v=0;v<c.v;++v) {
                if (!x) left[i][v]=0;
                for (U u=0;u<c.h;++u)
                    block(scan,coder,hdr.dc[c.dc],hdr.ac[c.ac],models[i],x*c.h+u,left[i][v]);
            }
        }
    }
    scan.marker(packing,0xffd9);
    if constexpr (packing) {
        need(scan.pos==src.size());
        for (int k=0;k<5;++k) coder.shift();
    } else {
        need(coder.pos==src.size() && !coder.value && out.size()==limit);
    }
}
} // namespace

uint64_t jpegFrameArea(std::istream& input,size_t bytes) {
    // Skip complete marker segments, including embedded EXIF thumbnails.
    // A missing, malformed or unusually late SOF keeps loading serial.
    const auto end=std::min(bytes,headerCap);
    input.seekg(0);
    if (end<4 || input.get()!=0xff || input.get()!=0xd8) return 0;
    size_t pos=2;
    while (pos+4<=end) {
        if (input.get()!=0xff) return 0;
        ++pos;
        int marker;
        do {
            if (pos+3>end) return 0;
            marker=input.get();
            ++pos;
        } while (marker==0xff);
        if (marker<=0 || (marker>=0xd0 && marker<=0xda)) return 0;
        uint8_t segment[8];
        if (!input.read(reinterpret_cast<char*>(segment),2)) return 0;
        const size_t length=be(segment);
        if (length<2 || length>end-pos) return 0;
        if (marker>=0xc0 && marker<=0xc3) {
            if (length<11 || !input.read(reinterpret_cast<char*>(segment+2),6)) return 0;
            const U h=be(segment+3),w=be(segment+5);
            if (segment[2]!=8 || !segment[7] || length!=8u+3u*segment[7] ||
                !shlimit::dimensions(w,h)) return 0;
            return uint64_t(w)*h;
        }
        input.ignore(length-2);
        pos+=length;
    }
    return 0;
}

bool jpegDimensions(const Bytes& file,uint32_t& w,uint32_t& h) {
    w=h=0;
    if (file.size()>fileCap || file.size()<4 || be(file.data())!=0xffd8) return false;
    try {
        Header header(file.data(),file.size(),true);
        w=header.width; h=header.height;
        return w && h;
    } catch (const std::runtime_error&) { return false; }
}

// JER1 | packed CRC32 | original CRC32 | original header length | header | range stream
Bytes unpackJpeg(const Bytes& encoded,size_t expectedSize) {
    need(expectedSize>=128 && expectedSize<=fileCap && encoded.size()>=25 && encoded.size()<=fileCap &&
         !std::memcmp(encoded.data(),"JER1",4) && word(encoded.data()+4)==crc(encoded,8));
    const U header=word(encoded.data()+12);
    need(header<=headerCap && header<=encoded.size()-21 && header<expectedSize-2);
    Header h(encoded.data()+16,header);
    need(h.offset==header);
    Bytes result(encoded.begin()+16,encoded.begin()+16+header);
    result.reserve(expectedSize);
    transcode<false>(h,encoded,result,expectedSize);
    need(crc(result,0)==word(encoded.data()+8));
    return result;
}

bool packJpeg(const Bytes& file,Bytes& encoded,bool force) {
    if (&file==&encoded) return false;
    encoded.clear();
    if (file.size()<128 || file.size()>fileCap || be(file.data())!=0xffd8) return false;
    try {
        Header h(file.data(),file.size());
        const size_t limit=force ? fileCap : file.size()-1;
        need(h.offset+21<=limit);
        Bytes dst{'J','E','R','1'};
        dst.reserve(file.size());
        put(dst,0); put(dst,crc(file,0)); put(dst,U(h.offset));
        dst.insert(dst.end(),file.begin(),file.begin()+h.offset);
        transcode<true>(h,file,dst,limit);
        U sum=crc(dst,8);
        for (U k=0;k<4;++k) dst[4+k]=uint8_t(sum>>(8*k));
        if (unpackJpeg(dst,file.size())!=file) return false;
        encoded.swap(dst);
        return true;
    } catch (const std::runtime_error&) { return false; }
}

namespace {
// Each input has its own DC predictors and restart sequence. A target
// restart may fall in the middle of a tile, independently of these.
struct Panel {
    Header h;
    Scan scan;
    U mcus=0,rst=0;
    int dc[4]{};
    Panel(const Bytes& file, Bytes& scratch, const Header& target)
        : h(file.data(),file.size()),scan{file,scratch,h.offset,0} {
        need(h.components==target.components && 3*h.width==target.width &&
             3*h.height==target.height && 3*h.cols==target.cols && 3*h.rows==target.rows);
        U maxH=0,maxV=0;
        for (U i=0;i<h.components;++i) {
            const auto& a=h.comp[i];
            const auto& b=target.comp[i];
            need(a.id==b.id && a.h==b.h && a.v==b.v &&
                 !std::memcmp(h.tables[a.q],target.tables[b.q],64));
            maxH=std::max(maxH,a.h);
            maxV=std::max(maxV,a.v);
        }
        need(h.width%(8*maxH)==0 && h.height%(8*maxV)==0);
    }
    void copyMCU(const Header& dest,Scan& out,int* predictors) {
        if (mcus && h.restart && !(mcus%h.restart)) {
            scan.marker(true,0xffd0+(rst++%8));
            std::fill_n(dc,4,0);
        }
        ++mcus;
        for (U i=0;i<h.components;++i) {
            const auto& a=h.comp[i];
            const auto& b=dest.comp[i];
            for (U k=0;k<a.h*a.v;++k) {
                const U len=scan.read(h.dc[a.dc]);
                const int raw=int(scan.get(len));
                dc[i]+=len && raw<(1<<(len-1)) ? raw+1-(1<<len) : raw;
                need(dc[i]>=-1024 && dc[i]<=1023);
                const int diff=dc[i]-predictors[i];
                predictors[i]=dc[i];
                U n=0;
                for (int v=diff<0?-diff:diff;v;v>>=1) ++n;
                out.write(dest.dc[b.dc],n);
                out.send(n,U(diff<0 ? diff+(1<<n)-1 : diff));
                for (U pos=1;pos<64;) {
                    U sym=scan.read(h.ac[a.ac]);
                    out.write(dest.ac[b.ac],sym);
                    if (!sym) break;
                    out.send(sym&15,scan.get(sym&15));
                    pos+=1+(sym>>4);
                    need(pos<=64);
                }
            }
        }
    }
};
} // namespace

// JGR1 | recipe CRC32 | original CRC32 | original byte length | original header
Bytes jpegGridRestore(const Bytes& recipe,const std::vector<const Bytes*>& parents,
                      size_t expectedSize) {
    need(parents.size()==9 && recipe.size()>=20 && recipe.size()<=headerCap+16 &&
         expectedSize>=128 && expectedSize<=fileCap && expectedSize>recipe.size()-16+2 &&
         !std::memcmp(recipe.data(),"JGR1",4) && word(recipe.data()+4)==crc(recipe,8) &&
         word(recipe.data()+12)==expectedSize);
    Header dest(recipe.data()+16,recipe.size()-16);
    need(dest.offset==recipe.size()-16 && !(dest.cols%3) && !(dest.rows%3));
    Bytes empty;
    std::vector<Panel> parts;
    parts.reserve(9);
    for (auto* file:parents) {
        need(file && file->size()>=128 && file->size()<=fileCap);
        parts.emplace_back(*file,empty,dest);
    }
    Bytes result(recipe.begin()+16,recipe.end());
    result.reserve(expectedSize);
    Scan out{empty,result,0,expectedSize};
    int predictors[4]{};
    U rst=0;
    for (U y=0;y<dest.rows;++y) for (U x=0;x<dest.cols;++x) {
        U cur=y*dest.cols+x;
        if (cur && dest.restart && !(cur%dest.restart)) {
            out.marker(false,0xffd0+(rst++%8));
            std::fill_n(predictors,4,0);
        }
        U index=3*(y/(dest.rows/3))+x/(dest.cols/3);
        parts[index].copyMCU(dest,out,predictors);
    }
    for (auto& p:parts) {
        p.scan.marker(true,0xffd9);
        need(p.scan.pos==p.scan.src.size());
    }
    out.marker(false,0xffd9);
    need(result.size()==expectedSize && crc(result,0)==word(recipe.data()+8));
    return result;
}

bool jpegGridRecipe(const Bytes& target,const std::vector<const Bytes*>& parents,Bytes& recipe) {
    if (&target==&recipe || std::find(parents.begin(),parents.end(),&recipe)!=parents.end())
        return false;
    recipe.clear();
    if (parents.size()!=9 || target.size()<128 || target.size()>fileCap) return false;
    try {
        Header h(target.data(),target.size());
        Bytes info{'J','G','R','1'};
        put(info,0); put(info,crc(target,0)); put(info,U(target.size()));
        info.insert(info.end(),target.begin(),target.begin()+h.offset);
        U sum=crc(info,8);
        for (U k=0;k<4;++k) info[4+k]=uint8_t(sum>>(8*k));
        if (jpegGridRestore(info,parents,target.size())!=target) return false;
        recipe.swap(info);
        return true;
    } catch (const std::runtime_error&) { return false; }
}
} // namespace shp
