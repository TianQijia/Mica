#include "mpr1.hpp"
#include <array>
#include <cstdlib>

namespace mica::gsc::cpu::mpr1 {
namespace {
constexpr U maxInput = 512u << 20;
constexpr U maxBlock = 16u << 20;
constexpr U maxEdits = 1u << 20;
constexpr U stripe = 32768;
constexpr U buckets = 8192;
constexpr U magic = 0x3152504d;
constexpr U alternate = 0x80000000u;

struct Geometry {
    U row, height, channels, pixels, filtered;
    Geometry(U w,U h,U c) {
        check(w && h && w<=32768 && h<=32768 && c>=1 && c<=4 &&
              Wide(w)*h <= (1u<<28), "Invalid MPR1 image geometry");
        row=w*c; height=h; channels=c; pixels=row*h; filtered=pixels+h;
    }
};
U little(const Byte* p) {
    return U(p[0]) | U(p[1])<<8 | U(p[2])<<16 | U(p[3])<<24;
}
U big(const Byte* p) {
    return U(p[3]) | U(p[2])<<8 | U(p[1])<<16 | U(p[0])<<24;
}
void put32(Byte* p,U v) {
    for(U i=0;i<4;++i) p[i]=Byte(v>>(i*8));
}
U adler(const Bytes& b) {
    U a=1,s=0;
    for(size_t i=0;i<b.size();) {
        const size_t end=std::min(b.size(),i+5552);
        for(;i<end;++i) { a+=b[i]; s+=a; }
        a%=65521; s%=65521;
    }
    return s<<16 | a;
}
U zlibWindow(Byte cmf,Byte flg) {
    check((cmf&15)==8 && cmf<=120 && !(flg&32) &&
         ((U(cmf)*256+flg)%31)==0, "Invalid MPR1 zlib header");
    return 1u << ((cmf>>4)+8);
}
U mask(U n) { return (1u<<n)-1; }
struct Bits {
    const Byte* src;
    U limit, pos=0;
    Bits(const Byte* p,U bits):src(p),limit(bits){}
    U peek() const {
        U at=pos>>3, n=(limit+7u)/8u;
        // limit may approach UINT32_MAX, but the maximum IDAT payload is
        // six bytes smaller than 512 MiB, so limit+7 cannot overflow.
        U word=0;
        for(U i=0;i<4 && at+i<n;++i) word|=U(src[at+i])<<(i*8);
        return word>>(pos&7);
    }
    U get(U n) {
        check(n<=24 && n<=limit-pos, "Truncated MPR1 DEFLATE bits");
        U v=peek()&mask(n);
        pos+=n;
        return v;
    }
    void skip(U n) {
        check(n<=limit-pos,"Truncated MPR1 DEFLATE block");
        pos+=n;
    }
};
struct Writer {
    Byte* out;
    U end,pos;
    void put(U v, U bits) {
        check(bits<=24 && bits<=end-pos,"MPR1 reproduced bit count mismatch");
        while(bits) {
            U shift=pos&7, n=std::min(bits,8u-shift);
            out[pos>>3]|=Byte((v&mask(n))<<shift);
            v>>=n; pos+=n; bits-=n;
        }
    }
    void copy(const Byte* p,U bits) {
        for(U i=0;i<bits;i+=8) put(p[i>>3],std::min(8u,bits-i));
    }
    void bytes(const Byte* p,U n) {
        check(!(pos&7) && Wide(n)*8<=end-pos,"MPR1 invalid stored block");
        if(n) std::memcpy(out+(pos>>3),p,n);
        pos+=n*8;
    }
};
U reverse(U v,U n) {
    U r=0;
    for(U i=0;i<n;++i) {r=(r<<1)|(v&1);v>>=1;}
    return r;
}

// Canonical RFC 1951 code tables, with a nine-bit immediate lookup
// and a canonical slow path for long codes. Incomplete trees follow
// the same rules as the existing reader (one symbol or empty distance).
struct Tree {
    std::array<U,16> count{},first{},base{};
    std::array<U,288> symbols{},encoded{};
    std::array<U,512> fast{};
    void build(const U* lengths,U size,bool alphabet=false,bool empty=false) {
        check(size<=symbols.size(),"Invalid MPR1 Huffman alphabet");
        count.fill(0); encoded.fill(0); fast.fill(0);
        for(U i=0;i<size;++i) {
            const U w=lengths[i];
            check(w<=15,"Invalid MPR1 Huffman length");
            if(w) ++count[w];
        }
        U code=0,at=0;
        for(U w=1;w<=15;++w) {
            first[w]=code; base[w]=at; at+=count[w]; code+=count[w];
            check(code<=(1u<<w),"Oversubscribed MPR1 Huffman tree");
            code*=2;
        }
        check(code==65536 || (empty&&!at) ||
              (!alphabet&&at==1&&count[1]), "Incomplete MPR1 Huffman tree");
        auto cursor=base, next=first;
        for(U s=0;s<size;++s) {
            const U w=lengths[s];
            if(!w) continue;
            symbols[cursor[w]++]=s;
            const U rev=reverse(next[w]++,w);
            encoded[s]=(rev<<4)|w;
            if(w<=9) for(U i=rev;i<512;i+=1u<<w)
                fast[i]=(s<<4)|w;
        }
    }
    U read(Bits& in) const {
        U entry=fast[in.peek()&511];
        if(!entry) {
            const U v=in.peek();
            U value=reverse(v&511,9);
            for(U w=10;w<=15;++w) {
                value=(value<<1)|((v>>(w-1))&1);
                if(value>=first[w] && value-first[w]<count[w]) {
                    entry=(symbols[base[w]+value-first[w]]<<4)|w;
                    break;
                }
            }
        }
        check(entry!=0,"Invalid MPR1 Huffman symbol");
        in.skip(entry&15);
        return entry>>4;
    }
    void write(Writer& out,U symbol) const {
        check(symbol<encoded.size() && encoded[symbol],"Missing MPR1 Huffman symbol");
        out.put(encoded[symbol]>>4,encoded[symbol]&15);
    }
};
struct Tables {
    Tree lit,dist;
    void prepare(Bits& in,U kind) {
        std::array<U,320> lens{};
        U nl=288, nd=32;
        if(kind==1) {
            for(U i=0;i<nl;++i) lens[i]=i<144?8:i<256?9:i<280?7:8;
            for(U i=0;i<nd;++i) lens[nl+i]=5;
        } else {
            check(kind==2,"Reserved MPR1 DEFLATE block type");
            nl=257+in.get(5); nd=1+in.get(5); U nc=4+in.get(4);
            check(nl<=286&&nd<=30,"Invalid MPR1 dynamic DEFLATE alphabet");
            constexpr U perm[]{16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            for(U i=0;i<nc;++i) lens[perm[i]]=in.get(3);
            Tree lengths;
            lengths.build(lens.data(),19,true);
            U at=0,previous=0;
            while(at<nl+nd) {
                U symbol=lengths.read(in), n=1;
                if(symbol<16) previous=symbol;
                else {
                    check(symbol!=16||at,"Invalid MPR1 length repeat");
                    if(symbol==16) n=3+in.get(2);
                    else if(symbol==17) {n=3+in.get(3);previous=0;}
                    else if(symbol==18) {n=11+in.get(7);previous=0;}
                    else check(false,"Invalid MPR1 code-length symbol");
                }
                check(n<=nl+nd-at,"Invalid MPR1 code-length count");
                std::fill_n(lens.data()+at,n,previous);
                at+=n;
            }
            check(lens[256]!=0,"Missing MPR1 DEFLATE end symbol");
        }
        lit.build(lens.data(),nl);
        dist.build(lens.data()+nl,nd,false,true);
    }
};
constexpr U lengthBase[]{
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
constexpr U lengthExtra[]{
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
constexpr U distanceBase[]{
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
    1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
constexpr U distanceExtra[]{
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
U tokenLength(U token) {return token?((token>>16)&32767)+2:1;}
U match(U len,U dist,bool alt=false) {return ((len-2)<<16)|dist|(alt?alternate:0);}
U lengthSymbol(U len,bool alt) {
    if(len==258) return alt?27:28;
    U s=0;
    while(s+1<28 && lengthBase[s+1]<=len) ++s;
    return s;
}
U distanceSymbol(U d) {
    U s=0;
    while(s+1<30 && distanceBase[s+1]<=d) ++s;
    return s;
}
void emitToken(Writer& out,const Tables& t,U token,Byte literal) {
    if(!token) { t.lit.write(out,literal);return;}
    U n=tokenLength(token),d=token&65535;
    check(n>=3&&n<=258&&d>=1&&d<=32768,"Invalid MPR1 match");
    U ls=lengthSymbol(n,token&alternate),ds=distanceSymbol(d);
    t.lit.write(out,ls+257);
    out.put(n-lengthBase[ls],lengthExtra[ls]);
    t.dist.write(out,ds);
    out.put(d-distanceBase[ds],distanceExtra[ds]);
}
struct Block { U begin,body,end,source,limit,kind; };
struct Profile {U matches=0,shorts=0,nonRun=0;};
struct Parsed {
    Bytes raw;
    std::vector<Block> blocks;
    Profile stats;
    U bits=0;
    bool eligible=true;
};

// Parse the original stream rather than rerunning zlib's encoder.
// Consecutive output bytes expand ordinary backward references, including
// overlap, and each token is presented in original uncompressed coordinates.
template<class Sink>
Block parseBlock(Bits& in,U& pos,U size,U window,bool& final,Sink&& sink) {
    Block rec{in.pos,0,0,pos,0,0};
    final=in.get(1)!=0;
    rec.kind=in.get(2);
    if(rec.kind==0) {
        in.skip((8-(in.pos&7))&7);
        U n=in.get(16),inv=in.get(16);
        check(n==(65535u^inv) && n<=size-pos,"Invalid MPR1 stored DEFLATE block");
        rec.body=in.pos;
        check(Wide(n)*8<=in.limit-in.pos,"Truncated MPR1 stored DEFLATE block");
        sink(pos,0,in.src+(in.pos>>3),n);
        in.skip(n*8);
        pos+=n;
    } else {
        Tables t;
        t.prepare(in,rec.kind);
        rec.body=in.pos;
        while(true) {
            U s=t.lit.read(in);
            if(s==256) break;
            check(s<=285,"Invalid MPR1 DEFLATE length symbol");
            if(s<256) {
                check(pos<size,"MPR1 inflated size mismatch");
                Byte v=Byte(s);
                sink(pos,0,&v,1);
                ++pos;
            } else {
                U ls=s-257,n=lengthBase[ls]+in.get(lengthExtra[ls]);
                U ds=t.dist.read(in);
                check(ds<30,"Invalid MPR1 DEFLATE distance symbol");
                U d=distanceBase[ds]+in.get(distanceExtra[ds]);
                check(d<=pos&&d<=window&&n<=size-pos,"Invalid MPR1 DEFLATE match range");
                sink(pos,match(n,d,s==284&&n==258),nullptr,n);
                pos+=n;
            }
        }
    }
    rec.end=in.pos;rec.limit=pos;
    return rec;
}
Parsed inflate(const Bytes& idat,const Geometry& g,bool captureBlocks) {
    check(idat.size()>=8 && idat.size()<=maxInput,"Invalid MPR1 IDAT size");
    U window=zlibWindow(idat[0],idat[1]);
    Bits in(idat.data()+2,U(idat.size()-6)*8);
    Parsed result;
    result.raw.resize(g.filtered);
    const U cap=64+U(idat.size()/512)+g.filtered/512;
    U pos=0; bool last=false;
    while(!last) {
        const auto block=parseBlock(in,pos,g.filtered,window,last,
            [&](U at,U token,const Byte* literal,U n) {
                Byte* dest=result.raw.data()+at;
                // The token parser supplies a non-null source for literal
                // and stored bytes, and null for a backward reference.
                if(literal) {
                    if(n) std::memcpy(dest,literal,n);
                    return;
                }
                U d=token&65535;
                for(U i=0;i<n;++i) dest[i]=result.raw[at+i-d];
                ++result.stats.matches;
                result.stats.shorts+=((token>>16)&32767)<4;
                result.stats.nonRun+=d!=1;
            });
        if(captureBlocks&&result.eligible) {
            if(result.blocks.size()>=cap||block.limit-block.source>maxBlock||
               block.body-block.begin>8192) {
                result.eligible=false;
                result.blocks.clear();
            } else result.blocks.push_back(block);
        }
    }
    check(pos==g.filtered && (in.pos+7u)/8u==idat.size()-6,
          "Incorrect MPR1 inflated size or excess input");
    check(adler(result.raw)==big(idat.data()+idat.size()-4),"MPR1 original Adler-32 mismatch");
    result.bits=in.pos;
    return result;
}
int paeth(int a,int b,int d) {
    const int p=a+b-d;
    const int da=std::abs(p-a),db=std::abs(p-b),dd=std::abs(p-d);
    return da<=db&&da<=dd?a:db<=dd?b:d;
}
int pngPredict(U f,int a,int b,int d) {
    switch(f) {
        case 0:return 0;
        case 1:return a;
        case 2:return b;
        case 3:return (a+b)/2;
        default:return paeth(a,b,d);
    }
}
Bytes unfilter(const Bytes& raw,const Geometry& g) {
    Bytes pixels(g.pixels);
    for(U y=0;y<g.height;++y) {
        const Byte* in=raw.data()+size_t(y)*(g.row+1);
        U f=*in++;
        check(f<5,"Invalid MPR1 PNG row filter");
        Byte* dest=pixels.data()+size_t(y)*g.row;
        for(U x=0;x<g.row;++x) {
            int a=x>=g.channels?dest[x-g.channels]:0;
            int b=y?pixels[size_t(y-1)*g.row+x]:0;
            int d=y&&x>=g.channels?pixels[size_t(y-1)*g.row+x-g.channels]:0;
            dest[x]=Byte(in[x]+pngPredict(f,a,b,d));
        }
    }
    return pixels;
}
Bytes filter(const Bytes& pixels,const Byte* filters,const Geometry& g) {
    check(pixels.size()==g.pixels,"Incorrect MPR1 raster size");
    Bytes raw(g.filtered);
    for(U y=0;y<g.height;++y) {
        U f=filters[y];
        check(f<5,"Invalid MPR1 PNG row filter");
        Byte* out=raw.data()+size_t(y)*(g.row+1);
        *out++=Byte(f);
        const Byte* src=pixels.data()+size_t(y)*g.row;
        for(U x=0;x<g.row;++x) {
            int a=x>=g.channels?src[x-g.channels]:0;
            int b=y?pixels[size_t(y-1)*g.row+x]:0;
            int d=y&&x>=g.channels?pixels[size_t(y-1)*g.row+x-g.channels]:0;
            out[x]=Byte(src[x]-pngPredict(f,a,b,d));
        }
    }
    return raw;
}

struct Model {U kind,depth,lazy,level;};
U packed(Model m) { return m.kind|m.depth<<4|m.lazy<<12|m.level<<24; }
Model unpack(U v) {
    Model m{v&15,(v>>4)&255,(v>>12)&4095,v>>24};
    check((m.kind==0||m.kind==1||m.kind==3||m.kind==6)&&m.depth<=64&&
          (m.lazy==0||m.lazy==16||m.lazy==259)&&(m.level==6||m.level==9),
          "Invalid MPR1 forecast parameters");
    return m;
}
U rankKey(const Byte* p,U left,U level) {
    if(left<3) return 0;
    U shift=level==9?6:5;
    U v=(U(p[0])<<(2*shift))^(U(p[1])<<shift)^U(p[2]);
    return (v^(v>>13))&(buckets-1);
}
U key(const Byte* p,U left,U kind) {
    if(left<kind) return 0;
    U v=p[0]|U(p[1])<<8|U(p[2])<<16;
    if(kind==6) v^=(p[3]|U(p[4])<<8|U(p[5])<<16)*0x9e3779b1u;
    v*=0x85ebca77u;v^=v>>16;
    return v&(buckets-1);
}
U common(const Byte* a,const Byte* b,U n) {
    U at=0;
    for(;at+8<=n;at+=8) {
        uint64_t x,y;
        std::memcpy(&x,a+at,8);std::memcpy(&y,b+at,8);
        if(x!=y) break;
    }
    while(at<n&&a[at]==b[at]) ++at;
    return at;
}
U load32(const Byte* p) { return little(p); }

// A monotone scalar implementation of the exact forecast.cuh wire rule.
// A 32 KiB ring retains the global predecessor and rank at each eligible
// position. The GPU's stripe/carry split represents precisely these same
// predecessors and prefix differences. We only evaluate actual token
// starts plus lazy look-ahead, not every pixel; advancing the dictionary
// through skipped positions maintains exact ranks with O(window) memory.
class Predictor {
    const Bytes& raw;
    Model model;
    U cursor=0;
    std::vector<U> prior,rank;
    std::array<U,buckets> heads{},seen{};
    void advance(U p) {
        for(;cursor<p;++cursor) {
            U k=key(raw.data()+cursor,U(raw.size())-cursor,model.kind);
            U r=rankKey(raw.data()+cursor,U(raw.size())-cursor,model.level);
            U i=cursor&(stripe-1);
            prior[i]=heads[k]; rank[i]=seen[r]++;
            heads[k]=cursor; // zero is excluded as a match candidate
        }
    }
    U predict(U p) {
        if(!model.kind||p>=raw.size()) return 0;
        const Byte* src=raw.data();
        const U size=U(raw.size());
        if(p&&size-p>=258&&!src[p]&&!src[p-1]&&
            !(load32(src+p)|load32(src+p+4)|load32(src+p+12)|load32(src+p+29)|
              load32(src+p+63)|load32(src+p+127)|load32(src+p+193)|load32(src+p+254)))
            return 1u|(255u<<15)|(256u<<23);
        if(model.kind==1&&p&&size-p>=3) {
            U len=common(src+p,src+p-1,std::min(258u,size-p));
            return len>=3?((len-3)<<15)|1:0;
        }
        if(model.kind<3||size-p<model.kind) return 0;
        advance(p);
        U q=heads[key(src+p,size-p,model.kind)];
        U limit=p>32506?p-32506:1;
        U maxlen=std::min(258u,size-p),best=model.kind-1;
        U current=seen[rankKey(src+p,size-p,model.level)];
        U chain=model.level==9?4096:128,nice=model.level==9?258:128;
        U item=0,reduced=0;
        for(U depth=0;depth<model.depth && q>=limit;++depth) {
            const U next=prior[q&(stripe-1)];
            if(src[p+best]==src[q+best]) {
                U n=common(src+p,src+q,maxlen);
                if(n>best) {
                    U order=current-rank[q&(stripe-1)];
                    if(order>chain) break;
                    best=n;
                    if(n>3||p-q<=4096) {
                        item=((n-3)<<15)|(p-q);
                        if(order<=chain/4) reduced=n-2;
                    }
                    if(n==maxlen||n>=nice) break;
                }
            }
            q=next;
        }
        return item|(reduced<<23);
    }
public:
    Predictor(const Bytes& bytes,Model m):raw(bytes),model(m) {
        if(m.kind>=3) {prior.resize(stripe);rank.resize(stripe);}
    }
    U at(U p) {
        U cur=predict(p);
        U d=cur&32767;
        if(!d) return 0;
        U n=((cur>>15)&255)+3;
        if(n>=model.lazy) return match(n,d);
        U next=predict(p+1);
        U future=!(next&32767)?0:n>=(model.lazy==16?8u:32u)?(next>>23)+2:((next>>15)&255)+3;
        return n>=future?match(n,d):0;
    }
};
void putVar(Bytes& out,U value) {
    while(value>=128){out.push_back(Byte(value|128));value>>=7;}
    out.push_back(Byte(value));
}
U getVar(const Byte*& p,const Byte* end) {
    U result=0;
    for(U shift=0;shift<=28;shift+=7) {
        check(p!=end,"Truncated MPR1 correction");
        U value=*p++;
        check(shift!=28||value<16,"Invalid MPR1 correction integer");
        result|=(value&127)<<shift;
        if(!(value&128)) {
            check(!shift||value,"Noncanonical MPR1 correction integer");
            return result;
        }
    }
    throw Error("Invalid MPR1 correction integer");
}
void writeEdit(Bytes& out,const Bytes& raw,U token,U pos,U& previous) {
    putVar(out,((pos-previous)<<1)|U(token!=0));
    previous=pos+1;
    if(!token) return;
    U d=token&65535,n=tokenLength(token);
    bool exact=(token&alternate)||(n<258&&pos+n<raw.size()&&raw[pos+n]==raw[pos-d+n]);
    U field=(d-1)|(U(exact)<<15);
    out.push_back(Byte(field));out.push_back(Byte(field>>8));
    if(exact) out.push_back(Byte(n-3));
}
struct Edit {
    const Byte* p=nullptr;
    const Byte* end=nullptr;
    U pos=0,token=0;
    bool valid=false;
    void next(const Bytes& raw,U previous,U limit) {
        valid=p!=end;
        if(!valid) return;
        U item=getVar(p,end),delta=item>>1;
        check(previous<=limit&&delta<limit-previous,"Invalid MPR1 correction position");
        pos=previous+delta;token=0;
        if(!(item&1)) return;
        check(end-p>=2,"Truncated MPR1 correction distance");
        U field=U(p[0])|U(p[1])<<8; p+=2;
        U d=(field&32767)+1,exact=0;
        if(field&32768) {
            check(p!=end,"Truncated MPR1 correction length");
            exact=U(*p++)+3;
        }
        check(d<=pos,"Invalid MPR1 correction distance");
        U n=common(raw.data()+pos,raw.data()+pos-d,std::min(258u,U(raw.size())-pos));
        check(exact<=n,"Invalid MPR1 explicit correction length");
        if(exact) n=exact;
        check(n>=3&&n<=limit-pos,"Invalid MPR1 correction match");
        token=match(n,d,exact==258);
    }
};
} // namespace

Bytes decodePixels(const Bytes& idat,U width,U height,U channels) {
    const Geometry g(width,height,channels);
    return unfilter(inflate(idat,g,false).raw,g);
}
Capture capture(const Bytes& idat,U width,U height,U channels,const DepthHint& hint) {
    const Geometry g(width,height,channels);
    auto source=inflate(idat,g,true);
    Capture out;
    out.pixels=unfilter(source.raw,g);
    if(!source.eligible) return out;
    auto& raw=source.raw;
    const auto& blocks=source.blocks;
    const U flevel=idat[1]>>6,level=flevel==3?9:6;
    const auto s=source.stats;
    const U kind=!s.matches?0:!s.nonRun?1:Wide(s.shorts)*5>s.matches?3:6;
    Model model{kind,level==9?32u:16u,kind<3||flevel==0?0u:level==9?259u:16u,level};
    const Wide prefix=32ull+g.height+16ull*blocks.size();
    if(prefix>maxInput) return out;
    if (hint && kind==6 && flevel==2) {
        const U depth=hint(out.pixels);
        if (depth==24 || depth==32) model.depth=depth;
    }
    Predictor predictor(raw,model);
    auto& recipe=out.recipe;
    recipe.resize(size_t(prefix),0);
    put32(recipe.data(),magic);
    put32(recipe.data()+4,U(idat.size()));
    put32(recipe.data()+8,g.filtered);
    put32(recipe.data()+12,U(blocks.size()));
    put32(recipe.data()+16,packed(model));
    recipe[20]=idat[0]; recipe[21]=idat[1];
    if(source.bits&7) recipe[22]=idat[idat.size()-5]&Byte(255u<<(source.bits&7));
    std::memcpy(recipe.data()+24,idat.data()+idat.size()-4,4);
    put32(recipe.data()+28,adler(idat));
    for(U y=0;y<g.height;++y) recipe[32+y]=raw[size_t(y)*(g.row+1)];
    Bits in(idat.data()+2,U(idat.size()-6)*8);
    const U window=zlibWindow(idat[0],idat[1]);
    U pos=0; bool last=false;
    for(size_t i=0;i<blocks.size();++i) {
        const auto& b=blocks[i];
        U header=b.body-b.begin,headerBytes=(header+7)/8;
        if(recipe.size()>maxInput-headerBytes) {recipe.clear();return out;}
        Bits copy(idat.data()+2,in.limit);
        copy.pos=b.begin;
        for(U left=header;left;) {
            U n=std::min(8u,left);recipe.push_back(Byte(copy.get(n)));left-=n;
        }
        const size_t editStart=recipe.size();
        if(b.kind&&kind) {
            U previous=b.source;
            parseBlock(in,pos,g.filtered,window,last,
                [&](U at,U token,const Byte*,U) {
                    if(recipe.size()-editStart>maxEdits) return;
                    if(token!=predictor.at(at)) writeEdit(recipe,raw,token,at,previous);
                });
            if(recipe.size()-editStart>maxEdits||recipe.size()>maxInput) {
                recipe.clear();return out;
            }
        } else {
            pos=b.limit;in.pos=b.end;
        }
        Byte* desc=recipe.data()+32+g.height+i*16;
        put32(desc,b.end);put32(desc+4,b.limit);put32(desc+8,header);
        put32(desc+12,U(recipe.size()));
    }
    return out;
}
Bytes replay(const Bytes& pixels,const Bytes& recipe,U width,U height,U channels,U expectedIdatBytes) {
    const Geometry g(width,height,channels);
    check(expectedIdatBytes>=8&&expectedIdatBytes<=maxInput&&
          recipe.size()>=32ull+g.height&&recipe.size()<=maxInput,
          "Invalid MPR1 replay sizes");
    const Byte* bytes=recipe.data();
    check(little(bytes)==magic&&little(bytes+4)==expectedIdatBytes&&little(bytes+8)==g.filtered,
          "Invalid MPR1 replay header");
    const U count=little(bytes+12),cap=64+expectedIdatBytes/512+g.filtered/512;
    check(count&&count<=cap&&count<=(recipe.size()-32-g.height)/16,
          "Invalid MPR1 block count");
    Model model=unpack(little(bytes+16));
    const U window=zlibWindow(bytes[20],bytes[21]);
    check(!bytes[23],"Invalid MPR1 reserved byte");
    const U payloadBits=(expectedIdatBytes-6)*8;
    U at=32+g.height+16*count,pos=0,bit=0;
    // Validate the entire directory before allocating reconstructed data.
    for(U i=0;i<count;++i) {
        const Byte* d=bytes+32+g.height+16*i;
        U end=little(d),limit=little(d+4),head=little(d+8),next=little(d+12);
        check(end>bit&&end<=payloadBits&&limit>=pos&&limit<=g.filtered&&limit-pos<=maxBlock&&
              head>=3&&head<=8192&&head<=end-bit&&next>=at&&next<=recipe.size()&&
              next-at>=(head+7)/8&&next-at-(head+7)/8<=maxEdits,
              "Invalid MPR1 block directory");
        check((bytes[at]&1)==U(i+1==count)&&
              (!(head&7)||!(bytes[at+head/8]>>(head&7))),
              "Invalid MPR1 original block header");
        at=next;pos=limit;bit=end;
    }
    check(at==recipe.size()&&pos==g.filtered&&(bit+7)/8==expectedIdatBytes-6,
          "Inconsistent MPR1 directory lengths");
    const U padding=(bit&7)?(255u<<(bit&7))&255u:0;
    check(!(bytes[22]&~padding),"Invalid MPR1 final byte padding");
    Bytes raw=filter(pixels,bytes+32,g);
    check(adler(raw)==big(bytes+24),"MPR1 filtered Adler-32 mismatch");
    Bytes result(expectedIdatBytes,0);
    result[0]=bytes[20];result[1]=bytes[21];
    result[result.size()-5]=bytes[22];
    std::memcpy(result.data()+result.size()-4,bytes+24,4);
    Predictor predictor(raw,model);
    at=32+g.height+16*count;pos=0;bit=0;
    for(U i=0;i<count;++i) {
        const Byte* d=bytes+32+g.height+16*i;
        U end=little(d),limit=little(d+4),head=little(d+8),next=little(d+12);
        const U hBytes=(head+7)/8;
        Bits in(bytes+at,head);
        in.skip(1);
        U kind=in.get(2);
        Writer writer{result.data()+2,end,bit};
        writer.copy(bytes+at,head);
        if(!kind) {
            U align=((bit+3+7)&~7u)-bit;
            check(head==align+32&&next-at==hBytes&&end-bit-head==Wide(limit-pos)*8,
                  "Invalid MPR1 stored block header");
            in.skip(align-3);
            U n=in.get(16),inv=in.get(16);
            check(n==(65535u^inv)&&n==limit-pos,"Invalid MPR1 stored block length");
            writer.bytes(raw.data()+pos,n);
        } else {
            Tables t;
            t.prepare(in,kind);
            check(in.pos==head,"Inconsistent MPR1 Huffman header length");
            Edit edit{bytes+at+hBytes,bytes+next};
            edit.next(raw,pos,limit);
            check(model.kind||!edit.valid,"MPR1 literal-only model contains corrections");
            for(U p=pos;p<limit;) {
                check(!edit.valid||edit.pos>=p,"MPR1 correction not on recovered token boundary");
                bool overridden=edit.valid&&edit.pos==p;
                U token=overridden?edit.token:predictor.at(p);
                U n=tokenLength(token),d=token&65535;
                check(n<=limit-p&&(!token||(d&&d<=p&&d<=window&&
                      common(raw.data()+p,raw.data()+p-d,n)==n)),
                      "Invalid MPR1 reconstructed token");
                emitToken(writer,t,token,raw[p]);
                if(overridden) edit.next(raw,p+1,limit);
                p+=n;
            }
            check(!edit.valid,"Unused MPR1 correction");
            t.lit.write(writer,256);
        }
        check(writer.pos==end,"MPR1 reproduced block boundary mismatch");
        at=next;pos=limit;bit=end;
    }
    check(adler(result)==little(bytes+28),"MPR1 exact stream checksum mismatch");
    return result;
}
Bytes encode(const Bytes& idat,U width,U height,U channels,Bytes& pixels) {
    auto c=capture(idat,width,height,channels);
    pixels=std::move(c.pixels);
    return std::move(c.recipe);
}
Bytes decode(const Bytes& pixels,U width,U height,U channels,const Bytes& recipe,U expectedIdatBytes) {
    return replay(pixels,recipe,width,height,channels,expectedIdatBytes);
}
}
