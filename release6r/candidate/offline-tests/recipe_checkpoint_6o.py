"""Exact startup checkpoint body; real recipe journal and validated snapshot."""
from pathlib import Path
import subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_raster.cpp').read_text()
body=s[s.index('    void checkpoint_recovered_recipes('):s.index('    void prewarm_hybrid(')]
fixture=r'''
#include "tls_vk_pipeline_recipes.hpp"
#include <cassert>
namespace fs=std::filesystem;
struct Persistent{
 tls_vk_recipes::Book recipes;
 fs::path recipe_path;
 std::vector<fs::path> prior_journals;
 bool startup_recovered_recipes=true,journal_recovery_complete=true;
 size_t startup_recovered_count=1;
'''+body+r'''
};
int main(){
 using namespace tls_vk_recipes;
 Persistent p;p.recipe_path="v3/test.bin";
 auto key=State::make(0,false,false,0,0,3).key();std::string src=std::string("vertex",6)+char(0)+"fragment";
 auto journal=journal_path(p.recipe_path);assert(append_journal(journal,src,key));
 p.prior_journals.push_back(journal);auto result=recover_journal(journal,p.recipes);assert(result.recovered==1&&!result.incomplete);
 p.checkpoint_recovered_recipes(false);assert(fs::exists(journal)&&!fs::exists(p.recipe_path));
 p.checkpoint_recovered_recipes(true);assert(!fs::exists(journal)&&p.prior_journals.empty()&&load(p.recipe_path).contains(src,key));
 auto incomplete=journal_path(p.recipe_path);assert(append_journal(incomplete,src,key));
 p.prior_journals.push_back(incomplete);p.journal_recovery_complete=false;p.checkpoint_recovered_recipes(true);
 assert(fs::exists(incomplete)&&load(p.recipe_path).contains(src,key));
 puts("PASS 6O startup snapshot after successful driver save only; failed save retains journal; incomplete evidence retained");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-pthread','-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],cwd=p,check=True)
