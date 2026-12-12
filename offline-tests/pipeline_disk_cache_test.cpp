#include "tls_vk_pipeline_disk_cache.hpp"
#include <cassert>
#include <iostream>
using namespace tls_vk_pipeline_cache;
int main(){
    Identity id{0x1002,0x744c,42,{1,2,3}};Bytes b(48,0);
    auto put=[&](size_t i,uint32_t n){for(unsigned k=0;k<4;++k)b[i+k]=uint8_t(n>>(8*k));};
    put(0,32);put(4,1);put(8,id.vendor);put(12,id.device);std::memcpy(b.data()+16,id.uuid.data(),16);assert(valid(b,id));
    for(size_t n=0;n<32;++n)assert(!valid(Bytes(b.begin(),b.begin()+n),id));
    for(size_t i=0;i<32;++i){auto c=b;c[i]^=255;assert(!valid(c,id));}
    auto dir=fs::temp_directory_path()/("tls-pipeline-policy-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));auto f=path(dir,id);
    assert(load(f,id).empty()&&save(f,id,b)&&load(f,id)==b);
    auto other=id;other.driver++;assert(path(dir,other)!=f&&load(path(dir,other),other).empty());other=id;other.uuid[15]=1;assert(load(f,other).empty());
    b.back()=7;assert(save(f,id,b)&&load(f,id)==b);
    {std::fstream out(f,std::ios::in|std::ios::out|std::ios::binary);out.seekp(-1,std::ios::end);out.put('x');}assert(load(f,id).empty());
    assert(save(f,id,b));
    {std::ofstream out(f,std::ios::app);out.put('x');}assert(load(f,id).empty());
    int calls=0;auto handle=create<int>(b,[&](size_t n,const void* p,int* h){++calls;if(n){assert(p);return false;}assert(!p);*h=8;return true;});assert(handle==8&&calls==2);
    calls=0;handle=create<int>({},[&](size_t n,const void* p,int*){++calls;assert(!n&&!p);return false;});assert(handle==0&&calls==1);
    calls=0;auto read=retrieve(id,[&](size_t* n,void* p){++calls;if(p)std::memcpy(p,b.data(),b.size());*n=b.size();return true;});assert(read==b&&calls==2);
    assert(retrieve(id,[&](size_t* n,void*){*n=max_bytes+1;return true;}).empty());
    assert(retrieve(id,[&](size_t* n,void* p){*n=b.size();return !p;}).empty());
    fs::remove_all(dir);std::cout<<"PASS: pipeline header, driver separation, checksum corruption, bounds, replacement, fallback and retrieval\n";
}
