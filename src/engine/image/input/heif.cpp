#include "readers.hpp"

namespace shp::input {
namespace {
// A HEIF auxiliary image may carry alpha, a depth map or a gain map. WIC
// can expose a color frame for all of these, even when the associated plane
// is unavailable. Only a single straight alpha link to the primary image
// can be represented by the separate WIC alpha transform.
struct HeifItems {
    uint32_t primary=0,master=0;
    bool alpha=false,other=false;
    bool straightAlpha() const {
        if(!other && !alpha && !master)return false;
        require(!other && alpha && master && master==primary,
                "HEIF / AVIF 使用预乘透明度或含不支持的附加影像，请保留原件");
        return true;
    }
    void type(const B* p,size_t n) {
        // Include the terminating NUL in the match. HEVC and AV1 encoders
        // use different, standardized auxiliary-type identifiers.
        constexpr char hevc[]="urn:mpeg:hevc:2015:auxid:1";
        constexpr char av1[]="urn:mpeg:mpegB:cicp:systems:auxiliary:alpha";
        if(alpha || n<4 || be(p)!=0 ||
           !((n>=4+sizeof(hevc) && !std::memcmp(p+4,hevc,sizeof(hevc))) ||
             (n>=4+sizeof(av1) && !std::memcmp(p+4,av1,sizeof(av1)))))other=true;
        else alpha=true;
    }
};

// Check HEIF/AVIF container properties before a system decoder can reduce precision.
// Parse only box lengths and the format-specific fields we need.
void inspectBoxes(const B* p,size_t size,HeifItems& items,unsigned level=0,unsigned version=0) {
    while(size) {
        require(size>=8);
        const auto* key=p+4;
        uint64_t bytes=be(p);
        unsigned header=8;
        if(bytes==0) bytes=size;
        else if(bytes==1) {
            require(size>=16);
            bytes=(uint64_t(be(p+8))<<32)|be(p+12);
            header=16;
        }
        require(bytes>=header && bytes<=size);
        const auto* q=p+header;
        size_t n=size_t(bytes-header);
        if(level==0) {
            require(!tag(key,"moov"),multi);
            if(tag(key,"ftyp")) {
                for(size_t k=0;k+4<=n;k+=4) if(k!=4)
                    require(!tag(q+k,"avis") && !tag(q+k,"msf1"),multi);
            }
            if(tag(key,"meta")) { require(n>=4); inspectBoxes(q+4,n-4,items,1); }
        } else if(level==1 && tag(key,"pitm")) {
            if(n>=6 && q[0]==0)items.primary=unsigned(q[4])*256+q[5];
            else if(n>=8 && q[0]==1)items.primary=be(q+4);
        } else if((level==1 && tag(key,"iprp")) || (level==2 && tag(key,"ipco"))) {
            inspectBoxes(q,n,items,level+1);
        } else if(level==1 && tag(key,"iinf")) {
            const size_t skip=n>=4 && q[0]==0 ? 6 : 8;
            if(n>=skip) inspectBoxes(q+skip,n-skip,items,5);
        } else if(level==5 && tag(key,"infe")) {
            // ISO 21496-1 HDR gain-map derived items carry item_type "tmap"
            // without an auxl/auxC box. Reject so gain maps are not stripped.
            const size_t typeAt=n>=4 && q[0]==2 ? 8 : n>=4 && q[0]==3 ? 10 : 0;
            if(typeAt && n>=typeAt+4 && tag(q+typeAt,"tmap")) items.other=true;
        } else if(level==1 && tag(key,"iref")) {
            require(n>=4);
            inspectBoxes(q+4,n-4,items,4,q[0]);
        } else if(level==4 && tag(key,"prem")) {
            items.other=true;
        } else if(level==4 && tag(key,"auxl")) {
            // from_item_ID, reference_count (16 bits), to_item_ID
            const size_t width=version==0?2:4;
            if(items.master || version>1 || n!=2*width+2 || q[width] || q[width+1]!=1)
                items.other=true;
            else {
                items.master=width==2 ? unsigned(q[4])*256+q[5] : be(q+6);
                if(!items.master)items.other=true;
            }
        } else if(level==3) {
            if(tag(key,"auxC"))items.type(q,n);
            if(tag(key,"pixi")) {
                require(n>=5 && n>=5u+q[4]);
                for(unsigned i=0;i<q[4];i++) require(q[5+i]<=8,depth);
            }
            if(tag(key,"av1C")) require(n>=3 && !(q[2]&0x60),depth);
            if(tag(key,"hvcC")) require(n>=19 && !(q[17]&7) && !(q[18]&7),depth);
        }
        p+=bytes;
        size-=size_t(bytes);
    }
}
} // namespace

bool hasHeifAlpha(const Bytes& file) {
    require(file.size()>=8 && tag(file.data()+4,"ftyp"));
    HeifItems items;
    inspectBoxes(file.data(),file.size(),items);
    return items.straightAlpha();
}
} // namespace shp::input
