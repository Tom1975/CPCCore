"""Compares CRTC_0.cpp with the simulated HD6845S, character by character (see README.md).

  compare.py [--exe crtc_trace.exe] [--jobs 8] [--phase L|H] [--half] [--show CLASS ...]

Static screen of 16 characters, then one register write (or R0 = 0, 1, 2 for a few us) on every C0 of several lines.
"""
import argparse, collections, subprocess
from multiprocessing import Pool
import numpy as np
from hdsim import Silicon, FIELDS
W=16; N=W*36
BASE=[15,8,10,0x23,3,0,2,2,0,3,0,0,1,0x20,1,0x22]          # 4 rows of 4 lines
def base(r5): b=BASE[:]; b[5]=r5; return b
BASES={'R5=0':base(0),'R5=3':base(3)}
LINES={'R5=0':{'middle':5,'row end':7,'before last':14,'last':15},
       'R5=3':{'middle':5,'row end':7,'before last':14,'last':15,'add 1':16,'add 3':18}}
VAL={0:(0,1,2,3,7,14,20),1:(0,4,12,15,30),2:(0,5,12,30),3:(0x21,0x25,0x43,0x2F),4:(0,1,2,5,20),5:(0,1,2,5,20),
     6:(0,1,3,4,10),7:(0,1,3,4,10),9:(0,1,2,5,20),12:(0x15,),13:(0x77,)}
SCEN=[[(c,r,v)] for r,vs in VAL.items() for v in vs for c in range(W)] \
    +[[(c,0,v),(c+k,0,15)] for v in (0,1,2) for c in range(v+1) for k in (1,2,3,4,5,6,7,9,12)]
def name(ev):
    c,r,v=ev[0]
    if len(ev)>1: return f'R0={v} then 15'
    if r: return f'R{r}'
    return 'R0=2' if v==2 else 'R0=C0' if v==c else f'R0={v}' if v<2 else 'R0 on C0=R0' if c==15 else 'R0 other'
def ours(exe,jobs):
    text=''.join(' '.join(map(str,[*R,n,len(ev),*(x for e in ev for x in e)]))+'\n' for R,n,ev in jobs)
    out=subprocess.run([exe],input=text,capture_output=True,text=True,check=True).stdout
    return [np.array([l.split()[:8] for l in b.strip().split('\n')],int) for b in out.split('#') if b.strip()]
def frame_start(t,first):
    for i in range(first,len(t)):
        if t[i][0]==0 and t[i][1]==0 and t[i][2]==0 and t[i-1][1]!=0: return i
    raise SystemExit('no frame start found')
def job(a):
    b,ln,exe,phase,half=a; R=BASES[b]; at=LINES[b][ln]*W
    i=frame_start(Silicon(R).run(W*60),W*30); s=Silicon(R); s.run(i+at); sn=s.snap()
    j=frame_start(ours(exe,[(R,W*60,[])])[0],W*30)+at; res=[]
    for ev,u in zip(SCEN,ours(exe,[(R,j+N,[(j+c,r,v) for c,r,v in ev]) for ev in SCEN])):
        s.load(sn); x=s.run(N,ev,phase); d=x!=u[j:j+N]
        if not half: d[:,FIELDS.index('de1')]=False
        w=np.nonzero(d.any(1))[0]
        res.append((name(ev),b,ln,ev,None if not len(w) else (int(w[0]),[f for f,q in zip(FIELDS,d[w[0]]) if q],x[w[0]].tolist(),u[j+w[0]].tolist())))
    return res
if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exe',default='./crtc_trace.exe'); ap.add_argument('--jobs',type=int,default=8)
    ap.add_argument('--phase',choices='LH',default='L',help='half of CLK the write lands in')
    ap.add_argument('--half',action='store_true',help='also compare de1, DISPTMG in the second half of the character')
    ap.add_argument('--show',nargs='*',default=[],help='classes to detail')
    a=ap.parse_args()
    with Pool(a.jobs) as p: res=[x for r in p.map(job,[(b,l,a.exe,a.phase,a.half) for b in BASES for l in LINES[b]],chunksize=1) for x in r]
    total=collections.Counter(x[0] for x in res); bad=collections.Counter(x[0] for x in res if x[4])
    for k in total: print(f'{k:14} {bad[k]:4} different / {total[k]}')
    for x in res:
        if x[4] and x[0] in a.show: print(x[0],x[1],x[2],x[3],'char',x[4][0],x[4][1],'silicon',x[4][2],'ours',x[4][3])
