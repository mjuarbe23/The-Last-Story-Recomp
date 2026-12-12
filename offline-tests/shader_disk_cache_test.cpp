#include "tls_vk_shader_disk_cache.hpp"
#include <cassert>
#include <iostream>
using namespace tls_vk_shader_disk_cache;
int main(){
 auto dir=fs::temp_directory_path()/("tls-shader-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 fs::create_directories(dir);
 auto key=identity("compiler-1","vert","exact source");
 std::vector<uint32_t> words={0x07230203,0x10000,0,1,0,0x10000}; // structural fixture, not executable shader
 assert(load(dir,key).empty());save(dir,key,words);assert(load(dir,key)==words);
 assert(load(dir,identity("compiler-2","vert","exact source")).empty());
 assert(load(dir,identity("compiler-1","frag","exact source")).empty());
 assert(load(dir,identity("compiler-1","vert","different source")).empty());
 auto other=identity("compiler-1","vert","collision fixture");fs::copy_file(entry(dir,key),entry(dir,other));assert(load(dir,other).empty());
 {std::fstream f(entry(dir,key),std::ios::binary|std::ios::in|std::ios::out);f.seekp(-1,std::ios::end);f.put('x');}assert(load(dir,key).empty());
 auto bad=identity("compiler-1","vert","bad");save(dir,bad,{1,2,3});assert(!fs::exists(entry(dir,bad)));
 {std::ofstream f(dir/"compiler.exe");f<<"first";}auto c=compiler_identity(dir/"compiler.exe");{std::ofstream f(dir/"compiler.exe");f<<"other";}assert(c!=compiler_identity(dir/"compiler.exe"));
 fs::remove_all(dir);std::cout<<"PASS disk cache exact identity, compiler/stage/source invalidation, checksum corruption, collision and invalid module rejection\n";
}
