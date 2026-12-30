#pragma once
#include <cstdint>

// The CPU model reader has already checked every CXM1 parameter and lookup
// value. Both compute APIs consume the same packed view of that model.
namespace shpyr {
constexpr int inputs=48, outputs=32, lanes=16;
template<int Width> struct alignas(16) Layer {
    int16_t w[inputs][lanes][Width]{};
    int32_t bias[lanes][Width]{};

    template<int N, class Source> void set(const Source& src) {
        static_assert(N<=lanes*Width);
        for(int i=0; i<N; ++i) {
            bias[i%lanes][i/lanes]=src.bias[i];
            for(int j=0; j<inputs; ++j)
                w[j][i%lanes][i/lanes]=src.weights[j][i];
        }
    }
};
struct Model {
    Layer<4> a,b;
    Layer<2> c;
    template<class Net> explicit Model(const Net& net) {
        a.set<48>(net.a);
        b.set<48>(net.b);
        c.set<32>(net.c);
    }
};
static_assert(sizeof(Layer<4>)==6400 && sizeof(Layer<2>)==3200 && sizeof(Model)==16000);

int init(const Model& model);
int eval(const int8_t* features,int16_t* logits,int n);
}
