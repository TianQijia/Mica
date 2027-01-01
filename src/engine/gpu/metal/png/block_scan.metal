// Optional parallel discovery of dynamic block headers. Nothing reaches
// output until exact bit offsets form a complete BFINAL-terminated chain.
namespace mica_png {
struct Candidate { U job,bit; };
inline U weight(U len){return (128u>>len)&127u;}
inline bool possible(U a,U b,U c,U shift){
    U h=a>>shift;
    if((h&6)!=4||((h>>3)&31)>29||((h>>8)&31)>29)return false;
    const U n=4+((h>>13)&15);
    U l=low(funnel(a,b,shift+17),3*min(10u,n));
    U r=low(funnel(b,c,shift+15),3*(max(10u,n)-10));
    U sum=0;
    #pragma unroll
    for(U i=0;i<10;++i)sum+=weight((l>>(3*i))&7);
    #pragma unroll
    for(U i=0;i<9;++i)sum+=weight((r>>(3*i))&7);
    return sum==128;
}
}
// grid.x = N*128. All histograms and result counters start at zero.
struct mica_png_scanArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device mica_png::Candidate* results;
    device uint* counts;
    alignas(8) uint maxCandidates;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_scan) {
    auto [idat, jobs, results, counts, maxCandidates, count] = args;
    using namespace mica_png;
    U jobId=gid/128;
    if(jobId>=count)return;
    Job j=jobs[jobId];
    if(j.bytes<8||j.bytes>(1u<<29)||j.input>mica_png::all-j.bytes)return;
    Stream s{idat+j.input+2,j.bytes-6};
    for(U byte=(gid%128)*groupSize+tid;byte<s.n;byte+=groupSize*128){
        U a=s.word(byte),b=s.word(byte+4),c=s.word(byte+8);
        U mask=!byte?1:0;
        // BTYPE=10 is a necessary condition at every dynamic header.
        // At most four such starts fit in eight adjacent bit positions.
        U starts=((a>>2)&~(a>>1))&255;
        while (starts) {
            U k=ctz(starts);
            if (possible(a,b,c,k)) mask|=1u<<k;
            starts&=starts-1;
        }
        if(mask){
            U at=addWord(counts,popcount(mask));
            while(mask){
                if(at<maxCandidates)results[at]={jobId,8*byte+U(firstSet(mask)-1)};
                ++at;mask&=mask-1;
            }
        }
    }
}
namespace mica_png {
// The candidate scan rejects incomplete code-length alphabets. Check
// remaining hypotheses independently per lane. Only the real data parser
// needs full literal and distance decode tables.
inline bool checkHeader(Stream s,U bit) {
    if (bit>s.limit() || s.limit()-bit<14) return false;
    const U h=s.peek(bit);
    const U nl=257+(h&31),nd=1+((h>>5)&31),nc=4+((h>>10)&15);
    bit+=14;
    if (nl>286 || nd>30 || s.limit()-bit<3*nc) return false;
    constexpr Byte order[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    Byte sizes[19]={},table[128];
    U counts[8]={},next[8]={};
    for (U i=0;i<nc;++i) {
        U len=s.peek(bit)&7;
        bit+=3;
        sizes[order[i]]=Byte(len);
        ++counts[len];
    }
    U code=0;
    for (U len=1;len<=7;++len) {
        next[len]=code;
        code=(code+counts[len])*2;
        if (code>(2u<<len)) return false;
    }
    if (code!=256) return false;
    for (U i=0;i<19;++i) {
        U len=sizes[i];
        if (!len) continue;
        U first=reverse_bits(next[len]++)>>(32-len);
        for (U j=first;j<128;j+=1u<<len) table[j]=Byte((i<<3)|len);
    }
    U pos=0,previous=0,weight=0,dist=0;
    while (pos<nl+nd) {
        U bits=s.peek(bit), entry=table[bits&127], width=entry&7, sym=entry>>3;
        U reps=1;
        if (sym<16) previous=sym;
        else {
            if (sym==16 && !pos) return false;
            U extra=sym==16?2:sym==17?3:7;
            reps=(sym==18?11:3)+low(bits>>width,extra);
            if (sym!=16) previous=0;
            width+=extra;
        }
        if (width>s.limit()-bit || reps>nl+nd-pos) return false;
        bit+=width;
        if (previous) {
            U literals=pos<nl?min(reps,nl-pos):0;
            weight+=literals<<(15-previous);
            dist+=(reps-literals)<<(15-previous);
            if (weight>32768 || dist>32768) return false;
        } else if (pos<=256 && pos+reps>256) return false;
        pos+=reps;
        if (pos>=nl && weight!=32768 && weight!=16384) return false;
    }
    return !dist || dist==32768 || dist==16384;
}
}

struct mica_png_validateArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Candidate* candidates;
    device mica_png::Candidate* accepted;
    device uint* counts;
    alignas(8) uint maxCandidates;
    alignas(8) uint maxAccepted;
};
GSC_KERNEL(mica_png_validate) {
    auto [idat, jobs, candidates, accepted, counts, maxCandidates, maxAccepted] = args;
    using namespace mica_png;
    U i=gid*groupSize+tid;
    if(i>=counts[0] || i>=maxCandidates) return;
    Candidate c=candidates[i];
    Job j=jobs[c.job];
    Stream s{idat+j.input+2,j.bytes-6};
    if(c.bit && !checkHeader(s,c.bit+3)) return;
    U at=addWord(counts+1,1u);
    if(at<maxAccepted)accepted[at]=c;
}
namespace mica_png {
// Each block is parsed independently of its 32 KiB LZ history. Its densely
// packed tokens are written to pages before its true output offset is known.
constant constexpr U pageSize=512;
constant constexpr U staged=0xfffffff0u;
// Stored DEFLATE blocks need only the validated byte range in their node.
// Regular pages have at most 512 tokens so this tag is unambiguous.
constant constexpr U literalPage=0xffffffffu;
struct Page {
    U node,position,count,unused;
    U token[pageSize];
};
struct Node {
    U job,begin,body,end,bytes,tokens,chain,offset;
};
struct Stash {
    device Page* pages;
    device U* counts;
    U node,capacity;
    U current=all,used=0;
    inline void finish(){
        if(!laneId()&&current!=all)pages[current].count=used;
    }
    inline U submit(U pos,U begin,U length,U code,U dist,U token){
        U lane=laneId();
        U mask=ballot(length!=0),add=popcount(mask);
        if(!mask)return ok;
        if(current==all||used+add>pageSize){
            finish();
            current=from(!lane?addWord(counts+2,1u):0,0);
            if(current>=capacity)return indexFull;
            if(!lane){
                pages[current].node=node;
                pages[current].position=pos;
                pages[current].count=0;
            }
            used=0;
        }
        if(length)pages[current].token[used+popcount(mask&((1u<<lane)-1))]=dist?token:code;
        used+=add;
        return ok;
    }
};
}
namespace mica_png {
// Decode many independent dynamic blocks concurrently. The byte-link
// arena is still unused during parsing and can hold the immutable tables.
struct Codebook {
    ushort lit[512], dist[128], sym[320];
    ushort count[32], first[32], base[32];
    uint bit;
};
static_assert(sizeof(Codebook)<=2304);
inline U readSymbol(device const Codebook* t, U bits, bool distance) {
    U entry=distance?t->dist[bits&127]:t->lit[bits&511];
    if (entry) return entry;
    U rev=reverse_bits(bits);
    for (U w=distance?8u:10u; w<=15; ++w) {
        U j=(distance?16:0)+w;
        U v=(rev>>(32-w))-t->first[j];
        if (v<t->count[j]) return w|(U(t->sym[t->base[j]+v])<<4);
    }
    return 0;
}
}

struct mica_png_tablesArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Candidate* accepted;
    device mica_png::Codebook* book;
};
GSC_KERNEL(mica_png_tables) {
    using namespace mica_png;
    auto c=args.accepted[gid];
    auto j=args.jobs[c.job];
    auto t=args.book+gid;
    if(!tid)t->bit=0;
    Stream s{args.idat+j.input+2,j.bytes-6};
    U bit=c.bit+3;
    if(bit>s.limit() || (s.peek(c.bit)&6)!=4)return;
    threadgroup Tables tree;
    if(!tree.prepare(s,2,bit))return;
    for(U i=tid;i<512;i+=32)t->lit[i]=ushort(tree.lit.lookup[i]);
    for(U i=tid;i<128;i+=32)t->dist[i]=ushort(tree.dist.lookup[i]);
    // Only populated symbols and positive code lengths are initialized.
    const U nl=tree.lit.base[15]+tree.lit.count[15],nd=tree.dist.base[15]+tree.dist.count[15];
    for(U i=tid;i<nl;i+=32)t->sym[i]=ushort(tree.lit.symbols[i]);
    if(tid<nd)t->sym[288+tid]=ushort(tree.dist.symbols[tid]);
    U k=tid&15;
    if(!tid)t->bit=bit;
    if(!k)return;
    t->count[tid]=ushort(tid<16?tree.lit.count[k]:tree.dist.count[k]);
    t->first[tid]=ushort(tid<16?tree.lit.first[k]:tree.dist.first[k]);
    t->base[tid]=ushort(tid<16?tree.lit.base[k]:288+tree.dist.base[k]);
}

struct mica_png_fastparseArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device mica_png::Candidate* accepted;
    device mica_png::Node* nodes;
    device mica_png::Page* pages;
    device uint* buckets;
    device uint* counts;
    device const mica_png::Codebook* books;
    alignas(8) uint total;
    alignas(8) uint maxPages;
};
GSC_KERNEL(mica_png_fastparse) {
    using namespace mica_png;
    auto [idat,jobs,accepted,nodes,pages,buckets,counts,books,total,maxPages]=args;
    U id=gid*groupSize+tid;
    if(id>=total)return;
    device const Codebook* table=books+id;
    U start=table->bit;
    if(!start)return;
    Candidate c=accepted[id]; Job j=jobs[c.job];
    Stream s{idat+j.input+2,j.bytes-6};
    bool final=s.peek(c.bit)&1;
    nodes[id].offset=mica_png::all;
    // The cooperative pass skips this dynamic hypothesis. A following
    // fixed or stored block reuses its slot with the high job bit set.
    accepted[id].bit=mica_png::all;
    U page=mica_png::all,bit=start,pos=0;
    for(U nt=0;nt<131072;++nt) {
        U bits=s.peek(bit),entry=readSymbol(table,bits,false);
        U code=entry>>4,span=entry&15;
        if(!span||code>285||span>s.limit()-bit)return;
        bit+=span;
        if(code==256) {
            if(nt)pages[page].count=1+((nt-1)&511);
            U link=exchangeWord(buckets+((j.input+(c.bit>>3))>>8),id);
            nodes[id]={c.job,c.bit,start,bit,pos,nt,link,mica_png::all};
            if (!final && bit+3<=s.limit() && (s.peek(bit)&6)!=4)
                accepted[id]={c.job|0x80000000u,bit};
            return;
        }
        U token=code,n=1;
        if(code>256) {
            U extra=code<265||code==285?0:(code-261)>>2;
            n=code<265?code-254:code==285?258:
              3+((4+((code-265)&3))<<extra)+low(bits>>span,extra);
            bit+=extra;
            if(bit>s.limit())return;
            U value=readSymbol(table,s.peek(bit),true);
            U key=value>>4,k=value&15;
            if(!k||key>29)return;
            bit+=k;
            U dBits=key<4?0:(key>>1)-1;
            U dist=key<4?key+1:1+((2+(key&1))<<dBits)+low(s.peek(bit),dBits);
            bit+=dBits;
            if(bit>s.limit())return;
            token=((n-2)<<16)|dist|(code==284&&n==258?0x80000000u:0);
        }
        if(n>j.size-pos)return;
        if(!(nt&511)){
            if(nt)pages[page].count=512;
            page=addWord(counts+2,1u);
            if(page>=maxPages)return;
            pages[page].node=id;
            pages[page].count=0;
            pages[page].position=pos;
        }
        pages[page].token[nt&511]=token;
        pos+=n;
    }
}

// grid.x = accepted headers, block.x = 32. A non-dynamic block following a
// dynamic one is parsed by the preceding SIMD group. Ignore failed hypotheses.
struct mica_png_parseArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Candidate* accepted;
    device mica_png::Node* nodes;
    device mica_png::Page* pages;
    device uint* buckets;
    device uint* counts;
    alignas(8) uint maxNodes;
    alignas(8) uint maxPages;
};
GSC_KERNEL(mica_png_parse) {
    auto [idat, jobs, accepted, nodes, pages, buckets, counts, maxNodes, maxPages] = args;
    using namespace mica_png;
    if(gid>=counts[1]||gid>=maxNodes||groupSize!=32)return;
    Candidate c=accepted[gid];
    if(c.bit==mica_png::all)return;
    bool continued=c.job>>31;
    c.job&=0x7fffffffu;
    Job j=jobs[c.job];
    Stream s{idat+j.input+2,j.bytes-6};
    U node=gid,bit=c.bit,lane=tid,budget=65536;
    threadgroup Tables t;
    for(U part=0;part<2048&&bit<=s.limit()&&s.limit()-bit>=3;++part){
        U h=s.peek(bit),kind=(h>>1)&3,begin=bit;
        if(kind==3||(part&&kind==2))break;
        if(part || continued){
            node=counts[1]+from(!lane?addWord(counts+3,1u):0,0);
            if(node>=maxNodes)return;
        }
        if(!lane)nodes[node].offset=mica_png::all;
        bit+=3;
        U body,pos=0,nt=0;
        Stash writer{pages,counts,node,maxPages};
        if(kind==0){
            bit=(bit+7)&~7u;
            if(s.limit()-bit<32)return;
            U f=s.word(bit/8);
            bit+=32;body=bit;nt=pos=f&65535;
            if((f>>16)!=(nt^65535u)||nt>j.size||s.limit()-bit<nt*8)return;
            if(!budget)return;
            --budget;
            if(nt){
                U page=from(!lane?addWord(counts+2,1u):0,0);
                if(page>=maxPages)return;
                if(!lane){
                    pages[page].node=node;
                    pages[page].position=0;
                    pages[page].count=literalPage;
                }
            }
            bit+=8*nt;
        }else{
            if(!t.prepare(s,kind,bit))return;
            body=bit;
            if(decode(t,s,bit,j.size,pos,nt,budget,writer)!=ok)return;
        }
        writer.finish();
        if(!lane){
            U link=exchangeWord(buckets+((j.input+(begin>>3))>>8),node);
            nodes[node]={c.job,begin,body,bit,pos,nt,link,mica_png::all};
        }
        if(h&1)break;
        syncLanes();
    }
}
// One coordinator per stream accepts only adjacent EOB-to-BFINAL chains.
// A missing or over-budget chain leaves the state at zero for direct decode.
struct mica_png_chainArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device mica_png::Node* nodes;
    device const uint* buckets;
    device uint* counts;
    device mica_png::Block* blocks;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_chain) {
    auto [idat, jobs, nodes, buckets, counts, blocks, status, count] = args;
    using namespace mica_png;
    U id=gid;
    if(id>=count||tid)return;
    Job j=jobs[id];
    status[id]={0,0,0,0};
    if(j.bytes<8||j.bytes>(1u<<29)||!j.size||j.size>0x40008000u||
       j.input>mica_png::all-j.bytes||j.output>mica_png::all-j.size||j.index>mica_png::all-j.capacity){
        status[id].code=bounds;return;
    }
    device const Byte* z=idat+j.input;
    if((z[0]&15)!=8||z[0]>120||(z[1]&32)||((z[0]*256u+z[1])%31)){
        status[id].code=zlibHeader;return;
    }
    Stream s{z+2,j.bytes-6};
    U at=0,pos=0,k=0,total=0;
    while(at<s.limit()&&(!blocks||k<j.capacity)){
        U ref=buckets[(j.input+(at>>3))>>8];
        while(ref!=mica_png::all&&(nodes[ref].job!=id||nodes[ref].begin!=at))ref=nodes[ref].chain;
        if(ref==mica_png::all)break;
        device Node& x=nodes[ref];
        if(x.bytes>j.size-pos||x.end<=at||x.end>s.limit())break;
        if(blocks)blocks[j.index+k]={at,x.body,x.end,pos,pos+x.bytes};
        x.offset=pos;
        ++k;pos+=x.bytes;total+=x.tokens;
        bool last=s.peek(at)&1;
        at=x.end;
        if(last){
            if(pos==j.size&&(at+7)/8==s.n){status[id]={staged,k,total,at};return;}
            break;
        }
    }
    addWord(counts+4,1u);
}
// A literal is marked by bit 31. Every other value points to a strictly
// earlier byte of the same file. Overlap collapses to the repeated seed.
struct mica_png_expandArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const mica_png::Node* nodes;
    device const mica_png::Page* pages;
    device uint* links;
    device uint* tokens;
    device mica_png::Status* status;
    device const uint* counts;
    alignas(8) uint maxPages;
};
GSC_KERNEL(mica_png_expand) {
    auto [idat, jobs, nodes, pages, links, tokens, status, counts, maxPages] = args;
    using namespace mica_png;
    U pg=gid,lane=laneId();
    if(pg>=counts[2]||pg>=maxPages||groupSize!=32)return;
    device const Page& page=pages[pg];
    if(!page.count)return;
    Node node=nodes[page.node];
    if(node.offset==mica_png::all)return;
    Job j=jobs[node.job];
    if(from(!lane?addWord(&status[node.job].code,0u):0,0)!=staged)return;
    device U* out=links+j.output;
    if(tokens)tokens+=j.output;
    U offset=node.offset+page.position;
    if(page.count==literalPage){
        // parse checked LEN/NLEN, alignment and input bounds. chain checked
        // the output extent and adjacency before marking the stream staged.
        device const Byte* bytes=idat+j.input+2+(node.body>>3);
        for(U k=lane;k<node.bytes;k+=32){
            if(tokens)tokens[offset+k]=0;
            out[offset+k]=0x80000000u|bytes[k];
        }
        return;
    }
    U window=256u<<(idat[j.input]>>4);
    for(U i=0;i<page.count;i+=32){
        U n=i+lane,word=n<page.count?page.token[n]:0;
        U dist=word<256?0:word&65535;
        U len=n>=page.count?0:dist?((word>>16)&32767)+2:1;
        U sum=inclusive(len),begin=offset+sum-len;
        if(simd_any(dist>begin||dist>window)){
            if(!lane)exchangeWord(&status[node.job].code,U(mica_png::distance));
            return;
        }
        if(len){
            if(tokens)tokens[begin]=dist?word:0;
            if(!dist)out[begin]=0x80000000u|word;
            else for(U k=0;k<len;++k)out[begin+k]=begin-dist+(k<dist?k:k%dist);
        }
        offset+=from(sum,31);
    }
}
// Only the owner of a byte updates its link. A device-scope relaxed load
// observes either the previous ancestor or a closer path to the same byte.
// Newly shortened paths are also available to later passes on the stream.
struct mica_png_resolveArgs {
    device const mica_png::Job* jobs;
    device uint* links;
    alignas(8) uint round;
    device uchar* filtered;
    device const mica_png::Status* status;
    device uint* counts;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_resolve) {
    auto [jobs, links, round, filtered, status, counts, count] = args;
    threadgroup uint votes[8];
    using namespace mica_png;
    U id=gid/128;
    if(id>=count||status[id].code!=staged)return;
    Job j=jobs[id];
    device U* map=links+j.output;
    bool againNeeded=false;
    for(U p=(gid%128)*groupSize+tid;p<j.size;p+=groupSize*128){
        U val=map[p];
        if(val>=0x80000000u){
            if(!round)filtered[j.output+p]=Byte(val);
            continue;
        }
        #pragma unroll 2
        for(int k=0;k<8&&val<0x80000000u;++k)
            val=metal::atomic_load_explicit((device atomic_uint*)(map+val),memory_order_relaxed);
        metal::atomic_store_explicit((device atomic_uint*)(map+p),val,memory_order_relaxed);
        if(val>=0x80000000u)filtered[j.output+p]=Byte(val);
        else againNeeded=true;
    }
    if(groupAny(againNeeded, votes, tid, groupSize)&&!tid)exchangeWord(counts+5,1u);
}
// One thread finalizes each stream's parallel Adler sums.
struct mica_png_checkArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device const uint* sums;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_check) {
    auto [idat, jobs, sums, status, count] = args;
    using namespace mica_png;
    U id=gid*groupSize+tid;
    if(id>=count||status[id].code!=staged)return;
    Job j=jobs[id];
    device const Byte* end=idat+j.input+j.bytes-4;
    U expected=(U(end[0])<<24)|(U(end[1])<<16)|(U(end[2])<<8)|end[3];
    status[id].code=sumValue(sums+4*id,j.size)==expected?ok:adlerMismatch;
}
