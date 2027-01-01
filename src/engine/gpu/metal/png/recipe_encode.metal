namespace mica_png {
// The second checksum covers the exact compressed stream, including its
// final partial byte. The zlib trailer independently checks the plaintext.
inline U checksum(device const Byte* p,U bytes,threadgroup U* scratch,U tid){
    U lane=tid;
    D a=0,b=0;
    for(U i=lane;i<bytes;i+=256){
        U v=p[i];a+=v;b+=D(bytes-i)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U i=16;i;i>>=1){
        x+=simd_shuffle_xor(x,i);
        y+=simd_shuffle_xor(y,i);
    }
    if(!(lane&31)){scratch[lane/32]=x;scratch[8+lane/32]=y;}
    syncGroup();
    U value=0;
    if(!lane){
        x=1;y=bytes;
        for(int i=0;i<8;++i){x+=scratch[i];y+=scratch[i+8];}
        value=(x%65521)|((y%65521)<<16);
    }
    syncGroup();
    return value;
}
}

struct mica_png_selectArgs {
    device const uint* keep;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_select) {
    auto [keep, status, count] = args;
    uint i=gid*groupSize+tid;
    if(i<count&&!keep[i]&&!status[i].code)status[i].code=mica_png::notSupported;
}
struct mica_png_profileArgs {
    device const mica_png::Job* jobs;
    device const uint* tokens;
    device const mica_png::Status* status;
    device mica_png::Profile* stats;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_profile) {
    auto [jobs, tokens, status, stats, count] = args;
    using namespace mica_png;
    U id=gid/128;
    if(id>=count||status[id].code)return;
    Job j=jobs[id];
    U matches=0,shorts=0,nonRun=0;
    for(U p=(gid%128)*groupSize+tid;p<j.size;p+=groupSize*128){
        U truth=tokens[j.output+p];
        if(!truth||truth==mica_png::all)continue;
        ++matches;
        shorts+=((truth>>16)&32767)<4;
        nonRun+=(truth&65535)!=1;
    }
    for(U d=16;d;d>>=1){
        matches+=simd_shuffle_down(matches,d);
        shorts+=simd_shuffle_down(shorts,d);
        nonRun+=simd_shuffle_down(nonRun,d);
    }
    if(!(tid&31)&&matches){
        addWord(&stats[id].matches,matches);
        addWord(&stats[id].shorts,shorts);
        addWord(&stats[id].nonRun,nonRun);
    }
}
struct mica_png_modelArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Profile* stats;
    device mica_png::Forecast* models;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_model) {
    auto [idat, jobs, stats, models, count] = args;
    using namespace mica_png;
    U id=gid*groupSize+tid;
    if(id>=count)return;
    Profile s=stats[id];
    U flevel=idat[jobs[id].input+1]>>6;
    U kind=!s.matches?0:!s.nonRun?1:s.shorts*5>s.matches?3:6;
    U level=flevel==3?9:6;
    // Six-byte matches are common in filtered RGB(A). A longer search
    // reduces the explicit corrections needed for exact IDAT replay.
    // The depth is part of the existing model, not a decoder-side default.
    U depth=(level==9 || kind==6)?32u:16u;
    models[id]={kind,depth,kind<3||flevel==0?0u:level==9?259u:16u,level};
}
struct mica_png_costArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const uchar* raw;
    device const uint* tokens;
    device const uint* predicted;
    device const mica_png::Block* blocks;
    device mica_png::Status* status;
    device const mica_png::Forecast* models;
    device uint* lengths;
    device mica_png::Portion* parts;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_cost) {
    auto [idat, jobs, raw, tokens, predicted, blocks, status, models, lengths, parts, count] = args;
    using namespace mica_png;
    U id=gid/128;
    if(id>=count||groupSize!=32*partitions)return;
    threadgroup Portion summaries[partitions];
    threadgroup U invalid;
    if(!tid)invalid=addWord(&status[id].code,0u);
    syncGroup();
    if(invalid)return;
    U warp=tid>>5,lane=tid&31;
    Job j=jobs[id];
    Stream stream{idat+j.input+2,j.bytes-6};
    for(U k=gid%128;k<status[id].count;k+=128){
        Block r=blocks[j.index+k];
        if(r.limit-r.source>maxReplayBlock){
            if(!tid)compareWord(&status[id].code,0u,U(notSupported));
            return;
        }
        bool need=(stream.peek(r.begin)&6)&&models[id].kind;
        if(need){
            Block part=partOf(r,warp);
            Portion s=differences<false>(raw+j.output,j.size,tokens+j.output,predicted+j.output,
                                         models[id].lazy,part,nullptr,part.source);
            if(!lane)summaries[warp]=s;
        }
        syncGroup();
        if(!tid){
            U previous=r.source,cost=0;
            if(need)for(U i=0;i<partitions;++i){
                Portion s=summaries[i];
                parts[(j.index+k)*partitions+i]={0,previous,0,cost};
                if(s.bytes){
                    cost+=s.bytes-bytesFor((s.first-partOf(r,i).source)*2)+bytesFor((s.first-previous)*2);
                    previous=s.previous;
                }
            }
            if(cost>maxReplayEdits)compareWord(&status[id].code,0u,U(notSupported));
            else lengths[j.index+k]=((r.body-r.begin+7)>>3)+cost;
        }
        syncGroup();
    }
}
struct mica_png_layoutArgs {
    device const mica_png::Job* jobs;
    device const mica_png::Plane* planes;
    device mica_png::Status* status;
    device uint* offsets;
    device mica_png::Slice* slices;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_layout) {
    auto [jobs, planes, status, offsets, slices, count] = args;
    using namespace mica_png;
    U id=gid*groupSize+tid;
    if(id>=count)return;
    Job j=jobs[id];Plane p=planes[id];
    U n=status[id].count;
    D size=prefixBytes+p.height+D(n)*blockBytes;
    if(!status[id].code){
        for(U k=0;k<n;++k){
            size+=offsets[j.index+k];
            offsets[j.index+k]=U(size);
        }
        if(size>(1u<<29))status[id].code=noSpace;
    }
    slices[id]={status[id].code,p.pixels,0,status[id].code?0u:U(size)};
}
struct mica_png_offsetsArgs {
    device mica_png::Slice* slices;
    device uint* total;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_offsets) {
    auto [slices, total, count] = args;
    using namespace mica_png;
    if(gid||tid)return;
    U offset=0;
    for(U id=0;id<count;++id){
        if(slices[id].recipeBytes>(1u<<29)-offset){
            slices[id].status=noSpace;slices[id].recipeBytes=0;
        }
        slices[id].recipeOffset=offset;offset+=slices[id].recipeBytes;
    }
    *total=offset;
}
struct mica_png_headerArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Plane* planes;
    device const uchar* filters;
    device const mica_png::Status* status;
    device const mica_png::Forecast* models;
    device const mica_png::Slice* slices;
    device uchar* recipes;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_header) {
    auto [idat, jobs, planes, filters, status, models, slices, recipes, count] = args;
    using namespace mica_png;
    U id=gid,lane=tid;
    if(id>=count||groupSize!=256||slices[id].status)return;
    Job j=jobs[id];Plane p=planes[id];
    device const Byte* z=idat+j.input;
    device Byte* out=recipes+slices[id].recipeOffset;
    threadgroup U sums[16];
    U digest=checksum(z,j.bytes,sums,tid);
    if(!lane){
        put32(out,mpr);put32(out+4,j.bytes);put32(out+8,j.size);
        put32(out+12,status[id].count);put32(out+16,packModel(models[id]));
        U used=status[id].bits&7,pad=used?z[j.bytes-5]&(~0u<<used):0;
        put32(out+20,z[0]|U(z[1])<<8|pad<<16);
        put32(out+24,load32(z+j.bytes-4));put32(out+28,digest);
    }
    for(U y=lane;y<p.height;y+=256)out[prefixBytes+y]=filters[p.filters+y];
}
struct mica_png_recordArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Plane* planes;
    device const uchar* raw;
    device const uint* tokens;
    device const uint* predicted;
    device const mica_png::Block* blocks;
    device const mica_png::Status* status;
    device const mica_png::Forecast* models;
    device const uint* offsets;
    device const mica_png::Portion* parts;
    device const mica_png::Slice* slices;
    device uchar* recipes;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_record) {
    auto [idat, jobs, planes, raw, tokens, predicted, blocks, status, models, offsets, parts, slices, recipes, count] = args;
    using namespace mica_png;
    U id=gid/128,lane=tid,warp=lane>>5;
    if(id>=count||slices[id].status||groupSize!=32*partitions)return;
    Job j=jobs[id];
    U n=status[id].count,head=prefixBytes+planes[id].height;
    Stream stream{idat+j.input+2,j.bytes-6};
    device Byte* out=recipes+slices[id].recipeOffset;
    for(U k=gid%128;k<n;k+=128){
        Block r=blocks[j.index+k];
        U off=k?offsets[j.index+k-1]:head+n*blockBytes;
        U header=r.body-r.begin,bytes=(header+7)>>3;
        if(!lane){
            device Byte* desc=out+head+k*blockBytes;
            put32(desc,r.end);put32(desc+4,r.limit);put32(desc+8,header);put32(desc+12,offsets[j.index+k]);
        }
        for(U i=lane;i<bytes;i+=32*partitions){
            U v=stream.peek(r.begin+i*8);
            if(i+1==bytes&&(header&7))v=low(v,header&7);
            out[off+i]=Byte(v);
        }
        if((stream.peek(r.begin)&6)&&models[id].kind){
            Portion seg=parts[(j.index+k)*partitions+warp];
            differences<true>(raw+j.output,j.size,tokens+j.output,predicted+j.output,
                              models[id].lazy,partOf(r,warp),out+off+bytes+seg.offset,seg.previous);
        }
    }
}
