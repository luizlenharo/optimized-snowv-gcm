#!/usr/bin/env python3
"""Monta a videoaula: aula.pdf + roteiro.txt -> aula.mp4 (+ aula.srt).

Uso (com o Python do venv onde o piper-tts e o num2words estão instalados):
    $VENV/bin/python build.py --voice /caminho/pt_BR-faber-medium.onnx
Opções:
    --pages 1-3     monta só essas páginas (piloto)
    --phonemes      imprime os fonemas de cada frase (para conferir pronúncia)
    --check         só valida roteiro x PDF, não sintetiza

roteiro.txt: um trecho por PÁGINA do PDF, na ordem. Cada trecho começa com
    === parte do título da página ===
Linhas começando com '#' são comentários. {chave} é trocado pelo valor de
../report/numeros.tex (o mesmo \\N{chave} dos slides).
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
PDF = HERE / "aula.pdf"
ROTEIRO = HERE / "roteiro.txt"
NUMEROS = HERE.parent / "report" / "numeros.tex"
BUILD = HERE / "build"

LEAD_S = 0.4          # silêncio antes da fala em cada página
TAIL_S = 0.9          # silêncio depois da fala em cada página
SENT_GAP_S = 0.30     # silêncio entre frases
LENGTH_SCALE = 1.08   # >1 = fala mais devagar
FPS = 30

# --------------------------------------------------------------------------
# Pronúncia: o texto de exibição (legenda) fica como está; o texto falado
# passa por estas trocas. Ordem importa (mais longas primeiro).
LEXICO = [
    (r"VPCLMULQDQ", "vê pê cê éle mul quê dê quê"),
    (r"PCLMULQDQ", "pê cê éle mul quê dê quê"),
    (r"VPCLMUL", "vê pê cê éle mul"),
    (r"PCLMUL", "pê cê éle mul"),
    (r"ChaCha20-Poly1305", "Tchatcha vinte, Póli treze zero cinco"),
    (r"AES-256-GCM", "á é ésse duzentos e cinquenta e seis gê cê ême"),
    (r"AES-256-CTR", "á é ésse duzentos e cinquenta e seis em modo contador"),
    (r"AES-GCM", "á é ésse gê cê ême"),
    (r"AES-CTR", "á é ésse em modo contador"),
    (r"AES-NI", "á é ésse ene i"),
    (r"AESENC", "á é ésse énqui"),
    (r"VAES", "vê á é ésse"),
    (r"AES", "á é ésse"),
    (r"SNOW-V-GCM", "Snôu Vê gê cê ême"),
    (r"SNOW-V", "Snôu Vê"),
    (r"GHASH", "gê réchi"),
    (r"GCM", "gê cê ême"),
    (r"AVX2", "á vê xis dois"),
    (r"AEAD", "á é á dê"),
    (r"LFSRs", "éle éfe ésse érres"),
    (r"LFSR", "éle éfe ésse érre"),
    (r"FSM", "éfe ésse ême"),
    (r"SIMD", "símdi"),
    (r"KAT", "cát"),
    (r"PMU", "pê ême u"),
    (r"IPC", "i pê cê"),
    (r"SMT", "ésse ême tê"),
    (r"CPU", "cê pê u"),
    (r"AAD", "á á dê"),
    (r"XOR", "xór"),
    (r"IVs", "i vês"),
    (r"IV", "i vê"),
    (r"OpenSSL", "Ôpen ésse ésse éle"),
    (r"llvm-mca", "éle éle vê ême, ême cê á"),
    (r"uiCA", "u i cê á"),
    (r"perf stat", "pérf stat"),
    (r"rdpmc", "érre dê pê ême cê"),
    (r"uops", "micro-operações"),
    (r"uop", "micro-operação"),
    (r"keystream", "quístrim"),
    (r"seal", "sil"),
    (r"open", "ôupen"),
    (r"stitching", "stítchin"),
    (r"pipeline", "páiplain"),
    (r"store forwarding", "stór fórwarding"),
    (r"store buffer", "stór bâfer"),
    (r"in-place", "in plêis"),
    (r"Karatsuba", "Caratsúba"),
    (r"Horner", "Hórner"),
    (r"Redwood Cove", "Rédvud Côuv"),
    (r"Golden Cove", "Gôlden Côuv"),
    (r"Tiger Lake", "Táiguer Leik"),
    (r"Core Ultra", "Côr Últra"),
    (r"gcc", "gê cê cê"),
    (r"clang", "clêng"),
    (r"-O0", "ó zero"),
    (r"-O2", "ó dois"),
    (r"-O3", "ó três"),
    (r"ymm", "ípsilon ême ême"),
    (r"bytes", "baites"),
    (r"byte", "baite"),
    (r"Gbps", "gigabits por segundo"),
    (r"ToSC", "tósqui"),
    (r"5G", "cinco gê"),
    (r"P-core", "pê córi"),
    (r"benchmark", "bêntchmark"),
    (r"bench", "bentch"),
    (r"shuffles", "xâfols"),
    (r"strict aliasing", "strict êiliasin"),
    (r"exit", "ékzit"),
    (r"cache", "kéxi"),
    (r"software", "sófitiuér"),
    (r"hardware", "rárdiuér"),
    (r"inserts", "insérts"),
    (r"extracts", "extráquits"),
    (r"S-box", "ésse box"),
    (r"hi", "rái"),
    (r"hyperthreading", "ráiper tréding"),
]

UNIDADES = [
    (r"(\d+(?:,\d+)?)\s*KB\b", r"\1 quilobaites"),
    (r"(\d+(?:,\d+)?)\s*GHz\b", r"\1 gigahertz"),
    (r"(\d+)\s*B\b", r"\1 baites"),
    (r"\bcpb\b", "ciclos por baite"),
    (r"(\d)\s*%", r"\1 por cento"),
    (r"(\d)\s*×", r"\1 vezes"),
    (r"\bH(\d)\b", r"agá \1"),          # "H8" -> "agá oito" (potências: escrever "agá à oitava")
    (r"\bv(\d)\b", r"vê \1"),
    (r"\bz(\d)\b", r"zê \1"),
    (r"\bR(\d)\b", r"érre \1"),
    (r"\bT(\d)\b", r"tê \1"),
    (r"\b1 ciclos\b", "um ciclo"),
]


def carregar_numeros():
    t = NUMEROS.read_text(encoding="utf-8")
    d = {}
    for m in re.finditer(r"\\@namedef\{snum@([^}]*)\}\{(.*)\}\s*$", t, re.M):
        d[m.group(1)] = m.group(2).replace("{,}", ",")
    return d


def inteiro_por_extenso(n):
    from num2words import num2words
    return num2words(n, lang="pt_BR").replace(",", "")


def numero_por_extenso(s):
    """'0,79' -> 'zero vírgula setenta e nove'; '0,02' -> 'zero vírgula zero dois'."""
    s = s.replace(".", "")
    if "," not in s:
        return inteiro_por_extenso(int(s))
    i, f = s.split(",", 1)
    partes = [inteiro_por_extenso(int(i or "0")), "vírgula"]
    zeros = len(f) - len(f.lstrip("0"))
    partes += ["zero"] * zeros
    if f.lstrip("0"):
        partes.append(inteiro_por_extenso(int(f.lstrip("0"))))
    return " ".join(partes)


def expandir_chaves(texto, numeros):
    def troca(m):
        k = m.group(1)
        if k not in numeros:
            sys.exit(f"roteiro: chave desconhecida {{{k}}}")
        return numeros[k]
    return re.sub(r"\{([^{}]+)\}", troca, texto)


POTENCIAS = dict(zip("¹²³⁴⁵⁶⁷⁸", ["à primeira", "ao quadrado", "ao cubo", "à quarta",
                                  "à quinta", "à sexta", "à sétima", "à oitava"]))


def falado(texto):
    s = re.sub(r"\bH([¹²³⁴⁵⁶⁷⁸])", lambda m: "agá " + POTENCIAS[m.group(1)], texto)
    for pat, rep in UNIDADES:
        s = re.sub(pat, rep, s)
    for pat, rep in LEXICO:
        s = re.sub(r"(?<![\w-])" + pat + r"(?![\w])", rep, s)
    s = re.sub(r"\d+(?:\.\d{3})*(?:,\d+)?", lambda m: numero_por_extenso(m.group(0)), s)
    s = s.replace("÷", " dividido por ").replace("→", " para ")
    s = s.replace("(", ", ").replace(")", ", ").replace(";", ",")
    s = re.sub(r"\bum quilobaites\b", "um quilobaite", s)
    s = re.sub(r"\bum baites\b", "um baite", s)
    s = re.sub(r"\s+,", ",", s)
    s = re.sub(r",\s*,", ",", s)
    return re.sub(r"\s+", " ", s).strip()


def frases(texto):
    texto = re.sub(r"\s+", " ", texto).strip()
    if not texto:
        return []
    partes = re.split(r"(?<=[.!?:])\s+(?=[A-ZÁÉÍÓÚÂÊÔÃÕÇ0-9{\"“])", texto)
    return [p.strip() for p in partes if p.strip()]


def ler_roteiro(numeros):
    trechos = []
    atual = None
    for linha in ROTEIRO.read_text(encoding="utf-8").splitlines():
        if linha.lstrip().startswith("#"):
            continue
        m = re.match(r"^===\s*(.*?)\s*===\s*$", linha)
        if m:
            atual = {"titulo": m.group(1), "texto": []}
            trechos.append(atual)
        elif atual is not None:
            atual["texto"].append(linha)
    for t in trechos:
        t["texto"] = expandir_chaves(" ".join(t["texto"]), numeros)
    return trechos


def texto_pagina(n):
    out = subprocess.run(["pdftotext", "-f", str(n), "-l", str(n), str(PDF), "-"],
                         capture_output=True, text=True, check=True).stdout
    return re.sub(r"\s+", " ", out).lower()


def num_paginas():
    out = subprocess.run(["pdfinfo", str(PDF)], capture_output=True, text=True, check=True).stdout
    return int(re.search(r"Pages:\s+(\d+)", out).group(1))


def validar(trechos):
    n = num_paginas()
    if len(trechos) != n:
        sys.exit(f"roteiro tem {len(trechos)} trechos, PDF tem {n} páginas")
    erros = 0
    for i, t in enumerate(trechos, 1):
        alvo = re.sub(r"\s+", " ", t["titulo"]).lower()
        if alvo not in texto_pagina(i):
            print(f"página {i}: título '{t['titulo']}' não encontrado", file=sys.stderr)
            erros += 1
        if not t["texto"].strip():
            print(f"página {i}: trecho vazio", file=sys.stderr)
            erros += 1
    if erros:
        sys.exit(f"{erros} erro(s) no roteiro")
    return n


def silencio(segundos, rate):
    return b"\x00\x00" * int(round(segundos * rate))


def sintetizar(voz, cfg, texto_falado, cache_dir, rate):
    h = hashlib.sha1(f"{LENGTH_SCALE}|{texto_falado}".encode()).hexdigest()[:16]
    f = cache_dir / f"{h}.pcm"
    if f.exists():
        return f.read_bytes()
    pcm = b"".join(c.audio_int16_bytes for c in voz.synthesize(texto_falado, syn_config=cfg))
    f.write_bytes(pcm)
    return pcm


def srt_tempo(t):
    ms = int(round(t * 1000))
    h, ms = divmod(ms, 3600000)
    m, ms = divmod(ms, 60000)
    s, ms = divmod(ms, 1000)
    return f"{h:02d}:{m:02d}:{s:02d},{ms:03d}"


def quebrar_legenda(texto, largura=60):
    palavras, linhas, atual = texto.split(), [], ""
    for p in palavras:
        if len(atual) + len(p) + 1 > largura and atual:
            linhas.append(atual)
            atual = p
        else:
            atual = f"{atual} {p}".strip()
    if atual:
        linhas.append(atual)
    return linhas


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--voice", default=os.environ.get("PIPER_VOICE"))
    ap.add_argument("--pages", default=None)
    ap.add_argument("--phonemes", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--out", default=str(HERE / "aula.mp4"))
    a = ap.parse_args()

    numeros = carregar_numeros()
    trechos = ler_roteiro(numeros)
    n = validar(trechos)
    print(f"roteiro ok: {n} páginas")
    if a.check:
        return

    paginas = list(range(1, n + 1))
    if a.pages:
        lo, hi = (int(x) for x in a.pages.split("-"))
        paginas = list(range(lo, hi + 1))

    from piper import PiperVoice, SynthesisConfig
    if not a.voice:
        sys.exit("informe --voice ou PIPER_VOICE")
    voz = PiperVoice.load(a.voice)
    cfg = SynthesisConfig(length_scale=LENGTH_SCALE)
    rate = voz.config.sample_rate

    BUILD.mkdir(exist_ok=True)
    cache = BUILD / "cache"
    cache.mkdir(exist_ok=True)
    img = BUILD / "img"
    img.mkdir(exist_ok=True)

    # 1. imagens 1920x1080
    for p in paginas:
        alvo = img / f"p{p:03d}.png"
        if not alvo.exists() or alvo.stat().st_mtime < PDF.stat().st_mtime:
            subprocess.run(["pdftoppm", "-f", str(p), "-l", str(p), "-png", "-singlefile",
                            "-scale-to-x", "1920", "-scale-to-y", "1080",
                            str(PDF), str(alvo.with_suffix(""))], check=True)

    # 2. áudio: uma faixa contínua; durações exatas por página; legendas por frase
    audio = bytearray()
    duracoes = []
    legendas = []
    for p in paginas:
        inicio_pag = len(audio) // 2
        audio += silencio(LEAD_S, rate)
        for k, fr in enumerate(frases(trechos[p - 1]["texto"])):
            fala = falado(fr)
            if a.phonemes:
                fon = " | ".join(" ".join(c.phonemes) for c in voz.synthesize(fala, syn_config=cfg))
                print(f"[{p}] {fala}\n     {fon}")
            pcm = sintetizar(voz, cfg, fala, cache, rate)
            t0 = len(audio) / 2 / rate
            audio += pcm
            t1 = len(audio) / 2 / rate
            legendas.append((t0, t1, fr))
            audio += silencio(SENT_GAP_S, rate)
        audio += silencio(TAIL_S, rate)
        duracoes.append((len(audio) // 2 - inicio_pag) / rate)
        print(f"página {p}: {duracoes[-1]:.1f} s")

    wav = BUILD / "narracao.wav"
    with wave.open(str(wav), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(audio))

    # 3. legendas (frases longas viram várias legendas, proporcional ao tamanho)
    srt = []
    for t0, t1, fr in legendas:
        linhas = quebrar_legenda(fr)
        blocos = [linhas[i:i + 2] for i in range(0, len(linhas), 2)]
        total = sum(len(" ".join(b)) for b in blocos)
        t = t0
        for b in blocos:
            dt = (t1 - t0) * len(" ".join(b)) / total
            srt.append((t, t + dt, "\n".join(b)))
            t += dt
    out = Path(a.out)
    srt_path = out.with_suffix(".srt")
    srt_path.write_text("".join(f"{i}\n{srt_tempo(s)} --> {srt_tempo(e)}\n{txt}\n\n"
                                for i, (s, e, txt) in enumerate(srt, 1)), encoding="utf-8")

    # 4. lista de imagens com durações exatas; vídeo codificado uma vez só
    lista = BUILD / "imagens.txt"
    with open(lista, "w") as f:
        f.write("ffconcat version 1.0\n")
        for p, d in zip(paginas, duracoes):
            f.write(f"file 'img/p{p:03d}.png'\nduration {d:.6f}\n")
        f.write(f"file 'img/p{paginas[-1]:03d}.png'\n")
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error",
                    "-f", "concat", "-safe", "0", "-i", str(lista),
                    "-i", str(wav), "-i", str(srt_path),
                    "-map", "0:v", "-map", "1:a", "-map", "2:s",
                    "-c:v", "libx264", "-tune", "stillimage", "-preset", "medium", "-crf", "20",
                    "-pix_fmt", "yuv420p", "-r", str(FPS),
                    "-c:a", "aac", "-b:a", "128k",
                    "-c:s", "mov_text", "-metadata:s:s:0", "language=por",
                    "-shortest", "-movflags", "+faststart", str(out)], check=True)
    total = sum(duracoes)
    print(f"ok: {out} ({total / 60:.1f} min), legendas em {srt_path}")


if __name__ == "__main__":
    main()
