#pragma once
// Shared CUDA / Metal PNG container writer. GPU reconstruction and adaptive
// scanline filtering precede this stage. zlib writes a standard compressed
// IDAT on the host; never publish the former uncompressed PNG by default.
#include "../runtime/types.hpp"
#include <array>
#include <zlib.h>

namespace mica::gsc::pngexport {
constexpr size_t limit = 512u << 20;
inline void big(Byte* p, U v) {
    p[0]=Byte(v>>24); p[1]=Byte(v>>16); p[2]=Byte(v>>8); p[3]=Byte(v);
}
inline Bytes compressed(U w, U h, U channels, const Bytes& filtered, size_t metadataBytes=0) {
    check(w && h && (channels==3 || channels==4) &&
          (Wide(w)*channels+1)*h==filtered.size() && filtered.size()<=limit,
          "Invalid filtered PNG raster");
    check(metadataBytes<=limit-57,"PNG metadata exceeds output limit");
    // Streaming output avoids allocating another full raster-sized buffer.
    // A single IDAT is retained so GSM1 may insert original chunk regions.
    Bytes out(41,0);
    std::memcpy(out.data(),"\211PNG\r\n\032\n",8);
    big(out.data()+8,13);
    std::memcpy(out.data()+12,"IHDR",4);
    big(out.data()+16,w); big(out.data()+20,h);
    out[24]=8; out[25]=channels==3?2:6;
    big(out.data()+29,U(crc32(0,out.data()+12,17)));
    std::memcpy(out.data()+37,"IDAT",4);

    z_stream z{};
    check(deflateInit(&z,Z_BEST_SPEED)==Z_OK,"Cannot initialize PNG DEFLATE compressor");
    struct End {
        z_stream& z;
        ~End() { deflateEnd(&z); }
    } end{z};
    z.next_in=const_cast<Byte*>(filtered.data());
    z.avail_in=static_cast<uInt>(filtered.size());
    std::array<Byte,65536> chunk{};
    U idatCrc=U(crc32(0,out.data()+37,4));
    for (;;) {
        z.next_out=chunk.data();
        z.avail_out=static_cast<uInt>(chunk.size());
        const int rc=deflate(&z,Z_FINISH);
        check(rc==Z_OK || rc==Z_STREAM_END,"PNG DEFLATE compression failed");
        const auto n=chunk.size()-z.avail_out;
        check(n<=limit-metadataBytes-16-out.size(),"Compressed PNG exceeds 512 MiB");
        out.insert(out.end(),chunk.data(),chunk.data()+n);
        idatCrc=U(crc32(idatCrc,chunk.data(),static_cast<uInt>(n)));
        if(rc==Z_STREAM_END) break;
        check(n!=0,"PNG DEFLATE compression made no progress");
    }
    check(!z.avail_in,"PNG DEFLATE input incomplete");
    big(out.data()+33,U(out.size()-41));
    const auto endOffset=out.size();
    out.resize(endOffset+16);
    big(out.data()+endOffset,idatCrc);
    std::memcpy(out.data()+endOffset+8,"IEND",4);
    big(out.data()+endOffset+12,0xae426082u);
    return out;
}
}
