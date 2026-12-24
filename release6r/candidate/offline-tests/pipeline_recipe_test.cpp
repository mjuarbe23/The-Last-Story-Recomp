#include "tls_vk_pipeline_recipes.hpp"
#include "tls_vk_descriptor_reuse.hpp"
#include <cassert>
#include <iostream>
#include <unordered_set>
using namespace tls_vk_recipes;
int main(){
    size_t tests=0;
    for(uint32_t cm=0;cm<65536;++cm)for(bool alpha:{false,true})for(bool dual:{false,true}){
        const auto p=dual?tls_vk_pe::decode(cm,alpha):tls_vk_pe::decode_single_source(cm,alpha);
        auto state=State::make(cm,alpha,dual,cm&31,cm%3,3);
        auto k=state.key();assert(valid_key(k));auto round=State::unpack(k);
        assert(round.blend==p.blend&&round.src==p.src&&round.dst==p.dst&&round.op==p.op&&round.mask==p.mask&&round.logic==p.logic&&round.logic_op==p.logic_op&&round.z==(cm&31)&&round.cull==cm%3&&round.topology==3);
        assert(State::make(cm|0xff0000,alpha,dual,cm&31,cm%3,3).key()==k);++tests;
    }
    const auto a=State::make(0,false,false,0,0,3).key();
    assert(State::make(0xffe0,false,false,0,0,3).key()==a); // inactive factors/logic op have no effect
    const auto b=State::make(1|8,false,false,1,0,3).key();
    const auto c=State::make(1|8,false,false,1,0,1).key();
    assert(a!=b&&b!=c);
    auto source=[](const char* a,const char* b){return std::string(a)+'\0'+b;};
    Book book;const auto s=source("exact vert","exact frag");const auto t=source("exact vert","different frag");
    assert(book.remember(s,a)&&book.remember(s,b)&&book.remember(s,a)&&book.remember(t,a)&&book.size()==3);
    assert(!book.remember(s,0xffffffff)&&!book.remember("bad",a));
    const auto payload=encode(book);auto parsed=decode(payload);assert(encode(parsed)==payload);
    for(size_t i=0;i<payload.size();++i){try{decode(payload.substr(0,i));assert(false);}catch(const std::runtime_error&){}}
    auto dir=fs::temp_directory_path()/("tls-pipeline-recipe-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto file=dir/"state.bin";assert(load(file).size()==0&&save(file,book)&&encode(load(file))==payload);
    assert(book.remember(t,c)&&save(file,book)&&load(file).size()==4);
    {std::fstream f(file,std::ios::binary|std::ios::in|std::ios::out);f.seekp(-1,std::ios::end);f.put('x');}assert(load(file).size()==0);
    fs::remove_all(dir);
    Book limit;for(size_t i=0;i<Book::max_groups;++i)assert(limit.remember(source("vs",std::to_string(i).c_str()),a));assert(!limit.remember(source("vs","extra"),a));
    std::cout<<"PASS: "<<tests<<" effective pipeline states compared with exact old PE decode; inactive bits collapse; topology preserved; recipe roundtrip, deduplication, replacement, truncation, checksum and group bound\n";
    using namespace tls_vk_descriptor_reuse;Key<void*> key;for(unsigned i=0;i<16;++i)key.handles[i]=reinterpret_cast<void*>(uintptr_t(i+1));
    Cache<void*> sets;sets.emplace(key,reinterpret_cast<void*>(100));assert(sets.at(key)==reinterpret_cast<void*>(100));
    for(unsigned i=0;i<16;++i){auto changed=key;changed.handles[i]=reinterpret_cast<void*>(200+i);assert(sets.find(changed)==sets.end());}
    sets.clear();assert(sets.empty());std::cout<<"PASS: exact eight-view/eight-sampler descriptor identity and per-batch invalidation\n";
}
