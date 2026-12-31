#pragma once
// Included after the local Feat descriptor in MGD1, HUE1 and VIV1.
// Each channel owns distinct bins. Visiting all channels of a row before
// moving on preserves the original row and column order inside every bin.
static_assert(shlearn::contexts==3*groups);
template<int C>
void gather(const Samples& image,const uint8_t* rgb,int y,int first,int step,shlearn::Bins& rows){
    for(int x=(y*23)%step;x<image.w;x+=step){
        Feat a; a.get<C>(image,first+x);
        if(!a.rough && !a.eg && !a.f[3] && !a.f[4] && !a.f[5])continue;
        shlearn::Row r;
        for(int j=0;j<16;j++) r.x[j]=int16_t(a.f[j]);
        r.target=int16_t(rgb[3*(image.w*y+x)+rgbOrder[C]]-a.base);
        r.activity=int16_t(a.rough);
        rows[C*groups+a.bucketID].push_back(r);
    }
}
void gatherBand(int w,int h,const uint8_t* pixels,int step,shlearn::Bins& rows){
    Window image(w);
    for(int y=0;y<h;y++){
        const int first=image.line<3>(y,h,pixels);
        gather<0>(image,pixels,y,first,step,rows);
        gather<1>(image,pixels,y,first,step,rows);
        gather<2>(image,pixels,y,first,step,rows);
    }
}

template<int C,class IO>
void dictPlane(IO& io,const Fits& table,int w,int h,const uint8_t* src,uint8_t* dst,int16_t* errors);
template<class IO>
void dictBand(IO& io,const Fits& table,int w,int h,int i,int count,const uint8_t* src,uint8_t* dst) {
    const int y=i*h/count;
    const int rows=(i+1)*h/count-y;
    if constexpr(IO::writing)src+=3*w*y;else dst+=3*w*y;
    // The preceding plane's residual at the same position is still needed.
    std::vector<int16_t> errors(size_t(w+8)*(rows+1));
    dictPlane<0>(io,table,w,rows,src,dst,errors.data());
    dictPlane<1>(io,table,w,rows,src,dst,errors.data());
    dictPlane<2>(io,table,w,rows,src,dst,errors.data());
}
