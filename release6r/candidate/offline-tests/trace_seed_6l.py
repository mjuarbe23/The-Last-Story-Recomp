"""Reproduce measured 6K burst shape inventory, using only user trace metadata.
Usage: python trace_seed_6l.py TLS_6K_trace_*.csv
Only accept image-create spans fully nested in actual texture-upload spans
and an exact mip-chain size matching the upload byte count.
"""
from collections import defaultdict, Counter
from pathlib import Path
from bisect import bisect_right
import csv, sys
rows=defaultdict(list)
with Path(sys.argv[1]).open(newline='') as f:
    for r in csv.DictReader(f):
        if r['event'] in ('6h_texture_upload','6h_image_create','6h_texture_resolve_upload'):
            rows[r['event']].append(tuple(int(r[k]) for k in ('start_us','duration_us','a','b')))
for r in rows.values():r.sort()
uploads=rows['6h_texture_upload'];batches=rows['6h_texture_resolve_upload']
ut=[r[0] for r in uploads];bt=[r[0] for r in batches];groups=defaultdict(Counter)
for t,d,w,h in rows['6h_image_create']:
    if not (1<=w<=1024 and 1<=h<=1024):continue
    i=bisect_right(ut,t)-1
    if i<0:continue
    u,du,_,size=uploads[i]
    if not (u<=t and t+d<=u+du):continue
    total=0
    for m in range(1,max(w,h).bit_length()+1):
        total+=max(1,w>>(m-1))*max(1,h>>(m-1))*4
        if total==size:break
    else:continue
    j=bisect_right(bt,t)-1
    if j>=0 and batches[j][0]<=t<=batches[j][0]+batches[j][1]:
        groups[bt[j]][(w,h,m)]+=1
worst=max(groups,key=lambda t:sum(groups[t].values()))
print('Largest validated burst:',sum(groups[worst].values()),'images')
for (w,h,m),n in groups[worst].most_common():print(f'{{{w},{h},{m},{n}}},')
