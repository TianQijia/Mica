#pragma once
#include <cstdint>
#include <cstddef>
#include <stdexcept>
#include "modes.hpp"
#include "weights.inc"
using Byte=uint8_t;
#define API(name) extern "C" int name##_encode(int,int,int,int,const Byte*,Byte**,size_t*); \
    extern "C" int name##_decode(int,const Byte*,size_t,int,int,Byte*); \
    extern "C" void name##_free(Byte*);
API(pyr) API(chr) API(den) API(ctx) API(fast) API(tur) API(fit) API(pri) API(pro) API(fus) API(dic) API(qc) API(arc) API(mgd) API(viv) API(hue) API(spd)
API(jxl) API(wbp)
#undef API
extern "C" double mgd_metric(int);
extern "C" double viv_metric(int);
extern "C" double hue_metric(int);
extern "C" int pyr_init(const Byte*,size_t,int);
extern "C" int ctx_init(const Byte*,size_t);

namespace shpixel {
struct Codec{
    const char* magic,*label;
    decltype(&pyr_encode) encode;
    decltype(&pyr_decode) decode;
    decltype(&pyr_free) release;
};
inline constexpr Codec codecs[]={
    {"PYM1","PYM · GPU",pyr_encode,pyr_decode,pyr_free},
    {"PYM1","PYM · CPU",pyr_encode,pyr_decode,pyr_free},
    {"CHR1","CHR1 · CPU",chr_encode,chr_decode,chr_free},
    {"DEN1","DEN1 · CPU",den_encode,den_decode,den_free},
    {"SHC1","CXM · CPU",ctx_encode,ctx_decode,ctx_free},
    {"PYF1","PYF · GPU + 8 路",fast_encode,fast_decode,fast_free},
    {"PYF1","PYF · CPU 8 路",fast_encode,fast_decode,fast_free},
    {"TUR1","TUR1 · CPU 8 线程",tur_encode,tur_decode,tur_free},
    {"FIT1","FIT1 · 逐图拟合",fit_encode,fit_decode,fit_free},
    {"PRI1","PRI1 · 分区选优",pri_encode,pri_decode,pri_free},
    {"PRO1","PRO1 · 实用强压",pro_encode,pro_decode,pro_free},
    {"FUS1","FUS1 · 动态字典与像素修正",fus_encode,fus_decode,fus_free},
    {"DIC1","DIC1 · 动态字典",dic_encode,dic_decode,dic_free},
    {"QCH1","QCH1 · 均衡回归",qc_encode,qc_decode,qc_free},
    {"QCH1","QCH1 · 精细回归",qc_encode,qc_decode,qc_free},
    {"QCH1","QCH1 · 快速回归",qc_encode,qc_decode,qc_free},
    {"","归档 · 双路选优",arc_encode,arc_decode,arc_free},
    {"MGD1","MGD1 · 逐图拟合",mgd_encode,mgd_decode,mgd_free},
    {"VIV1","VIV1 · 轻量训练",viv_encode,viv_decode,viv_free},
    {"HUE1","HUE1 · 色彩拟合",hue_encode,hue_decode,hue_free},
    {"SPD1","SPD1 · 轻量 CPU",spd_encode,spd_decode,spd_free},
    {"JXL1","JPEG XL · e1",jxl_encode,jxl_decode,jxl_free},
    {"JXL1","JPEG XL · e3",jxl_encode,jxl_decode,jxl_free},
    {"JXL1","JPEG XL · e7",jxl_encode,jxl_decode,jxl_free},
    {"WBP1","WebP · 无损 z4",wbp_encode,wbp_decode,wbp_free},
    {"","自动选优",nullptr,nullptr,nullptr}
};
constexpr int modeCount=sizeof(codecs)/sizeof(Codec);
constexpr int fusion=shmode::Fusion,jxlFast=shmode::Jxl1,jxlDefault=shmode::Jxl3,
              jxlSmall=shmode::Jxl7,webp=shmode::Webp,automatic=shmode::Auto;
static_assert(automatic+1==modeCount);
inline int workers(int mode){return mode>=5?8:1;}

inline int preset(int mode) {
    return mode==jxlFast?1:mode==jxlDefault?3:mode==jxlSmall?7:
           mode>=shmode::Quick&&mode<=shmode::Light?mode-shmode::Quick:0;
}
inline bool neural(int mode) {
    return mode==shmode::PyramidGPU||mode==shmode::PyramidCPU||
           mode==shmode::FastGPU||mode==shmode::FastCPU||mode==shmode::Context;
}
inline void prepare(int mode) {
    if(mode<0||mode>=modeCount)throw std::runtime_error("请选择有效的压缩模式。");
    if(neural(mode) && mode!=shmode::Context &&
       pyr_init(pyramidWeights,sizeof(pyramidWeights),shmode::get(mode).gpu()))
        throw std::runtime_error("GPU 初始化失败，请切换到对应的 CPU 版本再试。");
    if(mode==shmode::Context && ctx_init(contextWeights,sizeof(contextWeights)))
        throw std::runtime_error("无法初始化条件模型。");
}
}
