#!/usr/bin/env python3
"""V17 (09/11/2026): pesos f32 do treinador v17_rede (weights.bin) -> XZ17.
Cabeçalho: b'XZ17' + <6I (versão 1, HL, 16 baldes do rei, 8 baldes de saída, L1=32, L2=64) + <f escala + mapa dos baldes [32] + <I 64 368.
Corpo (pela ordem que o motor lê): l0w+l0f i16 ×255 [768·16][HL], l0b i16 ×255, m1w i8 ×64 [8·32][HL], m1b f32 [8·32],
m2w f32 [8·64][64], m2b f32 [8·64], m3w f32 [8][64], m3b f32 [8], TW i16 ×255 [59 808 + 4 560][HL] = l0t seguida de l0p.
Quantização igual à do Bullet/V16 (metade para longe do zero, em f64). Matrizes do Bullet em coluna-maior: (saídas, entradas).
Uso: exportar_xz17.py WEIGHTS.bin SAIDA.xz17 [ESCALA=250]"""
import sys, struct, hashlib
import numpy as np

HL, NB, OB, L1, L2, NT, NP = 768, 16, 8, 32, 64, 59808, 4560
LAYOUT = [0, 1, 2, 3, 4, 5, 6, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 12, 12, 13, 13, 14, 14, 15, 15, 14, 14, 15, 15]


def rnd(x):
    return (np.sign(x) * np.floor(np.abs(x) + 0.5)).astype(np.int64)


def pesos(path):
    b = open(path, 'rb').read(); o = 0; W = {}
    while o < len(b):
        e = b.index(b'\n', o); nome = b[o:e].decode(); o = e + 1
        n = int.from_bytes(b[o:o + 8], 'little'); o += 8
        W[nome] = np.frombuffer(b, '<f4', n, o); o += 4 * n
    return W


def main():
    global HL
    W = pesos(sys.argv[1]); saida = sys.argv[2]
    HL = int(W['l0b'].size)   # 10/11: largura vinda dos pesos (768 ou 640)
    escala = float(sys.argv[3]) if len(sys.argv) > 3 else 250.0
    f0 = (W['l0w'].reshape(768 * NB, HL) + np.tile(W['l0f'].reshape(768, HL), (NB, 1))).astype(np.float32).astype(np.float64)
    l0w = rnd(f0 * 255); assert np.abs(l0w).max() < 32768
    l0b = rnd(W['l0b'].astype(np.float64) * 255)
    grande = 'm1w' in W
    if grande:   # cabeça Stormphrax: L1 32, L2 64 (entradas 64)
        L1_, L2_, IN2 = 32, 64, 64
        m1w = rnd(W['m1w'].reshape(HL, OB * L1_).T.astype(np.float64) * 64); m1b = W['m1b'].astype('<f4')
        m2w = W['m2w'].reshape(IN2, OB * L2_).T.astype('<f4'); m2b = W['m2b'].astype('<f4')
        m3w = W['m3w'].reshape(L2_, OB).T.astype('<f4'); m3b = W['m3b'].astype('<f4')
    else:        # cabeça da V15/V16 (pesos l1/l2/l3, iguais aos da S2 no arranque)
        L1_, L2_, IN2 = 16, 32, 16
        l1f = W['l1w'].reshape(HL, OB * L1_).T.astype(np.float64)   # [OB*L1, HL]
        mxr = np.abs(l1f).max(1); S_row = np.where(mxr > 0, np.minimum(256.0, np.floor(127.0 / np.maximum(mxr, 1e-30))), 64.0); S_row = np.maximum(S_row, 64.0)
        m1w = rnd(l1f * S_row[:, None]); m1b = W['l1b'].astype('<f4'); K1K = (512.0 / (65025.0 * S_row)).astype('<f4')   # escala por neurónio (13/11, Carlos)
        m2w = W['l2w'].reshape(IN2, OB * L2_).T.astype('<f4'); m2b = W['l2b'].astype('<f4')
        m3w = W['l3w'].reshape(L2_, OB).T.astype('<f4'); m3b = W['l3b'].astype('<f4')
    assert np.abs(m1w).max() <= 127, np.abs(m1w).max()
    assert m1b.size == OB * L1_ and m2b.size == OB * L2_ and m3b.size == OB
    t = np.concatenate([W['l0t'].reshape(NT, HL), W['l0p'].reshape(NP, HL)]).astype(np.float64)
    tw = rnd(t * 255); assert np.abs(tw).max() < 32768
    corpo = (l0w.astype('<i2').tobytes() + l0b.astype('<i2').tobytes() + m1w.astype('i1').tobytes() + m1b.tobytes()
             + m2w.tobytes() + m2b.tobytes() + m3w.tobytes() + m3b.tobytes() + tw.astype('<i2').tobytes() + ((b'L1K1' + K1K.tobytes()) if not grande else b''))   # grande: sem trailer (cabeça grande não tem escala por neurónio exportada)
    cab = b'XZ17' + struct.pack('<6I', 1, HL, NB, OB, L1_, L2_) + struct.pack('<f', escala) + bytes(LAYOUT) + struct.pack('<I', NT + NP)
    dados = cab + corpo
    open(saida, 'wb').write(dados)
    print(f'{saida}: {len(dados)} bytes, sha256 {hashlib.sha256(dados).hexdigest()[:16]}… | |FT| máx {np.abs(l0w).max()} '
          f'| |ameaças| máx {np.abs(tw[:NT]).max()} | |pares| máx {np.abs(tw[NT:]).max()} (colunas não nulas {(np.abs(tw[NT:]).sum(1) > 0).sum()}) '
          f'| L1 i8 nos limites {(np.abs(m1w) == 127).mean() * 100:.3f} % | escala {escala} | cabeça {"grande" if grande else "pequena (V16)"}')


if __name__ == '__main__':
    main()
