// From the PWHL update's "RinkSide Automatic Save Conversion 0.33.7" source (upgrade.cpp), unchanged but for
// the zlib include: the game build has no zlib, offline/pwhl/rinksave/save_zlib.h routes these calls to the game's
// own inflate and deflate (offline/pwhl/save_convert.cpp).
#include "offline/pwhl/rinksave/upgrade.h"
#include "offline/pwhl/rinksave/save_zlib.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <iterator>

namespace rinkside {
namespace {
using U=std::uint32_t;
using Size=std::size_t;
constexpr Size limit=20*1024*1024;
struct Spec { U key, size; const Byte* fields; Size bytes; int cap[4]; };
#include "offline/pwhl/rinksave/layout.inc"
struct Invalid {};
void check(bool v){ if(!v) throw Invalid{}; }
U be(const Byte *p){return U(p[0])<<24 | U(p[1])<<16 | U(p[2])<<8 | p[3];}
U shortbe(const Byte *p){return U(p[0])<<8 | p[1];}
void store(Byte *p,U v){p[0]=Byte(v>>24);p[1]=Byte(v>>16);p[2]=Byte(v>>8);p[3]=Byte(v);}
void small(Byte *p,U v){p[0]=Byte(v>>8);p[1]=Byte(v);}
U little(U x){return (x>>24)|((x>>8)&0xff00)|((x<<8)&0xff0000)|(x<<24);}
U crc(const Byte*p, Size n){ return U(crc32(0,p,static_cast<uInt>(n))); }
U mpeg(const Byte* p, Size n){
    static const auto lut=[]{
        std::array<U,256> v{};
        for(U i=0;i<256;i++){
            U r=i<<24;
            for(int j=0;j<8;j++) r=(r<<1)^((r>>31)*0x04c11db7u);
            v[i]=r;
        }
        return v;
    }();
    U r=0xffffffffu;
    while(n--) r=(r<<8)^lut[(r>>24)^*p++];
    return r;
}
struct Column { U kind,bit,id,width; };
std::vector<Column> columns(const Byte* desc, Size n, U size){
    std::vector<Column> fields;
    std::vector<bool> taken(size*8);
    for(Size k=0;k<n;k++){
        auto f=desc+k*16;
        Column x{be(f),be(f+4),be(f+8),be(f+12)};
        check(x.width && x.bit<size*8 && x.width<size*8-x.bit);
        for(U i=x.bit;i<x.bit+x.width;++i){check(!taken[i]);taken[i]=true;}
        for(auto &old: fields)check(old.id!=x.id);
        fields.push_back(x);
    }
    return fields;
}
struct Entry{ Size offset, pointer; const Spec* schema; };
std::vector<Entry> directory(const Buffer &db,int mode){
    auto b=db.data();
    check(db.size()>=28 && !std::memcmp(b,"DB\0\x08\x01",5) && be(b+8)==db.size());
    U count=be(b+16);
    check(count==std::count_if(std::begin(specs),std::end(specs),[&](const Spec&s){return s.cap[mode]>=0;}));
    Size first=24+8*count;
    check(first<=db.size()-4 && be(b+20)==mpeg(b,20));
    std::vector<Entry> order;
    for(Size pos=24;pos<first;pos+=8){
        U id=be(b+pos);
        auto it=std::find_if(std::begin(specs),std::end(specs),[&](const Spec&s){return s.key==id;});
        check(it!=std::end(specs) && it->cap[mode]>=0);
        for(const auto& e:order)check(it!=e.schema);
        order.push_back({first+be(b+pos+4),pos+4,it});
    }
    std::sort(order.begin(),order.end(),[](auto a,auto c){return a.offset<c.offset;});
    Size start=24;
    check(order.front().offset==first);
    for(auto e:order){
        auto x=e.offset;
        check(x>=start && x+40<=db.size()-4);
        check(be(b+x)==mpeg(b+start,x-start) && be(b+x+36)==mpeg(b+x+4,32));
        start=x+40;
    }
    check(be(b+db.size()-4)==mpeg(b+start,db.size()-4-start));
    return order;
}
bool table(const Byte* in,Size len,const Spec& spec,int mode,Buffer& out){
    const U size=be(in+8), ns=spec.size, cap=shortbe(in+20), target=spec.cap[mode];
    const U rows=shortbe(in+22),deleted=shortbe(in+24),nf=in[28],ni=in[29];
    const Size hdr=40+16*nf;
    check((be(in+4)==2 || be(in+4)==6) && size>0 && size<4096 && be(in+12)==size*8-1);
    check(rows<=cap && rows<=target && deleted<=rows && nf*16==spec.bytes);
    check(hdr+Size(cap)*size+ni*16==len);
    const Size start=out.size();
    check(start+hdr+Size(ns)*target+ni*16<=limit);
    std::vector<bool> free(rows);
    U next=shortbe(in+26);
    for(U i=0;i<deleted;i++){
        check(next<rows && !free[next] && size>=2);
        free[next]=true;
        next=shortbe(in+hdr+next*size);
    }
    check(next==65535);
    if(ns==size && cap==target && !std::memcmp(in+40,spec.fields,spec.bytes)){
        out.insert(out.end(),in,in+len);return false;
    }
    auto from=columns(in+40,nf,size), to=columns(spec.fields,nf,ns);
    struct Move{U s,d,w;};
    std::vector<Move> moves;
    for(auto a:from){
        auto it=std::find_if(to.begin(),to.end(),[&](auto x){return x.id==a.id;});
        check(it!=to.end() && it->kind==a.kind && (it->width==a.width || (a.kind==3 && it->width>a.width)));
        moves.push_back({a.bit,it->bit+(it->width-a.width),a.width});
    }
    out.resize(start+hdr+Size(ns)*target+ni*16,0xdb);
    auto h=out.data()+start;
    std::memcpy(h,in,40);
    store(h+8,ns); store(h+12,ns*8-1); small(h+20,target);
    std::memcpy(h+40,spec.fields,spec.bytes);
    if(ns==size)std::memcpy(h+hdr,in+hdr,Size(std::min(cap,target))*size);
    for(U row=0;row<rows;row++){
        const auto a=in+hdr+size*row;
        auto b=h+hdr+ns*row;
        std::memset(b,0,ns);
        if(free[row]){std::memcpy(b,a,std::min(ns,size));continue;}
        b[ns-1]=a[size-1]&1;
        for(auto m:moves){
            if((m.s|m.d|m.w)%8==0){std::memcpy(b+m.d/8,a+m.s/8,m.w/8);continue;}
            for(U i=0;i<m.w;i++){
                U src=m.s+i,dst=m.d+i;
                b[dst/8]|=((a[src/8]>>(7-src%8))&1)<<(7-dst%8);
            }
        }
    }
    std::memcpy(h+hdr+ns*target,in+hdr+size*cap,ni*16);
    return true;
}
Buffer rebuild(const Buffer& db,int mode){
    auto order=directory(db,mode);
    Size first=24+order.size()*8;
    Buffer out(db.begin(),db.begin()+first);
    out.reserve(db.size()+300000);
    bool changed=false;
    Size prev=24;
    for(Size i=0;i<order.size();i++){
        auto e=order[i];
        Size end=i+1<order.size()?order[i+1].offset:db.size()-4;
        Size pos=out.size();
        store(out.data()+e.pointer,U(pos-first));
        changed|=table(db.data()+e.offset,end-e.offset,*e.schema,mode,out);
        if(i) store(out.data()+pos,mpeg(out.data()+prev,pos-prev));
        store(out.data()+pos+36,mpeg(out.data()+pos+4,32));
        prev=pos+40;
    }
    if(!changed)return {};
    store(out.data()+first,mpeg(out.data()+24,first-24));
    Size end=out.size();
    out.resize(end+4);
    store(out.data()+end,mpeg(out.data()+prev,end-prev));
    store(out.data()+8,U(out.size()));
    store(out.data()+20,mpeg(out.data(),20));
    directory(out,mode);
    return out;
}
} // namespace

Result upgrade(const Byte* p,Size n,Buffer& output) noexcept {
    if(!p || n<48 || n>limit)return Result::unrelated;
    int mode=-1;
    const char* types[]={"RosterFile","SeasonFile","Dynasty","BeAPros"};
    for(int i=0;i<4;i++)if(!std::memcmp(p,types[i],std::strlen(types[i])+1))mode=i;
    if(mode<0)return Result::unrelated;
    try{
        const U factor=mode?2:1;
        check(be(p+20)==3+factor);
        const Size region=be(p+36), length=little(be(p+44)), end=44+region;
        check(region>4 && region<=limit/factor && end<=n && (mode?end<n:end==n));
        check(length && length<=region-4 && be(p+16)==crc(p+28,n-28));
        check(be(p+40)==~mpeg(p+44,region) && std::all_of(p+48+length,p+end,[](Byte x){return !x;}));
        Buffer raw(region*factor);
        uLongf len=uLongf(raw.size()); uLong used=uLong(length);
        check(uncompress2(raw.data(),&len,p+48,&used)==Z_OK && used==length && len==raw.size());
        check(be(raw.data()+len-4)==0xdbdbdbdb);
        raw.resize(len-4);
        auto db=rebuild(raw,mode);
        if(db.empty())return Result::unchanged;
        db.insert(db.end(),4,0xdb);
        const Size space=db.size()/factor;
        check(space*factor==db.size() && space>4 && 44+space+(n-end)<=limit);
        Buffer result(44+space+n-end,0);
        std::memcpy(result.data(),p,44);
        auto dst=result.data();
        len=uLongf(space-4);
        check(compress2(dst+48,&len,db.data(),uLong(db.size()),6)==Z_OK);
        store(dst+44,little(U(len)));
        store(dst+36,U(space));store(dst+40,~mpeg(dst+44,space));
        std::memcpy(dst+44+space,p+end,n-end);
        store(dst+16,crc(dst+28,result.size()-28));
        output.swap(result);
        return Result::converted;
    }catch(...){return Result::invalid;}
}
} // namespace rinkside

