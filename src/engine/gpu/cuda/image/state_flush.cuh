// Insert in namespace gsc_pred after read16/32, put16/32, scan, last and
// rank. The new region tag 2 retains the original one-word renormalization.
// Each lane completes at t = width - 1 + 2*lane. In reverse order, borrow
// one 16-bit word emitted since the previous row started. On decode, that
// row's terminal state returns the next refill word. Restricting the loan
// to this interval guarantees at most one pending word at any time.
namespace flush {
static_assert(lower == 65536u, "packed states require the 16-bit lower bound");
constexpr bool packExponents = true;
constexpr bool collapseRuns = true;
constexpr U reserve = 130; // region tag, representation byte, 32 raw states

__device__ __forceinline__ U liveRows(U h) { return all >> (32-h); }

struct Encoder {
    U checkpoint;
    __device__ explicit Encoder(U bytes) : checkpoint(bytes) {}

    __device__ __forceinline__ void enter(B* out,U& at,U& state,U t,U w) {
        const U d=t+1-w;
        if (t+1<w || (d&1)) return;
        if (at<checkpoint) {
            __syncwarp(all);
            if (threadIdx.x==(d>>1)) state=lower+1+read16(out+at);
            __syncwarp(all);
            at+=2;
        }
        checkpoint=at;
    }

    // Choose among the raw active states, exponent-coded states, and a
    // repeat mask followed by exponent-coded runs. A state with top bit k
    // needs 4 exponent bits and k trailing bits. Each row owns the bytes
    // whose first bit is in that row, using at most seven bits of the next.
    __device__ __forceinline__ void finish(B* out,U& at,U state,U h) const {
        const U lane=threadIdx.x;
        U kind=0, length=4*h, active=liveRows(h), prefix=0;
        const U k=31u-__clz(state);
        if constexpr (packExponents) {
            const U sum=scan(lane<h?k:0u);
            const U size=(h+1)/2+(last(sum)+7)/8;
            if (size<length) {
                length=size;
                kind=1;
                prefix=sum-k;
            }
            if constexpr (collapseRuns) {
                const U prev=__shfl_up_sync(all,state,1);
                const bool changed=lane<h && state!=(lane?prev:lower);
                const U changes=__ballot_sync(all,changed);
                const U s=scan(changed?k:0u);
                const U bytes=4+(__popc(changes)+1)/2+(last(s)+7)/8;
                if (bytes<length) {
                    length=bytes;
                    kind=2;
                    prefix=s-k;
                    active=changes;
                }
            }
        }
        at-=length+2;
        B* p=out+at;
        if (!lane) { p[0]=2; p[1]=B(kind); }
        p+=2;
        if (!kind) {
            if (lane<h) put32(p+4*lane,state);
            return;
        }
        if (kind==2) {
            if (!lane) put32(p,active);
            p+=4;
        }
        const U following=active&(~1u<<lane);
        const U neighbor=(U(__ffs(following))-1)&31;
        const U ns=__shfl_sync(all,state,neighbor);
        if (!(active&(1u<<lane))) return;
        const U order=rank(active);
        if (!(order&1)) {
            const U other=following?15u-__clz(ns):0;
            p[order/2]=B(k-16+(other<<4));
        }
        const U start=(prefix+7)/8,end=(prefix+k+7)/8;
        const U shift=start*8-prefix;
        const U value=(state^(1u<<k))>>shift;
        const U bits=value|((following?ns:0u)<<(k-shift));
        p+=(__popc(active)+1)/2;
        #pragma unroll
        for (U j=0;j<4;++j)
            if (start+j<end) p[start+j]=B(bits>>(8*j));
    }
};

struct Decoder {
    U pending=0,limit=all;
    bool borrowed=false;

    __device__ __forceinline__ bool begin(const B* p,U size,U h,U& state,U& at) {
        const U lane=threadIdx.x;
        borrowed=p[0]==2;
        if (!borrowed) {
            if (p[0]!=1 || size<129 || !(size&1)) return false;
            at=129;
            state=read32(p+1+4*lane);
            return !__any_sync(all,state<lower);
        }
        if (size<2 || p[1]>2) return false;
        const U kind=p[1];
        at=2;
        if (!kind) {
            at+=4*h;
            if (size<at || ((size-at)&1)) return false;
            state=lane<h?read32(p+2+4*lane):lower;
            return !__any_sync(all,state<lower);
        }
        U active=liveRows(h);
        if (kind==2) {
            if (size<6) return false;
            active=read32(p+at);
            if (active&~liveRows(h)) return false;
            at+=4;
        }
        const U n=__popc(active), exponents=(n+1)/2;
        if (exponents>size-at) return false;
        if ((n&1) && (p[at+exponents-1]&0xf0)) return false;
        const bool selected=(active&(1u<<lane))!=0;
        const U order=rank(active);
        const U k=selected?16+((p[at+order/2]>>((order&1)*4))&15):0;
        at+=exponents;
        const U sum=scan(k),prefix=sum-k,total=last(sum);
        const U used=(total+7)/8;
        if (used>size-at || ((size-at-used)&1)) return false;
        if ((total&7) && (p[at+used-1]>>(total&7))) return false;
        state=lower;
        if (selected) {
            const B* q=p+at+prefix/8;
            const U shift=prefix&7, bytes=(shift+k+7)/8;
            U bits=read16(q);
            if (bytes>=3) bits|=U(q[2])<<16;
            if (bytes>=4) bits|=U(q[3])<<24;
            const U high=bytes==5?q[4]:0;
            bits=__funnelshift_r(bits,high,shift);
            state=(1u<<k)|(bits&((1u<<k)-1));
        }
        if (kind==2) {
            const U before=active&(all>>(31-lane));
            const U owner=before?31u-__clz(before):0;
            const U value=__shfl_sync(all,state,owner);
            state=before && lane<h?value:lower;
            const U prev=__shfl_up_sync(all,state,1);
            const bool changed=lane<h && state!=(lane?prev:lower);
            if (__ballot_sync(all,changed)!=active) return false;
        }
        at+=used;
        return true;
    }

    __device__ __forceinline__ bool refill(const B* p,U len,U& at,U& state,bool live) {
        const U mask=__ballot_sync(all,live && state<lower);
        const U bytes=2*__popc(mask);
        if (bytes>len-at) return false;
        if (mask&(1u<<threadIdx.x)) {
            const U index=rank(mask);
            const U word=pending && !index?pending-1:read16(p+at+index*2);
            state=(state<<16)|word;
        }
        if (mask) pending=0;
        at+=bytes;
        return true;
    }

    // pending is encoded as one plus a u16; zero means no word. Rewind the
    // logical cursor by one word so later lanes keep the ordinary offsets.
    // A non-borrowing row must have no refill before the next terminal.
    __device__ __forceinline__ bool leave(U t,U w,U& at,U& state) {
        const U d=t+1-w;
        if (!borrowed || t+1<w || (d&1)) return true;
        const U owner=d>>1;
        const U delta=__shfl_sync(all,state,owner)-lower;
        if (pending || at>limit || delta>65536) return false;
        if (threadIdx.x==owner) state=lower;
        pending=delta;
        limit=pending?all:at;
        if (pending) at-=2;
        return true;
    }
};
} // namespace flush
