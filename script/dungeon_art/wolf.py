# The battered wolf with ancient ornaments. The same 33 poses as the original animation, but everything is modelled and painted anew.
import numpy as np, sys, math
from golem import length,smin,ell,cone,torus,hexs
SS=4; X0,X1,Y0,Y1=-44,116,-46,96; W,H=X1-X0,Y1-Y0
FUR,GOLD,GEM,EYE,MOUTH,TOOTH,NOSE,SCAR,LINEN,LEATHER,WOOD,PAINT,PATINA,EAR,FEATHER,CLOSED=range(1,17)
RAMP={FUR:hexs('150e1c 231a2e 352a42 4b3f55 675b6b 8a7e85 b2a7a1 dad1c1'),GOLD:hexs('2a1410 4c2a16 764818 a66e20 d09a34 eec456 fce694 fffce0'),
 GEM:hexs('2c0e4a 471a7c 6a30b4 8e48dc ac68f0 c990fa e4c0ff fbeeff'),EYE:hexs('7a2008 b03a0a e06414 f88c24 ffb444 ffd878 fff0b4 ffffe6'),
 MOUTH:hexs('22060f 3c0a18 621222 8a1e30 b03444 d05660 e88488 f6b4b0'),TOOTH:hexs('3a2c30 6a5a56 94866f bcae90 dccfae f0e6c8 fdf8e4 ffffff'),
 NOSE:hexs('0c080e 120c14 1a121c 261c28 382c38 54465a 80708a b0a0b4'),SCAR:hexs('2c0a16 48101e 6c1a28 942c34 b84a46 d47264 e89a86 f4c0a8'),
 LINEN:hexs('2e2430 4c3e46 72625e 988776 bcab8e d8caa6 eee4c6 fdf8e2'),LEATHER:hexs('180c12 2a141a 422020 5e3024 7e462c a06038 c0824c dca86c'),
 WOOD:hexs('1c0e10 341c16 54301c 784a28 9c6838 be8a50 dab074 f0d4a0'),PAINT:hexs('141a34 1e2f52 2c4c74 427296 629cb4 8ec4cc bce2dc e6f8ee'),
 PATINA:hexs('10201f 1a3632 28544a 3c7664 5a9a80 84bc9c b0d8b8 dcf0d8'),EAR:hexs('20101a 381a26 58303a 7c4a4c a06a62 c08c7c d8ae98 ecd0ba'),
 FEATHER:hexs('24060f 420c18 6c1622 962430 bc3a3c d85c50 ea8870 f6b898'),CLOSED:hexs('0c080e 0c080e 120c14 120c14 1a121c 1a121c 261c28 261c28')}
OUT=(20,11,18)
# pelvis, chest, head, angle, jaw, tail middle, tail end, near hind, far hind, near fore, far fore, ears back
F={1:((2,33),(30,33),(47,46),-12,24,(-9,27),(-12,14),(-7,1),(6,4),(33,1),(38,4),0),
2:((1,33),(30,32),(51,38),-12,22,(-12,27),(-20,17),(-7,1),(6,4),(43,2),(37,7),.1),
3:((1,34),(33,30),(57,27),-20,30,(-15,31),(-27,23),(-6,1),(2,6),(43,0),(36,8),.9),
4:((7,37),(40,40),(64,44),-5,36,(-12,36),(-26,29),(-7,1),(-4,9),(51,18),(37,14),1),
5:((31,43),(65,45),(88,51),-2,44,(15,40),(0,30),(3,14),(14,18),(79,24),(66,22),1),
6:((41,42),(70,33),(91,41),-4,44,(24,42),(9,37),(34,17),(43,20),(80,2),(92,6),1),
7:((8,35),(37,34),(59,39),-15,22,(-7,31),(-15,18),(-12,4),(7,4),(33,2),(48,5),.8),
8:((16,34),(44,34),(70,34),-18,25,(1,31),(-14,22),(21,5),(5,3),(33,2),(64,5),.8),
9:((24,35),(52,35),(79,33),-22,28,(6,34),(-9,30),(34,2),(2,7),(38,4),(60,4),1),
10:((28,36),(60,36),(84,33),-20,25,(12,33),(-2,24),(34,2),(29,9),(71,6),(60,4),1),
11:((37,36),(66,36),(89,38),-12,22,(23,31),(12,18),(33,2),(46,5),(80,4),(60,4),.8),
12:((45,36),(74,35),(97,38),-12,22,(32,30),(21,18),(36,4),(51,4),(77,2),(69,6),.8),
13:((12,37),(37,45),(47,71),52,45,(-3,29),(-14,22),(15,6),(1,6),(56,30),(37,30),1),
14:((20,36),(44,42),(48,68),108,40,(8,23),(-1,13),(27,6),(12,9),(63,16),(42,25),1),
15:((10,33),(39,33),(51,57),55,45,(-7,27),(-18,22),(17,3),(2,8),(49,14),(33,7),1),
16:((38,33),(69,33),(93,38),-12,20,(25,28),(19,17),(34,1),(46,4),(83,2),(74,8),0),
17:((5,33),(34,24),(48,13),-52,34,(-16,38),(-27,46),(-6,1),(18,7),(27,-3),(60,3),1),
18:((20,18),(40,-4),(51,-21),-78,32,(8,33),(2,45),(5,4),(11,7),(27,-26),(65,-35),1),
19:((8,24),(34,11),(52,-3),-46,40,(-11,31),(-21,38),(-4,0),(4,8),(28,-16),(68,-12),1),
26:((-16,21),(4,43),(4,64),-12,22,(-27,15),(-20,6),(-4,2),(6,4),(26,22),(22,45),0),
27:((-18,20),(-6,47),(-10,73),-8,14,(-30,14),(-21,6),(-5,2),(8,5),(5,50),(8,74),.5),
28:((-16,21),(5,43),(-1,65),62,45,(-27,14),(-20,5),(-4,2),(7,4),(26,22),(22,45),1),
29:((6,22),(37,22),(49,43),46,40,(-9,17),(-23,9),(-3,3),(9,10),(61,9),(58,13),1),
30:((6,17),(38,18),(54,34),50,26,(-8,12),(-18,10),(3,9),(8,9),(66,9),(61,12),1),
31:((6,16),(38,17),(58,16),-10,0,(-5,12),(-15,10),(2,9),(8,9),(66,9),(60,11),1),
32:((6,15),(38,15.5),(58,14.5),-14,0,(-5,11),(-15,9),(2,8),(8,8),(66,8),(60,10),1)}
def idle(jaw,dx,dy,tail,ear):
    f=list(F[1]); f[1]=(30,33+dy*.5); f[2]=(47+dx,46+dy); f[4]=jaw; f[5]=(-9-tail*.4,27); f[6]=(-12-tail,14+abs(tail)*.4); f[11]=ear; return tuple(f)
F[20]=idle(24,0,0,0,0); F[21]=idle(18,0,.6,1,.2); F[22]=idle(10,1.5,.8,2.5,0); F[23]=idle(5,2.5,.8,3.5,.25); F[24]=idle(0,3,.5,2.5,0); F[25]=idle(8,2,.4,1,0)
V=lambda *a:np.array(a,float); unit=lambda a:a/(np.linalg.norm(a)+1e-9)
def ik(a,b,l1,l2,pole):
    d=b-a; L=np.linalg.norm(d); M=l1+l2-.3
    if L>M: b=a+d/L*M; d=b-a; L=M
    u=d/max(L,1e-6); x=(l1*l1-l2*l2+L*L)/(2*max(L,1e-6)); h=math.sqrt(max(l1*l1-x*x,0)); p=np.array(pole,float); p-=u*(p@u); return a+u*x+unit(p)*h,b
def build(i):
    P2,C2,H2,ang,jaw,T1,T2,nh,fh,nf,ff,eb=F[i]; dead=i>=31; P,C,Hh=V(*P2,0),V(*C2,0),V(*H2,0)
    ax=unit(C-P); up=V(-ax[1],ax[0],0); a=math.radians(ang); u=V(math.cos(a),math.sin(a),0); v=V(-u[1],u[0],0)
    if ang>90: v=-v if v[1]<-.99 else v
    D=np.linalg.norm(C-P); mid=(P+C)/2+up*1.2
    lying=i>=29
    def hind(p2,z):
        p=V(*p2,z*1.15)+V(0,1.6,0); h=P+up*-1.5+ax*1.0+V(0,0,z); L=np.linalg.norm(h-p); w=min(max((L-31)/9,0),1); back=unit(V(-.24,1,0)*(1-w)+unit(h-p)*w) if not lying else unit(V(-1,.25,0))
        hk=p+back*(11.0 if not lying else 9.0); kn,hk2=ik(h,hk,11.6,12.6,(1,.15,0) if not lying else (.5,1,0)); return h,kn,hk2,p+(hk2-hk)
    def fore(p2,z):
        p=V(*p2,z*1.05)+V(0,1.6,0); s=C+ax*3.0+up*-2.5+V(0,0,z); d=unit(s-p); wr=p+unit(V(.06,1,0)*.55+d*.45)*7.5; el,wr2=ik(s,wr,10.4,12.8,(-1,-.1,0) if not lying else (-1,-.6,0)); return s,el,wr2,p+(wr2-wr)
    NH,FH,NF,FF=hind(nh,5.2),hind(fh,-5.2),fore(nf,5.0),fore(ff,-5.0)
    nb,ne=C+ax*4+up*3.0,Hh-u*3.2-v*.6; nd=unit(ne-nb); npv=V(-nd[1],nd[0],0); npv=npv if npv@u<0 or True else npv
    tb=P-ax*6.5+up*4.5; t1,t2=V(*T1,0),V(*T2,0)
    tq=lambda t:(1-t)**2*tb+2*t*(1-t)*(t1*2-(tb+t2)/2)+t*t*t2
    ts=[tq(t) for t in np.linspace(0,1,7)]; tr=[2.4,3.2,3.8,4.0,3.5,2.4,.8]
    torc=nb*.42+ne*.58; tn=nd; front=-npv if (-npv)@(u-up*.3)>0 or ang<60 else -npv
    J=dict(P=P,C=C,ax=ax,up=up,D=D,H=Hh,u=u,v=v,P2=None)
    # tufts: from, to, width
    tuft=[]
    for k,(t,l) in enumerate(((.02,3.6),(.2,4.2),(.42,3.4),(.62,4.4),(.82,5.0),(1.0,5.6))): b=P+ax*(D*t)+up*(8.2 if t<.3 else 7.6 if t<.7 else 9.0); tuft.append((b,b-ax*l*.85+up*l*(.42+.12*(k%2)),1.9))
    for k,t in enumerate((.12,.38,.64,.88)): b=nb*(1-t)+ne*t+npv*(7.6-2.4*t); tuft.append((b,b-nd*(4.6-.8*(k%2))+npv*2.6,1.9))
    for k,t in enumerate((.05,.35,.62)): b=nb*(1-t)+ne*t-npv*(7.8-2.6*t); tuft.append((b,b-nd*3.6-npv*2.6-V(0,1.4,0),1.8))
    for z in (4.2,): b=Hh-u*2.6-v*2.6+V(0,0,z); tuft+= [(b,b-u*4.6-v*2.6,1.7),(b+v*2.4-u*.6,b+v*2.2-u*5.6,1.5)]
    for h,kn,hk,p in (NH,FH): b=h*.35+kn*.65-ax*4.6; tuft.append((b,b-ax*3.0-V(0,2.6,0),1.8)); tuft.append((hk,hk-unit(p-hk)*1.0-ax*2.6,1.3))
    for s,el,wr,p in (NF,FF): tuft.append((el-ax*1.4,el-ax*4.4-V(0,1.6,0),1.6))
    for t in (.45,.6,.72): b=P+ax*(D*t)-up*(5.4+2.6*t); tuft.append((b,b-ax*2.6-up*1.4,1.4))
    for k in (2,3,4,5): d_=unit(ts[k]-ts[k-1]); nn=V(-d_[1],d_[0],0); tuft.append((ts[k]-nn*tr[k]*.6,ts[k]-nn*(tr[k]+1.7)+d_*3.4,1.4)); tuft.append((ts[k]+nn*tr[k]*.6,ts[k]+nn*(tr[k]+1.2)+d_*3.4,1.3))
    fast=i in (4,5,6)
    ja_=a-math.radians(jaw)-.06; jd_=V(math.cos(ja_),math.sin(ja_),0); jb_=Hh+u*1.6-v*3.2
    def hair(q):
        s=(q-P)@ax; b=(q-P)@up; return .16*np.sin(.62*s+.8*b+1.3*np.sin(.33*s-.41*b)+.5*q[:,2])
    def scene(p):
        z=V(1,1,1.14); q=p*z
        body=cone(q,P,mid,8.0,5.5); body=smin(body,cone(q,mid,C,5.5,8.9),4); body=smin(body,cone(q,C-up*2.4,C+ax*4.0-up*.6,8.8,7.0),3)
        s_=(p-P)@ax; ribs=np.exp(-((s_-D*.60)/6.5)**2)*np.clip(p[:,2]/6,0,1)
        neck=cone(p,nb,ne,7.4,4.7); body=smin(body,neck,4)
        t=np.full(len(p),1e9)
        for k in range(6): t=np.minimum(t,cone(p,ts[k],ts[k+1],tr[k],tr[k+1])) if k==0 else smin(t,cone(p,ts[k],ts[k+1],tr[k],tr[k+1]),.8)
        body=smin(body,t,1.6)
        legs=[]
        for (h,kn,hk,pw),far in ((NH,0),(FH,1)):
            l=smin(cone(p,h,kn,6.9,4.3),cone(p,kn,hk,3.8,1.85),1.8); l=smin(l,cone(p,hk,pw+V(0,.6,0),1.8,1.6),.8)
            l=smin(l,cone(p,pw+V(-.6,-.1,0),pw+V(2.9,-.5,0),1.7,1.5),.8)
            for dz in (-1.1,1.1): l=np.minimum(l,cone(p,pw+V(3.6,-.8,dz),pw+V(5.0,-1.3,dz),.75,.35))
            legs.append(l)
        for (s,el,wr,pw),far in ((NF,0),(FF,1)):
            l=smin(cone(p,s+up*2,el,5.6,3.1),cone(p,el,wr,2.8,1.85),1.5); l=smin(l,cone(p,wr,pw+V(0,.6,0),1.9,1.6),.8)
            l=smin(l,cone(p,pw+V(-.6,-.1,0),pw+V(2.9,-.5,0),1.75,1.5),.8)
            for dz in (-1.1,1.1): l=np.minimum(l,cone(p,pw+V(3.6,-.8,dz),pw+V(5.0,-1.3,dz),.75,.35))
            legs.append(l)
        fur=body
        for l,k in zip(legs,(2.6,2.2,2.2,1.8)): fur=smin(fur,l,k)
        for b,e,w in tuft: fur=smin(fur,cone(p,b,e,w,.3),.9)
        # head
        hd=ell(p,Hh,(5.4,5.1,4.8)); hd=smin(hd,cone(p,Hh+u*2.5-v*.4,Hh+u*10.8-v*1.5,3.4,1.75),1.6); hd=smin(hd,cone(p,Hh+u*2.2+v*2.6-V(0,0,3.0),Hh+u*2.2+v*2.6+V(0,0,3.0),1.7,1.7),1.0)
        ja=a-math.radians(jaw)-.06; jd=V(math.cos(ja),math.sin(ja),0); jb=Hh+u*1.6-v*3.2; jw=cone(p,jb,jb+jd*9.0,1.8,1.0); hd=smin(hd,jw,.7)
        eu,ev=(-u*(.28+.62*eb)+v*(1-.38*eb)),None; eu=unit(eu)
        e0=Hh-u*2.6+v*3.4; e1=cone(p,e0+V(0,0,3.0),e0+V(0,0,3.6)+eu*8.2,2.8,.6); notch=ell(p,e0+V(0,0,3.6)+eu*5.6-u*2.0,(1.6,1.5,3)); e1=np.maximum(e1,-notch); e2=cone(p,e0+V(0,0,-3.0),e0+V(0,0,-3.4)+eu*10.4,2.7,.3)
        hd=smin(hd,np.minimum(e1,e2),.8); hd2=hd
        fur=smin(fur,hd,1.4); fur=fur+hair(p)*.9-ribs*.55*np.sin(s_*2.05+((p-P)@up)*.22)
        ear=ell(p,e0+V(0,0,5.5)+eu*3.4,(1.5,2.3,1.0))
        mouth=cone(p,Hh+u*2.6-v*2.5,(Hh+u*9.2-v*2.4)*.5+(jb+jd*7.8)*.5,1.5+jaw*.02,1.0+jaw*.022) if jaw>3 else np.full(len(p),1e9)
        te=np.full(len(p),1e9)
        nose=ell(p,Hh+u*12.4-v*.8,(1.45,1.35,1.5)); eye=ell(p,Hh+u*3.7+v*1.3+V(0,0,4.0),(1.55,1.1,1.1))
        # the ornaments
        ringr=7.4*.42+4.7*.58
        gold=torus(p,torc,tn,ringr+.9,1.25); gold=np.minimum(gold,np.minimum(ell(p,torc-npv*(ringr+1.2)+V(0,0,3.2),(2.1,2.1,2.1)),ell(p,torc+nd*0-npv*(ringr-.4)+V(0,0,5.6),(1.7,1.7,1.7))))
        gc=torc-npv*(ringr+2.6)+V(0,-1.0,3.2); gold=np.minimum(gold,ell(p,gc,(2.7,3.1,1.5))); gem=ell(p,gc+V(0,0,1.2),(1.6,2.0,1.4))
        for (A,B,r_) in ((NH[1]*.25+NH[2]*.75,NH[2]-NH[1],2.6),(NF[2]*.55+NF[3]*.45,NF[3]-NF[2],2.25),(FF[1]*.35+FF[2]*.65,FF[2]-FF[1],2.5),(ts[2],ts[3]-ts[1],4.0)): 
            n=unit(B); w=p-A; hh=w@n; rr=np.sqrt(np.maximum((w*w).sum(-1)-hh*hh,0)); gold=np.minimum(gold,np.maximum(np.abs(rr-r_)-.55,np.abs(hh)-1.35)-.3)
        ring=torus(p,e0+V(0,0,4.4)+eu*2.2-u*2.4,(.2,.1,1),1.35,.55); gold=np.minimum(gold,ring)
        # the strap with the disc
        sc=C-ax*4.6; w=(p*z-sc); hh=w@unit(ax-up*.12); rr=np.sqrt(np.maximum((w*w).sum(-1)-hh*hh,0)); strap=np.maximum(np.abs(rr-8.75)-.5,np.abs(hh)-1.25)-.15
        dc=sc+up*1.0+V(0,0,8.2); disc=ell(p,dc,(4.5,4.5,1.5)); gold=np.minimum(gold,disc); gem=np.minimum(gem,ell(p,dc+V(0,0,1.2),(1.35,1.35,.9)))
        # a dirty bandage on the near foreleg
        A,B=NF[1]*.72+NF[2]*.28,NF[1]*.1+NF[2]*.9; lin=cone(p,A,B,3.05,2.4); lin=lin+.10*np.sin(((p-A)@unit(B-A))*2.1+(p[:,0]-A[0])*.7); lb=A-ax*2.4; lin=np.minimum(lin,cone(p,lb,lb-ax*3.6-V(0,2.8,0),.95,.5))
        # a broken arrow in the back
        a0=P+ax*(D*.16)+up*7.6+V(0,0,3.4); ad=unit(up*1.0-ax*.62+V(0,0,.12)); wood=np.full(len(p),1e9); fe=wood
        ds=np.stack([fur,gold,gem,eye,mouth,te,nose,lin,strap,wood,ear,fe]); k=ds.argmin(0); return ds.min(0),np.array([FUR,GOLD,GEM,CLOSED if dead else EYE,MOUTH,TOOTH,NOSE,LINEN,LEATHER,WOOD,EAR,FEATHER])[k]
    def paint(q,m,n):   # colors of the fur, 'tone' makes it lighter or darker
        s=(q-P)@ax; b=(q-P)@up; tone=np.zeros(len(q)); t=s/D; near=q[:,2]>1.0
        tone+=np.where((t>-.3)&(t<1.5),np.clip((-b-3.2)/7,0,1)*.24-np.clip((b-1.5)/6,0,1)*.17,0)
        for leg in (NH,FH,NF,FF):
            pw,hk=leg[3],leg[2]; d=length(q-pw); tone+=np.clip(1-d/13,0,1)*.24
        w=q-Hh; hu,hv=w@u,w@v; hd=(hu>-6)&(length(w)<15); tone+=np.where(hd,np.clip((-hv-.4)/4,0,1)*.24+np.clip((hu-5)/7,0,1)*.05,0)
        tone+=.14*np.clip(1-length(q-ts[6])/8,0,1); m=m.copy(); f=m==FUR
        # war paint: a spiral on the haunch and stripes on the neck
        o=q-(P-up*1.0+ax*.6+V(0,0,0)); r=np.hypot(o@ax,o@up); th=np.arctan2(o@up,o@ax); sp=np.abs(((r-(th+math.pi)*.62)%3.9)-1.95); worn=np.sin(q[:,0]*2.3+q[:,1]*1.7)*np.sin(q[:,1]*2.9-q[:,0]*.8)
        m[f&near&(r<5.9)&(sp<.62)&(worn>-.80)&(n[:,2]>.2)]=PAINT
        # deep scars on the flank, one across the muzzle and the eye
        for c,l0,l1 in ((.36,-4.5,4.6),(.445,-5.4,5.2),(.53,-3.6,3.4)):
            x=s-D*c-b*.42; m[f&near&(np.abs(x)<.52)&(b>l0)&(b<l1)&(n[:,2]>.2)]=SCAR
        x=hu-3.4-(hv-1)*-.38; m[f&(q[:,2]>1.5)&hd&(np.abs(x)<.5)&(((hv>2.7)&(hv<5.0))|((hv>-2.2)&(hv<-.2)))]=SCAR; x=hu-7.6-hv*.4; m[f&(q[:,2]>.6)&hd&(np.abs(x)<.42)&(hv>-3)&(hv<1.6)]=SCAR
        # fur: short tufts which point back and down, every one of them has its own strength
        x_=s*.86+b*.62; y_=b*.80-s*.34; row=np.floor(y_/2.7); fy=y_/2.7-row; sh_=row*1.7+np.sin(row*2.4)*1.3; col=np.floor((x_+sh_)/4.3); fx=(x_+sh_)/4.3-col; hs=np.sin(row*127.1+col*311.7)*43758.5; hs-=np.floor(hs); tuftv=(fy-.45)*1.0-np.abs(fx-.5)*.9+.22
        fm=(m==FUR); leg=np.min([length(q-x[3]) for x in (NH,FH,NF,FF)],0); tone=np.where(fm,tone+tuftv*(.05+.17*hs)*np.clip((leg-4)/8,.25,1),tone)
        g=m==GOLD; d_=C-ax*4.6+up*1.0+V(0,0,8.2); rr=np.hypot((q-d_)@ax,(q-d_)@up); an=np.arctan2((q-d_)@up,(q-d_)@ax); on=g&(rr<4.7)&(q[:,2]>6); tone=np.where(on&(np.abs(rr-3.1)<.45),-.34,tone); tone=np.where(on&(rr<2.7)&(np.sin(an*6)>.35),-.2,tone); tone=np.where(g&~on,.10*np.sign(np.sin((q[:,0]+q[:,1]*1.3+q[:,2])*2.0))-.06,tone)
        m[g&(np.sin(q[:,0]*1.1+1)*np.sin(q[:,1]*1.4+.6)*np.sin(q[:,2]*.9+.4)>.42)]=PATINA
        lm=m==LINEN; w2=(q-(NF[1]*.72+NF[2]*.28)); tone=np.where(lm&(np.sin((w2@unit(NF[2]-NF[1]))*2.1+w2[:,0]*.7)>.30),-.30,tone)
        return m,tone
    pts=[P,C,Hh+u*13,Hh-u*3+v*13,Hh-u*12+v*6,t1,t2,*[x[3] for x in (NH,FH,NF,FF)],P+up*20]; pts=np.array(pts); return scene,paint,(pts[:,0].min()-9,pts[:,0].max()+10,pts[:,1].min()-7,pts[:,1].max()+7),dict(H=Hh,u=u,v=v,jaw=jaw,jb=jb_,jd=jd_,paws=[x[3] for x in (NH,FH,NF,FF)],disc=C-ax*4.6+up*1.0+V(0,0,8.2),pend=torc-npv*(7.4*.42+4.7*.58+2.6)+V(0,-1.0,3.2),a0=P+ax*(D*.16)+up*6.6+V(0,0,3.4),ad=unit(up*1.0-ax*.62),dead=dead,lin=NF[1]*.45+NF[2]*.55,pelvis=P,chest=C)
TILT=math.radians(7); ct,st=math.cos(TILT),math.sin(TILT)
def to_local(v_): y,z=v_[:,1],v_[:,2]; return np.stack([v_[:,0],y*ct+z*st,-y*st+z*ct],-1)
def render(i):
    scene,paint,box,J=build(i); ys,xs=np.mgrid[0:H*SS,0:W*SS]; vx=(xs.ravel()+.5)/SS+X0; vy=Y1-(ys.ravel()+.5)/SS; N=len(vx); depth=np.full(N,26.0); mat=np.zeros(N,int); act=np.arange(N); act=act[(vx>box[0])&(vx<box[1])&(vy>box[2])&(vy<box[3])]
    for _ in range(42):
        d,M=scene(to_local(np.stack([vx[act],vy[act],depth[act]],-1))); hit=d<.06; mat[act[hit]]=M[hit]; depth[act]-=np.where(hit,0,d*.82); act=act[~hit&(depth[act]>-24)]
        if len(act)==0: break
    I=np.nonzero(mat)[0]; Q=np.stack([vx[I],vy[I],depth[I]],-1); n=np.zeros((len(I),3)); e=.32
    for a in range(3):
        o=np.zeros(3); o[a]=e; n[:,a]=scene(to_local(Q+o))[0]-scene(to_local(Q-o))[0]
    n/=length(n)[:,None]+1e-9; ao=np.zeros(len(I))
    for s_ in (1.4,3.4,6.5): ao+=np.clip(scene(to_local(Q+n*s_))[0]/s_,0,1)/3
    q=to_local(Q); M,tone=paint(q,mat[I],n); key=unit(V(-.42,.74,.52)); h=unit(key+V(0,0,1)); sp=np.clip(n@h,0,1)
    lum=.13+.66*np.clip(n@key,0,1)+.13*(n[:,1]*.5+.5); lum*=.42+.58*ao; lum=np.where(q[:,2]<-2.2,lum*.70,lum); fur=(M==FUR)|(M==PAINT)|(M==SCAR); lum=np.where(fur,lum*1.02-.09+tone,lum+tone)
    lum=np.where((M==GOLD),lum*.86+.06+.42*sp**18,lum); lum=np.where(M==PATINA,lum+.05,lum); lum=np.where(M==GEM,.42+.4*lum+.5*sp**10,lum); lum=np.where(M==EYE,.36+.22*n[:,2],lum); lum=np.where(M==NOSE,lum*.6+.5*sp**10,lum); lum=np.where((M==TOOTH)|(M==LINEN),lum+.10,lum); lum=np.where(M==SCAR,lum*.7+.16,lum); lum=np.where(M==PAINT,lum*.9+.14,lum); lum=np.where(M==MOUTH,lum*.6+.16,lum)
    A=np.zeros(N); LU=A.copy(); LU[I]=lum; mat[I]=M; bl=lambda a:a.reshape(H,SS,W,SS).transpose(0,2,1,3).reshape(H,W,SS*SS)
    MM,LB,ZB=bl(mat),bl(LU),bl(depth); cnt=np.stack([(MM==k).sum(-1) for k in range(17)],-1).astype(float); cover=SS*SS-cnt[:,:,0]; pr=cnt.copy(); pr[:,:,0]=0
    for k,w in ((EYE,2.4),(GEM,1.4),(TOOTH,1.7),(GOLD,1.35),(PATINA,1.1),(SCAR,1.6),(PAINT,1.45),(WOOD,2.0),(FEATHER,1.5),(NOSE,1.4),(LEATHER,1.3)): pr[:,:,k]*=w
    solid=cover>=SS*SS*.5; best=np.where(solid,pr.argmax(-1),0); sel=(MM==best[:,:,None])&solid[:,:,None]; c=np.maximum(sel.sum(-1),1); L=(LB*sel).sum(-1)/c; Z=np.where(solid,(ZB*sel).sum(-1)/c,-99); lev=np.clip(np.floor(L*8.8),0,7).astype(int)
    for dy,dx in ((0,1),(0,-1),(1,0),(-1,0)):
        Zn=np.roll(Z,(dy,dx),(0,1)); lev=np.where(solid&(Zn-Z>2.6)&(Zn>-90)&(best!=EYE)&(best!=TOOTH),np.maximum(lev-2,0),lev)
    # clusters: a pixel which differs from everything around it takes the most common value
    for _ in range(2):
        L4=np.stack([np.roll(lev,d,(0,1)) for d in ((0,1),(0,-1),(1,0),(-1,0))]); B4=np.stack([np.roll(best,d,(0,1)) for d in ((0,1),(0,-1),(1,0),(-1,0))]); same=(B4==best); k=same.sum(0); alone=(((L4==lev)&same).sum(0)==0)&(k>=3)&(best>0)&(best!=EYE)&(best!=GEM)
        av=np.where(same,L4,0).sum(0)/np.maximum(k,1); lev=np.where(alone,np.round(av),lev).astype(int)
    lone=np.stack([np.roll(best,d,(0,1)) for d in ((0,1),(0,-1),(1,0),(-1,0),(1,1),(-1,-1),(1,-1),(-1,1))]); speck=((best==PATINA)|(best==SCAR)|(best==PAINT))&((lone==best).sum(0)==0); best=np.where(speck,np.where(best==PATINA,GOLD,FUR),best)
    # scars: raw inside, a lighter edge on the left and a shadow on the right
    sc=best==SCAR; lev=np.where(sc,3,lev); lev=np.where(sc&~np.roll(sc,1,0),4,lev); sh=np.roll(sc,(0,1),(0,1))&(best==FUR); lev=np.where(sh,np.maximum(lev-1,0),lev)
    img=np.zeros((H,W,4),np.uint8)
    for k in RAMP: s=best==k; img[s,:3]=RAMP[k][lev[s]]; img[s,3]=255
    s=img[:,:,3]>0; nb=sum(np.roll(s,d,(0,1)).astype(int) for d in ((0,1),(0,-1),(1,0),(-1,0))); s&=nb>1; img[~s]=0
    px=lambda q:(int(math.floor(q[0]-X0)),int(math.floor(Y1-(q[1]*ct-q[2]*st))))
    hx=lambda c:tuple(int(c[k:k+2],16) for k in (0,2,4)); lock=np.zeros((H,W),bool)
    def dot(x,y,c,on=False):
        if 0<=x<W and 0<=y<H and (not on or img[y,x,3]): img[y,x]=(*hx(c),255); lock[y,x]=True
    # claws and toes
    for k,pw in enumerate(J['paws']):
        x,y=px(pw+V(0,0,1.5 if k in (0,2) else -1.5)); far=k in (1,3)
        for d_ in range(6,1,-1):
            if 0<=x+d_<W and img[y,x+d_,3]:
                yb=y
                while yb+1<H and img[yb+1,x+d_,3] and yb<y+3: yb+=1
                dot(x+d_,yb,'94866f' if far else 'f0e6c8'); dot(x+d_-2,yb,'bcae90' if not far else '6a5a56'); dot(x+d_-1,yb,'231a2e'); dot(x+d_-1,yb-1,'4b3f55' if not far else '231a2e'); break
    # the face
    Hh,u,v=J['H'],J['u'],J['v']; at=lambda a,b,z=4.0:px(Hh+u*a+v*b+V(0,0,z))
    if J['jaw']>6:
        lip=lambda a:at(a,-2.3-.02*a,1.6); jv=V(-J['jd'][1],J['jd'][0],0)
        for a_ in (4.6,6.4,8.2): dot(*lip(a_),'dccfae',True)
        for b_,c_ in ((-2.2,'ffffff'),(-3.1,'f0e6c8'),(-4.0,'bcae90'))[:3 if J['jaw']>18 else 2]: dot(*at(10.0,b_,1.6),c_)
        f=J['jb']+J['jd']*8.0
        for b_,c_ in ((.6,'bcae90'),(1.5,'f0e6c8'),(2.3,'ffffff'))[:3 if J['jaw']>18 else 2]: dot(*px(f+jv*b_+V(0,0,1.6)),c_)
        for a_ in (3.4,5.4): dot(*px(J['jb']+J['jd']*a_+jv*.9+V(0,0,1.6)),'dccfae',True)
        for a_ in (4.0,5.0,6.0,6.8): dot(*px(J['jb']+J['jd']*a_+jv*1.9+V(0,0,1.0)),'d05660' if a_<6 else 'e88488',True)
    elif not J['dead']: dot(*at(9.8,-3.0,1.6),'f0e6c8',True); dot(*at(9.8,-3.8,1.6),'bcae90',True)
    dot(*at(12.6,-.2,1.5),'80708a',True); dot(*at(12.2,-1.4,1.5),'0c080e',True)
    ex,ey=at(3.8,1.2)
    if J['dead']:
        for d_ in (-1,0,1): dot(ex+d_,ey,'0c080e',True)
    else:
        for a_,b_,c_ in ((2.4,2.5,'150e1c'),(3.5,2.6,'150e1c'),(4.6,2.2,'150e1c'),(5.6,1.5,'150e1c'),(2.5,.6,'7a2008'),(4.0,.1,'7a2008'),(2.8,1.4,'e06414')): dot(*at(a_,b_),c_,True)
        dot(ex,ey,'ffd878'); dot(ex+(1 if u[0]>.3 else 0),ey-(0 if u[0]>.3 else 1),'ffb444')
    # the engraved disc and the pendant
    DISC=['..KKKKK..','.KhLLLMK.','KhLDMDMMK','KLDPQvDMK','KLMQWVMDK','KLDvVvDdK','KMMDMDMdK','.KMMDddK.','..KKKKK..']; PEND=['.KKK.','KhLMK','KPQVK','KQWvK','KVvdK','.KdK.','..K..']
    CO=dict(K='2a1410',h='fffce0',L='eec456',M='d09a34',D='764818',d='a66e20',P='e4c0ff',Q='c990fa',W='fbeeff',V='8e48dc',v='6a30b4')
    for q,T,must in ((J['disc'],DISC,True),(J['pend'],PEND,True)):
        x,y=px(q); hit=sum(best[min(max(y+a,0),H-1),min(max(x+b,0),W-1)] in (GOLD,GEM,PATINA) for a in (-1,0,1) for b in (-1,0,1))
        if hit<5: continue
        for a_,row in enumerate(T):
            for b_,c_ in enumerate(row):
                if c_!='.': X_,Y_=x+b_-len(row)//2,y+a_-len(T)//2; dot(X_,Y_,CO[c_])
    # blood on the bandage
    x,y=px(J['lin']+V(0,0,3))
    for a_,b_,c_ in ((0,0,'942c34'),(1,0,'b84a46'),(0,1,'b84a46'),(-1,0,'d47264')):
        if 0<=y+b_<H and best[y+b_,x+a_]==LINEN: dot(x+a_,y+b_,c_)
    # outline: its color depends on what is inside, it is darker below
    s=img[:,:,3]>0; o=np.zeros_like(s)
    for d in ((0,1),(0,-1),(1,0),(-1,0)): o|=np.roll(s,d,(0,1))
    o&=~s; base=img.copy()
    for y,x in zip(*np.nonzero(o)):
        c=[base[(y+a)%H,(x+b)%W,:3].astype(float) for a,b in ((1,0),(0,1),(0,-1),(-1,0)) if s[(y+a)%H,(x+b)%W]]; below=s[(y+1)%H,x]; m_=np.mean(c,0); k=.30 if below else .14; img[y,x]=(*(np.array(OUT)*(1-k)+m_*k*np.array([.9,.75,1.])).astype(int),255)
    # the broken arrow
    if True:
        a0,ad=J['a0'],J['ad']; x0,y0=px(a0); dx,dy=ad[0],-ad[1]; L=11; line=[]
        for k in range(L*2+1):
            t=k/2; q=(int(round(x0+dx*t)),int(round(y0+dy*t))); 
            if q not in line: line.append(q)
        nx,ny=-dy,dx; cells={}
        for n_,q in enumerate(line): cells[q]='dab074' if n_%4==1 else '9c6838'
        for k in range(9):
            t=6.0+k*.6; w_=1 if k in (0,8) else 2; white=k in (3,4)
            for sgn in (1,-1):
                for w in range(1,w_+1): q=(int(round(x0+dx*(t+w*.6)+nx*w*sgn)),int(round(y0+dy*(t+w*.6)+ny*w*sgn))); cells.setdefault(q,('fdf8e2' if sgn>0 else 'bcab8e') if white else ('d85c50' if sgn>0 and w==1 else 'bc3a3c' if sgn>0 else '962430' if w==1 else '6c1622'))
        rim={(x+a_,y+b_) for (x,y) in cells for a_,b_ in ((0,1),(0,-1),(1,0),(-1,0))}-set(cells)
        for x,y in rim:
            if 0<=x<W and 0<=y<H and (not s[y,x] or (x-x0)**2+(y-y0)**2<9): img[y,x]=(*OUT,255)
        for (x,y),c_ in cells.items():
            if 0<=x<W and 0<=y<H: img[y,x]=(*hx(c_),255)
        for a_,b_,c_ in ((0,0,'6c1a28'),(1,1,'942c34'),(-1,1,'942c34'),(0,1,'48101e'),(0,2,'6c1a28')):
            if s[min(y0+b_,H-1),x0+a_]: img[y0+b_,x0+a_]=(*hx(c_),255)
    return img
if __name__=='__main__':
    for a in sys.argv[2:]: np.save(f'{sys.argv[1]}/w{a}.npy',render(int(a)))
