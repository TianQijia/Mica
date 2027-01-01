#pragma once
#include "prediction.hpp"
#include "image_ans.hpp"

namespace mica::gsc::cpu::prediction {
using Histogram=std::array<U,models*tokens>;
using Model=std::array<ans::Model<tokens>,models>;
constexpr U scale=ans::scale;

// Distribute the available probability mass in token order. Round to
// renormalization quanta, then debit the largest range, ties going last.
inline void normalize(const Histogram& hist,Model& model) {
    for (U m=0;m<models;++m) {
        const auto* counts=hist.data()+m*tokens;
        U sum=0;
        for (U i=0;i<tokens;++i) sum+=counts[i];
        if (!sum) { model[m][0]={0,scale}; continue; }
        U weights[tokens], total=0, reserved=0;
        for (U k=0;k<tokens;++k) {
            if (counts[k]) reserved+=gsc_pred::minimum(m,k);
            weights[k]=counts[k]>sum/scale?counts[k]-sum/scale:0;
            total+=weights[k];
        }
        U active=0,cumulative=0,last=0,mass=0,winner=0;
        U f[tokens];
        for (U k=0;k<tokens;++k) {
            U quantum=gsc_pred::minimum(m,k);
            if (counts[k]) active+=quantum;
            cumulative+=weights[k];
            U top=active+U((Wide(cumulative)*(scale-reserved)+total/2)/total);
            f[k]=(top-last+quantum-1)&~(quantum-1);
            if (f[k]>=f[winner]) winner=k;
            mass+=f[k];
            last=top;
        }
        const U extra=mass-scale, q=gsc_pred::minimum(m,winner);
        U debit=(extra+q-1)&~(q-1);
        f[0]+=debit-extra;
        require(f[winner]>=debit);
        f[winner]-=debit;
        U start=0;
        for (U k=0;k<tokens;++k) {
            model[m][k]={uint16_t(start),uint16_t(f[k])};
            start+=f[k];
        }
        require(start==scale);
    }
}
inline void writeModel(Bytes& out,const Model& model) {
    const auto at=out.size();
    out.resize(at+models);
    for (U m=0;m<models;++m) {
        U active=0,last=0;
        for (U i=0;i<tokens;++i) if (model[m][i].freq) { ++active;last=i; }
        if (active==1) { out[at+m]=Byte(last); continue; }
        auto begin=out.size();
        for (U i=1;i<=last;++i) {
            U f=model[m][i].freq;
            out.push_back(Byte(f<128?f:(f&127)|128));
            if (f>=128) out.push_back(Byte(f>>7));
        }
        out[at+m]=Byte(17+out.size()-begin);
    }
    out.resize((out.size()+3)&~size_t(3));
}

// Coarse entries occupy 128 KiB across the 250 contexts. Allocate a
// 32-element subtable only for a bucket straddling a token boundary.
class Tables {
    static constexpr U width=32, buckets=scale/width;
    std::array<U,buckets*models> main;
    std::vector<ans::Entry> edge;
    void build(U m,const U* freq) {
        U base=0;
        for (U i=0;i<tokens;++i) {
            U f=freq[i];
            if (!f) continue;
            require(!(f%gsc_pred::minimum(m,i)) && f<=scale-base);
            const U end=base+f;
            const U pdf=(base<<20)|((f-1)<<8)|i;
            while (base<end) {
                U& bucket=main[m*buckets+base/width];
                const U limit=std::min(end,(base/width+1)*width);
                if (limit-base==width) {
                    // A real symbol occupies only five low bits.
                    bucket=pdf;
                } else {
                    if (base%width==0) {
                        bucket=(U(edge.size())<<8)|255;
                        edge.resize(edge.size()+width);
                    }
                    std::fill_n(edge.begin()+(bucket>>8)+base%width,limit-base,ans::Entry{pdf});
                }
                base=limit;
            }
        }
        require(base==scale);
    }
public:
    explicit Tables(Input in) {
        require(in.size>=models && in.size<=wire::modelSize && !(in.size%4));
        const auto* tags=in.take(models);
        edge.reserve(models*tokens*width);
        for (U m=0;m<models;++m) {
            U freq[tokens]{};
            if (tags[m]<tokens) freq[tags[m]]=scale;
            else {
                require(tags[m]<=51);
                U size=tags[m]-17;
                Input encoded{in.take(size),size};
                U col=0,total=0,active=0;
                while (encoded.size) {
                    require(++col<tokens);
                    U v=encoded.byte();
                    if (v>=128) {
                        U hi=encoded.byte();
                        require(hi && hi<=31);
                        v=(v&127)|(hi<<7);
                    }
                    freq[col]=v;
                    total+=v;
                    active+=v!=0;
                }
                require(total<=scale && freq[col] && active+(total<scale)>=2);
                freq[0]=scale-total;
            }
            build(m,freq);
        }
        require(in.size<4);
        while (in.size) require(!in.byte());
    }
    struct Row {
        const U* coarse;
        const ans::Entry* fine;
        ans::Entry operator[](U slot) const {
            U v=coarse[slot/width];
            return (v&255)==255?fine[(v>>8)+slot%width]:ans::Entry{v};
        }
    };
    Row operator[](U m) const { return {main.data()+m*buckets,edge.data()}; }
};
} // namespace mica::gsc::cpu::prediction
