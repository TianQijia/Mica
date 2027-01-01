#pragma once
#include "internal.hpp"

namespace mica::gsc::cpu::prediction {
constexpr U rows=gsc_layout::rows, axes=gsc_layout::channels, groups=gsc_layout::groups;
constexpr U taps=gsc_layout::taps, models=gsc_layout::models, tokens=gsc_layout::alphabet;
constexpr U chromaOffset=gsc_layout::greenContexts-20;
using Coefficients=std::array<short,axes*groups*taps>;
static_assert(sizeof(Coefficients)==gsc_layout::coefficientBytes);
struct Region {
    U x,y,w,h;
    explicit Region(const Frame& f,U index) {
        U width=wire::predWidth(f.mode), columns=wire::groups(f.width,width);
        x=(index%columns)*width; y=(index/columns)*rows;
        w=std::min(f.width-x,width); h=std::min(f.height-y,rows);
    }
    U steps() const { return w+2*(h-1); }
    U first(U t) const { return t<w?0:(t+2-w)/2; }
    U end(U t) const { return std::min(h,t/2+1); }
};
inline U pixel(const Byte* p,U channels) {
    return U(p[1])|U(p[0])<<8|U(p[2])<<16|(channels==4?U(p[3])<<24:0);
}
inline void store(Byte* p,U value,U channels) {
    p[1]=Byte(value); p[0]=Byte(value>>8); p[2]=Byte(value>>16);
    if (channels==4) p[3]=Byte(value>>24);
}
void fit(const Frame& f,const Byte* src,Coefficients& coeff,Statistics& stats,unsigned workers);
} // namespace mica::gsc::cpu::prediction
