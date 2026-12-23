"""Profundidade e ramificação ao mesmo tempo: os nossos motores contra o Sirius 9, 1 fio, intercalados por posição.
uso: profundidade.py SEGUNDOS N_POSICOES nome=binário[:opção=v,...] ...   (EvalFile em REDE)
Ramificação efectiva = (nós até à prof. final / nós até à prof. final-4)^(1/4), das linhas info de cada pesquisa."""
import subprocess, sys, statistics, os
REDE = os.environ.get('REDE', '')
LIVRO = os.environ.get('LIVRO', '')
seg = float(sys.argv[1]); npos = int(sys.argv[2])
motores = []
for a in sys.argv[3:]:
    nome, resto = a.split('=', 1)
    binario, _, ops = resto.partition(':')
    motores.append((nome, binario, [o.split('=') for o in ops.split(',') if o]))
fens = [l.split(' bm')[0].strip() for l in open(LIVRO) if l.strip()][:npos]
def corre(binario, ops, fen):
    p = subprocess.Popen([binario], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    w = lambda s: (p.stdin.write(s + '\n'), p.stdin.flush())
    w('uci')
    for l in p.stdout:
        if l.startswith('uciok'): break
    if 'sirius' not in binario.lower() and REDE: w(f'setoption name EvalFile value {REDE}')
    w('setoption name Hash value 16'); w('setoption name Threads value 1')
    for k, v in ops: w(f'setoption name {k} value {v}')
    w('isready')
    for l in p.stdout:
        if l.startswith('readyok'): break
    w('ucinewgame'); w(f'position fen {fen}'); w(f'go movetime {int(seg*1000)}')
    nos_por_prof = {}; ult = None
    for l in p.stdout:
        t = l.split()
        if t[:1] == ['info'] and 'depth' in t and 'nodes' in t and 'score' in t and 'lowerbound' not in t and 'upperbound' not in t:
            d = int(t[t.index('depth') + 1]); n = int(t[t.index('nodes') + 1])
            nos_por_prof[d] = n; ult = (d, n)
        if t[:1] == ['bestmove']: break
    w('quit'); p.wait()
    d, n = ult
    ebf = (n / nos_por_prof[d - 4]) ** 0.25 if (d - 4) in nos_por_prof and nos_por_prof[d - 4] > 0 else None
    return d, n, ebf
res = {m[0]: [] for m in motores}
for i, fen in enumerate(fens):
    ordem = motores if i % 2 == 0 else motores[::-1]
    for nome, b, ops in ordem:
        res[nome].append(corre(b, ops, fen))
print(f'{len(fens)} posições, {seg:.1f} s cada, 1 fio, Hash 16')
print(f'{"motor":10s} {"prof.média":>10s} {"prof.mediana":>12s} {"nós/s (M)":>10s} {"ramificação":>12s}')
for nome in res:
    ds = [r[0] for r in res[nome]]; ns = [r[1] for r in res[nome]]; es = [r[2] for r in res[nome] if r[2]]
    print(f'{nome:10s} {statistics.mean(ds):10.2f} {statistics.median(ds):12.1f} {statistics.mean(ns)/seg/1e6:10.2f} {statistics.median(es) if es else float("nan"):12.3f}')
