#pragma once
// Native Vulkan GX pipeline state, canonicalized to the actual Vk pipeline
// fields. No draw-dependent uniforms or process-local shader IDs on disk.
#include "tls_vk_pe_state.hpp"
#include "tls_vk_shader_disk_cache.hpp"
#include <chrono>
#include "tls_vk_cache_io.hpp"
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <stdexcept>
namespace tls_vk_recipes {
struct State {
    uint32_t blend,src,dst,op,mask,logic,logic_op,z,cull,topology;
    constexpr uint32_t key() const noexcept {
        return blend|(src<<1)|(dst<<6)|(op<<11)|(mask<<13)|(logic<<17)|
            (logic_op<<18)|(z<<22)|(cull<<27)|(topology<<29);
    }
    static constexpr State unpack(uint32_t k) noexcept {
        return {k&1,(k>>1)&31,(k>>6)&31,(k>>11)&3,(k>>13)&15,(k>>17)&1,
            (k>>18)&15,(k>>22)&31,(k>>27)&3,(k>>29)&3};
    }
    static constexpr State make(uint32_t cm,bool alpha,bool dual,uint32_t z,uint32_t cull,uint32_t topology) noexcept {
        auto p=dual?tls_vk_pe::decode(cm,alpha):tls_vk_pe::decode_single_source(cm,alpha);
        return {p.blend,p.src,p.dst,p.op,p.mask,p.logic,p.logic_op,z,cull,topology};
    }
    constexpr bool valid() const noexcept {
        auto factor=[](uint32_t v){return v<=9||(v>=15&&v<=18);};
        return factor(src)&&factor(dst)&&(op==0||op==2)&&(mask==0||mask==7||mask==8||mask==15)&&
            !(blend&&logic)&&(!logic?logic_op==0:true)&&cull<=2&&(topology==0||topology==1||topology==3)&&
            (topology==3||cull==0)&&(!blend?(src==1&&dst==0&&op==0):true)&&
            (op!=2||(src==1&&dst==1));
    }
};
inline bool valid_key(uint32_t k){return !(k&0x80000000u)&&State::unpack(k).valid();}
inline bool source_valid(const std::string& s){
    const auto sep=s.find('\0');return s.size()<=2*1024*1024&&sep!=std::string::npos&&sep>0&&sep+1<s.size()&&s.find('\0',sep+1)==std::string::npos;
}
struct Group {std::string source;std::vector<uint32_t> states;};
class Book {
    std::vector<Group> groups_;
    std::unordered_multimap<uint64_t,size_t> index_;
    size_t find_group(const std::string& source)const noexcept{
        auto range=index_.equal_range(tls_vk_shader_disk_cache::hash(source.data(),source.size()));
        for(auto i=range.first;i!=range.second;++i)if(groups_[i->second].source==source)return i->second;
        return SIZE_MAX;
    }
    size_t states_=0,bytes_=0;
public:
    static constexpr size_t max_states=4096,max_groups=4096,max_bytes=256*1024*1024;
    const auto& groups()const noexcept{return groups_;}
    size_t size()const noexcept{return states_;}
    size_t byte_count()const noexcept{return bytes_;}
    const char* rejection(const std::string& source,uint32_t k)const noexcept{
        if(!valid_key(k))return "invalid_state";
        if(!source_valid(source))return "invalid_source";
        const auto i=find_group(source);
        if(i!=SIZE_MAX&&std::find(groups_[i].states.begin(),groups_[i].states.end(),k)!=groups_[i].states.end())return nullptr;
        if(states_>=max_states)return "state_limit";
        if(i==SIZE_MAX&&groups_.size()>=max_groups)return "group_limit";
        if(bytes_+(i==SIZE_MAX?source.size()+12:4)>max_bytes)return "byte_limit";
        return nullptr;
    }
    bool contains(const std::string& source,uint32_t k)const noexcept {
        auto i=find_group(source);if(i==SIZE_MAX)return false;
        const auto& v=groups_[i].states;return std::find(v.begin(),v.end(),k)!=v.end();
    }
    bool remember(const std::string& source,uint32_t k){
        if(rejection(source,k))return false;
        auto i=find_group(source);
        if(i!=SIZE_MAX){
            auto& v=groups_[i].states;
            if(std::find(v.begin(),v.end(),k)!=v.end())return true;
            if(states_>=max_states||bytes_+4>max_bytes)return false;
            v.push_back(k);++states_;bytes_+=4;return true;
        }
        if(states_>=max_states||groups_.size()>=max_groups||bytes_+source.size()+12>max_bytes)return false;
        const size_t index=groups_.size();groups_.push_back({source,{k}});
        try{index_.emplace(tls_vk_shader_disk_cache::hash(source.data(),source.size()),index);}catch(...){groups_.pop_back();throw;}
        ++states_;bytes_+=source.size()+12;return true;
    }
};
namespace fs=std::filesystem;
inline constexpr uint64_t magic=0x315549504c54534cull; // version 1, independent from driver cache
inline void put(std::string& b,uint32_t v){for(unsigned i=0;i<4;i++)b.push_back(char(v>>(8*i)));}
inline uint32_t get(const std::string& b,size_t& p){
    if(p>b.size()||b.size()-p<4)throw std::runtime_error("truncated recipe");
    uint32_t n=0;for(unsigned i=0;i<4;i++)n|=uint32_t(uint8_t(b[p++]))<<(i*8);return n;
}
inline std::string encode(const Book& book){
    std::string b;put(b,uint32_t(book.groups().size()));
    for(const auto& g:book.groups()){put(b,uint32_t(g.source.size()));put(b,uint32_t(g.states.size()));b+=g.source;for(auto k:g.states)put(b,k);}
    return b;
}
inline Book decode(const std::string& b){
    if(b.size()>Book::max_bytes+4)throw std::runtime_error("recipe cache too large");
    Book book;size_t p=0;auto groups=get(b,p);if(groups>Book::max_groups)throw std::runtime_error("recipe group limit");
    for(uint32_t i=0;i<groups;i++){
        auto len=get(b,p),count=get(b,p);
        if(!len||len>2*1024*1024||len>b.size()-p||!count||count>Book::max_states-book.size())throw std::runtime_error("recipe bounds");
        std::string src=b.substr(p,len);p+=len;
        for(uint32_t j=0;j<count;j++){auto k=get(b,p);auto old=book.size();if(!book.remember(src,k)||book.size()!=old+1)throw std::runtime_error("invalid or duplicate recipe");}
    }
    if(p!=b.size()||book.groups().size()!=groups)throw std::runtime_error("recipe trailing data or duplicate group");return book;
}
inline Book load(const fs::path& file) noexcept {
    try{
        auto n=fs::file_size(file);if(n<28||n>Book::max_bytes+28)return {};
        std::ifstream in(file,std::ios::binary);uint64_t h[3]{};
        if(!in.read(reinterpret_cast<char*>(h),sizeof h)||h[0]!=magic||h[1]!=n-sizeof h)return {};
        std::string b(size_t(h[1]),'\0');if(!in.read(b.data(),std::streamsize(b.size()))||in.peek()!=std::char_traits<char>::eof()||tls_vk_shader_disk_cache::hash(b.data(),b.size())!=h[2])return {};
        return decode(b);
    }catch(...){return {};}
}
inline bool save(const fs::path& file,const Book& book) noexcept {
    fs::path temp;
    try{
        if(!book.size())return false;auto b=encode(book);if(b.size()>Book::max_bytes+4)return false;
        fs::create_directories(file.parent_path());temp=tls_vk_cache_io::temporary(file);
        uint64_t h[]={magic,uint64_t(b.size()),tls_vk_shader_disk_cache::hash(b.data(),b.size())};
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(h),sizeof h);out.write(b.data(),std::streamsize(b.size()));out.close();if(!out)throw std::runtime_error("recipe write");}
        if(!tls_vk_cache_io::replace(temp,file)){tls_vk_cache_io::cleanup(temp);return false;}return true;
    }catch(...){if(!temp.empty()){std::error_code ec;fs::remove(temp,ec);}return false;}
}
// Crash recovery: append only newly learned states, not per-draw cache hits.
// Journal files are unique per launch. A torn final record is ignored; the
// validated prefix survives. The v1 snapshot is retained until replacement.
inline constexpr uint64_t journal_magic=0x314a504c53544cull;
inline fs::path journal_path(const fs::path& file){auto p=file;p+=".journal";return tls_vk_cache_io::temporary(p);}
inline bool append_journal(const fs::path& file,const std::string& source,uint32_t key) noexcept {
    try{
        if(!source_valid(source)||!valid_key(key))return false;
        std::string b;put(b,key);b+=source;
        fs::create_directories(file.parent_path());
        const auto n=fs::exists(file)?fs::file_size(file):0;
        if(n+24+b.size()>2ull*Book::max_bytes)return false;
        uint64_t h[]={journal_magic,uint64_t(b.size()),tls_vk_shader_disk_cache::hash(b.data(),b.size())};
        std::ofstream out(file,std::ios::binary|std::ios::app);
        out.write(reinterpret_cast<const char*>(h),sizeof h);out.write(b.data(),std::streamsize(b.size()));out.close();return bool(out);
    }catch(...){return false;}
}
struct JournalResult {size_t recovered=0;bool incomplete=false;};
inline JournalResult recover_journal(const fs::path& file,Book& book) noexcept {
    JournalResult r;
    try{
        const auto n=fs::file_size(file);if(n>2ull*Book::max_bytes){r.incomplete=true;return r;}
        std::ifstream in(file,std::ios::binary);if(!in){r.incomplete=true;return r;}
        while(in.peek()!=std::char_traits<char>::eof()){
            uint64_t h[3]{};
            if(!in.read(reinterpret_cast<char*>(h),sizeof h)||h[0]!=journal_magic||h[1]<7||h[1]>2*1024*1024+4){r.incomplete=true;break;}
            std::string b(size_t(h[1]),'\0');
            if(!in.read(b.data(),std::streamsize(b.size()))||tls_vk_shader_disk_cache::hash(b.data(),b.size())!=h[2]){r.incomplete=true;break;}
            size_t pos=0;auto key=get(b,pos);auto old=book.size();
            if(!book.remember(b.substr(pos),key)){r.incomplete=true;break;}
            r.recovered+=book.size()-old;
        }
    }catch(...){r.incomplete=true;}
    return r;
}
inline std::vector<fs::path> journals(const fs::path& file){
    std::vector<fs::path> result;const auto prefix=file.filename().string()+".journal.tmp-";
    if(fs::is_directory(file.parent_path()))for(const auto& e:fs::directory_iterator(file.parent_path()))
        if(e.is_regular_file()&&e.path().filename().string().rfind(prefix,0)==0)result.push_back(e.path());
    std::sort(result.begin(),result.end());return result;
}

}
