// Match PNG encoders that feed zlib-ng one filtered row at a time.
// A separate translation unit keeps the two zlib C APIs isolated.
#include <zlib-ng.h>
#include "recipe.hpp"
#include "../../common/codec_progress.hpp"
#include <cstring>
namespace shp::recipes {
Bytes ngRows(const Bytes& raw,size_t stride,size_t length,int level,int strategy,int memory,const Bytes* expected){
    if(!stride || stride>raw.size() || raw.size()%stride || length>raw.size()*2+65536)return {};
    Bytes result(length+1);
    zng_stream s{};
    if(zng_deflateInit2(&s,level,Z_DEFLATED,15,memory,strategy)!=Z_OK)return {};
    s.next_out=result.data();s.avail_out=uint32_t(result.size());
    int status=Z_OK;
    size_t checked=0;
    for(size_t pos=0;pos<raw.size()&&status==Z_OK;pos+=stride){
        s.next_in=raw.data()+pos;
        s.avail_in=uint32_t(stride);
        status=zng_deflate(&s,Z_NO_FLUSH);
        if((pos/stride)%64==0)reportCodecProgress("还原 PNG",double(pos+stride)/raw.size());
        if(expected && s.total_out>checked){
            if(s.total_out>expected->size() ||
               std::memcmp(result.data()+checked,expected->data()+checked,s.total_out-checked)){
                status=Z_DATA_ERROR;break;
            }
            checked=s.total_out;
        }
        if(s.avail_in||!s.avail_out){status=Z_BUF_ERROR;break;}
    }
    if(status==Z_OK)status=zng_deflate(&s,Z_FINISH);
    const size_t n=s.total_out;
    zng_deflateEnd(&s);
    if(status!=Z_STREAM_END||n!=length)return {};
    result.resize(n);return result;
}
}
