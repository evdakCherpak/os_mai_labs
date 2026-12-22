CFLAGS ?= -std=c17 -pedantic-errors -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Iinclude $(shell pkg-config --cflags libzmq)
ifeq ($(shell uname -s),Darwin)
CPPFLAGS += -D_DARWIN_C_SOURCE
endif
LDLIBS += $(shell pkg-config --libs libzmq)
TEX_BIN := $(firstword $(wildcard /Library/TeX/texbin /usr/local/texlive/*/bin/universal-darwin))
ifneq ($(TEX_BIN),)
export PATH := $(TEX_BIN):$(PATH)
endif
LATEXMK ?= latexmk

all: controller

compile_flags.txt: FORCE
	printf '%s\n' -xc $(CPPFLAGS) $(CFLAGS) > $@

controller: src/controller.c src/queue.c src/worker.c include/queue.h | compile_flags.txt
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@

test: controller
	python3 test/integration.py

report:
	cd report && $(LATEXMK) -outdir=latex_build -pdf -interaction=nonstopmode -halt-on-error report.tex
	cp report/latex_build/report.pdf report/report.pdf

FORCE:

clean:
	$(RM) controller compile_flags.txt

.PHONY: all test report clean FORCE
