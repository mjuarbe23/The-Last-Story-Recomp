"""Reconstruct EFB shape-only seed from the 6L hardware trace.
Usage: python trace_seed_6m.py TLS_6L_trace_1797632086546.csv
No pandas, no game assets, no guest-address output.
"""
import csv,sys,collections
from pathlib import Path
rows=collections.defaultdict(list)
with open(sys.argv[1],newline='') as f:
 for row in csv.DictReader(f):
  if row['event'] in ('xfb_unique_present','6h_efb_target','6h_image_create'):
   rows[row['event']].append(tuple(map(int,(row['start_us'],row['duration_us'],row['a'],row['b']))))
present=sorted(rows['xfb_unique_present'])
start=present[0][0]
lo,hi=max(((a[0],b[0]) for a,b in zip(present,present[1:]) if b[0]-start>=200000),key=lambda v:v[1]-v[0])
def counts(lo,hi):
 targets=[r for r in rows['6h_efb_target'] if lo<=r[0]<hi]
 return collections.Counter((w//4,h//4) for t,d,w,h in rows['6h_image_create'] if any(tt<=t and t+d<=tt+dd for tt,dd,_,_ in targets))
startup=counts(start-100000,start);burst=counts(lo,hi)
print('Startup',startup,'gameplay',burst,'gap_us',hi-lo)
assert startup+burst==collections.Counter({(320,224):13,(640,448):6,(80,56):6,(160,112):2})
print('PASS exact 27-shape seed from actual nested EFB allocation spans')
