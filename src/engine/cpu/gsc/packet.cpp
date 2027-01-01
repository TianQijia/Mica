#include "internal.hpp"
#include <zlib.h>

namespace mica::gsc::cpu {
namespace {
U checksum(const Byte* p,size_t n) {
    return U(crc32(0,p,uInt(n)));
}
}
Reader::Reader(const Byte* data,size_t length) {
    size_t n=0;
    header=Frame::readImageFile(data,length,&n);
    check(checksum(data,n-4)==read32(data+n-4),"GSC1 packet checksum mismatch");
    aux={data+sizeof(Frame),header.aux};
    table={data+header.offset(),4*(size_t(header.blocks)+1)};
    payload={data+header.body(),header.payload};
    check(read32(table.p+4*header.blocks)==header.payload,"Invalid GSC1 final offset");
}
void Packet::finish(Bytes& out,const Byte* raw) const {
    Frame f=header;
    f.magic=Frame::signature; f.blocks=U(blocks.size()); f.aux=U(aux.size());
    f.checksum=checksum(raw,f.size);
    size_t total=0;
    for (auto& b:blocks) total+=b.size();
    check(total+f.body()+4<=wire::maxFrame,"GSC1 encoded frame too large");
    f.payload=U(total);
    out.resize(f.body()+total+4);
    std::memcpy(out.data(),&f,sizeof(f));
    if (f.aux) std::memcpy(out.data()+sizeof(f),aux.data(),f.aux);
    Byte* table=out.data()+f.offset();
    Byte* body=out.data()+f.body();
    U cursor=0;
    put32(table,0);
    for (auto& b:blocks) {
        std::memcpy(body+cursor,b.data(),b.size());
        cursor+=U(b.size());table+=4;
        put32(table,cursor);
    }
    put32(body+cursor,checksum(out.data(),out.size()-4));
}
Codec::Codec(unsigned threads):workers(threads) {
    check(workers>=1 && workers<=64,"Invalid SPD2 worker count");
}

Bytes Codec::encodeBytes(const Byte* input,size_t n) {
    check(n<=wire::maxBytes && (input || !n),"GSC1 expects a byte batch up to 64 MiB");
    Packet packet;
    packet.header.size=U(n);
    encodeBlocks(packet,input,U(n),true,workers);
    Bytes result;
    packet.finish(result,input);
    ++counts.encoded[Frame::bytes];
    return result;
}

void checkRaw(const Frame& f,const Byte* data) {
    check(checksum(data,f.size)==f.checksum,"GSC1 decoded checksum mismatch");
}
} // namespace mica::gsc::cpu
