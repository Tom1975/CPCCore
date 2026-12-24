"""Switch-level simulation of the HD6845S (CRTC 0) from the netlist of https://github.com/waitingforvsync/hd6845-trace

Ratioed NMOS : each transistor that conducts is a conductance W/L (depletion loads : W/L x kdep), each group of nodes
they join is solved as a resistive network, a node with no path to a supply keeps its charge. Unit delay between waves.
The netlist is not in this repository (no licence) : see README.md.
"""
import json, os, numpy as np, numba as nb
NL=os.environ.get('HD6845_NETLIST','hd6845-trace/out/netlist.json')
@nb.njit(cache=True)
def settle(q,qn,val,rail,V,chp,chl,gtp,gtl,tg,c1,c2,g,dep,cap,idx,A,b,thr):
    # unit-delay waves ; returns number of waves, -1 if it does not settle
    n=len(val); inq=np.zeros(n,np.uint8); grp=np.empty(n,np.int64)
    done=np.zeros(n,np.int64); wave=0
    nxt=np.empty(n,np.int64); chg=np.empty(n,np.int64); inq2=np.empty(n,np.int64); newv=np.empty(n,np.uint8)
    while qn>0:
        wave+=1
        if wave>6000: return -wave
        seq=wave>60
        nc=0
        for qi in range(qn):
            s=q[qi]
            if rail[s] or done[s]==wave: continue
            m=1; grp[0]=s; idx[s]=0; done[s]=wave; i=0
            while i<m:
                u=grp[i]; i+=1
                for k in range(chp[u],chp[u+1]):
                    t=chl[k]
                    if not(dep[t] or val[tg[t]]): continue
                    w=c2[t] if c1[t]==u else c1[t]
                    if rail[w] or done[w]==wave: continue
                    done[w]=wave; idx[w]=m; grp[m]=w; m+=1
            if m>A.shape[0]: return -9999
            for a in range(m):
                b[a]=1e-7*cap[grp[a]]*V[grp[a]]
                for c in range(m): A[a,c]=0.
                A[a,a]=1e-7*cap[grp[a]]
            for a in range(m):
                u=grp[a]
                for k in range(chp[u],chp[u+1]):
                    t=chl[k]
                    if not(dep[t] or val[tg[t]]): continue
                    w=c2[t] if c1[t]==u else c1[t]
                    if w==u: continue
                    A[a,a]+=g[t]
                    if rail[w]: b[a]+=g[t]*val[w]
                    else: A[a,idx[w]]-=g[t]
            for p in range(m):
                for r in range(p+1,m):
                    if A[r,p]!=0.:
                        f=A[r,p]/A[p,p]
                        for c in range(p,m): A[r,c]-=f*A[p,c]
                        b[r]-=f*b[p]
            for p in range(m-1,-1,-1):
                x=b[p]
                for c in range(p+1,m): x-=A[p,c]*b[c]
                b[p]=x/A[p,p]
            for a in range(m):
                u=grp[a]; V[u]=b[a]; nv=1 if b[a]>thr else 0
                if nv!=val[u]: chg[nc]=u; newv[nc]=nv; nc+=1
            if seq and nc>0:
                qi+=1; break
        rem=0
        if seq and nc>0:
            for k in range(qi,qn): nxt[rem]=q[k]; inq2[rem]=q[k]; rem+=1
        qn=0; inq[:]=0
        for i in range(rem):
            nxt[qn]=inq2[i]; inq[inq2[i]]=1; qn+=1
        for i in range(nc): val[chg[i]]=newv[i]
        for i in range(nc):
            u=chg[i]
            for k in range(gtp[u],gtp[u+1]):
                t=gtl[k]
                if dep[t]: continue
                for w in (c1[t],c2[t]):
                    if not rail[w] and not inq[w]: inq[w]=1; nxt[qn]=w; qn+=1
        for i in range(qn): q[i]=nxt[i]
    return wave
# AMB-020 of the trace : two gates drive the line tc1_x1, and every frame is then irregular, even with R8 = 0. The gates of
# tc1_o4020 and tc1_o3740 (selects of the VSYNC switch) are given NOT tcw_o3820, the others NOT ras_o0_sel1. west=None :
# the netlist as published. The numbers are transistor ids of the commit in README.md, checked by Chip.
AMB020=frozenset({1700,1701,1713,1714,1716,1706,1707})
class Chip:
    def __init__(s,thr=.3,kdep=.3,west=AMB020):
        n=json.load(open(NL))
        # AMB-020 : split the doubly driven line tc1_x1. W = NOT tcw_o3820 (+ west load), E = NOT ras_o0_sel1
        if west is not None:
            W=max(x['id'] for x in n['nodes'])+1; n['nodes'].append({'id':W,'name':'x1w'}); E_=[x['id'] for x in n['nodes'] if x['name']=='tc1_x1'][0]
            nm={x['id']:x['name'] for x in n['nodes']}
            for t in n['transistors']:
                if t['id'] in set(west) and nm[t['gate']]!='tc1_x1': raise SystemExit('transistor ids changed in the netlist : use the commit of README.md, or update AMB020')
                if t['id'] in {1717,1720}|set(west):
                    for k in('gate','c1','c2'):
                        if t[k]==E_: t[k]=W
        s.names={x['name']:i for i,x in enumerate(n['nodes'])}
        ident={x['id']:i for i,x in enumerate(n['nodes'])}; N=len(n['nodes']); s.N=N
        vss,vcc=s.names['vss'],s.names['vcc']; T=[]
        for t in n['transistors']:
            if t['kind'] in('clamp','field'): continue
            G,a,b=(ident[t[k]] for k in('gate','c1','c2'))
            d=G in(a,b) and G!=vss
            if G==vss:
                if vss in(a,b): continue
                d=True
            if a==b: continue
            T.append((G,a,b,t['w']/t['l']*(kdep if d else 1),d))
        s.tg=np.array([t[0] for t in T]);s.c1=np.array([t[1] for t in T]);s.c2=np.array([t[2] for t in T])
        s.g=np.array([t[3] for t in T]);s.dep=np.array([t[4] for t in T],np.uint8)
        def csr(pairs):
            l=[[] for _ in range(N)]
            for i,u in pairs:l[u].append(i)
            p=np.zeros(N+1,np.int64);p[1:]=np.cumsum([len(x) for x in l])
            return p,np.array([i for x in l for i in x])
        s.chp,s.chl=csr([(i,u) for i,t in enumerate(T) for u in(t[1],t[2])])
        s.gtp,s.gtl=csr([(i,t[0]) for i,t in enumerate(T)])
        s.cap=np.ones(N)
        for x,t in enumerate(T): s.cap[t[0]]+=1
        s.val=np.zeros(N,np.uint8);s.V=np.zeros(N);s.rail=np.zeros(N,np.uint8)
        s.rail[[vss,vcc]]=1;s.val[vcc]=1;s.V[vcc]=1
        s.pins=['clk','e','rw','rs','cs','res','lpstb']+['d%d'%i for i in range(8)]
        for p in s.pins:s.rail[s.names[p]]=1
        s.q=np.empty(N,np.int64);s.idx=np.zeros(N,np.int64);s.A=np.zeros((400,400));s.b=np.zeros(400);s.thr=thr
        s.set(cs=1,rw=1);s.q[:N]=np.arange(N);s._go(N)
    def _go(s,qn):
        r=settle(s.q,qn,s.val,s.rail,s.V,s.chp,s.chl,s.gtp,s.gtl,s.tg,s.c1,s.c2,s.g,s.dep,s.cap,s.idx,s.A,s.b,s.thr)
        if r<0: s.bad=getattr(s,'bad',0)+1
        return r
    def set(s,**kw):
        todo=set()
        for k,v in kw.items():
            u=s.names[k]
            if s.val[u]!=v:
                s.val[u]=v;s.V[u]=v
                for t in s.gtl[s.gtp[u]:s.gtp[u+1]]:todo|={s.c1[t],s.c2[t]}
                for t in s.chl[s.chp[u]:s.chp[u+1]]:todo|={s.c1[t],s.c2[t]}
        todo=[u for u in todo if not s.rail[u]]
        s.q[:len(todo)]=todo
        return s._go(len(todo))
    def bus(s,rs,v):
        s.set(rs=rs,rw=0,cs=0);s.set(**{'d%d'%i:v>>i&1 for i in range(8)});s.set(e=1);s.set(e=0);s.set(cs=1,rw=1)
    def wr(s,r,v): s.bus(0,r);s.bus(1,v)
    def __getitem__(s,n): return int(s.val[s.names[n]])
    def num(s,p,n,suf='',inv=0): return sum((s[f'{p}{i}{suf}']^inv)<<i for i in range(n))
    def reset(s):
        s.set(res=0,lpstb=0)
        for i in range(6): s.set(clk=0);s.set(clk=1)
        s.set(res=1)
    def st(s):
        return dict(c0=s.num('hc',8),c4=s.num('rc',7),c9=s.num('sl',5),c3h=s.num('c4l',4),c3l=s.num('hsw',4),
          ma=s.num('ma',14),ra=s.num('ra',5),de=s['disptmg'],hs=s['hsync'],vs=s['vsync'],cu=s['cudisp'])

FIELDS=('c0','c4','ra','ma','de0','de1','hsync','vsync')
@nb.njit(cache=True)
def setp(u,v,q,val,rail,V,chp,chl,gtp,gtl,tg,c1,c2,g,dep,cap,idx,A,b,thr):
    if val[u]==v: return 0
    val[u]=v;V[u]=v;n=0
    seen=np.zeros(len(val),np.uint8)
    for a in range(2):
        p,l=(gtp,gtl) if a==0 else (chp,chl)
        for k in range(p[u],p[u+1]):
            for w in (c1[l[k]],c2[l[k]]):
                if not rail[w] and not seen[w]: seen[w]=1;q[n]=w;n+=1
    return settle(q,n,val,rail,V,chp,chl,gtp,gtl,tg,c1,c2,g,dep,cap,idx,A,b,thr)
@nb.njit(cache=True)
def runc(n,ev,phase,pin,sig,sp,out,args):
    # pin: clk,e,rw,rs,cs,d0..d7 ; sig/sp: bits of each recorded value ; ev rows (t,reg,val)
    q,val,rail,V,chp,chl,gtp,gtl,tg,c1,c2,g,dep,cap,idx,A,b,thr=args
    e=0;bad=0
    for i in range(n+1):
        if setp(pin[0],1,*args)<0: bad+=1
        if i>0: out[i-1,5]=val[sig[sp[4]]]
        if i==n: break
        for half in range(2):
            if half==1:
                x=0
                for k in range(sp[1],sp[2]): x|=int(val[sig[k]])<<(k-sp[1])
                out[i,1]=x
                if setp(pin[0],0,*args)<0: bad+=1
            if half==phase:
                while e<len(ev) and ev[e,0]==i:
                    for w in range(2):
                        setp(pin[3],w,*args);setp(pin[2],0,*args);setp(pin[4],0,*args)
                        for k in range(8): setp(pin[5+k],ev[e,1+w]>>k&1,*args)
                        setp(pin[1],1,*args);setp(pin[1],0,*args);setp(pin[4],1,*args);setp(pin[2],1,*args)
                    e+=1
        for f in range(8):
            if f==1 or f==5: continue
            x=0
            for k in range(sp[f],sp[f+1]): x|=int(val[sig[k]])<<(k-sp[f])
            out[i,f]=x
    return bad
def fastrun(sil,n,ev=(),phase='L'):
    c=sil.c
    if not hasattr(c,'fs'):
        g=[[f'hc{i}' for i in range(8)],[f'rc{i}' for i in range(7)],[f'ra{i}' for i in range(5)],[f'ma{i}' for i in range(14)],['disptmg'],['disptmg'],['hsync'],['vsync']]
        c.fs=(np.array([c.names[x] for y in g for x in y]),np.cumsum([0]+[len(y) for y in g]),np.array([c.names[x] for x in ['clk','e','rw','rs','cs']+[f'd{i}' for i in range(8)]]))
    s,sp,pin=c.fs;E=np.array(sorted(ev,key=lambda e:e[0]),np.int64).reshape(-1,3);out=np.zeros((n,8),np.int64)
    a=(c.q,c.val,c.rail,c.V,c.chp,c.chl,c.gtp,c.gtl,c.tg,c.c1,c.c2,c.g,c.dep,c.cap,c.idx,c.A,c.b,c.thr)
    sil.bad=runc(n,E,1 if phase=='L' else 0,pin,s,sp,out,a)
    return out

class Silicon:
    """The chip with its registers R0..R15 programmed ; run() gives one row per character : FIELDS"""
    def __init__(s,R,**k):
        s.c=c=Chip(**k);c.reset()
        for _ in range(2):
            for i,v in enumerate(R): c.set(clk=0);c.set(clk=1);c.wr(i,v)
        c.set(clk=0)
    def snap(s): return s.c.val.copy(),s.c.V.copy()
    def load(s,x): s.c.val[:]=x[0];s.c.V[:]=x[1]
    def run(s,n,ev=(),phase='L'): return fastrun(s,n,ev,phase)
