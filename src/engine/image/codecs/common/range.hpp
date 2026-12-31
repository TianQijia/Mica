#pragma once
// Integer binary range coding and the common 16-byte SHC prefix.
#include "../../../common/image_limits.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace shcodec {
using std::uint8_t;
using std::uint32_t;
using std::uint64_t;
using std::size_t;

inline constexpr uint32_t renorm = 1u << 24;
inline constexpr size_t header = 16;

inline void put32(uint8_t* b, uint32_t v) {
    for (int i=0; i<4; ++i) b[i]=uint8_t(v >> (i*8));
}
inline uint32_t get32(const uint8_t* b) {
    return b[0] | (uint32_t(b[1])<<8) | (uint32_t(b[2])<<16) | (uint32_t(b[3])<<24);
}

// A reciprocal table avoids an integer division in every binary decision.
// Multiplication is rounded down identically at both ends of the stream.
inline constexpr auto inverses=[] {
    std::array<uint32_t,1024> inv{};
    for(unsigned i=2;i<1024;i++) inv[i]=uint32_t((uint64_t(1)<<32)/i);
    return inv;
}();
struct Frequency {
    uint16_t zero=1, total=2;
    inline uint32_t split(uint32_t range) const {
        return uint32_t((uint64_t(range)*inverses[total])>>32)*zero;
    }
    inline void observe(unsigned one) {
        total += 2;
        zero += (one ^ 1u) * 2;
        if (total >= 1024) {
            zero = (zero + 1) >> 1;
            total = (total >> 1) + 1;
        }
    }
};

// Byte-oriented range coder. Delay 0xff bytes until a carry is resolved.
struct Encoder {
    static constexpr bool writing=true;
    std::vector<uint8_t> bytes;
    uint64_t low=0;
    uint32_t range=~0u;
    uint8_t cached=0;
    size_t pending=1;
    void shift() {
        const unsigned carry=unsigned(low >> 32);
        if (uint32_t(low)<0xff000000u || carry) {
            bytes.push_back(uint8_t(cached+carry));
            if (pending>1) bytes.insert(bytes.end(),pending-1,uint8_t(255+carry));
            cached=uint8_t(low >> 24);
            pending=1;
        } else ++pending;
        low=uint32_t(low)<<8;
    }
    inline unsigned bit(Frequency& model, unsigned one) {
        const uint32_t split=model.split(range);
        if (one) {low+=split; range-=split;}
        else range=split;
        model.observe(one);
        while (range<renorm) {range<<=8; shift();}
        return one;
    }
    void finish() { for (int i=0;i<5;++i) shift(); }
};
struct Decoder {
    static constexpr bool writing=false;
    const uint8_t *p,*end;
    uint32_t value=0, range=~0u;
    Decoder(const uint8_t *src,size_t n):p(src),end(src+n) {
        for(int i=0; i<5; ++i) value=(value<<8)|*p++;
    }
    inline unsigned bit(Frequency& model, unsigned) {
        const uint32_t split=model.split(range);
        const unsigned one=value>=split;
        if (one) {value-=split; range-=split;}
        else range=split;
        model.observe(one);
        while (range<renorm) {
            if(p==end) throw 1;
            range<<=8;
            value=(value<<8)|*p++;
        }
        return one;
    }
};

struct Distribution {
    Frequency prefix[8], tail[8][8];
    template<class IO>
    inline unsigned code(IO& io, unsigned rank) {
        unsigned n=0;
        ++rank;
        while(n<8 && io.bit(prefix[n],rank>=(2u<<n))) ++n;
        if (n==8) return 255;
        unsigned v=1;
        for(int b=int(n)-1; b>=0; --b)
            v=v*2+io.bit(tail[n][b],(rank>>b)&1);
        return v-1;
    }
};

inline int bucket(int x) {
    // Two bins per octave. All indices remain within 32 columns.
    const unsigned u=unsigned(x)+1;
#if defined(__GNUC__) || defined(__clang__)
    const int k=31-__builtin_clz(u);
#else
    int k=0;
    for (unsigned v=u; v>1; v>>=1) ++k;
#endif
    return 2*k+(k ? int((u>>(k-1))&1) : 0);
}

inline bool valid(int w,int h) {
    return w>0 && h>0 && shlimit::dimensions(w,h);
}
} // namespace shcodec
