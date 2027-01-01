// SHA-256 for independent, complete archive members (FIPS 180-4, 6.2).
// Spans are host-validated pairs of byte offsets and lengths. A thread
// processes its entire message in order, including the 64-bit bit length.
namespace mica_sha256 {
using U = unsigned;
using B = unsigned char;
static_assert(sizeof(U) == 4, "SHA-256 needs 32-bit words");

__device__ __constant__ U k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

__device__ __forceinline__ U rotr(U x, U n) {
    return (x >> n) | (x << (32 - n));
}

__device__ __forceinline__ void compress(U* s, U* w) {
    U a=s[0], b=s[1], c=s[2], d=s[3], e=s[4], f=s[5], g=s[6], h=s[7];
    #pragma unroll
    for (U t=0; t<64; ++t) {
        if (t>=16) {
            const U x=w[(t-15)&15], y=w[(t-2)&15];
            const U sigma0=rotr(x,7)^rotr(x,18)^(x>>3);
            const U sigma1=rotr(y,17)^rotr(y,19)^(y>>10);
            w[t&15]+=sigma0+w[(t-7)&15]+sigma1;
        }
        const U choice=(e&f)^(~e&g);
        const U majority=(a&b)^(a&c)^(b&c);
        const U t1=h+(rotr(e,6)^rotr(e,11)^rotr(e,25))+choice+k[t]+w[t&15];
        const U t2=(rotr(a,2)^rotr(a,13)^rotr(a,22))+majority;
        h=g; g=f; f=e; e=d+t1;
        d=c; c=b; b=a; a=t1+t2;
    }
    s[0]+=a; s[1]+=b; s[2]+=c; s[3]+=d;
    s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
}

extern "C" __global__ void gsc_sha256_batch(const B* data, const U* spans, B* digests, U count) {
    const U id=blockIdx.x*blockDim.x+threadIdx.x;
    if (id>=count) return;
    const U offset=spans[2ull*id], length=spans[2ull*id+1];
    const U whole=length/64, tail=length%64;
    U state[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const U last=whole+(tail>=56);
    for (U block=0; block<=last; ++block) {
        U words[16];
        if (block<whole) {
            const B* p=data+offset+block*64;
            #pragma unroll
            for (U i=0; i<16; ++i)
                words[i]=U(p[i*4])<<24 | U(p[i*4+1])<<16 | U(p[i*4+2])<<8 | p[i*4+3];
        } else {
            // Include the delimiter exactly once, even for an empty input
            // or a message ending on a block boundary. Never read past it.
            #pragma unroll
            for (U i=0; i<16; ++i) {
                U word=0;
                #pragma unroll
                for (U j=0; j<4; ++j) {
                    const U at=i*4+j;
                    U byte=0;
                    if (block==whole)
                        byte=at<tail ? data[offset+64ull*block+at] : at==tail ? 0x80u : 0u;
                    word=(word<<8)|byte;
                }
                words[i]=word;
            }
            if (block==last) {
                words[14]=length>>29;
                words[15]=length<<3;
            }
        }
        compress(state,words);
    }
    #pragma unroll
    for (U i=0; i<8; ++i) {
        B* out=digests+32ull*id+i*4;
        out[0]=B(state[i]>>24); out[1]=B(state[i]>>16);
        out[2]=B(state[i]>>8); out[3]=B(state[i]);
    }
}
} // namespace mica_sha256
