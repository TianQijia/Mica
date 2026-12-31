// GSC1 predictive region entry points. The rANS state updates are shared.
namespace gsc_pred {
struct gsc_pred_encodeArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const Record* records;
    device const U* model;
    device B* slots;
    device U* sizes;
    alignas(8) U width;
};
GSC_KERNEL(gsc_pred_encode) {
    auto [src, W, Ht, channels, records, model, slots, sizes, width] = args;
    encodeRegion(tid,gid,src,W,Ht,channels,records,model,slots,sizes,width);
}

struct gsc_pred_compactArgs {
    device const B* slots;
    device U* frame;
};
GSC_KERNEL(gsc_pred_compact) {
    auto [slots, frame] = args;
    device const U* offsets=frame+gsc_layout::headerBytes/4+frame[8]/4;
    device B* payload=reinterpret_cast<device B*>(frame+gsc_layout::headerBytes/4+frame[8]/4+frame[7]+1);
    if (gid>=frame[7]) return;
    U i=gid, a=offsets[i], n=offsets[i+1]-a;
    U start=frame[1]==gsc_layout::indexed ? i*(fitWidth*height+4) :
            (i+1)*pitch(frame[1]==gsc_layout::regression?fitWidth:medWidth)-n;
    for (U j=tid;j<n;j+=groupSize) payload[a+j]=slots[start+j];
}

struct gsc_pred_decodeArgs {
    device const B* payload;
    alignas(8) U length;
    device const U* offsets;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const U* lookup;
    device B* dst;
    device U* error;
};
GSC_KERNEL(gsc_pred_decode) {
    auto [payload, length, offsets, W, Ht, channels, lookup, dst, error] = args;
    if (channels==3) decodeRegion<History,3>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
    else decodeRegion<History,4>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
}
} // namespace gsc_pred
