#pragma once
// Shared sample and predictor windows for the fitted codecs.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace shcodec {
struct Samples {
    int w,h,d;
    size_t area;
    std::vector<int16_t> rgb;
    Samples(int width,int height):w(width),h(height),d(w+8),area(size_t(d)*(h+8)),rgb(area*3){}
    int first(int y) const{return (y+4)*d+4;}
};

// Each strip needs y-3 through y+1. At wrap, copy the three preceding
// rows into the top padding.
// Only the red predictor needs a row ahead, from an already available green
// plane. The bottom and side padding stay zero at every strip boundary.
struct Window : Samples {
    explicit Window(int width):Samples(width,5){}
    // Planes already available in the interleaved input or decoded output.
    // Training has all three. During coding this is the current plane index.
    template<int planes>
    int line(int y,int height,const uint8_t* pixels) {
        const int slot=y%h,k=first(slot);
        if(y && !slot) {
            for(int c=0;c<3;c++){
                auto* top=rgb.data()+c*area+k-4;
                std::copy_n(top+(h-3)*d,3*d,top-3*d);
            }
        }
        if constexpr(planes>0) {
            const auto* row=pixels+size_t(y)*w*3;
            auto* g=rgb.data()+k;
            for(int x=0;x<w;x++) {
                g[x]=row[3*x+1];
                if constexpr(planes>=2)g[area+x]=int16_t(row[3*x]-g[x]);
                if constexpr(planes==3)g[2*area+x]=int16_t(row[3*x+2]-g[x]);
            }
            if constexpr(planes!=2) {
                if(y+1<height)for(int x=0;x<w;x++)g[d+x]=row[3*(w+x)+1];
                else std::fill_n(g+d,w,0);
            }
        }
        return k;
    }
};
} // namespace shcodec
