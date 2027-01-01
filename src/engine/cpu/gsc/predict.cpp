#include "model.hpp"

namespace mica::gsc::cpu {
namespace {
using namespace prediction;
struct Event {
    uint16_t item[4];
    void set(U component,U context,U value) {
        item[component]=uint16_t((context<<(component?8:9))|value);
    }
};
struct History {
    struct Point { U rgb,error; };
    const int stride;
    std::vector<Point> samples;
    explicit History(const Region& r):stride(int(r.w)+4),samples(stride*(r.h+3)) {}
    Point* at(U x,U y) { return samples.data()+(y+3)*stride+x+3; }
    template<bool fitted> auto neighbors(const Point* p) const {
        const int w=stride;
        gsc_pred::Neighbors base{p[-1].rgb,p[-w].rgb,p[-w-1].rgb,p[1-w].rgb,
            p[-2].rgb,p[-2*w].rgb,p[-1].error,p[-w].error,p[-w-1].error,p[1-w].error};
        if constexpr (fitted)
            return gsc_fit::Neighborhood{base,p[-2*w-1].rgb,p[1-2*w].rgb,p[-w-2].rgb,
                                         p[-3].rgb,p[-3*w].rgb,p[-2*w-2].rgb};
        else return base;
    }
};

template<bool fitted>
void analyze(const Frame& f,const Region& r,const Byte* src,const short* coeff,Histogram& hist,Event* events) {
    History history(r);
    for (U y=0;y<r.h;++y) {
        const U start=(y+r.y)*f.width+r.x;
        auto* row=history.at(0,y);
        for (U x=0;x<r.w;++x) {
            auto nb=history.neighbors<fitted>(row+x);
            const U sample=pixel(src+(start+x)*f.channels,f.channels);
            U errors=0,cross=0,z[4],context[4];
            int previous=0;
            for (U k=0;k<f.channels;++k) {
                const auto pr=nb.predict(k,sample,cross,coeff,x&&y,previous);
                const int v=gsc_pred::channel(sample,k);
                z[k]=pr.reverse?gsc_pred::fold(255-v,255-pr.p):gsc_pred::fold(v,pr.p);
                context[k]=k?pr.context+chromaOffset:gsc_pred::greenContext(nb.base(),pr);
                previous=v-pr.p;
                U mag=U(std::abs(previous));
                errors|=mag<<(8*k);
                if (k<2) cross+=mag*(k+1);
            }
            row[x]={sample,errors};
            auto& data=events[start+x];
            const U code=gsc_pred::greenCode(nb.base(),sample,errors,z[0]);
            ++hist[context[0]*tokens+gsc_pred::greenToken(code)];
            data.set(0,context[0],code);
            for (U k=1;k<f.channels;++k) {
                if (code>=gsc_pred::copyFirst) data.item[k]=uint16_t(gsc_pred::skip);
                else {
                    ++hist[context[k]*tokens+gsc_pred::token(z[k])];
                    data.set(k,context[k],z[k]);
                }
            }
        }
    }
}

Bytes writeRegion(const Frame& f,const Region& r,const Byte* src,const Event* events,const Model& model) {
    const U bytes=r.w*r.h*f.channels;
    ans::Encoder coder;
    coder.words.reserve(bytes/4);
    for (U t=r.steps();t--;) {
        if (t+1>=r.w && (t+1-r.w)%2==0) coder.borrow((t+1-r.w)/2);
        const U first=r.first(t),end=r.end(t);
        for (U k=f.channels;k--;) {
            for (U y=end;y-->first;) {
                const U x=t-2*y;
                U e=events[(r.y+y)*f.width+r.x+x].item[k];
                if (e==gsc_pred::skip) continue;
                U v=e&(k?255:511);
                U symbol=k?gsc_pred::token(v):gsc_pred::greenToken(v);
                U bits=k?gsc_pred::suffix(symbol):gsc_pred::greenBits(symbol);
                coder.push(y,model[e>>(k?8:9)][symbol],bits,v&((1u<<bits)-1));
            }
        }
        if (coder.words.size()*2>=bytes+2*r.h) break;
    }
    auto out=coder.finish(r.h,false);
    if (out.size()<=bytes) return out;
    out.resize(bytes+1);out[0]=0;
    for (U y=0;y<r.h;++y)
        std::memcpy(out.data()+1+y*r.w*f.channels,src+(r.y+y)*f.stride+r.x*f.channels,r.w*f.channels);
    return out;
}

struct Residual {
    U rgb=0,errors=0,cross=0,label=0,copy=0;
    int previous=0;
};
template<bool fitted,U channels>
void readRegion(const Frame& f,const Region& r,Input data,Byte* dst,const short* coeff,const Tables& tables) {
    const U tag=data.byte();
    const U bytes=r.w*r.h*channels;
    if (!tag) {
        require(data.size==bytes);
        for (U y=0;y<r.h;++y)
            std::memcpy(dst+(r.y+y)*f.stride+r.x*channels,data.take(r.w*channels),r.w*channels);
        return;
    }
    require((tag==1 || tag==2) && data.size<bytes);
    ans::Decoder stream(data,tag==2?r.h:32,tag==2);
    History history(r);
    // A complete diagonal is independent, but the refill cursor advances
    // in component order before the next diagonal may consume a token.
    for (U t=0;t<r.steps();++t) {
        Residual row[rows]{};
        const U first=r.first(t),end=r.end(t);
        for (U k=0;k<channels;++k) {
            for (U y=first;y<end;++y) {
                U x=t-2*y;
                auto& q=row[y];
                auto nb=history.neighbors<fitted>(history.at(x,y));
                auto pr=nb.predict(k,q.rgb,q.cross,coeff,x&&y,q.previous);
                U z=0;
                if (!k) {
                    U item=stream.pop(y,tables[gsc_pred::greenContext(nb.base(),pr)]);
                    q.label=item>>16;
                    if (q.label<4) q.copy=gsc_pred::reference(nb.base(),q.label);
                    else if (q.label<17) z=q.label<12?q.label-4:item&65535;
                } else if (q.label>=4 && q.label<17) {
                    z=stream.pop(y,tables[pr.context+chromaOffset],k)&65535;
                }
                const int v=q.label<4 ? gsc_pred::channel(q.copy,k) : q.label==17 ? pr.p :
                    pr.reverse?255-gsc_pred::unfold(z,255-pr.p):gsc_pred::unfold(z,pr.p);
                q.previous=v-pr.p;
                U mag=U(std::abs(q.previous));
                q.rgb|=U(v)<<(8*k);
                q.errors|=mag<<(8*k);
                if (k<2) q.cross+=mag*(k+1);
            }
        }
        if (t+1>=r.w && (t+1-r.w)%2==0) stream.complete((t+1-r.w)/2);
        for (U y=first;y<end;++y) {
            U x=t-2*y;
            *history.at(x,y)={row[y].rgb,row[y].errors};
            store(dst+(r.y+y)*f.stride+(r.x+x)*channels,row[y].rgb,channels);
        }
    }
    stream.finish();
}
} // namespace

void predict(Packet& packet,const Byte* src,Statistics& stats,unsigned workers) {
    const Frame& f=packet.header;
    const bool fitted=f.mode==Frame::regression;
    Coefficients coeff{};
    if (fitted) {
        fit(f,src,coeff,stats,workers);
        for (short c:coeff) word(packet.aux,uint16_t(c));
    }
    const U count=wire::regions(f.width,f.height,f.mode);
    const U jobs=std::min(workers,count);
    std::vector<Histogram> hist(jobs);
    std::vector<Event> events(f.width*f.height);
    parallel(jobs,jobs,[&](size_t thread) {
        for (U i=U(thread);i<count;i+=jobs) {
            const Region tile(f,i);
            if (fitted) analyze<true>(f,tile,src,coeff.data(),hist[thread],events.data());
            else analyze<false>(f,tile,src,nullptr,hist[thread],events.data());
        }
    });
    for (U j=1;j<jobs;++j) for (U i=0;i<hist[0].size();++i) hist[0][i]+=hist[j][i];
    Model model{};
    normalize(hist[0],model);
    writeModel(packet.aux,model);
    packet.blocks.resize(count);
    parallel(count,jobs,[&](size_t i) {
        packet.blocks[i]=writeRegion(f,Region(f,U(i)),src,events.data(),model);
    });
}

void unPredict(const Reader& reader,Byte* dst,unsigned workers) {
    const auto& f=reader.header;
    Input input=reader.aux;
    Coefficients coeff{};
    const bool fitted=f.mode==Frame::regression;
    if (fitted) for (auto& v:coeff) {
        U value=input.u16();
        int signedValue=value>32767?int(value)-65536:int(value);
        require(signedValue>=-3072 && signedValue<=3072);
        v=short(signedValue);
    }
    const Tables tables(input);
    parallel(f.blocks,workers,[&](size_t i){
        auto read=[&](auto fitTag,auto count) {
            readRegion<decltype(fitTag)::value,decltype(count)::value>(f,Region(f,U(i)),reader.block(U(i)),
                                                                       dst,coeff.data(),tables);
        };
        if (fitted) {
            if (f.channels==3) read(std::true_type{},std::integral_constant<U,3>{});
            else read(std::true_type{},std::integral_constant<U,4>{});
        } else {
            if (f.channels==3) read(std::false_type{},std::integral_constant<U,3>{});
            else read(std::false_type{},std::integral_constant<U,4>{});
        }
    });
}
} // namespace mica::gsc::cpu
