"""Nós até uma profundidade fixa, posição a posição, para várias configurações do MESMO motor (régua de ramificação).
uso: nos_ate_prof.py BINÁRIO PROF N_POS nome=op=v,op=v ...   (a 1.ª configuração é a referência)
Saída: média geométrica de nós(config)/nós(ref) por posição, e mediana. Cada posição começa com ucinewgame (TT limpa).
Diagnóstico de ramificação, não prova de força."""
import math, os, statistics, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
REDE = os.environ['REDE']; LIVRO = os.environ['LIVRO']; BASE = os.environ.get('BASEOPS', 'gear_on=1,links_on=1')
binario, prof, npos = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
cfgs = []
for a in sys.argv[4:]:
    nome, _, ops = a.partition('=')
    cfgs.append((nome, [o.split('=') for o in (BASE + (',' + ops if ops else '')).split(',') if o]))
fens = [l.split(' bm')[0].strip() for l in open(LIVRO) if l.strip()][:npos]
def corre(cfg):
    nome, ops = cfg
    p = subprocess.Popen([binario], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    def w(s): p.stdin.write(s + '\n'); p.stdin.flush()
    def ate(pref):
        for l in p.stdout:
            if l.startswith(pref): return l
    w('uci'); ate('uciok'); w(f'setoption name EvalFile value {REDE}'); w('setoption name Hash value 16')
    for k, v in ops: w(f'setoption name {k} value {v}')
    nos = []
    for fen in fens:
        w('ucinewgame'); w('isready'); ate('readyok'); w(f'position fen {fen}'); w(f'go depth {prof}')
        n = 0
        for l in p.stdout:
            t = l.split()
            if 'nodes' in t: n = int(t[t.index('nodes') + 1])
            if t[:1] == ['bestmove']: break
        nos.append(n)
    w('quit'); p.wait(); return nome, nos
with ThreadPoolExecutor(max_workers=min(6, len(cfgs))) as ex:
    res = dict(ex.map(corre, cfgs))
ref = res[cfgs[0][0]]
print(f'{len(fens)} posições, prof. {prof}, referência {cfgs[0][0]} (média geométrica dos nós {math.exp(statistics.mean(math.log(max(x,1)) for x in ref)):.0f})')
for nome, _ in cfgs[1:]:
    r = [math.log(max(a, 1) / max(b, 1)) for a, b in zip(res[nome], ref)]
    g = math.exp(statistics.mean(r)); se = statistics.stdev(r) / math.sqrt(len(r))
    print(f'{nome:22s} nós/ref geo {(g-1)*100:+6.1f}%  [IC95 {(math.exp(statistics.mean(r)-1.96*se)-1)*100:+.1f}; {(math.exp(statistics.mean(r)+1.96*se)-1)*100:+.1f}]  mediana {(math.exp(statistics.median(r))-1)*100:+6.1f}%')
