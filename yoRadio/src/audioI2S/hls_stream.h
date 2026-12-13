#pragma once
#include <stddef.h>
#include "hls_fmp4.h"
#include <stdint.h>

// Bounded, allocation-free HLS primitives. The owning State is placed in PSRAM.
namespace Hls {
constexpr size_t URL=2048, PLAYLIST=65536, SEGMENT=512*1024, QUEUE=12;
struct View {
    const char* p=nullptr; size_t n=0;
    constexpr char operator[](size_t i) const {return i<n?p[i]:0;}
    constexpr View sub(size_t i,size_t count=SIZE_MAX) const {
        return i>n?View{}:View{p+i,count<n-i?count:n-i};
    }
};
constexpr size_t length(const char* s){size_t n=0;if(s)while(s[n])++n;return n;}
constexpr View view(const char* s){return {s,length(s)};}
constexpr char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
constexpr bool equal(View a,View b,bool ci=false){
    if(a.n!=b.n)return false;for(size_t i=0;i<a.n;++i)if((ci?lower(a[i]):a[i])!=(ci?lower(b[i]):b[i]))return false;return true;
}
constexpr bool begins(View a,const char* b,bool ci=false){return a.n>=length(b)&&equal(a.sub(0,length(b)),view(b),ci);}
constexpr size_t find(View a,char c,size_t start=0){for(size_t i=start;i<a.n;++i)if(a[i]==c)return i;return a.n;}
constexpr bool contains(View a,const char* b){for(size_t i=0;i+length(b)<=a.n;++i)if(begins(a.sub(i),b))return true;return false;}
constexpr View trim(View a){while(a.n&&(a[0]==' '||a[0]=='\r'||a[0]=='\t'))a=a.sub(1);while(a.n&&(a[a.n-1]==' '||a[a.n-1]=='\r'||a[a.n-1]=='\t'))--a.n;return a;}
constexpr bool copy(char* out,size_t cap,View a){
    if(a.n>=cap)return false;for(size_t i=0;i<a.n;++i)out[i]=a[i];out[a.n]=0;return true;
}
constexpr uint64_t hash(View a){uint64_t v=14695981039346656037ull;for(size_t i=0;i<a.n;++i){v^=uint8_t(a[i]);v*=1099511628211ull;}return v;}
constexpr bool number(View a,uint64_t& v){
    a=trim(a);if(!a.n)return false;v=0;for(size_t i=0;i<a.n;++i){if(a[i]<'0'||a[i]>'9'||v>(UINT64_MAX-unsigned(a[i]-'0'))/10)return false;v=v*10+unsigned(a[i]-'0');}return true;
}
constexpr uint32_t duration(View a){
    uint64_t seconds=0;size_t dot=find(a,'.');if(!number(a.sub(0,dot),seconds)||seconds>86400)return 0;
    uint32_t ms=uint32_t(seconds*1000),scale=100;
    for(size_t i=dot+1;i<a.n&&scale;i++,scale/=10){if(a[i]<'0'||a[i]>'9')return 0;ms+=unsigned(a[i]-'0')*scale;}return ms;
}
// Quoted commas are part of an attribute value, not attribute separators.
constexpr View attribute(View line,const char* name){
    size_t i=line[0]=='#'?find(line,':'):line.n;i=i<line.n?i+1:0;
    while(i<line.n){
        size_t begin=i;while(i<line.n&&line[i]!='='&&line[i]!=',')++i;
        if(i==line.n)return {};if(line[i]==','){++i;continue;}
        View key=trim(line.sub(begin,i-begin));++i;while(i<line.n&&(line[i]==' '||line[i]=='\t'))++i;
        bool quoted=line[i]=='"';if(quoted)++i;begin=i;
        while(i<line.n){if(quoted&&line[i]=='\\'&&i+1<line.n){i+=2;continue;}if(line[i]==(quoted?'"':','))break;++i;}
        View value=trim(line.sub(begin,i-begin));if(equal(key,view(name)))return value;
        if(quoted&&i<line.n)++i;while(i<line.n&&line[i]!=',')++i;if(i<line.n)++i;
    }return {};
}
constexpr bool extension(View uri,const char* ext){
    uri=uri.sub(0,find(uri,'?'));uri=uri.sub(0,find(uri,'#'));size_t n=length(ext);return uri.n>=n&&equal(uri.sub(uri.n-n),view(ext),true);
}
constexpr bool absolute(View a){return begins(a,"http://")||begins(a,"https://");}
constexpr bool audioCodecs(View codecs){
    bool any=false;for(size_t i=0;i<codecs.n;){size_t end=find(codecs,',',i);View codec=trim(codecs.sub(i,end-i));
        if(!equal(codec,view("mp4a.40.2"),true)&&!equal(codec,view("mp4a.40.5"),true)&&!equal(codec,view("mp4a.40.02"),true)&&!equal(codec,view("mp4a.40.05"),true))return false;
        any=true;i=end<codecs.n?end+1:end;
    }return any;
}
// Resolve RFC3986-style HTTP references, including ../, /, // and ?query.
// Signed queries remain byte-for-byte unchanged; fragments are not sent.
constexpr bool resolve(View base,View ref,char* out,size_t cap){
    ref=trim(ref);ref=ref.sub(0,find(ref,'#'));if(!ref.n||!absolute(base))return false;
    size_t scheme=find(base,':'),authorityEnd=find(base,'/',scheme+3);
    size_t query=find(base,'?',scheme+3);if(query<authorityEnd)authorityEnd=query;
    View prefix{};
    if(absolute(ref)){}
    else if(begins(ref,"//"))prefix=base.sub(0,scheme+1);
    else if(ref[0]=='/')prefix=base.sub(0,authorityEnd);
    else if(ref[0]=='?'){size_t end=find(base,'?');end=end<find(base,'#')?end:find(base,'#');prefix=base.sub(0,end);}
    else{
        // A colon in a relative first path component indicates an unsupported scheme.
        if(find(ref,':')<find(ref,'/')&&find(ref,':')<find(ref,'?'))return false;
        size_t end=find(base,'?');end=end<find(base,'#')?end:find(base,'#');
        size_t slash=authorityEnd;for(size_t j=authorityEnd;j<end;++j)if(base[j]=='/')slash=j;
        prefix=base.sub(0,slash<end?slash+1:end);
    }
    bool addSlash=prefix.n==authorityEnd&&ref[0]!='/'&&ref[0]!='?'&&!absolute(ref)&&!begins(ref,"//");
    size_t size=prefix.n+ref.n+(addSlash?1:0);if(size>=cap)return false;
    size_t n=0;for(size_t i=0;i<prefix.n;++i)out[n++]=prefix[i];if(addSlash)out[n++]='/';for(size_t i=0;i<ref.n;++i)out[n++]=ref[i];out[n]=0;
    View uri{out,n};if(!absolute(uri))return false;
    size_t root=find(uri,'/',find(uri,':')+3),q=find(uri,'?');if(q<root)return true;if(root==n)return true;
    size_t write=root+1,read=write;
    while(read<q){
        size_t end=read;while(end<q&&out[end]!='/')++end;
        size_t count=end-read;
        if(count==1&&out[read]=='.'){}
        else if(count==2&&out[read]=='.'&&out[read+1]=='.'){
            if(write>root+1){--write;while(write>root+1&&out[write-1]!='/')--write;}
        }else{
            for(size_t i=0;i<count;++i)out[write++]=out[read+i];if(end<q)out[write++]='/';
        }
        read=end<q?end+1:end;
    }
    for(size_t i=q;i<n;++i)out[write++]=out[i];out[write]=0;return true;
}
struct Segment {char url[URL]{},map[URL]{};char title[160]{};uint64_t sequence=0,id=0;uint32_t ms=0;bool sequenced=false,discontinuity=false;};
enum class Parse {Media,Master,Invalid,Unsupported,TooLong};
struct Plan {
    Segment items[QUEUE]{};size_t count=0;char selected[URL]{};uint32_t targetMs=10000;
    bool end=false,more=false;uint64_t lastSequence=0,doneHashes[64]{};bool haveSequence=false;size_t hashCount=0,hashNext=0;
    constexpr bool seen(uint64_t seq,bool sequenced,uint64_t id)const{
        if(sequenced)return haveSequence&&seq<=lastSequence;
        for(size_t i=0;i<hashCount;++i)if(doneHashes[i]==id)return true;return false;
    }
    constexpr void complete(const Segment& s){
        if(s.sequenced){lastSequence=s.sequence;haveSequence=true;}
        doneHashes[hashNext]=s.id;hashNext=(hashNext+1)%64;if(hashCount<64)++hashCount;
    }
    constexpr void pop(){if(count){for(size_t i=1;i<count;++i)items[i-1]=items[i];--count;}}
    // Called only when the old queue is empty. Failed downloads never advance
    // completed sequence/history, so an intact whole segment can be retried.
    constexpr Parse parse(View text,View base){
        count=0;selected[0]=0;end=more=false;
        if(text.n>=3&&uint8_t(text[0])==239&&uint8_t(text[1])==187&&uint8_t(text[2])==191)text=text.sub(3);
        bool header=false,master=false,hasSequence=false;uint64_t seq=0;size_t total=0;
        for(size_t i=0;i<text.n;){size_t next=find(text,'\n',i);View line=trim(text.sub(i,next-i));i=next<text.n?next+1:next;
            if(!header){if(!line.n)continue;if(!equal(line,view("#EXTM3U")))return Parse::Invalid;header=true;continue;}
            if(begins(line,"#EXT-X-KEY:")||begins(line,"#EXT-X-SESSION-KEY:")){if(!equal(attribute(line,"METHOD"),view("NONE")))return Parse::Unsupported;}
            if(begins(line,"#EXT-X-BYTERANGE:")||equal(line,view("#EXT-X-I-FRAMES-ONLY")))return Parse::Unsupported;
            if(begins(line,"#EXT-X-STREAM-INF:")||begins(line,"#EXT-X-MEDIA:"))master=true;
            if(begins(line,"#EXT-X-MEDIA-SEQUENCE:")){if(!number(line.sub(22),seq))return Parse::Invalid;hasSequence=true;}
            if(begins(line,"#EXT-X-TARGETDURATION:")){uint64_t n=0;if(!number(line.sub(22),n)||!n||n>86400)return Parse::Invalid;targetMs=uint32_t(n*1000);}
            if(equal(line,view("#EXT-X-ENDLIST")))end=true;
            if(begins(line,"#EXTINF:"))++total;
        }
        if(!header)return Parse::Invalid;
        if(master){
            // Prefer a default audio rendition, then audio-only AAC variants,
            // then a codec-unspecified variant. Never choose advertised video.
            int best=100;uint64_t bestRate=UINT64_MAX;View candidate{};bool pending=false;int rank=99;uint64_t rate=0;
            for(size_t i=0;i<text.n;){size_t next=find(text,'\n',i);View line=trim(text.sub(i,next-i));i=next<text.n?next+1:next;
                if(begins(line,"#EXT-X-MEDIA:")&&equal(attribute(line,"TYPE"),view("AUDIO"))){
                    View uri=attribute(line,"URI");int r=equal(attribute(line,"DEFAULT"),view("YES"))?0:1;
                    if(uri.n&&r<best){candidate=uri;best=r;bestRate=0;}
                }
                if(begins(line,"#EXT-X-STREAM-INF:")){
                    View codecs=attribute(line,"CODECS");rank=codecs.n?2:3;
                    if((codecs.n&&!audioCodecs(codecs))||attribute(line,"RESOLUTION").n)rank=99;
                    rate=0;number(attribute(line,"BANDWIDTH"),rate);pending=true;continue;
                }
                if(pending&&line.n&&line[0]!='#'){
                    if(rank<99&&(rank<best||(rank==best&&rate<bestRate))){candidate=line;best=rank;bestRate=rate;}pending=false;
                }
            }
            if(!candidate.n)return Parse::Unsupported;
            return resolve(base,candidate,selected,URL)?Parse::Master:Parse::TooLong;
        }
        bool pending=false,discontinuity=false,gap=false;uint32_t ms=0;View title{},map{};size_t index=0;
        const size_t skip=!end&&!haveSequence&&!hashCount&&total>3?total-3:0;
        for(size_t i=0;i<text.n;){size_t next=find(text,'\n',i);View line=trim(text.sub(i,next-i));i=next<text.n?next+1:next;
            if(equal(line,view("#EXT-X-DISCONTINUITY"))){discontinuity=true;continue;}
            if(begins(line,"#EXT-X-MAP:")){
                map=attribute(line,"URI");
                if(!map.n || attribute(line,"BYTERANGE").n)return Parse::Unsupported;
                continue;
            }
            if(equal(line,view("#EXT-X-GAP"))){gap=true;continue;}
            if(begins(line,"#EXTINF:")){size_t comma=find(line,',');ms=duration(line.sub(8,comma-8));if(!ms)return Parse::Invalid;title=comma<line.n?trim(line.sub(comma+1)):View{};pending=true;continue;}
            if(!pending||!line.n||line[0]=='#')continue;
            pending=false;if(seq>UINT64_MAX-index)return Parse::Invalid;uint64_t current=seq+index++;
            if(gap){gap=false;discontinuity=true;continue;}
            if(index<=skip){discontinuity=false;continue;}
            if(!resolve(base,line,selected,URL))return Parse::TooLong;
            uint64_t id=hash(view(selected));if(seen(current,hasSequence,id)){discontinuity=false;continue;}
            bool duplicate=false;for(size_t j=0;j<count;++j)if(hasSequence?items[j].sequence==current:items[j].id==id)duplicate=true;if(duplicate)continue;
            if(count==QUEUE){more=true;break;}
            auto& item=items[count++];copy(item.url,URL,view(selected));item.id=id;item.sequence=current;item.sequenced=hasSequence;item.ms=ms;item.discontinuity=discontinuity;discontinuity=false;
            item.map[0]=0;
            if(map.n && !resolve(base,map,item.map,URL))return Parse::TooLong;
            View named=attribute(View{title.p?title.p-1:nullptr,title.n?title.n+1:0},"title");
            View shown=named.n?named:title;size_t len=shown.n<sizeof(item.title)-1?shown.n:sizeof(item.title)-1;copy(item.title,sizeof(item.title),shown.sub(0,len));
        }
        return Parse::Media;
    }
};
// Incremental HTTP body framing. consume() returns 1 for a payload byte,
// 0 for framing; -1 is malformed. Trailers and split chunk headers are handled.
struct Body {
    bool chunked=false,known=false,done=false,bad=false;uint64_t remaining=0,total=0;
    enum Mode {Size,SizeLF,Data,DataCR,DataLF,Trailer,TrailerLF} mode=Size;
    uint64_t chunk=0;bool digit=false,extension=false;size_t trailerLength=0,framing=0;
    constexpr void reset(bool chunks,bool lengthKnown,uint64_t size){*this=Body{};chunked=chunks;known=lengthKnown;remaining=size;done=known&&!remaining&&!chunks;}
    constexpr int consume(uint8_t c){
        if(done||bad)return -1;
        if(!chunked){if(known&&!remaining){bad=true;return -1;}if(known)--remaining;++total;if(known&&!remaining)done=true;return 1;}
        if(mode!=Data&&++framing>8192){bad=true;return -1;}
        switch(mode){
            case Size:
                if(c=='\r'){if(!digit){bad=true;break;}mode=SizeLF;break;}
                if(c==';'&&digit){extension=true;break;}if(extension)break;
                {int v=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;
                if(v<0||chunk>(UINT64_MAX-unsigned(v))/16){bad=true;break;}chunk=chunk*16+unsigned(v);digit=true;}break;
            case SizeLF:if(c!='\n'){bad=true;break;}mode=chunk?Data:Trailer;trailerLength=0;framing=0;break;
            case Data:--chunk;++total;if(!chunk)mode=DataCR;return 1;
            case DataCR:if(c!='\r'){bad=true;break;}mode=DataLF;break;
            case DataLF:if(c!='\n'){bad=true;break;}mode=Size;chunk=0;digit=extension=false;break;
            case Trailer:if(c=='\r')mode=TrailerLF;else if(c=='\n')bad=true;else ++trailerLength;break;
            case TrailerLF:if(c!='\n'){bad=true;break;}if(!trailerLength)done=true;else{trailerLength=0;mode=Trailer;}break;
        }return bad?-1:0;
    }
    constexpr bool closed(){if(!chunked&&!known){done=true;return true;}return done;}
    constexpr size_t payloadLimit(size_t cap)const{
        if(done||bad)return 0;uint64_t left=chunked?(mode==Data?chunk:0):(known?remaining:cap);return left<cap?size_t(left):cap;
    }
    constexpr bool advance(size_t n){
        if(n>payloadLimit(n)){bad=true;return false;}total+=n;
        if(chunked){chunk-=n;if(!chunk)mode=DataCR;}
        else if(known){remaining-=n;if(!remaining)done=true;}return true;
    }
};
// Bounds-checked, cross-packet PSI/PES state for AAC/ADTS transport streams.
struct Section {
    uint8_t bytes[1024]{};size_t used=0,need=0;int lastCC=-1;
    constexpr void reset(){used=need=0;lastCC=-1;}
    constexpr bool append(const uint8_t* p,size_t n){
        for(size_t i=0;i<n;++i){if(!used&&p[i]==255)return false;if(used==sizeof(bytes))return false;bytes[used++]=p[i];
            if(used==3){need=3+((bytes[1]&15)<<8)+bytes[2];if(need<8||need>sizeof(bytes)){used=need=0;return false;}}
            if(need&&used==need)return true;
        }return false;
    }
    constexpr bool feed(const uint8_t* p,size_t n,bool start,int cc){
        if(lastCC==cc)return false;if(lastCC>=0&&cc!=((lastCC+1)&15))used=need=0;lastCC=cc;
        if(start){if(!n)return false;size_t pointer=p[0];if(pointer+1>n){used=need=0;return false;}used=need=0;p+=1+pointer;n-=1+pointer;}
        else if(!used)return false;
        return append(p,n);
    }
};
struct Transport {
    Section pat{},pmt{};int pmtPid=-1,aacPid=-1,lastCC=-1;uint8_t pes[9]{};size_t prefix=0,skip=0;uint32_t remaining=0;bool unlimited=false,waiting=true,unsupported=false;
    constexpr void reset(){pat.reset();pmt.reset();pmtPid=aacPid=lastCC=-1;prefix=skip=remaining=0;unlimited=unsupported=false;waiting=true;}
    constexpr int packet(const uint8_t* p,size_t& offset,size_t& size){
        offset=size=0;if(p[0]!=0x47)return -1;if(p[1]&128)return 0;if(p[3]&192)return -1;
        const int pid=((p[1]&31)<<8)|p[2],cc=p[3]&15;const bool start=p[1]&64;size_t pos=4;unsigned afc=(p[3]>>4)&3;
        if(!afc)return -1;if(afc&2){if(p[4]>183)return -1;pos=5+p[4];if(p[4]&&(p[5]&128)){if(pid==aacPid){lastCC=-1;waiting=true;}if(pid==pmtPid)pmt.reset();if(!pid)pat.reset();}}
        if(!(afc&1)||pos>=188)return 0;
        if(!pid){if(pat.feed(p+pos,188-pos,start,cc)){
            if(pat.bytes[0]!=0||pat.need<12)return -1;
            for(size_t i=8;i+4<=pat.need-4;i+=4)if(pat.bytes[i]||pat.bytes[i+1]){int next=((pat.bytes[i+2]&31)<<8)|pat.bytes[i+3];if(next!=pmtPid){pmtPid=next;pmt.reset();}break;}
            pat.used=pat.need=0;
        }return 0;}
        if(pid==pmtPid){if(pmt.feed(p+pos,188-pos,start,cc)){
            if(pmt.bytes[0]!=2||pmt.need<16)return -1;
            size_t i=12+((pmt.bytes[10]&15)<<8)+pmt.bytes[11];if(i>pmt.need-4)return -1;
            bool any=false;while(i+5<=pmt.need-4){size_t n=((pmt.bytes[i+3]&15)<<8)|pmt.bytes[i+4];if(i+5+n>pmt.need-4)return -1;
                if(pmt.bytes[i]==15){int next=((pmt.bytes[i+1]&31)<<8)|pmt.bytes[i+2];if(next!=aacPid){aacPid=next;lastCC=-1;waiting=true;}any=true;break;}
                if(pmt.bytes[i]==17||pmt.bytes[i]==3||pmt.bytes[i]==4)unsupported=true;i+=5+n;
            }unsupported=!any;pmt.used=pmt.need=0;
        }return 0;}
        if(pid!=aacPid)return 0;
        if(cc==lastCC)return 0;if(lastCC>=0&&cc!=((lastCC+1)&15))waiting=true;lastCC=cc;
        if(start){waiting=false;prefix=skip=0;remaining=0;unlimited=false;}if(waiting)return 0;
        while(prefix<9&&pos<188)pes[prefix++]=p[pos++];if(prefix<9)return 0;
        if(prefix==9){if(pes[0]||pes[1]||pes[2]!=1||(pes[3]&224)!=192||(pes[6]&192)!=128)return -1;
            size_t length=(pes[4]<<8)|pes[5];skip=pes[8];if(length&&length<3+skip)return -1;
            remaining=length?length-3-skip:0;unlimited=!length;++prefix;
        }
        while(skip&&pos<188){--skip;++pos;}if(skip)return 0;
        size=188-pos;if(!unlimited&&size>remaining)size=remaining;if(!unlimited)remaining-=size;offset=pos;return size?1:0;
    }
};
enum class Phase {Header,Playlist,Download,Feed,Wait,Drain};
struct State {
    Mp4::Config mp4Config{};Mp4::Fragment fragment{};
    char loadedMap[URL]{};bool initRequest=false,mp4Mode=false;
    Plan plan{};Body body{};Transport ts{};
    char playlist[PLAYLIST+1]{},url[URL]{},media[URL]{},scratch[URL]{},location[URL]{},header[4096]{},request[URL+512]{},host[256]{},peer[256]{},title[160]{};
    uint8_t* segment=nullptr;size_t used=0,feed=0,line=0,headerBytes=0;
    uint64_t contentLength=0;bool lengthKnown=false,chunked=false,playlistRequest=true,headerStarted=false,tsMode=false,feedStarted=false;
    uint16_t port=0,peerPort=0,status=0;bool tls=false,peerTls=false,retryRequest=false,forceDiscontinuity=false,paused=false,playbackStarted=false;uint8_t attempts=0,redirects=0,nesting=0;
    Phase phase=Phase::Header;uint32_t activity=0,waitUntil=0,drainSince=0,requestStarted=0,lastSegment=0;
};
}
