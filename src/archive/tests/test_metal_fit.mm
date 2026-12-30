// The same dependent columns as the D3D11 regression, in every order.
// The original order alone does not expose the precision loss on M4.
#import <Metal/Metal.h>
#include "../../image/native/learn.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

int main(){@autoreleasepool {
    if(!MTLCreateSystemDefaultDevice()){
        std::puts("SKIP Metal regression, no device");
        return 0;
    }
    shlearn::Bins bins;
    std::array<int,4> order{0,1,2,3};
    std::vector<std::array<int,4>> permutations;
    do {
        auto& rows=bins[permutations.size()];
        permutations.push_back(order);
        rows.reserve(4000);
        for(int i=0;i<4000;++i){
            const int a=(i%2?1:-1)*(1000+(i%7)*300);
            const int b=((i/3)%2?1:-1)*(800+(i%5)*250);
            const int features[]={a,b,a+b,a-b};
            shlearn::Row row{};
            for(int j=0;j<4;++j)row.x[j]=int16_t(features[order[j]]);
            row.target=int16_t(a/2);
            rows.push_back(row);
        }
    }while(std::next_permutation(order.begin(),order.end()));
    // For a small diagonal the first pass still uses a ridge of 64.
    const size_t small=permutations.size();
    shlearn::Row row{};
    row.x[0]=8;row.target=8;
    bins[small].push_back(row);
    shlearn::Weight table[shlearn::contexts]{};
    for(int rounds=1;rounds<=3;++rounds){
        double ms=-1;
        if(shlearn::fit(bins,table,rounds,ms) || !std::isfinite(ms) || ms<0)return 1;
        if(rounds==1 && table[small].w[0]!=512)return 2;
        double worst=0;
        for(size_t c=0;c<permutations.size();++c){
            const double sample[]={1000.,800.,1800.,200.};
            double prediction=0;
            for(int j=0;j<4;++j)
                prediction+=sample[permutations[c][j]]*table[c].w[j]/1024.;
            worst=std::max(worst,std::abs(prediction-500.));
        }
        std::printf("Metal fit, %d passes, %zu permutations, worst error %.6f\n",
                    rounds,permutations.size(),worst);
        if(worst>=20.)return 3;
    }
    return 0;
}}
