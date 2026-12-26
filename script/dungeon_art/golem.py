# A tallow golem: modelled from soft shapes, lit by its own candles, then reduced to pixel art with fixed color ramps.
import numpy as np, sys, math
W,H,SS=112,102,4
GX,GY=52,86            # the point on the ground under the body
YAW,TILT=math.radians(52),math.radians(12)
WAX,BONE,IRON,GEM,EYE,DARK,TOOTH,WICK=range(1,9)
hexs=lambda s:np.array([[int(c[i:i+2],16) for i in (0,2,4)] for c in s.split()],float)
RAMP={WAX:hexs('26131f 47232f 73403a 9f6844 c69858 e2c47c f3e2ac fff7da'),
      BONE:hexs('1c1722 393140 645a62 948a84 c0b6a4 e4dcc6 f8f4e2 fffff4'),
      IRON:hexs('12101a 232431 3a3f50 59637a 7f8ba0 a9b5c4 d6e0ea ffffff'),
      GEM:hexs('2c0e4a 471a7c 6a30b4 8e48dc ac68f0 c990fa e4c0ff fbeeff'),
      EYE:hexs('7a2008 b03a0a e06414 f88c24 ffb444 ffd878 fff0b4 ffffe6'),
      DARK:hexs('0c060c 0c060c 140a12 1c0e16 28141a 341a1e 40221f 4c2a22'),
      TOOTH:hexs('2a2028 4a3c42 7c6c66 aa9a86 d2c4a4 ece2c6 fdf8e4 ffffff'),
      WICK:hexs('140a0c 1c0e10 281414 341a16 44221a 58301e 70421e 8a5420')}
HOT=hexs('4a1a1c 86341c bc5820 e4842c fbb044 ffd06c ffe8a0 fffad8')
OUT=np.array([22,10,16],float)
def length(a): return np.sqrt((a*a).sum(-1))
def smin(a,b,k): h=np.clip(0.5+0.5*(b-a)/k,0,1); return b+(a-b)*h-k*h*(1-h)
def ell(p,c,r): r=np.array(r,float); q=(p-np.array(c))/r; k0=length(q); k1=length(q/r); return np.where(k1>1e-6,k0*(k0-1)/np.maximum(k1,1e-6),-min(r))
def cone(p,a,b,ra,rb):
    a=np.array(a,float); b=np.array(b,float); ab=b-a; t=np.clip(((p-a)@ab)/max(ab@ab,1e-6),0,1); return length(p-a-t[:,None]*ab)-(ra+(rb-ra)*t)
def cyl(p,a,h,r):   # upright candle with a soft edge
    q=p-np.array(a,float); dx=np.sqrt(q[:,0]**2+q[:,2]**2)-r+.5; dy=np.abs(q[:,1]-h/2)-h/2+.5
    return np.minimum(np.maximum(dx,dy),0)+np.sqrt(np.maximum(dx,0)**2+np.maximum(dy,0)**2)-.5
def torus(p,c,n,R,r):
    n=np.array(n,float); n/=np.linalg.norm(n); q=p-np.array(c,float); h=q@n; return np.sqrt((np.sqrt(np.maximum((q*q).sum(-1)-h*h,0))-R)**2+h*h)-r
def lerp(a,b,t): return tuple(np.array(a,float)*(1-t)+np.array(b,float)*t)

def make_pose(kind,k,n):
    f=k/n; s=math.sin(2*math.pi*f); c=math.cos(2*math.pi*f)
    P=dict(bob=0,lean=0,sq=0,near=(0,0),far=(0,0),jaw=0,flare=1,arms=None,shake=0,impact=None)
    P['ne'],P['nf']=(3,27,27),(13,11,25); P['fe'],P['ff']=(5,27,-26),(16,12,-24)
    if kind=='idle':
        P.update(bob=.9*s,lean=.015*s,sq=.35*s,jaw=.5+.5*s); 
        P['nf']=(13+.5*s,11+1.1*s,25.4); P['ff']=(16+.5*s,12+1.1*s,-24.4)
    if kind=='walk':
        P.update(near=(7.5*s,max(0,c)*4.5),far=(-7.5*s,max(0,-c)*4.5),bob=1.5*abs(c)-.5,lean=-.03+.03*c,jaw=.4)
        P['nf']=(12-9*s,12+1.5*abs(s),25); P['ne']=(3-4*s,27,27); P['ff']=(14+9*s,12.5+1.5*abs(s),-24); P['fe']=(5+4*s,27,-26)
    if kind=='attack':
        # windup, slam, rest
        up=dict(ne=(-2,46,27),nf=(3,63,24),fe=(2,46,-26),ff=(6,63,-22),lean=.17,bob=1.5,jaw=1.6,flare=.8)
        dn=dict(ne=(17,25,21),nf=(30,7.5,13),fe=(18,25,-20),ff=(31,7.5,-10),lean=-.30,bob=-3.5,jaw=2.2,flare=1.7)
        re=dict(ne=P['ne'],nf=P['nf'],fe=P['fe'],ff=P['ff'],lean=0,bob=0,jaw=.5,flare=1)
        keys=[(re,0),(up,.55),(up,.95),(up,1.0),(dn,.9),(dn,1.0),(dn,1.0),(dn,.72),(dn,.36),(dn,.1)]
        K,t=keys[k]
        if K is dn and k==4: base=up
        else: base=re
        for q in re: P[q]=lerp(base[q],K[q],t) if isinstance(re[q],tuple) else base[q]*(1-t)+K[q]*t
        P['near']=(-3*t if K is dn else 2*t,0); P['far']=(3*t if K is dn else 0,0)
        if k>=5: P['impact']=k-5
    return P

def build(P):
    bob=P['bob']; ca,sa=math.cos(P['lean']),math.sin(P['lean'])
    def U(q):  # the upper body leans around hips
        x,y,z=q; y-=16; return (x*ca-y*sa,16+bob+x*sa+y*ca,z)
    sq=P['sq']; nx,ny=P['near']; fx,fy=P['far']
    candles=[((13,51,-1),11,2.7,1.0),((-4,50,7),13,2.6,.85),((-2,50,-9),11,2.4,.78),((3,43.5,18),9,2.5,.72),((3,43.5,-19),7,2.4,.66),((-1,43,23.5),4,2.1,.5)]
    cs=[(U(c),h,r,f) for c,h,r,f in candles]
    tips=[((c[0],c[1]+h+1.2,c[2]),f) for c,h,r,f in cs]
    ne,nf,fe,ff=P['ne'],P['nf'],P['fe'],P['ff']; ns,fs=U((3,38,17)),U((4,38,-17))
    jaw=P['jaw']
    def scene(p):
        wax=ell(p,(1,22+bob*.6,0),(13.5+sq,13,14+sq))
        wax=smin(wax,ell(p,U((3,35,0)),(11.5,10.5,16)),5)
        wax=smin(wax,ell(p,U((-4,41,0)),(11,10,12)),6)
        for (ox,oy),z in (((nx,ny),8.5),((fx,fy),-8.5)):
            leg=cone(p,(1,17+bob*.5,z*.85),(2+ox,4.5+oy,z*1.15),7.2,6.2)
            leg=smin(leg,ell(p,(4.5+ox,2.6+oy,z*1.2),(9,3.6,7.2)),3)
            wax=smin(wax,leg,3.5)
        for sh,el,fi,z in ((ns,ne,nf,1),(fs,fe,ff,-1)):
            arm=smin(cone(p,sh,el,6.8,4.6),cone(p,el,fi,4.6,5.8),2.2)
            arm=smin(arm,ell(p,fi,(7.6,7.0,7.2)),2.2)
            fv=np.array(fi)-np.array(el); fv/=np.linalg.norm(fv)+1e-6
            for i in range(4):   # fingers
                b=np.array(fi)+fv*3.0+np.array([4.2*(1-.15*i),1.8-i*.4,(i-1.5)*3.7]); arm=smin(arm,cone(p,b,b+fv*3.6+np.array([1.2,-1.4,0]),2.3,1.9),.9)
            # drops hang under the arm
            for t,l in ((.25,5.5),(.55,8.0),(.8,4.5)):
                a=np.array(lerp(el,fi,t)); arm=smin(arm,cone(p,a-(0,4.0,0),a-(0,4.0+l,0),1.7,1.05),1.4)
            wax=smin(wax,arm,2.0)
        for x,z,l in ((9,8,6),(12,2,7.5),(10,-6,5.5),(2,14,7),(-6,12,6)):  # drops of the belly
            wax=smin(wax,cone(p,(x,16+bob,z),(x+.4,16+bob-l,z),2.2,1.15),1.8)
        for (x,y,z),l in (((8,39,13),11),((10,37,9),8),((-1,40,20),10),((9,38,-12),9),((2,41,17),6),((12,26,7),7),((13,27,-6),6)):
            a=np.array(U((x,y,z))); wax=smin(wax,cone(p,a,a-(-.6,l,-.6),2.0,1.5),1.0)
        # a hood of wax around the skull
        hood=ell(p,U((10.0,46.5,0)),(9.6,8.2,10.4)); wax=smin(wax,hood,4)
        for z,l in ((-8.2,11),(-5.4,4.0),(-1.2,3.0),(2.4,4.4),(8.0,8.5)):
            a=np.array(U((19.6-abs(z)*.62,50.0-abs(z)*.35,z))); wax=smin(wax,cone(p,a,a-(-.7,l,0),1.9,1.15),1.3)
        for (c,h,r,f) in cs:
            wax=smin(wax,cyl(p,(c[0],c[1]-3,c[2]),h+3,r),1.5)
            wax=smin(wax,cone(p,(c[0]+r*.7,c[1]+h-1,c[2]+r*.5),(c[0]+r*.9,c[1]+h-6.5,c[2]+r*.7),1.0,.75),.8)
        # skull
        sk=ell(p,U((16.5,43,0)),(8.8,8.2,8.2)); sk=smin(sk,ell(p,U((20.8,37.2,0)),(5.0,4.0,5.2)),2.2)
        sk=smin(sk,cone(p,U((22.8,45.2,-4.6)),U((22.8,45.2,4.6)),1.8,1.8),1.6)   # brows
        eyes=np.minimum(ell(p,U((24.4,41.8,3.7)),(4.2,2.7,2.7)),ell(p,U((24.4,41.8,-3.7)),(4.2,2.7,2.7)))
        nose=ell(p,U((26,37.8,0)),(2.0,1.8,1.3))
        jw=ell(p,U((19.6,31.6-jaw*1.6,0)),(5.6,2.6,5.0)); mouth=ell(p,U((22,34.2-jaw*.7,0)),(6.0,1.2+jaw*.8,5.2))
        bone=np.minimum(sk,jw); cut=-np.minimum(np.minimum(eyes,nose),mouth-.2); sk=np.maximum(bone,cut); hole=cut>bone+.05
        throat=np.minimum(ell(p,U((16.4,42.2,0)),(6.6,5.6,6.8)),ell(p,U((18,34.6-jaw*.5,0)),(5.2,3.6+jaw*.5,4.6)))
        inner=np.minimum(ell(p,U((22.6,41.6,3.6)),(1.5,1.5,1.5)),ell(p,U((22.6,41.6,-3.6)),(1.5,1.5,1.5)))
        teeth=np.full(len(p),1e9)
        for z in (-3.4,-1.15,1.15,3.4):
            a=np.array(U((25.3-abs(z)*.4,35.4,z))); teeth=np.minimum(teeth,cone(p,a,a-(0,1.6,0),1.0,.7))
            a=np.array(U((24.4-abs(z)*.4,32.6-jaw*1.5,z))); teeth=np.minimum(teeth,cone(p,a,a+(0,1.3,0),.95,.65))
        # iron
        fv=np.array(nf)-np.array(ne); w1=np.array(lerp(ne,nf,.52)); iron=torus(p,w1,fv,6.2,1.45)
        fv2=np.array(ff)-np.array(fe); iron=np.minimum(iron,torus(p,lerp(fe,ff,.52),fv2,6.2,1.45))
        for i in range(4): iron=np.minimum(iron,torus(p,w1+np.array([-1.0-.5*i,-6.6-3.3*i,3.2]),(1,0,0) if i%2 else (.25,0,1),1.75,.72))
        gem=ell(p,U((14.4,22.0,0)),(2.8,3.7,3.0)); setting=torus(p,U((13.8,22.0,0)),(1,0,0),3.7,1.0); iron=np.minimum(iron,setting)
        wick=np.full(len(p),1e9)
        for (c,h,r,f) in cs: wick=np.minimum(wick,cone(p,(c[0],c[1]+h-.5,c[2]),(c[0],c[1]+h+1.4,c[2]),.55,.5))
        ds=[(wax,WAX),(sk,BONE),(inner,EYE),(throat,DARK),(teeth,TOOTH),(iron,IRON),(gem,GEM),(wick,WICK)]
        d=np.stack([x for x,_ in ds]); i=d.argmin(0); m=np.array([m for _,m in ds])[i]; return d.min(0),np.where((i==1)&hole,DARK,m)
    return scene,tips

cy,sy,ct,st=math.cos(YAW),math.sin(YAW),math.cos(TILT),math.sin(TILT)
# view: x right, y up, z to the viewer
def to_local(v):
    x,y,z=v[:,0],v[:,1],v[:,2]; y2=y*ct+z*st; z2=-y*st+z*ct; return np.stack([x*cy+z2*sy,y2,-x*sy+z2*cy],-1)
def to_view(q):
    X,Y,Z=q; x=X*cy-Z*sy; z=X*sy+Z*cy; return np.array([x,Y*ct-z*st,Y*st+z*ct])

def torch_heat(x,y,h,t,ph):
    p=y/h
    if p<0 or p>=1: return 0
    b=(math.sin(t*.0105-p*4.6+ph)*.20+math.sin(t*.0237-p*7.4+ph*2.3)*.10)*h*p*p
    sh=.55+.45*math.sqrt(p/.24) if p<.24 else (1-(p-.24)/.76)**.85
    d=abs(x-b)/max(h*.25*sh*(1+.16*math.sin(t*.0301-p*9+ph*1.7)),.1)
    return 0 if d>=1 else min(max((1-d*d)*(1.12-p*.72)+.10,0),1)
def flame_color(h): return (255,250,214) if h>.9 else (255,220,104) if h>.66 else (252,160,36) if h>.40 else (226,88,14) if h>.22 else (150,34,10)

def render(kind,k,n,ms):
    P=make_pose(kind,k,n); scene,tips=build(P); t=ms
    ys,xs=np.mgrid[0:H*SS,0:W*SS]; vx=(xs.ravel()+.5)/SS-GX; vy=GY-(ys.ravel()+.5)/SS
    N=len(vx); depth=np.full(N,70.0); mat=np.zeros(N,int); act=np.arange(N)
    act=act[(vx>-46)&(vx<50)&(vy<80)&(vy>-9)]
    for _ in range(46):
        d,m=scene(to_local(np.stack([vx[act],vy[act],depth[act]],-1))); hit=d<.06; mat[act[hit]]=m[hit]; depth[act]-=np.where(hit,0,d*.86); act=act[~hit&(depth[act]>-60)]
        if len(act)==0: break
    I=np.nonzero(mat)[0]; V=np.stack([vx[I],vy[I],depth[I]],-1); e=.35; nrm=np.zeros((len(I),3))
    for a in range(3):
        o=np.zeros(3); o[a]=e; nrm[:,a]=scene(to_local(V+o))[0]-scene(to_local(V-o))[0]
    nrm/=length(nrm)[:,None]+1e-9
    ao=np.zeros(len(I))
    for s_ in (1.5,3.5,7): ao+=np.clip(scene(to_local(V+nrm*s_))[0]/s_,0,1)/3
    key=np.array([-.50,.72,.48]); key/=np.linalg.norm(key)
    lum=.17+.62*np.clip(nrm@key,0,1)+.12*(nrm[:,1]*.5+.5); lum*=.42+.58*ao
    glow=np.zeros(len(I)); warm=np.zeros(len(I))
    for (q,f) in tips:
        L=to_view(q)+np.array([0,3,0]); D=L-V; dist=length(D); fl=f*P['flare']
        nl=np.clip((nrm*D).sum(-1)/dist*.75+.25,0,1); warm+=fl*nl*1.0/(1+(dist/9.0)**2); glow+=fl*np.exp(-dist/4.2)
    m=mat[I]; lum+=np.clip(warm,0,.75)*.52*(.5+.5*ao)
    lum=np.where(m==WAX,lum+glow*.26,lum); h=np.array([0,0,1.]); 
    spec=np.clip((nrm@((key+h)/np.linalg.norm(key+h))),0,1)
    lum=np.where(m==WAX,lum+.16*spec**22,lum); lum=np.where(m==IRON,lum*.85+.55*spec**14,lum); lum=np.where(m==GEM,.45+.35*lum+.5*spec**12+.08*math.sin(t*.006),lum)
    eye=.40+.08*math.sin(t*.013)+.25*(P['flare']-1); lum=np.where(m==EYE,eye+.24*nrm[:,2],lum); lum=np.where(m==DARK,.12+.35*np.clip(nrm[:,1],0,1),lum)
    # to pixels
    A=np.zeros((H*SS*W*SS,)); LU=A.copy(); GL=A.copy(); LU[I]=lum; GL[I]=glow+warm*.35
    bl=lambda a:a.reshape(H,SS,W,SS).transpose(0,2,1,3).reshape(H,W,SS*SS)
    M,LB,GB,ZB=bl(mat),bl(LU),bl(GL),bl(depth); cnt=np.stack([(M==i).sum(-1) for i in range(9)],-1).astype(float); cover=SS*SS-cnt[:,:,0]
    pr=cnt.copy(); pr[:,:,0]=0
    for i,wg in ((EYE,2.2),(GEM,1.3),(TOOTH,1.9),(IRON,1.4),(WICK,1.8),(DARK,1.2)): pr[:,:,i]*=wg
    best=pr.argmax(-1); solid=cover>=SS*SS*.5; best=np.where(solid,best,0)
    sel=(M==best[:,:,None])&solid[:,:,None]; c=np.maximum(sel.sum(-1),1); L=(LB*sel).sum(-1)/c; G=(GB*sel).sum(-1)/c; Z=np.where(solid,(ZB*sel).sum(-1)/c,-99)
    img=np.zeros((H,W,4),np.uint8); lev=np.clip(np.floor(L*8.6),0,7).astype(int)
    # depth edges inside
    for dy,dx in ((0,1),(0,-1),(1,0),(-1,0)):
        Zn=np.roll(Z,(dy,dx),(0,1)); lev=np.where(solid&(Zn-Z>4.2)&(Zn>-90)&(best!=EYE),np.maximum(lev-2,0),lev)
    for y in range(H):
        for x in range(W):
            b=best[y,x]
            if not b: continue
            r=HOT if b==WAX and G[y,x]>.62 else RAMP[b]; col=r[lev[y,x]]
            if b==WAX and .40<G[y,x]<=.62: col=(HOT[lev[y,x]]+RAMP[WAX][lev[y,x]])/2
            img[y,x]=(*col,255)
    # outline: lighter where the candles shine
    s=img[:,:,3]>0; o=np.zeros_like(s)
    for dy,dx in ((0,1),(0,-1),(1,0),(-1,0)): o|=np.roll(s,(dy,dx),(0,1))
    o&=~s; img[o]=(*OUT,255)
    # flames, far ones are hidden by the body
    order=sorted(range(len(tips)),key=lambda i:to_view(tips[i][0])[2])
    for i in order:
        q,f=tips[i]; v=to_view(q); px,py=GX+v[0],GY-v[1]; h=(7.0+4.5*f)*(.55+.45*P['flare'])*(1+.07*math.sin(t*.02+i*2)); x0,y0=int(math.floor(px)),int(round(py))
        for j in range(int(h)+1):
            for x in range(-5,6):
                X,Y=x0+x,y0-j
                if not(0<=X<W and 0<=Y<H): continue
                hh=torch_heat(x,j+.5,h,t+i*377,i*1.9)
                if hh>0 and not (best[Y,X] and Z[Y,X]>v[2]+2.5): img[Y,X]=(*flame_color(hh),255)
    # splash of hot wax
    if P['impact'] is not None:
        a=P['impact']; rng=np.random.RandomState(5); c=to_view((33,1,0)); cx,cyy=GX+c[0],GY-c[1]
        for i in range(34):
            an=rng.uniform(0,math.pi); sp=rng.uniform(2.6,6.0); u=(a+.6)*1.0; X=cx+math.cos(an)*sp*u*2.0; Y=cyy-math.sin(an)*sp*u*1.7+1.25*u*u*1.5; r_=1 if i%3 else 2
            if Y>cyy+4 or a>3: continue
            cc=HOT[max(7-a*2-(i%2),1)]
            for yy in range(r_):
                for xx in range(r_):
                    X1,Y1=int(X)+xx,int(Y)+yy
                    if 0<=X1<W and 0<=Y1<H: img[Y1,X1]=(*cc,255)
        if a<3:
            R=9+a*7
            for i in range(int(R*5)):
                an=2*math.pi*i/(R*5); X1,Y1=int(cx+math.cos(an)*R),int(cyy+math.sin(an)*R*.36)
                if 0<=X1<W and 0<=Y1<H and not (img[Y1,X1,3] and math.sin(an)<0): img[Y1,X1]=(*HOT[6-a*2 if i%4 else 7-a],255)
    return img
SETS={'idle':(8,110),'walk':(8,95),'attack':(10,75)}
if __name__=='__main__':
    for a in sys.argv[2:]:
        kind,k=a.split(':'); k=int(k); n,ms=SETS[kind]; np.save(f'{sys.argv[1]}/{kind}{k}.npy',render(kind,k,n,k*ms+(0 if kind=='idle' else 900)))
