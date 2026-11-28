# Videoaula do SNOW-V-GCM.
#   make setup    cria .venv com piper-tts e num2words e baixa a voz pt_BR (~60 MB)
#   make          compila aula.pdf e monta aula.mp4 + aula.srt
#   make piloto   só as páginas 4-5, em build/piloto.mp4
#   make check    confere roteiro.txt contra as páginas do PDF
VENV  ?= .venv
PY    := $(VENV)/bin/python
VOICE ?= voices/pt_BR-faber-medium.onnx

all: aula.mp4

setup:
	python3 -m venv $(VENV)
	$(VENV)/bin/pip install -q piper-tts num2words
	mkdir -p voices
	test -f $(VOICE) || $(PY) -m piper.download_voices --data-dir voices pt_BR-faber-medium

aula.pdf: aula.tex ../report/numeros.tex
	latexmk -pdf -interaction=nonstopmode -halt-on-error aula.tex

aula.mp4: aula.pdf roteiro.txt build.py
	$(PY) build.py --voice $(VOICE)

piloto: aula.pdf
	$(PY) build.py --voice $(VOICE) --pages 4-5 --out build/piloto.mp4

check: aula.pdf
	$(PY) build.py --check

clean:
	latexmk -C aula.tex
	rm -rf build

.PHONY: all setup piloto check clean
