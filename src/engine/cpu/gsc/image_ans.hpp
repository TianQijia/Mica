#pragma once
#include "internal.hpp"

// A region has one state per physical row. Its forward refill order is
// diagonal, component, row. Encoding traverses exactly the reverse order.
namespace mica::gsc::cpu::ans {
constexpr U precision=gsc_layout::precision, scale=1u<<precision;
constexpr U lower=1u<<16, paletteLower=1u<<15;
struct Range { uint16_t base=0, freq=0; };
template<U N> using Model=std::array<Range,N>;
struct Entry {
    U bits;
    U token() const { return bits&255; }
    U base() const { return bits>>20; }
    U freq() const { return ((bits>>8)&4095)+1; }
};
inline void expand(Entry* table,Range r,U symbol) {
    if (r.freq) std::fill_n(table+r.base,r.freq,Entry{(U(r.base)<<20)|((U(r.freq)-1)<<8)|symbol});
}

struct Encoder {
    U states[32];
    std::vector<uint16_t> words;
    size_t checkpoint=0;
    explicit Encoder(U low=lower) { std::fill_n(states,32,low); }
    void push(U row,Range r,U shift,U bits,U low=lower) {
        U x=states[row];
        require(r.freq!=0);
        const Wide limit=Wide(r.freq)*(low>>precision)<<(16-shift);
        if (x>=limit) {
            words.push_back(uint16_t(x));
            x>>=16;
        }
        x=(x<<shift)|bits;
        states[row]=(x/r.freq)*scale+(x%r.freq)+r.base;
    }
    // The first refill following a row's end may live inside that
    // terminal state. A zero delta forbids refills until the next end.
    void borrow(U y) {
        if (words.size()>checkpoint) {
            states[y]=lower+1+words.back();
            words.pop_back();
        }
        checkpoint=words.size();
    }
    Bytes finish(U rows,bool indexed) const {
        Bytes result{2};
        if (indexed) {
            for (U i=0;i<rows;++i) dword(result,states[i]);
        } else {
            U mask=0, allBits=0, changed=0, changedBits=0;
            U width[32];
            for (U i=0;i<rows;++i) {
                width[i]=31-gsc_math::leadingZeros(states[i]);
                allBits+=width[i];
                if (states[i]!=(i?states[i-1]:lower)) {
                    mask|=1u<<i;
                    ++changed;
                    changedBits+=width[i];
                }
            }
            U raw=4*rows, dense=(rows+1)/2+(allBits+7)/8;
            U runs=4+(changed+1)/2+(changedBits+7)/8;
            U kind=runs<std::min(raw,dense)?2:dense<raw?1:0;
            result.push_back(Byte(kind));
            if (!kind) {
                for (U i=0;i<rows;++i) dword(result,states[i]);
            } else {
                if (kind==2) dword(result,mask);
                else mask=~0u;
                size_t head=result.size();
                result.resize(head+((kind==2?changed:rows)+1)/2);
                Wide cache=0;
                U used=0, at=0;
                for (U i=0;i<rows;++i) if (mask&(1u<<i)) {
                    U bits=width[i];
                    result[head+at/2]|=Byte((bits-16)<<((at%2)*4));
                    ++at;
                    cache|=Wide(states[i]^(1u<<bits))<<used;
                    used+=bits;
                    while (used>=8) {
                        result.push_back(Byte(cache));cache>>=8;used-=8;
                    }
                }
                if (used) result.push_back(Byte(cache));
            }
        }
        result.reserve(result.size()+words.size()*2);
        for (auto i=words.rbegin();i!=words.rend();++i) word(result,*i);
        return result;
    }
};

struct Decoder {
    U states[32]{};
    Input in;
    U bound, rows, pending=0;
    bool forbid=false,borrowed;
    Decoder(Input stream,U count,bool borrow,U low=lower)
        : in(stream),bound(low),rows(count),borrowed(borrow) {
        const U kind=borrow?in.byte():0;
        require(kind<=2);
        if (!kind) {
            for (U i=0;i<rows;++i) states[i]=in.u32();
        } else {
            U valid=~0u>>(32-rows);
            U mask=kind==2?in.u32():valid;
            require(!(mask&~valid));
            U active=0;
            for (U v=mask;v;v&=v-1) ++active;
            const Byte* exponents=in.take((active+1)/2);
            if (active%2) require(!(exponents[active/2]&0xf0));
            Wide cache=0;
            U used=0,ord=0,previous=lower;
            for (U i=0;i<rows;++i) {
                if (mask&(1u<<i)) {
                    const U width=16+((exponents[ord/2]>>((ord%2)*4))&15);
                    ++ord;
                    while (used<width) {
                        cache|=Wide(in.byte())<<used;used+=8;
                    }
                    const U next=(1u<<width)|(U(cache)&((1u<<width)-1));
                    require(kind!=2 || next!=previous);
                    previous=next;
                    cache>>=width;used-=width;
                }
                states[i]=previous;
            }
            require(!cache);
        }
        require(!(in.size%2));
        for (U i=0;i<rows;++i) require(states[i]>=bound && Wide(states[i])<Wide(bound)*65536);
    }
    template<bool indexed=false,class Table>
    U pop(U y,const Table& table,U component=0) {
        const U state=states[y],slot=state&(scale-1);
        const Entry e=table[slot];
        const U tok=e.token();
        const U bits=indexed?0:component?gsc_pred::suffix(tok):gsc_pred::greenBits(tok);
        U value=e.freq()*(state>>precision)+slot-e.base();
        const U tail=value&((1u<<bits)-1);
        value>>=bits;
        if (value<bound) {
            require(!forbid);
            const U extra=pending?pending-1:in.u16();
            pending=0;
            value=(value<<16)|extra;
        }
        states[y]=value;
        if constexpr (indexed) return tok;
        const U leading=component?2+(tok&1):1;
        return (tok<<16)|(bits?(leading<<bits)+tail:tok);
    }
    void complete(U row) {
        if (!borrowed) return;
        U delta=states[row]-lower;
        require(!pending && delta<=65536);
        states[row]=lower;
        forbid=!delta;
        pending=delta;
    }
    void finish() const {
        require(!pending && !in.size);
        for (U i=0;i<rows;++i) require(states[i]==bound);
    }
};
} // namespace mica::gsc::cpu::ans
