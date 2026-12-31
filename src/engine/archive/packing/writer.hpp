#pragma once
#include "input.hpp"
#include "../container/image_records.hpp"
#include "../container/picture_cache.hpp"
#include "../../common/file_io.hpp"
#include <deque>
#include <map>
#include <mutex>

namespace shp {
using shfile::Output;
struct Writer:Index{
    Output out;
    Options opt;
    Cache cache;
    std::map<Hash,u32> chunks,whole;
    u64 offset=8;
    size_t encodedImages=0,kept=0,extended=0,smallerPlain=0;
    vector<string> notes;
    // Only optional trials consume this cumulative wall-time allowance.
    // No ticking during I/O, normal coding, validation or UI interaction.
    double spent=0;
    bool canTry()const{return opt.maximum&&spent<opt.seconds;}
    template<typename Trial> Bytes extra(Trial trial){
        auto start=Clock::now();
        auto result=trial();
        spent+=std::chrono::duration<double>(Clock::now()-start).count();
        return result;
    }
    // Calibrate once per recipe family, size class and codec eligibility.
    // Selection is only a hint. The final plan still compares the complete
    // cost, including repair bytes, against ordinary archive storage.
    std::map<unsigned,PixelMode> winners;
    std::mutex winnerGate; // owner calibrates; worker only reads completed classes
    u32 gpuDiffs=0,gpuFits=0,zstdTrials=0,zstdWins=0;double gpuTime=0;
    struct JpegParent {u32 id;Swatch pixels;Bytes file;};
    std::deque<JpegParent> jpegCache;
    size_t jpegBytes=0;

    explicit Writer(const fs::path& path,Options opts);
    void run(const vector<Input>& files);
    void finish();
    EncodingReport takeReport();

    static unsigned balancedKey(const Picture& p,uint8_t family,bool train);
    PixelMode balanced(const Picture& p,const Entry& e,uint8_t family);
    Bytes trial(const Picture& p,PixelMode mode,const Entry& e,unsigned index=0,unsigned count=1);
    Bytes chooseShc(const Picture& p,const Entry& e,uint8_t family=0);

    Bytes compressed(const Bytes& in,bool ordinary,bool tryCompress);
    void commitChunk(Entry& e,const Hash& h,const uint8_t* p,size_t len,const Bytes& z);
    void chunk(Entry& e,const Bytes& in,bool compress=true);
    void payload(Entry& e,const Bytes& data,bool compress);

    // Nothing is written while a candidate is being evaluated. The accounting
    // includes shared-block hits and the candidate's uncompressed index fields.
    // Paths, file digests and other common per-file fields cancel in comparisons.
    struct Plan{vector<PreparedPart> parts;u64 cost=0,body=0;};
    // Prepared original blocks are immutable byte ranges from this very
    // source. Recalculate costs against the current dedup table, not the
    // worker's earlier view of the archive.
    Plan plan(const Bytes& data,bool ordinary,bool compress,vector<PreparedPart>* prepared=nullptr);
    void commitPlan(Entry& e,const Bytes& data,const Plan& chosen);
    void plainInstead(Entry& e,const Bytes& orig,const Plan& base);
    bool selectPayload(Entry& e,const Bytes& data,bool compress,const Bytes& orig,vector<PreparedPart>* prepared=nullptr,
                       vector<PreparedPart>* encoded=nullptr);
    bool duplicate(Entry &e);
    void plain(Entry& e,const fs::path& p,bool parallel=true);

    void fitCaches(u64 work,u64 budget);
    bool jpegGrid(Entry& e,Loaded& a);
    Bytes extendedFrame(Loaded& a,const Entry& e,Bytes stream,size_t id);
    void picture(Entry& e,Loaded& a,u64 pending=0);
};
}
