#pragma once
#include <array>
#include <string_view>

// Stable sh_run IDs, independent of display order and GPU availability.
namespace shmode {
enum Id : int {
    PyramidGPU, PyramidCPU, Chroma, Dense, Context, FastGPU, FastCPU, Turbo,
    Fitted, Prism, Pro, Fusion, Dict, Quick, Quality, Light, Dual, Mgd, Vivid,
    Hue, Speed, Jxl1, Jxl3, Jxl7, Webp, Auto
};
struct Choice {
    Id id;
    const char *command, *label, *brief;
    constexpr bool trained() const {return id==Mgd || id==Vivid || id==Hue;}
    constexpr bool gpu() const {return trained() || id==PyramidGPU || id==FastGPU;}
    constexpr Id cpuAlternative() const {
        return id==PyramidGPU ? PyramidCPU : id==FastGPU ? FastCPU : Auto;
    }
};
// Both platforms and both applications enumerate this same list.
inline constexpr Choice choices[]={
    {Auto,       "auto",    "自动选优",                "自动选优"},
    {Speed,      "speed",   "SPD1 · 轻量拟合",         "SPD1 · 轻量"},
    {Fusion,     "fusion",  "FUS1 · 动态字典",         "FUS1"},
    {Dict,       "dict",    "DIC1 · 动态字典",         "DIC1"},
    {Hue,        "hue",     "HUE1 · 色彩拟合",         "HUE1"},
    {Vivid,      "vivid",   "VIV1 · 轻量训练",         "VIV1"},
    {Turbo,      "turbo",   "TUR1 · 极速",            "TUR1 · 极速"},
    {Dual,       "archive", "SHC · 双路选优",          "双路选优"},
    {Mgd,        "gpufit",  "MGD1 · 逐图训练",         "MGD1"},
    {Jxl1,       "jxl1",    "JPEG XL · 极速 e1",      "JPEG XL e1"},
    {Jxl3,       "jxl",     "JPEG XL · 快速 e3",      "JPEG XL e3"},
    {Jxl7,       "jxl7",    "JPEG XL · 高压缩 e7",    "JPEG XL e7"},
    {Webp,       "webp",    "WebP · 无损 z4",         "WebP z4"},
    {Quick,      "quick",   "QCH1 · 均衡回归",         "QCH1 均衡"},
    {Quality,    "quality", "QCH1 · 精细回归",         "QCH1 精细"},
    {Light,      "light",   "QCH1 · 快速回归",         "QCH1 快速"},
    {Chroma,     "chroma",  "CHR1 · 高压彩稿",         "CHR1"},
    {Pro,        "pro",     "PRO1 · 扫描选优",         "PRO1"},
    {Fitted,     "fitted",  "FIT1 · 快速拟合",         "FIT1"},
    {Prism,      "prism",   "PRI1 · 分区选优",         "PRI1"},
    {Dense,      "dense",   "DEN1 · 快速线稿",         "DEN1"},
    {Context,    "context", "CXM · 深度彩稿",          "CXM"},
    {FastGPU,    "fastgpu", "PYF1 · 8 路网络",         "PYF1"},
    {FastCPU,    "fastcpu", "PYF1 · 8 路网络",         "PYF1"},
    {PyramidGPU, "gpu",     "PYM1 · 基础网络",         "PYM1"},
    {PyramidCPU, "cpu",     "PYM1 · 基础网络",         "PYM1"}
};
inline constexpr Id balanced[]={Speed,Fusion,Dict,Hue,Vivid,Turbo};
inline constexpr const char* presets[]={"极致快速","智能均衡","极致压图"};
static_assert([]{
    for(std::size_t i=0;i<std::size(balanced);++i)if(choices[i+1].id!=balanced[i])return false;
    std::array<bool,Auto+1> seen{};
    for(auto& choice:choices){
        if(seen[choice.id])return false;
        seen[choice.id]=true;
    }
    return std::size(choices)==seen.size() && choices[0].id==Auto;
}());
constexpr const Choice& get(int id) {
    for(auto& item:choices)if(item.id==id)return item;
    return choices[0];
}
constexpr int parse(std::string_view key) {
    if(key=="metal")return PyramidGPU;
    if(key=="fastmetal")return FastGPU;
    if(key=="metalfit")return Mgd;
    if(key=="jxl3")return Jxl3;
    for(auto& item:choices)if(key==item.command)return item.id;
    return -1;
}
}
