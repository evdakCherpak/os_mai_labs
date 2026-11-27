CC ?= cc
LATEXMK ?= latexmk
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Isrc
LDLIBS += -pthread

vpath %.c src
vpath %.h src

all: master slave

master: master.o common.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

slave: slave.o common.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

master.o slave.o common.o: common.h

test: all
	python3 tests/test_mapping.py

report:
	cd report && $(LATEXMK) -pdf -auxdir=latex_build -interaction=nonstopmode -halt-on-error report.tex

clean:
	rm -f master slave *.o

.PHONY: all test report clean
