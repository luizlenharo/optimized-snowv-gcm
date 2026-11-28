# Relatório (report/, template SBC).
#
#   make docs       regenera report/numeros.tex e as figuras a partir da
#                   campanha CAMPAIGN e compila o PDF
#   make docs-clean apaga os auxiliares do LaTeX
#
# Os números do relatório vêm só de report/numeros.tex
# (analysis/texnums.py); nada é digitado à mão.

CAMPAIGN ?= results/campaign-20261121-160231
PY       ?= .venv/bin/python
DOC_FIGS := cpb-seal cpb-seal-fast fixed-cost compilers

.PHONY: docs docs-clean report/numeros.tex
docs: report/numeros.tex
	$(PY) analysis/report.py $(CAMPAIGN) >/dev/null
	cp $(foreach f,$(DOC_FIGS),$(CAMPAIGN)/report/$(f).pdf) report/fig/
	cd report && latexmk -pdf -interaction=nonstopmode relatorio.tex

report/numeros.tex:
	$(PY) analysis/texnums.py $(CAMPAIGN) > $@

docs-clean:
	cd report && latexmk -c relatorio.tex
