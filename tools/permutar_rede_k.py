#!/usr/bin/env python3
"""permutar_rede.py ENTRADA.xz16 PERM.npy SAIDA.xz16
Reordena os canais do acumulador de uma rede XZ16 (exacto): o canal novo j recebe o antigo p[j] e o j+H/2 recebe p[j]+H/2,
em W, B, TW e nas colunas da L1 (V1W) das duas metades. O par pairwise (j, j+H/2) nunca se separa; as camadas float
ficam intactas. Serve só para agrupar os bytes não nulos da entrada da L1 em blocos de 4 (L1 esparsa, ideia 4 do Álvaro)."""
import sys, struct, numpy as np
src, pf, dst = sys.argv[1:4]
raw = open(src, 'rb').read(); o = 0
magic = raw[:4]; assert magic in (b'XZ16', b'XZ17'), magic; o = 4   # 09/11: XZ17 (pares de peões) tem o mesmo arranjo, só mais colunas
version, hh, kz, ob, l1, l2 = struct.unpack_from('<6I', raw, o); o += 24
o += 4 + 32            # escala f32 + mapa dos baldes do rei
tn, = struct.unpack_from('<I', raw, o); o += 4
hdr = o; half = hh // 2
p = np.load(pf); assert sorted(p.tolist()) == list(range(half)) and len(p) == half
full = np.concatenate([p, p + half])
def take(dtype, n):
    global o
    a = np.frombuffer(raw, dtype=dtype, count=n, offset=o); o += a.nbytes; return a
W = take('<i2', 768 * kz * hh).reshape(-1, hh)[:, full]
B = take('<i2', hh)[full]
V1W = take('i1', ob * l1 * hh).reshape(ob, l1, 2, half)[:, :, :, p]
floats_start = o
nf = ob * l1 + ob * l2 * l1 + ob * l2 + ob * l2 + ob
o += 4 * nf; floats_end = o
TW = take('<i2', tn * hh).reshape(-1, hh)[:, full]
tail = raw[o:]; assert tail == b'' or tail[:4] == b'L1K1', (o, len(raw))   # 13/11: preserva o trailer L1K1
with open(dst, 'wb') as f:
    f.write(raw[:hdr]); f.write(np.ascontiguousarray(W).tobytes()); f.write(np.ascontiguousarray(B).tobytes())
    f.write(np.ascontiguousarray(V1W).tobytes()); f.write(raw[floats_start:floats_end]); f.write(np.ascontiguousarray(TW).tobytes()); f.write(tail)
print('ok', dst, 'H', hh, 'baldes rei', kz, 'saída', ob, 'ameaças', tn)
