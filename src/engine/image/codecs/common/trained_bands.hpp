#pragma once
#include "regression.hpp"
#include "../../../gpu/common/learn.hpp"

namespace shcodec {
// MGD1, HUE1 and VIV1 supply their own feature descriptors and planes.
// Each channel owns distinct bins. Visiting all channels of a row before
// moving on preserves the original row and column order inside every bin.
static_assert(shlearn::contexts==3*groups);
template<int C,class Feature>
void gather(const Samples& image,const uint8_t* rgb,int y,int first,int step,shlearn::Bins& rows){
    for(int x=(y*23)%step;x<image.w;x+=step){
        Feature a; a.template get<C>(image,first+x);
        if(!a.rough && !a.eg && !a.f[3] && !a.f[4] && !a.f[5])continue;
        shlearn::Row r;
        for(int j=0;j<16;j++) r.x[j]=int16_t(a.f[j]);
        r.target=int16_t(rgb[3*(image.w*y+x)+rgbOrder[C]]-a.base);
        r.activity=int16_t(a.rough);
        rows[C*groups+a.bucketID].push_back(r);
    }
}
template<class Feature>
void gatherBand(int w,int h,const uint8_t* pixels,int step,shlearn::Bins& rows){
    Window image(w);
    for(int y=0;y<h;y++){
        const int first=image.line<3>(y,h,pixels);
        gather<0,Feature>(image,pixels,y,first,step,rows);
        gather<1,Feature>(image,pixels,y,first,step,rows);
        gather<2,Feature>(image,pixels,y,first,step,rows);
    }
}

// Plane functions are supplied in green, red, blue order by each codec.
// The band owns the residuals shared by the three passes.
template<class IO,auto green,auto red,auto blue>
void trainedBand(IO& io,const Fits& table,int w,int h,int i,int count,const uint8_t* src,uint8_t* dst) {
    const int y=i*h/count;
    const int rows=(i+1)*h/count-y;
    if constexpr(IO::writing)src+=3*w*y;else dst+=3*w*y;
    // The preceding plane's residual at the same position is still needed.
    std::vector<int16_t> errors(size_t(w+8)*(rows+1));
    green(io,table,w,rows,src,dst,errors.data());
    red(io,table,w,rows,src,dst,errors.data());
    blue(io,table,w,rows,src,dst,errors.data());
}
} // namespace shcodec
