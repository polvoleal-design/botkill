import numpy as np, time
H=640; half=320; rng=np.random.default_rng(7)
def load(n): return np.fromfile(n+'.bin',dtype=np.uint8).reshape(-1,H+1)[:,:H].view(np.int8)
def rows(x): return (x!=0).reshape(-1,half)
x=load('f300'); n=len(x); prep=rows(x[:n//2]); val=rows(x[n//2:])
idx=rng.choice(len(prep),120000,replace=False); P=np.packbits(prep[idx].T,axis=1); R=len(idx)
fr=np.bitwise_count(P).sum(1)
def custo(perm): return np.bitwise_count(np.bitwise_or.reduce(P[perm].reshape(80,4,-1),axis=1)).sum()/R/80
def blocos(r,p): return r[:,p].reshape(len(r),half//4,4).any(2).mean()
# 1) ordenar por frequência, grupos consecutivos
p1=np.argsort(-fr)
# 2) guloso por cobertura: semente = mais frequente; junta o canal com maior fracção da sua actividade já coberta
livre=set(range(half)); p2=[]
while livre:
    s=max(livre,key=lambda c: fr[c]); livre.discard(s); g=[s]; u=P[s].copy()
    for _ in range(3):
        L=np.array(sorted(livre)); inter=np.bitwise_count(np.bitwise_and(P[L],u)).sum(1)
        k=int(L[np.argmax(inter/np.maximum(fr[L],1)+1e-9*fr[L])]); g.append(k); livre.discard(k); u|=P[k]
    p2+=g
p2=np.array(p2)
for nome,p in [('original',np.arange(half)),('freq',p1),('cobertura',p2)]:
    print(f'{nome:10s} prep {100*custo(p):.1f} % | val {100*blocos(val,p):.1f} %')
# 3) trocas locais a partir do melhor
best=min([p1,p2],key=custo).copy(); G=best.reshape(80,4)
U=np.bitwise_or.reduce(P[G],axis=1); C=np.bitwise_count(U).sum(1)
t=time.time(); acc=0
for it in range(60000):
    a,b=rng.integers(80,size=2)
    if a==b: continue
    i,j=rng.integers(4,size=2)
    ga=G[a].copy(); gb=G[b].copy(); ga[i],gb[j]=gb[j],ga[i]
    ua=np.bitwise_or.reduce(P[ga]); ub=np.bitwise_or.reduce(P[gb])
    ca=np.bitwise_count(ua).sum(); cb=np.bitwise_count(ub).sum()
    if ca+cb < C[a]+C[b]: G[a]=ga; G[b]=gb; C[a]=ca; C[b]=cb; acc+=1
p3=G.reshape(-1)
print(f'trocas     prep {100*C.sum()/R/80:.1f} % | val {100*blocos(val,p3):.1f} % ({acc} trocas aceites, {time.time()-t:.0f} s)')
assert sorted(p3.tolist())==list(range(half))
np.save('perm715.npy',p3)
