CC ?= cc
LATEXMK ?= latexmk
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Isrc/include
UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)
SHARED_FLAGS = -dynamiclib -Wl,-install_name,@rpath/$(notdir $@)
PROGRAM_RPATH = -Wl,-rpath,@loader_path/lib
else
SHARED_FLAGS = -shared -Wl,-soname,$(notdir $@)
PROGRAM_RPATH = -Wl,-rpath,'$$ORIGIN/lib'
MATH_LIBS = -lm
DL_LIBS = -ldl
endif

all: lib/libimplementation1.so lib/libimplementation2.so linking runtime

lib/libimplementation1.so: src/impls/impl1.c src/include/contracts.h src/include/types.h | lib
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC $(SHARED_FLAGS) $(LDFLAGS) -o $@ $< $(MATH_LIBS)

lib/libimplementation2.so: src/impls/impl2.c src/include/contracts.h src/include/types.h | lib
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC $(SHARED_FLAGS) $(LDFLAGS) -o $@ $< $(MATH_LIBS)

linking: linking.o commands.o lib/libimplementation1.so
	$(CC) $(LDFLAGS) -o $@ linking.o commands.o -Llib -limplementation1 $(PROGRAM_RPATH) $(MATH_LIBS)

runtime: runtime.o commands.o
	$(CC) $(LDFLAGS) -o $@ $^ $(DL_LIBS) $(MATH_LIBS)

lib:
	mkdir -p $@

test: all
	python3 tests/test_libraries.py
