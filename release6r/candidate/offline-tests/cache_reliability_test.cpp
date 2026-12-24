#include "tls_vk_pipeline_recipes.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
#include <cassert>
#include <iostream>
using namespace tls_vk_shader_disk_cache;
using tls_vk_recipes::Book;
const auto words=std::vector<uint32_t>{0x07230203,0x10000,0,1,0,0x10000};
const auto key=identity("compiler-1","frag","exact old GLSL source");
const auto source=std::string("exact vert")+'\0'+"exact frag";
const auto packed=std::string("TLS-PREBUILT-v1")+'\0'+"0:123:456";
const auto state=tls_vk_recipes::State::make(0,false,false,0,0,3).key();
const auto state2=tls_vk_recipes::State::make(0,false,false,1,0,3).key();
int main(int argc,char** argv){
    assert(argc==3);fs::path base=argv[1];auto disk=base/"shaders";auto recipe=base/"recipes"/"msaa-4-fog-2.bin";
    if(std::string(argv[2])=="write"){
        assert(save(disk,key,words)==WriteStatus::saved);
        assert(save(disk,key,words)==WriteStatus::exists);
        Book book;assert(book.remember(source,state));assert(tls_vk_recipes::save(recipe,book));
        auto j=tls_vk_recipes::journal_path(recipe);assert(tls_vk_recipes::append_journal(j,source,state2));assert(tls_vk_recipes::append_journal(j,packed,state));
        // Simulate termination during final append: prefix remains recoverable.
        {std::ofstream f(j,std::ios::app|std::ios::binary);f<<"torn";}
        std::cout<<"PASS writer: shader persisted and pipeline journal written\n";return 0;
    }
    ReadStatus status;assert(load(disk,key,&status)==words&&status==ReadStatus::hit);
    assert(load(disk,identity("new compiler","frag","exact old GLSL source"),&status).empty()&&status==ReadStatus::missing);
    auto other=identity("compiler-1","frag","other source");fs::copy_file(entry(disk,key),entry(disk,other));
    assert(load(disk,other,&status).empty()&&status==ReadStatus::collision);
    assert(save(disk,other,words)==WriteStatus::collision);
    {std::fstream f(entry(disk,key),std::ios::binary|std::ios::in|std::ios::out);f.seekp(-1,std::ios::end);f.put('x');}
    assert(load(disk,key,&status).empty()&&status==ReadStatus::corrupt);
    assert(save(disk,key,words)==WriteStatus::repaired&&load(disk,key)==words);
    auto blocked=base/"not-a-directory";{std::ofstream f(blocked);f<<"x";}
    assert(save(blocked,key,words)==WriteStatus::io_error);
    assert(save(disk,"bad",{1,2})==WriteStatus::invalid);
    auto limit=base/"budget";fs::create_directories(limit);{std::ofstream f(limit/"large.bin");f.put('a');}fs::resize_file(limit/"large.bin",max_cache_bytes);
    assert(save(limit,key,words)==WriteStatus::full);
    auto book=tls_vk_recipes::load(recipe);assert(book.size()==1&&book.contains(source,state));
    auto js=tls_vk_recipes::journals(recipe);assert(js.size()==1);
    auto recovered=tls_vk_recipes::recover_journal(js.front(),book);assert(recovered.recovered==2&&recovered.incomplete&&book.size()==3&&book.contains(packed,state));
    assert(tls_vk_recipes::save(recipe,book));assert(tls_vk_recipes::encode(tls_vk_recipes::load(recipe))==tls_vk_recipes::encode(book));
    assert(tls_vk_recipes::recover_journal(js.front(),book).recovered==0);
    assert(tls_vk_cache_io::root_for("/app/build/unified-graphics-r2/wiiboot.exe","/elsewhere")==fs::path("/app/build/unified-graphics-r2/run-vulkan"));
    assert(tls_vk_cache_io::root_for("/app/build/unified-graphics/wiiboot.exe","/elsewhere")==fs::path("/app/build/run-vulkan"));
    assert(tls_vk_cache_io::root_for("/app/wiiboot.exe","/elsewhere")==fs::path("/elsewhere"));
    std::cout<<"PASS reader: separate-process cache hit, compiler invalidation, collision protection, corruption repair, I/O and budget reporting, journal recovery/deduplication, launcher path selection\n";
}
