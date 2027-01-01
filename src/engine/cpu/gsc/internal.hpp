#pragma once
#include "codec.hpp"
#include "rules.hpp"
#include "../../gpu/common/runtime/batch_workers.hpp"
#include <array>
#include <limits>

namespace mica::gsc::cpu {
using gsc_bytes::read16;
using gsc_bytes::read32;
using gsc_bytes::put16;
using gsc_ans::put32;
inline void word(Bytes& out,U v) {
    out.push_back(Byte(v));
    out.push_back(Byte(v>>8));
}
inline void dword(Bytes& out,U v) {
    word(out,v);word(out,v>>16);
}
inline void require(bool ok) {
    check(ok,"Malformed GSC1 entropy stream");
}
struct Input {
    const Byte* p;
    size_t size;
    Input sub(size_t off,size_t len) const {
        require(off<=size && len<=size-off);
        return {p+off,len};
    }
    const Byte* take(size_t n) {
        require(n<=size);
        const auto* bytes=p;
        p+=n;
        size-=n;
        return bytes;
    }
    U byte() { return *take(1); }
    U u16() { return read16(take(2)); }
    U u32() { return read32(take(4)); }
};
struct Packet {
    Frame header{};
    Bytes aux;
    std::vector<Bytes> blocks;
    void finish(Bytes& out,const Byte* raw) const;
};
struct Reader {
    Frame header;
    Input aux,table,payload;
    explicit Reader(const Byte* data,size_t length);
    Input block(U index) const {
        require(index<header.blocks);
        const auto* pos=table.p+index*4;
        U begin=read32(pos),end=read32(pos+4);
        require(begin<end);
        return payload.sub(begin,end-begin);
    }
};
void checkRaw(const Frame& f,const Byte* data);
void encodeBlocks(Packet& packet,const Byte* data,U n,bool full,unsigned workers);
void decodeBlocks(const Reader& reader,Byte* data,U n,unsigned workers);
void transform(const Frame& f,const Byte* src,Byte* dst,bool inverse,unsigned workers);
bool palette(Packet& packet,const Byte* src,unsigned workers);
void unpalette(const Reader& reader,Byte* dst,unsigned workers);
void predict(Packet& packet,const Byte* src,Statistics& stats,unsigned workers);
void unPredict(const Reader& reader,Byte* dst,unsigned workers);
} // namespace mica::gsc::cpu
