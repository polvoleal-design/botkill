#!/usr/bin/env python3
"""Local board bridged to the real engine. No network, no CDN, no cloud.

  ./board_server.py --engine engine/build/stockfish-baseline
  open http://127.0.0.1:8777

Plays a real game against the target: one engine process for the whole game, so
the TT carries over exactly as it does in a match. The "analyse" button runs a
separate fresh process at a bigger budget, which is the honest way to ask
whether the move it just played was right.
"""
import argparse, json, os, random, threading, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import chess, chess.engine

HERE = os.path.dirname(os.path.abspath(__file__))

SEEDS = {
    "start": chess.STARTING_FEN,
    "A1 breakthrough (brancas)": "5k2/8/pppppppp/8/PPPPPPPP/8/8/5K2 w - - 0 1",
    "A2 breakthrough (pretas)": "5k2/8/8/pppppppp/8/PPPPPPPP/8/5K2 b - - 0 1",
    "B torre + corrida de peoes": "6k1/8/2R3P1/1PK5/6P1/8/8/1r6 w - - 0 1",
    "C dois cavalos vs peao": "8/8/8/7p/3K1N2/5N2/2k5/8 b - - 0 1",
    "D final 6 pecas": "1k6/pPr3p1/P6p/5K2/5B2/8/8/8 w - - 3 3",
    "E sacrificio Nolot": "r4rk1/pp1n1p1p/1nqP2p1/2b1P1B1/4NQ2/1B3P2/PP2K2P/2R5 w - - 0 1",
    "F lance quieto": "8/p5p1/7p/1p1B4/1k1bp1PP/1P3r2/5PK1/5R2 b - - 0 1",
}


V18X = HERE   # pacote autónomo: motor/, rede/ e opcoes/ ao lado deste ficheiro
# ---- livro de aberturas (na página, o motor não é tocado): linhas das famílias principais da base do Lichess ----
_LIVRO = None
LIVRO_PLIES = 8                                   # o BOTKILL só joga por livro nos primeiros 8 meios-lances
LIVRO_ANALISE = 18                                # na análise o livro mostra teoria até aos 18 meios-lances
RAIZ_OK = {"e4", "d4", "Nf3", "c4"}               # 1.º lance: só os quatro principais


def livro_indice():
    global _LIVRO
    if _LIVRO is None:
        d = json.load(open(os.path.join(HERE, "aberturas.json"), encoding="utf-8"))
        fams = {f[0] for f in d["f"]}
        idx = {}
        for _eco, nome, sans in d["a"]:
            if nome.split(":")[0] not in fams:
                continue
            a = sans.split()
            for k in range(min(len(a), LIVRO_ANALISE)):
                o = idx.setdefault(" ".join(a[:k]), {})
                o[a[k]] = o.get(a[k], 0) + 1
        _LIVRO = idx
    return _LIVRO


_FREQ = None
def livro_freq():
    # livro por frequência: lances que >=5 % dos humanos (1000-1600, Lichess, 100 000 jogos) jogam nessa posição; ver livro_freq.json
    global _FREQ
    if _FREQ is None:
        try: _FREQ = json.load(open(os.path.join(HERE, "livro_freq.json"), encoding="utf-8"))
        except Exception: _FREQ = {}
    return _FREQ


def livro_lances(sans, limite=6):
    # lances de teoria possíveis depois destes lances (SAN), com quantas linhas os seguem; para as setas douradas
    try:
        b = chess.Board()
        for m in sans:
            b.push_san(m)
    except Exception:
        return []
    cand = livro_indice().get(" ".join(sans)) if len(sans) < LIVRO_ANALISE else None
    if not cand:
        return []
    total = sum(cand.values()); out = []
    for i, (san, n) in enumerate(sorted(cand.items(), key=lambda x: -x[1])[:limite]):
        if i >= 2 and n / total < 0.10:               # só lances que contam: os 2 principais e os com pelo menos 10 %
            continue
        try:
            mv = b.parse_san(san)
            out.append({"san": san, "uci": mv.uci(), "n": n, "pct": round(100 * n / total)})
        except Exception:
            pass
    return out


CLIP_N = {'F1A':3,'F1P':4,'F2A':8,'F2P':9,'F4A':5,'F4P':10,'F3A':6,'F3P':7,'F5':11,'R1A':12,'R1P':23,'R2A':13,'R2P':14,'R3A':15,'R3P':16,'R4A':17,'R4P':18,
          'E1A':19,'E1P':20,'E2A':21,'E2P':22,'E3A':24,'E3P':25,'E4A':26,'E4P':27,'E5A':28,'E5P':29,'B1A':30,'B1P':31,'B2A':32,'B2P':33,'B3A':34,'B3P':35,'B4A':36,'B4P':37}


def motivo_lance(bb, mv):
    """O que o lance é, em termos que os clips conhecem (28/11): roque, promoção, garfo de cavalo, xeque descoberto, peão que derruba peça maior, dama por dama, captura."""
    V = {chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5, chess.QUEEN: 9, chess.KING: 0}
    pt = bb.piece_type_at(mv.from_square)
    ep = bb.is_en_passant(mv)
    cap = chess.PAWN if ep else bb.piece_type_at(mv.to_square)
    roque = bb.is_castling(mv)
    b2 = bb.copy(); b2.push(mv)
    desc = (not roque) and b2.is_check() and any(c != mv.to_square for c in b2.checkers())
    garfo = False
    if pt == chess.KNIGHT and not mv.promotion:
        alvos = [b2.piece_type_at(q) for q in b2.attacks(mv.to_square) if b2.piece_at(q) and b2.piece_at(q).color != b2.piece_at(mv.to_square).color]
        garfo = sum(1 for t in alvos if t == chess.KING or V.get(t, 0) >= 3) >= 2 and any(t in (chess.KING, chess.QUEEN, chess.ROOK) for t in alvos)
    return {"p": chess.piece_symbol(pt) if pt else None, "roque": bool(roque), "promo": chess.piece_symbol(mv.promotion) if mv.promotion else None,
            "capt": chess.piece_symbol(cap) if cap else None, "desc": bool(desc), "garfo": bool(garfo),
            "qxq": pt == chess.QUEEN and cap == chess.QUEEN, "pbig": pt == chess.PAWN and cap in (chess.KNIGHT, chess.BISHOP, chess.ROOK, chess.QUEEN)}


def clips_para(cls, mot, lado, wpa, wpd):
    """Candidatos de vídeo (números clipN.mp4) para o modo cine. Devolve (nivel, [números]); nivel B/E/R, ou Q para promoção a dama."""
    L = "A" if lado == "w" else "P"
    if mot.get("promo") == "q": return "Q", [CLIP_N["F2" + L]]
    if mot.get("promo") == "n": return "R", [CLIP_N["F4" + L]]
    if cls == "!!":
        ids = {"q": ["R1"], "r": ["R2"], "b": ["R3"], "p": ["R4"]}.get(mot.get("p"), ["R1", "R2", "R3", "R4"])
        return "R", [CLIP_N[i + L] for i in ids]
    if cls == "!":
        if mot.get("garfo"): ids = ["E3"]
        elif mot.get("pbig"): ids = ["E4"]
        elif mot.get("qxq"): ids = ["E5"]
        elif wpa < 40 and wpd - wpa >= 10: ids = ["E2"]
        else: ids = ["E1"]
        return "E", [CLIP_N[i + L] for i in ids]
    if cls == "★":
        if mot.get("roque"): ids = ["B3"]
        elif mot.get("desc"): ids = ["B2"]
        elif mot.get("capt"): ids = ["B4", "B1"]
        else: ids = ["B1"]
        return "B", [CLIP_N[i + L] for i in ids]
    return None, []


def abrir_v18x(path, hash_mb=16):
    eng = chess.engine.SimpleEngine.popen_uci(path)
    cfg = {}
    for l in open(V18X + "/opcoes/opcoes-V18X.txt"):
        if "=" in l:
            k, v = l.strip().split("=", 1)
            cfg[k] = v
    cfg["EvalFile"] = V18X + "/rede/V18X.xz17"; cfg["Hash"] = hash_mb; cfg["Threads"] = 1
    for k, v in cfg.items():
        if k in eng.options:
            eng.configure({k: v if k not in ("Hash", "Threads") else int(v)})
        elif k not in ("Move Overhead",):
            pass
    return eng


class Session:
    def __init__(self, engine_path):
        self.engine_path = engine_path
        self.lock = threading.Lock()
        self.board = chess.Board()
        self.eng = None
        self.log = []
        self.new(chess.STARTING_FEN)

    def _spawn(self):
        if self.eng:
            try:
                self.eng.quit()
            except Exception:
                pass
        self.eng = abrir_v18x(self.engine_path)

    def new(self, fen):
        self.board = chess.Board(fen)
        self.log = []
        self.redo = []
        self.resigned = None
        self._spawn()

    def resign(self, lado):
        if self.board.is_game_over(claim_draw=True) or getattr(self, "resigned", None):
            return {}
        self.resigned = chess.WHITE if lado == "w" else chess.BLACK
        return {}

    def _hist(self):
        b = self.board.root(); fens = [b.fen()]; ucis = []; sans = []
        for mv in self.board.move_stack:
            sans.append(b.san(mv)); ucis.append(mv.uci()); b.push(mv); fens.append(b.fen())
        self._sans = sans
        return fens, ucis

    def state(self, extra=None):
        rs = getattr(self, "resigned", None)
        d = {
            "fen": self.board.fen(),
            "turn": "w" if self.board.turn else "b",
            "legal": [m.uci() for m in self.board.legal_moves],
            "over": self.board.is_game_over(claim_draw=True),
            "result": self.board.result(claim_draw=True) if self.board.is_game_over(claim_draw=True) else "*",
            "check": self.board.is_check(),
            "motivo": self._motivo(),
            "rei_xeque": (chess.square_name(self.board.king(self.board.turn)) if self.board.is_check() else None),
            "log": self.log[-40:],
            "lastmove": self.board.peek().uci() if self.board.move_stack else None,
            "seeds": list(SEEDS.keys()),
            "lastsan": self.log[-1].strip() if self.log else None,
            "material": self._material(),
        }
        d["hist"], d["hucis"] = self._hist()
        d["sans"] = self._sans
        if rs is not None:
            d.update({"over": True, "result": "0-1" if rs == chess.WHITE else "1-0", "motivo": "desistência", "legal": [],
                      "check": False, "rei_xeque": chess.square_name(self.board.king(rs)), "resignou": "w" if rs == chess.WHITE else "b"})
        if extra:
            d.update(extra)
        return d

    def _motivo(self):
        b = self.board
        if b.is_checkmate(): return "xeque-mate"
        if b.is_stalemate(): return "rei afogado (empate)"
        if b.is_insufficient_material(): return "material insuficiente (empate)"
        if b.is_seventyfive_moves(): return "75 lances sem captura nem peão (empate)"
        if b.is_fivefold_repetition(): return "repetição de posição (empate)"
        if b.can_claim_threefold_repetition(): return "triplo repetição (empate)"
        if b.can_claim_fifty_moves(): return "50 lances sem captura nem peão (empate)"
        return None

    def _material(self):
        v = {chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5, chess.QUEEN: 9}
        w = sum(v.get(p.piece_type, 0) for p in self.board.piece_map().values()
                if p.color == chess.WHITE)
        b = sum(v.get(p.piece_type, 0) for p in self.board.piece_map().values()
                if p.color == chess.BLACK)
        return {"w": w, "b": b, "diff": w - b}

    def push_uci(self, uci):
        if getattr(self, "resigned", None) is not None:
            return {"error": "a partida terminou por desistência"}
        try:
            mv = chess.Move.from_uci(uci)
        except ValueError:
            return {"error": f"uci invalido: {uci}"}
        if mv not in self.board.legal_moves:
            promo = chess.Move.from_uci(uci + "q")
            if promo in self.board.legal_moves:
                mv = promo
            else:
                return {"error": "lance ilegal"}
        self.log.append(self._entry(mv))
        self.board.push(mv)
        self.redo = []
        return {}

    # A escala do motor, por inteiro: `UCI_Elo` vai de 1320 a 3190 e mais nada.
    #
    # **Não há números fora destes.** Houve aqui uma tentativa de oferecer 100,
    # 200, 300 Elo cortando o tempo de pensar e atirando lances à sorte: jogava
    # mesmo fraco, mas o número no ecrã deixava de querer dizer o que toda a
    # gente do xadrez entende por Elo. Um rótulo que promete uma medida e
    # entrega uma estimativa é pior do que não ter o rótulo.
    #
    # Acima de 3190 também não se inventa: quem quiser mais forte escolhe
    # BOTKILL, que é o motor sem limite nenhum — e essa é a resposta honesta a
    # «e mais?».
    ELO_MIN, ELO_MAX = 1320, 3190

    def _forca(self, elo):
        """Põe o motor à força pedida, ou solta-o de vez."""
        return   # V18X não tem UCI_LimitStrength: joga sempre à força total
        if elo is None:
            self.eng.configure({"UCI_LimitStrength": False, "Skill Level": 20})
            return
        elo = max(self.ELO_MIN, min(self.ELO_MAX, int(elo)))
        self.eng.configure({"UCI_LimitStrength": True, "UCI_Elo": elo,
                            "Skill Level": 20})

    # nível: (nós por lance, ruído σ em cp, bónus captura, bónus xeque). Humano = vê pouco (poucos nós) + percepção ruidosa + gosta de capturas/xeques.
    NIVEIS = {"h1": (1, 260, 70, 70), "h2": (1, 170, 40, 40), "h3": (3, 120, 25, 25), "h4": (10, 90, 15, 15),
              "h5": (50, 70, 0, 0), "m1": (90, 70, 0, 0), "m2": (130, 65, 0, 0), "m3": (180, 60, 0, 0), "m4": (240, 55, 0, 0), "q1": (90, 250, 60, 60), "r1": (600, 50, 0, 0), "h9": (20000, 6, 0, 0), "a1": (90, 170, 40, 40), "a2": (90, 115, 20, 20), "p1": (150, 85, 0, 0), "p3": (400, 45, 0, 0), "p4": (800, 35, 0, 0), "p5": (1500, 60, 0, 0), "h6": (300, 45, 0, 0), "h7": (1500, 25, 0, 0), "h8": (8000, 12, 0, 0)}

    def _lance_nivel(self, nivel):
        """Nível humano: avalia cada lance legal com POUCOS nós (não vê táticas fundas), soma ruído de percepção e um gosto por capturas/xeques,
        e joga o que PARECE melhor. Erros típicos: deixa peças pendentes, perde ameaças a 2 lances — como um jogador de clube, não ao acaso."""
        import random
        n, sig, bc, bx = self.NIVEIS[nivel]
        me = self.board.turn; av = []
        for mv in list(self.board.legal_moves):
            cap = self.board.is_capture(mv); chk = self.board.gives_check(mv)
            self.board.push(mv)
            try:
                if self.board.is_game_over(claim_draw=True):
                    r = self.board.result(claim_draw=True)
                    cp = 0 if r == "1/2-1/2" else 100000
                else:
                    cp = self.eng.analyse(self.board, chess.engine.Limit(nodes=n))["score"].pov(me).score(mate_score=100000)
            finally:
                self.board.pop()
            cp = max(-1500, min(1500, cp)) if abs(cp) < 90000 else cp
            av.append((cp + random.gauss(0, sig) + (bc if cap else 0) + (bx if chk else 0), mv))
        return max(av, key=lambda t: t[0])[1]

    def _livro_lance(self, linha=None):
        # devolve um lance do livro (ou None, e aí joga o motor). `linha`: treino de uma abertura concreta.
        b = self.board
        if b.root().fen() != chess.STARTING_FEN:
            return None
        tmp = b.root(); sans = []
        for m in b.move_stack:
            sans.append(tmp.san(m)); tmp.push(m)
        try:
            if linha:
                if len(sans) < len(linha) and list(linha[:len(sans)]) == sans:
                    return b.parse_san(linha[len(sans)])
                return None
            if len(sans) >= LIVRO_PLIES:
                return None
            cand = livro_indice().get(" ".join(sans))
            if not cand:
                return None
            if not sans:
                cand = {k: v for k, v in cand.items() if k in RAIZ_OK}
                if not cand:
                    return None
            lances = list(cand); pesos = [cand[k] ** 0.5 for k in lances]
            return b.parse_san(random.choices(lances, weights=pesos)[0])
        except Exception:
            return None

    def engine_move(self, nodes, elo=None, linha=None, livro=True):
        if getattr(self, "resigned", None) is not None or self.board.is_game_over(claim_draw=True):
            return {}
        mvl = self._livro_lance(linha) if (livro or linha) else None
        if mvl is not None:
            san = self.board.san(mvl)
            entry = self._entry(mvl, "livro")
            self.log.append(entry); cap = self._capture_text(mvl); self.board.push(mvl); self.redo = []
            return {"engine": {"move": san, "info": "📖 livro", "capture": cap, "entry": entry}}
        if isinstance(elo, str) and elo in self.NIVEIS:
            mv = self._lance_nivel(elo)
            san = self.board.san(mv)
            entry = self._entry(mv, "nível reduzido")
            self.log.append(entry); cap = self._capture_text(mv); self.board.push(mv); self.redo = []
            return {"engine": {"move": san, "info": "nível reduzido", "capture": cap, "entry": entry}}
        self._forca(None)
        info = self.eng.analyse(self.board, chess.engine.Limit(nodes=nodes), game="live")
        mv = info["pv"][0] if info.get("pv") else None
        if mv is None:
            return {"error": "sem lance"}
        san = self.board.san(mv)
        entry = self._entry(mv, fmt(info, self.board.turn))
        self.log.append(entry)
        cap = self._capture_text(mv)
        self.board.push(mv)
        self.redo = []
        return {"engine": {"move": san, "info": fmt(info, not self.board.turn),
                           "capture": cap, "entry": entry}}

    def _capture_text(self, mv):
        """Say plainly what was taken — the board alone does not show it."""
        if self.board.is_en_passant(mv):
            return "captura en passant"
        pc = self.board.piece_at(mv.to_square)
        if pc is None:
            return None
        names = {chess.PAWN: "peao", chess.KNIGHT: "cavalo", chess.BISHOP: "bispo",
                 chess.ROOK: "torre", chess.QUEEN: "dama"}
        side = "branco" if pc.color == chess.WHITE else "preto"
        return f"capturou o {names.get(pc.piece_type, 'peca')} {side} em {chess.square_name(mv.to_square)}"

    def _entry(self, mv, info=None):
        n = self.board.fullmove_number
        san = self.board.san(mv)
        cap = self._capture_text(mv)
        pref = f"{n}." if self.board.turn == chess.WHITE else f"{n}..."
        line = f"{pref:>6} {san:<8}"
        if info:
            line += f" [{info}]"
        if cap:
            line += f"   <- {cap}"
        return line

    def analyse(self, nodes, multipv=3):
        """V18X não tem MultiPV nem searchmoves. Substituto honesto: cada lance legal é jogado e a posição seguinte
        pesquisada (triagem a 25 000 nós; os melhores 6 voltam a ser pesquisados com o orçamento pedido). O valor
        do lance é o da posição seguinte visto por quem o joga. Processo novo, TT limpa."""
        if self.board.is_game_over(claim_draw=True):
            return {"analysis": {"lines": [], "over": True}}
        e = abrir_v18x(self.engine_path, hash_mb=64)
        try:
            me = self.board.turn
            def valor(mv, n):
                self.board.push(mv)
                try:
                    if self.board.is_game_over(claim_draw=True):
                        r = self.board.result(claim_draw=True)
                        cp = 0 if r == "1/2-1/2" else (100000 if (r == "1-0") == (me == chess.WHITE) else -100000)
                        return cp, None, [], 0
                    e.protocol.send_line("ucinewgame") if False else None
                    inf = e.analyse(self.board, chess.engine.Limit(nodes=n))
                    sc = inf["score"].pov(me)
                    cp = sc.score(mate_score=100000)
                    return cp, sc, inf.get("pv", []), inf.get("depth", "?")
                finally:
                    self.board.pop()
            tri = []
            for mv in self.board.legal_moves:
                cp, sc, pv, d = valor(mv, 25000)
                tri.append((cp, mv))
            tri.sort(key=lambda t: -t[0])
            fin = []
            for cp0, mv in tri[:max(multipv, 1) + 3]:
                cp, sc, pv, d = valor(mv, max(25000, nodes // 6))
                fin.append((cp, mv, sc, pv, d))
            fin.sort(key=lambda t: -t[0])
            out = []; best = fin[0][0] if fin else None
            for cp, mv, sc, pv, d in fin[:max(1, multipv)]:
                san = self.board.san(mv)
                linha = self.board.variation_san([mv] + list(pv)[:7])
                mate = sc.mate() if (sc is not None and sc.is_mate()) else None
                out.append({"uci": mv.uci(), "san": san, "score": f"#{mate}" if mate else f"{cp/100:+.2f}",
                            "cp": None if mate else cp, "loss": None if mate or best is None else max(0, best - cp),
                            "depth": d, "line": linha})
            return {"analysis": {"nodes": nodes, "lines": out}}
        finally:
            e.quit()

    def revisao(self, nodes=120000, so_ultimo=False):
        """Revisão da partida (pedido do Jorge, 23/11): cada posição pesquisada uma vez com `nodes` nós; o valor do lance jogado é o da posição
        seguinte visto por quem o joga. Classe pela perda de probabilidade de ganhar (escala do Lichess): !! melhor, ! excelente, bom, ?! imprecisão, ? erro, ?? gafe."""
        import math
        stack = list(self.board.move_stack)
        if not stack:
            return {"revisao": {"moves": [], "resumo": {}}}
        b = self.board.root()
        e = abrir_v18x(self.engine_path, hash_mb=64)
        def wp(cp): return 50 + 50 * (2 / (1 + math.exp(-0.00368208 * max(-1500, min(1500, cp)))) - 1)
        try:
            VAL = {chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5, chess.QUEEN: 9, chess.KING: 0}
            def ganho_max(board, quem):
                """Maior ganho de material (em peões) que o adversário de `quem` pode tirar com uma captura simples."""
                g = 0
                for c in board.legal_moves:
                    if not board.is_capture(c): continue
                    vit = VAL.get(board.piece_type_at(c.to_square), 1) if not board.is_en_passant(c) else 1
                    capt = VAL.get(board.piece_type_at(c.from_square), 0)
                    board.push(c)
                    defendida = board.is_attacked_by(quem, c.to_square)
                    board.pop()
                    g = max(g, vit - (capt if defendida else 0))
                return g
            pos = []           # por posição: (cp do lado a jogar, melhor lance, cp do 2.º melhor ou None)
            bb = b.copy()
            for _k, mv in enumerate([None] + stack):
                if mv is not None: bb.push(mv)
                if so_ultimo and _k < len(stack) - 1: pos.append((0, None, None)); continue      # só o último lance: duas posições pesquisadas
                if bb.is_checkmate(): pos.append((-100000, None, None))
                elif bb.is_game_over(): pos.append((0, None, None))
                else:
                    inf = e.analyse(bb, chess.engine.Limit(nodes=nodes))
                    sc = inf["score"].pov(bb.turn).score(mate_score=100000)
                    pv = inf.get("pv") or []
                    pos.append((sc, pv[0] if pv else None, None))
            moves = []; bb = b.copy(); perda_ant = 0.0
            livro_sans = []; _idx = livro_indice()
            for i, mv in enumerate(stack):
                if so_ultimo and i < len(stack) - 1: livro_sans.append(bb.san(mv)); bb.push(mv); continue
                antes, best, seg = pos[i]; depois = -pos[i + 1][0]
                lado = "w" if bb.turn else "b"
                perda = max(0.0, wp(antes) - wp(depois))
                san = bb.san(mv); melhor = bb.san(best) if best is not None else None
                lv = (i < LIVRO_ANALISE and san in _idx.get(" ".join(livro_sans), {})) or (san in livro_freq().get(" ".join(livro_sans), {})); livro_sans.append(san)      # lance de teoria (livro de aberturas)
                mot = motivo_lance(bb, mv)
                if best is not None and best == mv: perda = min(perda, 0.0)
                # sacrifício: depois do lance, o adversário pode ganhar material (>= 2 peões líquidos)
                cv = VAL.get(bb.piece_type_at(mv.to_square), 1) if bb.is_capture(mv) and not bb.is_en_passant(mv) else (1 if bb.is_en_passant(mv) else 0)
                bb.push(mv); sacr = (ganho_max(bb, bb.turn ^ True) - cv) >= 2; bb.pop()
                unico = False
                if best == mv and 15 < wp(antes) < 97 and perda <= 0.5:      # «só-lance»: o 2.º melhor (triagem a 10 000 nós) fica >= 12 % de vitória abaixo
                    seg = None
                    for alt in bb.legal_moves:
                        if alt == mv: continue
                        b2 = bb.copy(); b2.push(alt)
                        if b2.is_checkmate(): v = 100000
                        elif b2.is_game_over(): v = 0
                        else: v = -e.analyse(b2, chess.engine.Limit(nodes=10000))["score"].pov(b2.turn).score(mate_score=100000)
                        seg = v if seg is None else max(seg, v)
                    unico = seg is not None and (wp(antes) - wp(seg)) >= 12
                if perda > 5 and perda <= 10 and i < 12: c = "bom"      # abertura: sem imprecisões nos primeiros 6 lances (teoria)
                elif perda > 20: c = "??"
                elif perda > 5 and perda_ant >= 15 and i >= 12: c = "✕"
                elif perda > 10: c = "?"
                elif perda > 5: c = "?!"
                elif perda > 2: c = "bom"
                else:
                    c = "★" if (best == mv) else "ót"      # «melhor» = exactamente o 1.º lance do motor
                    if sacr and wp(depois) >= 45 and wp(antes) <= 85: c = "!!"
                    elif best == mv and unico: c = "!"
                # posição já decidida (>95 % ou <5 % de vitória): a perda em % fica esmagada e tudo parecia «melhor»; só é «melhor» se for mesmo o lance do motor
                if c in ("★", "ót", "!", "!!") and best != mv and (wp(antes) > 95 or wp(antes) < 5): c = "bom"
                perda_ant = perda
                _niv, _clips = (None, []) if lv else clips_para(c, mot, lado, wp(antes), wp(depois))
                moves.append({"n": bb.fullmove_number, "side": lado, "san": san, "best": melhor if best != mv else None,
                              "cls": c, "loss": round(perda, 1), "acc": round(max(0, min(100, 103.1668 * math.exp(-0.04354 * perda) - 3.1669)), 1),
                              "cp": None if abs(depois) >= 90000 else depois, "livro": bool(lv), "ply": i + 1, "mot": mot, "nivel": _niv, "clips": _clips, "sac": bool(sacr), "wpa": round(wp(antes), 1), "wpd": round(wp(depois), 1)})
                bb.push(mv)
            resumo = {}
            for lado in ("w", "b"):
                ms = [m for m in moves if m["side"] == lado]
                r = {k: sum(1 for m in ms if m["cls"] == k) for k in ("!!", "!", "★", "ót", "bom", "?!", "?", "✕", "??")}
                r["prec"] = round(sum(m["acc"] for m in ms) / len(ms), 1) if ms else None
                resumo[lado] = r
            return {"revisao": {"moves": moves, "resumo": resumo, "nodes": nodes}}
        finally:
            e.quit()

    def undo(self, n=2):
        self.resigned = None
        if not hasattr(self, "redo"): self.redo = []
        for _ in range(n):
            if self.board.move_stack:
                mv = self.board.pop()
                self.redo.append((mv, self.log.pop() if self.log else None))
        return {}

    def linha(self, sans):
        # carrega uma linha de abertura (lista de lances em SAN) a partir da posição inicial
        self.new(chess.STARTING_FEN)
        for san in sans:
            try:
                mv = self.board.parse_san(san)
            except ValueError:
                return {"error": f"lance inválido na linha: {san}"}
            self.log.append(self._entry(mv))
            self.board.push(mv)
        self.redo = []
        return {}

    def avancar(self, n=2):
        # o contrário de recuar: volta a pôr os lances que foram desfeitos (só enquanto não se jogar um lance novo)
        if not getattr(self, "redo", None): return {}
        for _ in range(n):
            if not self.redo: break
            mv, entry = self.redo.pop()
            if mv not in self.board.legal_moves:
                self.redo = []; break
            if entry is not None: self.log.append(entry)
            self.board.push(mv)
        return {}


def fmt(info, pov):
    s = info["score"].pov(pov)
    txt = f"#{s.mate()}" if s.is_mate() else f"{s.score()/100:+.2f}"
    return f"{txt}  d{info.get('depth','?')}  {info.get('nodes','?')} nos"


class Handler(BaseHTTPRequestHandler):
    session: Session = None

    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="application/json"):
        b = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store, must-revalidate")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            with open(os.path.join(HERE, "board.html"), "rb") as f:
                return self._send(200, f.read(), "text/html; charset=utf-8")
        # As peças e as casas de pedra, servidas do disco.
        #
        # São imagens de um render, e não desenho vetorial: nenhuma quantidade
        # de gradientes num SVG chega ao mármore. Ficam em ficheiros para se
        # poderem trocar sem mexer na página — e a página continua a funcionar
        # sem elas, porque as peças desenhadas não desapareceram.
        if self.path == "/puzzles.json":
            caminho = os.path.join(HERE, "puzzles.json")
            if os.path.isfile(caminho):
                with open(caminho, "rb") as f:
                    return self._send(200, f.read(), "application/json; charset=utf-8")
            return self._send(404, b"not found", "text/plain")
        if self.path == "/aberturas.json":
            caminho = os.path.join(HERE, "aberturas.json")
            if os.path.isfile(caminho):
                with open(caminho, "rb") as f:
                    return self._send(200, f.read(), "application/json; charset=utf-8")
            return self._send(404, b"not found", "text/plain")
        if self.path.startswith("/vozes/") or self.path.startswith("/clips/"):
            import urllib.parse
            nome = os.path.basename(urllib.parse.unquote(self.path.split("?")[0]))
            if self.path.startswith("/vozes/"): caminho, ext, tipo = os.path.join(HERE, "demo-modo", "vozes", nome), ".mp3", "audio/mpeg"
            else: caminho, ext, tipo = os.path.join(HERE, "demo-modo", nome), ".mp4", "video/mp4"
            if os.path.isfile(caminho) and nome.endswith(ext) and not nome.startswith(".") and (ext == ".mp3" or nome.startswith("clip")):
                with open(caminho, "rb") as f: dados = f.read()
                rg = self.headers.get("Range")
                if rg and rg.startswith("bytes="):
                    ini, _, fim = rg[6:].partition("-")
                    ini = int(ini or 0); fim = int(fim) if fim else len(dados) - 1; fim = min(fim, len(dados) - 1)
                    parte = dados[ini:fim + 1]
                    self.send_response(206); self.send_header("Content-Type", tipo); self.send_header("Accept-Ranges", "bytes")
                    self.send_header("Content-Range", f"bytes {ini}-{fim}/{len(dados)}"); self.send_header("Content-Length", str(len(parte)))
                    self.end_headers(); self.wfile.write(parte); return
                self.send_response(200); self.send_header("Content-Type", tipo); self.send_header("Accept-Ranges", "bytes")
                self.send_header("Content-Length", str(len(dados))); self.end_headers(); self.wfile.write(dados); return
            return self._send(404, b"not found", "text/plain")
        if self.path.startswith("/pedra/"):
            nome = os.path.basename(self.path)
            caminho = os.path.join(HERE, "pedra", nome)
            tipo = "image/png" if nome.endswith(".png") else "image/jpeg"
            if os.path.isfile(caminho) and not nome.startswith("."):
                with open(caminho, "rb") as f:
                    return self._send(200, f.read(), tipo)
            return self._send(404, b"not found", "text/plain")

        # Read-only. Exists so nobody inspects the game by calling something
        # that changes it — /api/undo was being used for that, and it silently
        # ate two plies every time.
        if self.path == "/api/state":
            with Handler.session.lock:
                return self._send(200, json.dumps(Handler.session.state()))
        self._send(404, b"not found", "text/plain")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        req = json.loads(self.rfile.read(n) or b"{}")
        s = Handler.session
        try:
            with s.lock:
                # A stale page must never apply a move onto a board that moved
                # underneath it. The client states the position it believes it is
                # on; a mismatch is refused and the real state is returned.
                expect = req.get("expect")
                if expect and self.path in ("/api/move", "/api/engine", "/api/ultimo") \
                        and expect != s.board.fen():
                    return self._send(200, json.dumps(s.state(
                        {"error": "a posicao mudou noutro sitio — pagina recarregada"})))
                if self.path == "/api/log":
                    print(__import__("time").strftime("%H:%M:%S"), req.get("m"), flush=True)
                    return self._send(200, "{}")
                if self.path == "/api/new":
                    fen = SEEDS.get(req.get("seed", ""), req.get("fen") or chess.STARTING_FEN)
                    s.new(fen); extra = {}
                elif self.path == "/api/move":
                    extra = s.push_uci(req["uci"])
                elif self.path == "/api/engine":
                    elo = req.get("elo")
                    extra = s.engine_move(int(req.get("nodes", 100000)),
                                          None if elo in (None, "", "max") else elo,
                                          req.get("linha") or None, req.get("livro", True))
                elif self.path == "/api/analyse" and not req.get("fen"):
                    extra = s.analyse(int(req.get("nodes", 1000000)),
                                      int(req.get("multipv", 3)))
                elif self.path == "/api/resign":
                    extra = s.resign(req.get("side", "w"))
                elif self.path == "/api/analyse" and req.get("fen"):
                    real = s.board; s.board = chess.Board(req["fen"])
                    try: extra = s.analyse(int(req.get("nodes", 1000000)), int(req.get("multipv", 3)))
                    finally: s.board = real
                elif self.path == "/api/revisao":
                    extra = s.revisao(int(req.get("nodes", 120000)))
                elif self.path == "/api/ultimo":
                    extra = s.revisao(int(req.get("nodes", 60000)), so_ultimo=True)
                elif self.path == "/api/undo":
                    extra = s.undo(1)
                elif self.path == "/api/livro":
                    extra = {"livro": livro_lances(req.get("san", []))}
                elif self.path == "/api/linha":
                    extra = s.linha(req.get("san", []))
                elif self.path == "/api/redo":
                    extra = s.avancar(1)
                else:
                    return self._send(404, json.dumps({"error": "no such endpoint"}))
                return self._send(200, json.dumps(s.state(extra)))
        except Exception as ex:
            try:
                body = s.state({"error": f"{type(ex).__name__}: {ex}"})
            except Exception:
                body = {"error": f"{type(ex).__name__}: {ex}"}
            self._send(200, json.dumps(body))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", default=os.path.join(HERE, "motor", "botkill-v18x"))
    ap.add_argument("--port", type=int, default=8777)
    a = ap.parse_args()
    Handler.session = Session(os.path.abspath(a.engine))
    srv = ThreadingHTTPServer(("127.0.0.1", a.port), Handler)   # só este computador
    url = f"http://127.0.0.1:{a.port}"
    print(f"tabuleiro em {url}   (ctrl-c para parar)")
    try:
        webbrowser.open(url)
    except Exception:
        pass
    srv.serve_forever()


if __name__ == "__main__":
    main()
