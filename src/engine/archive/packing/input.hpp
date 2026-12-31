#pragma once
#include "../container/index.hpp"
#include "../container/shpack.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <memory>

namespace shp {
using Clock=std::chrono::steady_clock;
struct Input{
    fs::path file;
    Entry row;
    u64 area=0;
    bool native=false,jpeg=false,recognized=false,knownArea=false;
    u64 reservation()const{
        // Do not infer decoded size from JPEG/HEIF or TIFF file length.
        // Process uncertain dimensions one at a time until parsed.
        return shlimit::estimate(knownArea?area:shlimit::maxPixels,row.size);
    }
    // Admission estimate for results waiting for ordered commit. Charge
    // RGBA plus both source and fallback candidate. Scratch space and
    // unknown dimensions remain covered by the larger OS reservation.
    u64 queueBytes()const{return 4*area+2*row.size;}
    double weight()const{
        const double perPixel=native?3.0:jpeg?4.0:20.0;
        return std::max(double(row.size),perPixel*area);
    }
};

using Swatch=std::array<uint8_t,3*12*12>;

// A worker may prepare hashes and compressed ordinary blocks without
// referencing the mutable archive index. The owner accounts for duplicates
// and commits only the selected plan in original order.
struct PreparedPart{Hash key;size_t start,length;Bytes z;};
struct Loaded {
    Bytes file,recipe,alpha,packedJpeg,preencoded;
    Hash fileHash{},pixelHash{};
    vector<PreparedPart> ordinary,encodedParts;
    bool hasFileHash=false,hasOrdinary=false,independentPrepared=false;
    Swatch thumbnail{};vector<Swatch> panels;
    std::shared_ptr<Picture> p;
    bool extended=false,retain=false,stream=false,encodingPrepared=false;
    u32 w=0,h=0;
    string reason;
};

void scan(const fs::path& path,const string& name,vector<Input>& files,const Options& options);
Loaded loadPic(const Input& input,size_t id,bool force,Bytes source={},
               Clock::time_point until=Clock::time_point::min());
Loaded preparePicture(const Input& input,size_t id,bool force);
}
