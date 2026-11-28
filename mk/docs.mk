# Relatório (report/, template SBC) e slides (slides/, Beamer Metropolis).
#
#   make docs       regenera report/numeros.tex e as figuras a partir da
#                   campanha CAMPAIGN e compila os dois PDFs
#   make docs-clean apaga os auxiliares do LaTeX
#
# Os números dos dois documentos vêm só de report/numeros.tex
# (analysis/texnums.py); nada é digitado à mão.

CAMPAIGN ?= results/campaign-20261121-160231
PY       ?= .venv/bin/python
DOC_FIGS := cpb-seal cpb-seal-fast fixed-cost compilers

.PHONY: docs docs-clean report/numeros.tex
docs: report/numeros.tex
	$(PY) analysis/report.py $(CAMPAIGN) >/dev/null
	cp $(foreach f,$(DOC_FIGS),$(CAMPAIGN)/report/$(f).pdf $(CAMPAIGN)/report/slide-$(f).pdf) report/fig/
	cd report && latexmk -pdf -interaction=nonstopmode relatorio.tex
	cd slides && latexmk -pdf -interaction=nonstopmode apresentacao.tex

report/numeros.tex:
	$(PY) analysis/texnums.py $(CAMPAIGN) > $@

docs-clean:
	cd report && latexmk -c relatorio.tex
	cd slides && latexmk -c apresentacao.tex
