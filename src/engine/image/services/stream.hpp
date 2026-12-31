#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shstudio {
using Buffer=std::vector<std::uint8_t>;
struct Image{
    int w=0,h=0;
    Buffer rgb,alpha; // empty alpha means implicit 255
    const char* model() const{return alpha.empty()?"RGB":"RGBA";}
    bool operator==(const Image& other)const{
        return w==other.w && h==other.h && rgb==other.rgb && alpha==other.alpha;
    }
};

// Internal in-memory path for Studio and the benchmark worker. Prepare the
// chosen codec before starting the timer. The automatic encoder updates mode
// and the decoder reports the actual stream tag through the same argument.
void validate(std::uint32_t w,std::uint32_t h,std::size_t bytes);
void prepareCodec(int mode);
Buffer encodeStream(const Image& image,int& mode,std::string& detail);
Image decodeStream(const Buffer& stream,int& mode);
}
