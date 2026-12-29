#include "../image_limits.hpp"
#include "layers.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace shp {
namespace {
constexpr uint32_t maxLayers = 256;
constexpr uint8_t paper[] = {247,251,255};
constexpr int64_t Q = 1 << 22;

size_t area(uint32_t w, uint32_t h) {
    if (!shlimit::dimensions(w,h))
        throw std::runtime_error("Invalid image dimensions in layer prediction");
    return size_t(w)*h;
}
void validate(const Picture& p) {
    if (p.rgb.size() != 3*area(p.w,p.h))
        throw std::runtime_error("Invalid RGB length in layer prediction");
}

// floor(n/d), including negatives, for d > 0.
int64_t floorDiv(int64_t n, int64_t d) { return n/d - (n%d < 0); }

// Exact floor(n*2^22 / d + 1/2). Avoid a nonportable 128-bit intermediate
// when large coprime dimensions give large cubic kernel numerators.
int32_t fraction(int64_t n, int64_t d) {
    int64_t q = floorDiv(n,d), rem = n - q*d;
    for (int bit=0; bit<22; ++bit) {
        rem *= 2;
        q = q*2 + (rem >= d);
        if (rem >= d) rem -= d;
    }
    return int32_t(q + (rem*2 >= d));
}

struct Taps { uint32_t index[4]; int32_t weight[4]; };

Taps kernel(uint32_t src, uint32_t dst, uint32_t x) {
    Taps a{};
    if (src == dst) { a.index[0] = x; a.weight[0] = int32_t(Q); return a; }
    // Pixel centers map to t / d. Mitchell B=C=1/3. A common denominator
    // of 18*d^3 cancels when normalizing the in-bounds powers.
    const int64_t d = 2*dst;
    const int64_t t = (2*int64_t(x)+1)*src - dst;
    const int64_t first = floorDiv(t,d)-1;
    int64_t v[4] = {}, total=0;
    int peak=0;
    for (int k=0; k<4; ++k) {
        const int64_t i=first+k;
        a.index[k]=uint32_t(std::clamp<int64_t>(i,0,src-1));
        if (i<0 || i>=src) continue;
        const int64_t delta=t-i*d, u=delta<0 ? -delta : delta;
        v[k] = u<d ? (21*u-36*d)*u*u + 16*d*d*d
                   : ((-7*u+36*d)*u-60*d*d)*u + 32*d*d*d;
        total += v[k];
        if (v[k]>v[peak]) peak=k;
    }
    if (total<=0) throw std::runtime_error("Degenerate resize kernel");
    int64_t correction=Q;
    for (int k=0; k<4; ++k) {
        a.weight[k]=fraction(v[k],total);
        correction-=a.weight[k];
    }
    a.weight[peak]+=int32_t(correction);
    int64_t magnitude=0;
    for (auto v : a.weight) magnitude += v < 0 ? -int64_t(v) : v;
    if (magnitude>2*Q) throw std::runtime_error("Unsafe resize kernel");
    return a;
}

std::vector<Taps> axis(uint32_t src, uint32_t dst) {
    std::vector<Taps> out(dst);
    for (uint32_t x=0; x<dst; ++x) out[x]=kernel(src,dst,x);
    return out;
}

int32_t horizontal(const uint8_t* row, const Taps& t, int c) {
    int32_t v=0;
    for (int j=0; j<4; ++j) v+=t.weight[j]*row[3*t.index[j]+c];
    return v;
}

uint8_t rounded(int64_t v) {
    return uint8_t(std::clamp<int64_t>((v+Q*Q/2)/(Q*Q),0,255));
}

void render(Picture& dst, const Layer& l, const Picture& src) {
    uint8_t* base = dst.rgb.data() + (size_t(l.y)*dst.w+l.x)*3;
    if (l.w==src.w && l.h==src.h) {
        for (uint32_t y=0; y<l.h; ++y)
            std::memcpy(base+y*dst.w*3,src.rgb.data()+y*src.w*3,l.w*3);
        return;
    }
    const auto xs=axis(src.w,l.w), ys=axis(src.h,l.h);
    // Four consecutive source rows suffice even on the clamped boundaries.
    std::vector<int32_t> cache(4*l.w*3);
    uint32_t tags[4]={src.h,src.h,src.h,src.h};
    for (uint32_t y=0; y<l.h; ++y) {
        const Taps& b=ys[y];
        int32_t* rows[4];
        for (int k=0; k<4; ++k) {
            uint32_t sy=b.index[k], slot=sy%4;
            int32_t* row=rows[k]=cache.data()+slot*l.w*3;
            if (!b.weight[k] || tags[slot]==sy) continue;
            tags[slot]=sy;
            const uint8_t* s=src.rgb.data()+sy*src.w*3;
            for (uint32_t x=0; x<l.w; ++x) {
                const Taps& a=xs[x];
                for (int c=0; c<3; ++c) row[x*3+c]=horizontal(s,a,c);
            }
        }
        uint8_t* line=base+y*dst.w*3;
        for (uint32_t i=0; i<l.w*3; ++i) {
            int64_t v=0;
            for (int k=0; k<4; ++k) v += int64_t(b.weight[k])*rows[k][i];
            line[i]=rounded(v);
        }
    }
}
} // namespace

Picture compose(uint32_t w, uint32_t h, const std::vector<Layer>& layers,
                const std::vector<const Picture*>& parents) {
    const size_t pixels=area(w,h);
    if (layers.size()>maxLayers) throw std::runtime_error("Too many layers");
    uint64_t work=0, coefficients=0;
    for (const auto& l : layers) {
        if (l.parent>=parents.size() || !parents[l.parent] || !l.w || !l.h ||
            l.x>=w || l.y>=h || l.w>w-l.x || l.h>h-l.y)
            throw std::runtime_error("Invalid layer reference or bounds");
        const auto& src=*parents[l.parent];
        validate(src);
        if (l.w<src.w || l.h<src.h || l.w>2*src.w || l.h>2*src.h)
            throw std::runtime_error("Layer scale outside 1x to 2x");
        work+=uint64_t(l.w)*l.h;
        if (l.w!=src.w) coefficients+=l.w;
        if (l.h!=src.h) coefficients+=l.h;
        if (work>std::max<uint64_t>(128000000,pixels) || coefficients>2000000) throw std::runtime_error("Layer work budget exceeded");
    }
    Picture out{w,h,Bytes(pixels*3)};
    for (size_t i=0; i<pixels; ++i) std::memcpy(out.rgb.data()+3*i,paper,3);
    for (const auto& l : layers) render(out,l,*parents[l.parent]);
    return out;
}

namespace {
using Ids=std::vector<uint32_t>;
using Cost=uint64_t;
constexpr Cost noMatch=std::numeric_limits<Cost>::max();
constexpr Cost unit=1024;

// Compare sparse stratified samples. Scaled candidates use the same kernel
// as compose: nearest neighbors can reject a genuine resize of fine detail.
Cost error(const Picture& t, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
           const Picture* src) {
    const uint32_t cols=std::min(w,11u), rows=std::min(h,11u);
    const bool scaled=src && (src->w!=w || src->h!=h);
    uint32_t offsets[11];
    Taps xs[11];
    for (uint32_t i=0; i<cols; ++i) {
        offsets[i]=((8*i+2+(i*3%5))*w)/(8*cols);
        if (scaled) xs[i]=kernel(src->w,w,offsets[i]);
    }
    Cost sum=0;
    for (uint32_t j=0; j<rows; ++j) {
        const uint32_t b=((8*j+2+(j*2%5))*h)/(8*rows);
        const Taps ys=scaled ? kernel(src->h,h,b) : Taps{};
        for (uint32_t i=0; i<cols; ++i) {
            const uint32_t a=offsets[i];
            const uint8_t* p=t.rgb.data()+((y+b)*t.w+x+a)*3;
            uint8_t filtered[3];
            const uint8_t* q=paper;
            if (scaled) {
                for (int c=0; c<3; ++c) {
                    int64_t v=0;
                    for (int k=0; k<4; ++k) {
                        const uint8_t* line=src->rgb.data()+3*ys.index[k]*src->w;
                        v+=int64_t(ys.weight[k])*horizontal(line,xs[i],c);
                    }
                    filtered[c]=rounded(v);
                }
                q=filtered;
            } else if (src) q=src->rgb.data()+(b*src->w+a)*3;
            for (int c=0; c<3; ++c) sum+=p[c]>=q[c]?p[c]-q[c]:q[c]-p[c];
        }
    }
    return sum*unit/(3*cols*rows);
}

struct Match { Cost cost=noMatch; uint32_t id=0; };

bool withinBudget(uint32_t w, uint32_t h, const std::vector<Layer>& layers,
                  const std::vector<const Picture*>& parents) {
    if (layers.size()>maxLayers) return false;
    const uint64_t workCap=std::max<uint64_t>(128000000, uint64_t(w)*h);
    uint64_t work=0, coefficients=0;
    for (const auto& l : layers) {
        if (l.parent>=parents.size() || !parents[l.parent]) return false;
        const auto& src=*parents[l.parent];
        if (l.w<src.w || l.h<src.h || l.w>2*src.w || l.h>2*src.h) return false;
        work+=uint64_t(l.w)*l.h;
        if (l.w!=src.w) coefficients+=l.w;
        if (l.h!=src.h) coefficients+=l.h;
        if (work>workCap || coefficients>2000000) return false;
    }
    return true;
}
} // namespace

std::vector<Layer> discover(const Picture& t,const std::vector<const Picture*>& parents) {
    validate(t);
    if (parents.size()>256) throw std::runtime_error("Too many layer candidates");
    // Group compatible shapes. A grid has exact copies, a row is scaled
    // to a common height with widths rounded to the nearest pixel.
    std::map<std::pair<uint32_t,uint32_t>,Ids> grids;
    std::map<uint32_t,Ids> strips;
    for (uint32_t i=0; i<parents.size(); ++i) {
        if (!parents[i] || parents[i]==&t) continue;
        const Picture& s=*parents[i];
        validate(s);
        if (s.w>t.w || s.h>t.h) continue;
        if (!(t.w%s.w) && !(t.h%s.h) && (t.w/s.w)*(t.h/s.h)<=maxLayers)
            grids[{s.w,s.h}].push_back(i);
        if (t.h<=2*s.h) {
            uint32_t width=(s.w*t.h+s.h/2)/s.h;
            if (width<=t.w) strips[width].push_back(i);
        }
    }
    Cost best=24*unit;
    std::vector<Layer> result;
    size_t trials=0;
    auto match=[&](const Ids& ids,uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
        Match winner;
        for (uint32_t id:ids) {
            if (++trials>65536) break;
            const auto e=error(t,x,y,w,h,parents[id]);
            if (e<winner.cost) winner={e,id};
            if (!e) break;
        }
        return winner;
    };
    // Larger tiles first, including same-size parents. Permit repeated tiles.
    for (auto it=grids.rbegin(); it!=grids.rend() && trials<65536; ++it) {
        const auto [w,h]=it->first;
        const auto n=(t.w/w)*(t.h/h);
        Cost sum=0;
        std::vector<Layer> grid;
        for (uint32_t k=0; k<n && sum<best*n; ++k) {
            const uint32_t x=k%(t.w/w)*w, y=k/(t.w/w)*h;
            const Match m=match(it->second,x,y,w,h);
            if (m.cost==noMatch) break;
            sum+=m.cost;
            grid.push_back({m.id,x,y,w,h});
        }
        if (grid.size()==n && sum/n<best && withinBudget(t.w,t.h,grid,parents)) {
            result=std::move(grid);
            best=sum/n;
            if (!best) return result;
        }
    }
    if (strips.empty() || trials>=65536) return result;

    // Gap candidates come from visible paper runs and from fitting equally
    // wide tiles. Zero handles a single resized parent and adjacent strips.
    std::set<uint32_t> gaps{0};
    uint32_t run=0;
    for (uint32_t x=0; x<t.w; ++x) {
        bool blank=true;
        for (uint32_t j=0; j<7 && blank; ++j) {
            const uint32_t y=(2*j+1)*t.h/14;
            blank=!std::memcmp(t.rgb.data()+(y*t.w+x)*3,paper,3);
        }
        if (blank) ++run;
        else {
            if (run && run<x) gaps.insert(run);
            run=0;
        }
    }
    for (const auto& [w,ids]:strips)
        for (uint32_t n=2; n*w<=t.w && n<=maxLayers; ++n)
            if ((t.w-n*w)%(n-1)==0) gaps.insert((t.w-n*w)/(n-1));
    // Try narrow gaps as well if an edit obscured some of the separators.
    for (uint32_t g=1; g<=32 && g<t.w; ++g) gaps.insert(g);

    // For each uniform gap, dynamic programming over the occupied prefix.
    // A state stores only the previous boundary, never a copy of the path.
    struct Node { Cost sum=0; uint32_t prev=0, count=0; Layer tile{}; };
    std::map<std::pair<uint32_t,uint32_t>,Match> memo;
    size_t steps=0;
    for (uint32_t gap:gaps) {
        std::map<uint32_t,Node> dp{{0,{}}};
        for (const auto& [end,cur]:dp) {
            if (end==t.w || cur.count>=maxLayers) continue;
            const uint32_t x=end+(end?gap:0);
            if (x>=t.w) continue;
            Cost partial=cur.sum;
            if (x>end) partial+=gap*error(t,end,0,gap,t.h,nullptr);
            for (const auto& [w,ids]:strips) {
                if (++steps>131072 || trials>=65536) return result;
                if (w>t.w-x) break;
                const uint32_t next=x+w;
                if (next<t.w && t.w-next<gap+strips.begin()->first) continue;
                auto [entry,fresh]=memo.try_emplace({x,w});
                if (fresh) entry->second=match(ids,x,0,w,t.h);
                const Match m=entry->second;
                if (m.cost==noMatch) continue;
                const Cost sum=partial+w*m.cost;
                if (sum>=best*t.w) continue;
                auto found=dp.find(next);
                if (found==dp.end() || sum<found->second.sum)
                    dp[next]={sum,end,cur.count+1,{m.id,x,0,w,t.h}};
            }
        }
        auto goal=dp.find(t.w);
        if (goal==dp.end()) continue;
        std::vector<Layer> candidate;
        for (uint32_t i=t.w; i; i=dp.at(i).prev) candidate.push_back(dp.at(i).tile);
        std::reverse(candidate.begin(),candidate.end());
        if (!withinBudget(t.w,t.h,candidate,parents)) continue;
        best=goal->second.sum/t.w;
        result=std::move(candidate);
        if (!best) break;
    }
    return result;
}
} // namespace shp
