#pragma once
// Recover DEFLATE decisions from the uncompressed scanlines. The predictor
// is deterministic, independent of upload order, and every disagreement is
// represented in original token coordinates in the replay recipe.
namespace mica_png {
using S=unsigned short;
GSC_CONST U stripe=32768, buckets=8192;
GSC_FN U rankKey(GSC_GLOBAL const Byte* p,U left,U level){
    if(left<3)return 0;
    U shift=level==9?6:5;
    U hash=(U(p[0])<<(2*shift))^(U(p[1])<<shift)^U(p[2]);
    return (hash^(hash>>13))&(buckets-1);
}
GSC_FN U load32(GSC_GLOBAL const Byte* p){
#ifdef __METAL_VERSION__
    return as_type<uint>(*reinterpret_cast<device const packed_uchar4*>(p));
#else
    return p[0]|U(p[1])<<8|U(p[2])<<16|U(p[3])<<24;
#endif
}
GSC_FN U key(GSC_GLOBAL const Byte* p,U left,U minMatch){
    if(left<minMatch)return 0;
    U v=p[0]|U(p[1])<<8|U(p[2])<<16;
    if(minMatch>=6)v^=(p[3]|U(p[4])<<8|U(p[5])<<16)*0x9e3779b1u;
    v*=0x85ebca77u;v^=v>>16;
    return v&(buckets-1);
}
GSC_FN U common(GSC_GLOBAL const Byte* a,GSC_GLOBAL const Byte* b,U len){
    U n=0;
#ifdef __METAL_VERSION__
    // Compare four independent words together on long matches. Never
    // fetch a byte beyond the last possible match in the current image.
    while (n+16<=len) {
        U x=load32(a+n)^load32(b+n);
        U y=load32(a+n+4)^load32(b+n+4);
        U z=load32(a+n+8)^load32(b+n+8);
        U w=load32(a+n+12)^load32(b+n+12);
        if (x|y|z|w) {
            U skip=x?0:y?4:z?8:12;
            return n+skip+(gsc_math::trailingZeros(x?x:y?y:z?z:w)>>3);
        }
        n+=16;
    }
#endif
    while(n+4<=len){
        U diff=load32(a+n)^load32(b+n);
        if(diff)return n+(gsc_math::trailingZeros(diff)>>3);
        n+=4;
    }
    while(n<len&&a[n]==b[n])++n;
    return n;
}
// Prefix offset in the global tail table. Each interval of L bytes reserves
// one full stripe for the last partial stripe of the preceding image.
GSC_FN U stripeOffset(Job j,U i){return (j.output>>15)+i;}
GSC_FN U packModel(Forecast f){
    return f.kind|(f.depth<<4)|(f.lazy<<12)|(f.level<<24);
}
GSC_FN Forecast unpackModel(U v){
    return {v&15,(v>>4)&255,(v>>12)&4095,v>>24};
}
GSC_FN bool known(Forecast f){
    return (f.kind==0||f.kind==1||f.kind==3||f.kind==6)&&f.depth<=64&&
           (f.lazy==0||f.lazy==16||f.lazy==259)&&(f.level==6||f.level==9);
}
// The exact ordering and lazy decision are part of MPR1. A faster
// prediction may change the recipe only if it is recorded as an edit.
GSC_FN U predictToken(Job j, Forecast model, U p, GSC_GLOBAL const Byte* src, GSC_GLOBAL const S* prior,
                       GSC_GLOBAL const S* carry, GSC_GLOBAL const S* carried, GSC_GLOBAL const S* ranks) {
    U item=0;
    // Predict long zero spans cheaply. A false positive is encoded by
    // exactly the same correction mechanism as a missed dictionary hit.
    if(model.kind&&p&&p+258<=j.size&&!src[p]&&!src[p-1]&&
       !(load32(src+p)|load32(src+p+4)|load32(src+p+12)|load32(src+p+29)|
         load32(src+p+63)|load32(src+p+127)|load32(src+p+193)|load32(src+p+254))){
        item=1u|(255u<<15)|(256u<<23);
    }else if(model.kind==1&&p&&p+3<=j.size){
        U len=common(src+p,src+p-1,j.size-p<258?j.size-p:258);
        if(len>=3)item=((len-3)<<15)|1;
    }else if(model.kind>=3&&p+model.kind<=j.size){
        U v=prior[p];
        U base=p&~(stripe-1);
        U limit=p>32506?p-32506:1;
        U maxlen=j.size-p<258?j.size-p:258;
        U best=model.kind-1;
        U chain=model.level==9?4096:128,nice=model.level==9?258:128;
        U current=ranks[p],reduced=0;
#ifdef __METAL_VERSION__
        U q=p;
#endif
        for(U depth=0;depth<model.depth;++depth){
#ifdef __METAL_VERSION__
            if (!v) break;
            q-=v;
            if (q<limit) break;
#else
            if(!v){
                if(!base||base<=limit)break;
                U hash=key(src+p,j.size-p,model.kind);
                U key3=rankKey(src+p,j.size-p,model.level);
                base-=stripe;
                v=carry[(base>>15)*mica_png::buckets+hash];
                current+=carried[(base>>15)*mica_png::buckets+key3];
                if(!v)break;
            }
            U q=base+v-1;
            if(q<limit)break;
#endif
            v=prior[q];
            if(src[p+best]!=src[q+best])continue;
            U n=common(src+p,src+q,maxlen);
            if(n>best){
                U order=current-ranks[q];
#ifdef __METAL_VERSION__
                if (q<base) {
                    U before=(base>>15)-1;
                    order+=carried[before*mica_png::buckets+rankKey(src+p,j.size-p,model.level)];
                }
#endif
                if(order>chain)break;
                best=n;
                if(n>3||p-q<=4096){
                    item=((n-3)<<15)|(p-q);
                    if(order<=chain/4)reduced=n-2;
                }
                if(n==maxlen||n>=nice)break;
            }
        }
        item|=reduced<<23;
    }
    return item;
}
GSC_FN U choose(U cur,U next,U lazy){
    if(!(cur&32767))return 0;
    U len=((cur>>15)&255)+3;
    U future=!(next&32767)?0:len>=(lazy==16?8u:32u)?(next>>23)+2:((next>>15)&255)+3;
    return len>=lazy||len>=future?((len-2)<<16)|(cur&32767):0;
}
GSC_FN U forecast(GSC_GLOBAL const U* predicted,U p,U size,U lazy){
    return choose(predicted[p],p+1<size?predicted[p+1]:0,lazy);
}
}
