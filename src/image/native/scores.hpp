#pragma once
#include <array>

// Historical scores on 34 illustrations, normalized to FUS1 = 100. The
// JXL and WebP rows are standalone codec references. Auto has no fixed score.
namespace shscores {
constexpr int points[][3]={
    {86,9,5}, // metal
    {86,3,2}, // cpu
    {113,1,1}, // chroma
    {95,29,13}, // dense
    {97,3,2}, // extended
    {94,13,8}, // fastmetal
    {94,13,7}, // fastcpu
    {94,150,95}, // turbo
    {98,104,101}, // fitted
    {99,32,65}, // prism
    {99,28,98}, // pro
    {100,100,100}, // fusion
    {100,102,101}, // dict
    {110,14,8}, // quick
    {112,5,3}, // quality
    {107,28,17}, // light
    {112,5,3}, // archive
    {106,87,89}, // metalfit
    {101,137,113}, // vivid
    {102,135,111}, // hue
    {101,135,103}, // speed
    {61,1852,418}, // JPEG XL e1
    {82,128,136}, // JPEG XL e3
    {94,5,77}, // JPEG XL e7
    {84,10,221}, // WebP lossless z4
};
constexpr int count=sizeof(points)/sizeof(points[0]);
// A tie in all three columns keeps both choices on the same footing.
constexpr auto front=[]{
    std::array<bool,count> result{};
    for(int i=0;i<count;++i){
        const auto& p=points[i];
        result[i]=true;
        for(const auto& q:points){
            if(q[0]>=p[0] && q[1]>=p[1] && q[2]>=p[2] &&
               (q[0]>p[0] || q[1]>p[1] || q[2]>p[2])){
                result[i]=false;
                break;
            }
        }
    }
    return result;
}();
}
