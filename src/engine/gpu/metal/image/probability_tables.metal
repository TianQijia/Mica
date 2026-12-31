// Lossless coding of GSC1 predictive frequency tables. Launch one
// 256-thread threadgroup. Each row contains 18 u16 frequencies summing to 4096.
// The compact form starts with one byte per row. A tag 0..17 selects a
// singleton, otherwise tag-17 is the number of following bytes for this
// row. Rows are concatenated after the tags, with zero padding to 4 bytes.
// f1 through the last nonzero frequency are minimal uint LEB128 words.
// The decoder infers f0 by subtraction. No probability rounding takes place.
namespace gsc_model_io {
using U = uint;
using B = uchar;
using H = ushort;
constant constexpr U alphabet = gsc_layout::alphabet, target = 1u << gsc_layout::precision, full = 0xffffffffu;
constant constexpr U maxRow = 2 * (alphabet - 1);

// Exclusive byte offset for this row, and total unpadded payload bytes.
inline U scan(U tid, U n, threadgroup U* sums, thread U& offset) {
    const U t=tid, lane=t&31;
    U x=n;
    #pragma unroll
    for (U d=1;d<32;d*=2) {
        const U y=simd_shuffle_up(x,d);
        if (lane>=d) x+=y;
    }
    if (lane==31) sums[t>>5]=x;
    syncGroup();
    offset=x-n;
    U total=0;
    #pragma unroll
    for (U i=0;i<8;++i) {
        if (i<t/32) offset+=sums[i];
        total+=sums[i];
    }
    return total;
}
inline U aligned(U n) { return (n+3u)&~3u; }
} // namespace gsc_model_io

// Caller allocates 36*rows bytes of output and a separate 4-byte length.
// An invalid source table produces length zero. Read the entire input table
// before writing, so aux may also be the byte view of the table itself.
struct gsc_model_packArgs {
    device const ushort* table;
    alignas(8) uint rows;
    device uchar* aux;
    device uint* length;
};
GSC_KERNEL(gsc_model_pack) {
    auto [table, rows, aux, length] = args;
    threadgroup uint votes[8];
    using namespace gsc_model_io;
    if (gid) return;
    const U t=tid;
    if (groupSize!=256 || !rows || rows>256) {
        if (!t) *length=0;
        return;
    }
    threadgroup U sums[8];
    U nonzero=0,last=0,total=0,bytes=0;
    H values[alphabet];
    #pragma unroll
    for (U j=0;j<alphabet;++j) {
        const U x=t<rows?table[t*alphabet+j]:0;
        values[j]=H(x);
        total+=x;
        nonzero+=U(x!=0);
        if (x) last=j;
        if (j) bytes+=U(x>=128);
    }
    if (groupAny(t<rows && total!=target, votes, tid, groupSize)) {
        if (!t) *length=0;
        return;
    }
    const U n=nonzero>1 ? last+bytes : 0;
    U offset;
    const U used=rows+scan(tid,n,sums,offset);
    if (!t) *length=aligned(used);
    if (t<3 && used+t<aligned(used)) aux[used+t]=0;
    if (t>=rows) return;
    aux[t]=B(n?17+n:last);
    U pos=rows+offset;
    #pragma unroll
    for (U j=1;j<alphabet;++j) {
        if (n && j<=last) {
            const U f=values[j];
            aux[pos++]=B((f&127)|(f>=128?128:0));
            if (f>=128) aux[pos++]=B(f>>7);
        }
    }
}

// The caller verifies that aux has length bytes and table has 18*rows
// elements. Input and output need not be adjacent in the frame. Discard all
// output on error. Only validated rows are written, after all reads finish.
struct gsc_model_unpackArgs {
    device const uchar* aux;
    alignas(8) uint length;
    alignas(8) uint rows;
    device ushort* table;
    device uint* error;
};
GSC_KERNEL(gsc_model_unpack) {
    auto [aux, length, rows, table, error] = args;
    threadgroup uint votes[8];
    using namespace gsc_model_io;
    if (gid) return;
    const U t=tid;
    if (groupSize!=256 || !rows || rows>256 || (length&3) ||
        length<rows || length>aligned(rows*(1+maxRow))) {
        if (!t) setBits(error,8u);
        return;
    }
    threadgroup U sums[8];
    const U tag=t<rows?aux[t]:0;
    const U n=tag<alphabet?0:tag-17;
    U offset;
    const U used=rows+scan(tid,n,sums,offset);
    if (groupAny(n>maxRow || aligned(used)!=length, votes, tid, groupSize)) {
        if (!t) setBits(error,8u);
        return;
    }
    // Tag lengths are now known to fit. Unused high bytes are canonical.
    bool bad=t<3 && used+t<length && aux[used+t]!=0;
    U pos=rows+offset,end=pos+n;
    U sum=0,last=0,positive=0;
    H values[alphabet];
    #pragma unroll
    for (U j=1;j<alphabet;++j) {
        U value=0;
        if (!n) {
            value=tag==j?target:0;
        } else if (pos<end) {
            const U b=aux[pos++];
            value=b&127;
            if (b&128) {
                if (pos==end) bad=true;
                else {
                    const U high=aux[pos++];
                    bad|=high==0 || high>31;
                    value|=high<<7;
                }
            }
            last=value;
        }
        positive+=U(value!=0);
        sum+=value;
        values[j]=H(value);
    }
    // Reject extra words, an encoded trailing zero, an overfull histogram
    // or a one-symbol row encoded in the long form.
    bad|=n && (pos!=end || last==0 || sum>target ||
                positive+U(sum<target)<2);
    values[0]=H(target-sum);
    if (groupAny(bad, votes, tid, groupSize)) {
        if (!t) setBits(error,8u);
        return;
    }
    if (t<rows) {
        #pragma unroll
        for (U j=0;j<alphabet;++j) table[t*alphabet+j]=values[j];
    }
}
