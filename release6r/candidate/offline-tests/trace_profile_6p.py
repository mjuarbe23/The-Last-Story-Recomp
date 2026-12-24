"""Verify actual lean/full/off trace profiles; optional real CSV replay.
Host fixture only; never writes to user installation or shader caches.
"""
import os, subprocess, tempfile, csv, sys, pathlib, collections
rt=pathlib.Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
fixture=r'''
#include "tls_6e_trace.hpp"
#include <cassert>
#include <thread>
#include <cstdlib>
#include <string>
#include <fstream>
#include <map>
int main(int argc,char** argv){
 using namespace tls_6e_trace;
 const std::string mode=argv[1];
 if(mode=="off"){assert(!start());return 0;}
 assert(start());
 assert(release_lean==(mode!="full"));
 if(mode=="burst"){
   // Stop background writer before invoking checkpoints manually. Exercise
   // exact production checkpoint budget and independent presentation lane.
   auto* w=writer;
   {std::lock_guard<std::mutex> lk(w->mutex);w->stop=true;w->cv.notify_all();}
   w->worker.join();
   for(unsigned i=0;i<9000;++i)span("6p_sdl_poll",i,5000);
   for(unsigned i=0;i<100;++i)span("xfb_unique_present",100000+i*33367,0,i);
   w->checkpoint(false);assert(w->detail_next==4096&&w->present_next==100&&w->max_rows==4196);
   w->checkpoint(false);assert(w->detail_next==8192&&w->present_next==100);
   w->checkpoint(false);assert(w->detail_next==9000&&w->present_next==100);
   dump();return 0;
 }
 if(mode=="replay"){
   std::ifstream input(argv[2]);assert(input);
   std::string line;std::getline(input,line);std::map<std::string,size_t> events;
   while(std::getline(input,line)){
     const char* text=line.c_str();const char* comma=std::strchr(text,',');assert(comma);
     const auto& key=events.try_emplace(std::string(text,comma),0).first->first;
     unsigned long long t,u,a,b;
     assert(std::sscanf(comma+1,"%llu,%llu,%llu,%llu",&t,&u,&a,&b)==4);
     span(key.c_str(),t,u,a,b);
   }
   // Event names live through final flush.
   dump();
   return 0;
 }
 if(mode=="full"){
   for(unsigned i=0;i<1000;++i)mark("ordinary",i);
 }else{
   for(unsigned i=0;i<1500000;++i){mark("6g_field_output",i);span("idle",i,5001);}
   assert(cursor.load()==0);
 }
 for(unsigned i=0;i<100;++i)span("xfb_unique_present",100000+i*33367,0,i);
 span("6p_sdl_poll",1,114908);
 span("6p_sdl_handler",2,84882,123);
 span("6k_vkCreateGraphicsPipelines",3,181559,241,1707139074);
 span("guest_queue_wait",4,1002,5);
 span("vi_clock_lateness",5,11719);
 span("6h_texture_resolve_upload",6,12970);
 span("6g_field_lateness",7,1500);
 mark("6q_shader_promote",220,20);
 if(mode=="crash"){
     // writer must persist both lanes independently across an abrupt exit.
     std::this_thread::sleep_for(std::chrono::milliseconds(1400));
     std::_Exit(19);
 }
 dump();dump();
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=pathlib.Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++20','-O1','-pthread','-Dnear=','-Dfar=','-Dsmall=char','-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 environment={k:v for k,v in os.environ.items() if k not in ('TLS_VK_6E_TRACE_OFF','TLS_VK_6P_FULL_TRACE')}
 for mode in ('lean','full','off','crash','burst'):
  d=p/mode;d.mkdir()
  if mode=='full':(d/'TLS_6P_FULL_TRACE').touch()
  if mode=='off':(d/'TLS_6P_TRACE_OFF').touch()
  r=subprocess.run([str(p/'test'),mode],cwd=d,env=environment,capture_output=True,text=True)
  print(r.stderr.strip())
  assert r.returncode==(19 if mode=='crash' else 0)
  files=list(d.glob('TLS_6R_trace_*.csv'))
  if mode=='off':assert not files;print('PASS off profile writes nothing');continue
  assert len(files)==1
  rows=list(csv.DictReader(files[0].open()))
  present=[int(x['a']) for x in rows if x['event']=='xfb_unique_present']
  assert present==list(range(100))
  counts=collections.Counter(x['event'] for x in rows)
  if mode=='burst':
   assert counts['6p_sdl_poll']==9000 and len(rows)==9100
   print('PASS 4096 detail rows per checkpoint, independent presents, backlog drained, no duplicates');continue
  for e in ('6p_sdl_poll','6p_sdl_handler','6k_vkCreateGraphicsPipelines','guest_queue_wait','vi_clock_lateness','6h_texture_resolve_upload','6g_field_lateness','6q_shader_promote'):assert counts[e]==1
  assert counts['ordinary']==(1000 if mode=='full' else 0)
  assert not counts['idle'] and not counts['6g_field_output']
  print('PASS',mode,'rows',len(rows),'all 100 presents and 8 significant events')
 if len(sys.argv)>1:
  src=pathlib.Path(sys.argv[1]).resolve();d=p/'replay';d.mkdir()
  r=subprocess.run([str(p/'test'),'replay',str(src)],cwd=d,env=environment,check=True,capture_output=True,text=True)
  print(r.stderr.strip())
  result=list(d.glob('TLS_6R_trace_*.csv'))[0]
  # Compare all unique present IDs/timestamps in source order; check each
  # measured large stall from the source remains visible.
  def summarize(f):
   count=0; present=[]; critical=[]
   with f.open(newline='') as fh:
    for row in csv.DictReader(fh):
     count+=1
     if row['event']=='xfb_unique_present':present.append((row['start_us'],row['a'],row['b']))
     if row['event'] in ('events','6k_vkCreateGraphicsPipelines','vi_clock_lateness','6h_texture_resolve_upload') and int(row['duration_us'])>=10000:critical.append(tuple(row.values()))
   return count,present,critical
  old_n,old_p,old_s=summarize(src);new_n,new_p,new_s=summarize(result)
  assert old_p==new_p and sorted(old_s)==sorted(new_s)
  assert new_n<old_n/4
  print('PASS real-record replay:',old_n,'->',new_n,'rows;',len(new_p),'identical presents;',len(new_s),'key long stall records retained')
  print('CSV bytes:',src.stat().st_size,'->',result.stat().st_size)
