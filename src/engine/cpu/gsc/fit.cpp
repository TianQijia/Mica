#include "prediction.hpp"
#include <cmath>

namespace mica::gsc::cpu::prediction {
namespace {
// Use the same 12 causal neighbours as the decoder. Sparse training reads
// directly from the input, without constructing a whole image of features.
gsc_fit::Neighborhood neighborhood(const Frame& f,const Byte* src,U index) {
    const U w=f.width,c=f.channels;
    const U x=(index%w)%gsc_layout::fitWidth,y=(index/w)%rows;
    const bool right=x+1<gsc_layout::fitWidth && index%w+1<w;
    auto at=[&](U back){return pixel(src+(index-back)*c,c);};
    return {{at(1),at(w),at(w+1),right?at(w-1):0,x>1?at(2):0,y>1?at(w*2):0,0,0,0,0},
            y>1?at(2*w+1):0,y>1&&right?at(2*w-1):0,x>1?at(w+2):0,x>2?at(3):0,
            y>2?at(3*w):0,x>1&&y>1?at(2*w+2):0};
}
struct Sample {
    short values[taps+1];
    short weight;
};

// Regularized weighted least squares, followed by quantized back substitution.
// The second pass reweights actual integer prediction errors. Values stored
// on the wire have ten fractional bits and the same bounds on every backend.
void solve(const std::vector<Sample>& examples,short* result) {
    if (examples.empty()) return;
    for (unsigned pass=0;pass<2;++pass) {
        int64_t sums[taps][taps+1]{};
        for (const auto& example:examples) {
            const auto* v=example.values;
            int weight=example.weight;
            if (pass) {
                int correction=0;
                for (U j=0;j<taps;++j) correction+=int(result[j])*v[j];
                int error=v[taps]-((correction+512)>>10);
                weight=std::max(1,256/(1+std::abs(error)));
            }
            for (U i=0;i<taps;++i) {
                const int64_t factor=weight*v[i];
                for (U j=i;j<=taps;++j) sums[i][j]+=factor*v[j];
            }
        }
        double a[taps][taps+1];
        for (U i=0;i<taps;++i) {
            for (U j=i;j<=taps;++j) a[i][j]=double(sums[i][j]);
            a[i][i]+=8192.;
        }
        for (U i=0;i<taps;++i) {
            const double inv=1./a[i][i];
            for (U r=i+1;r<taps;++r) {
                const double factor=a[i][r]*inv;
                for (U c=r;c<=taps;++c) a[r][c]-=factor*a[i][c];
            }
        }
        for (U i=taps;i--;) {
            const double scaled=std::clamp(a[i][taps]*1024./a[i][i],-3072.,3072.);
            result[i]=short(std::nearbyint(scaled));
            for (U j=0;j<i;++j) a[j][taps]-=a[j][i]*(result[i]/1024.);
        }
    }
}
} // namespace

void fit(const Frame& f,const Byte* src,Coefficients& coeff,Statistics& stats,unsigned workers) {
    const U n=f.width*f.height;
    const U step=std::max(17u,wire::groups(n,32768)|1u);
    std::array<std::vector<Sample>,axes*groups> samples;
    for (U i=0;i<n;i+=step) {
        if (!(i%f.width%gsc_layout::fitWidth) || !(i/f.width%rows)) continue;
        const U rgb=pixel(src+i*f.channels,f.channels);
        const auto near=neighborhood(f,src,i);
        for (U k=0;k<axes;++k) {
            auto d=near.feature(k,rgb);
            Sample sample{};
            int any=0;
            for (U j=0;j<taps;++j) {
                sample.values[j]=short(d.f[j]);
                any|=d.f[j];
            }
            if (!any) continue;
            sample.values[taps]=short(gsc_pred::channel(rgb,k)-d.baseline);
            sample.weight=short(5120/(20+d.rough));
            samples[d.group].push_back(sample);
            ++stats.samples;
        }
    }
    parallel(samples.size(),workers,[&](size_t i){solve(samples[i],coeff.data()+i*taps);});
    ++stats.fits;
    stats.nonzero+=std::count_if(coeff.begin(),coeff.end(),[](short v){return v!=0;});
}
} // namespace mica::gsc::cpu::prediction
