CXX     ?= g++
CC      ?= cc
LIB      = lib
WARN      = -Wall -Wextra
CXXFLAGS  = -O3 -march=native -flto=auto -Wno-stringop-overflow -Dunix -I. -I$(LIB)
CFLAGS    = -O3 -flto=auto -DZ7_ST
LZMA_C    = Alloc CpuArch LzFind LzFindOpt LzmaDec LzmaEnc LzmaLib
LZMA_O    = $(LZMA_C:=.o)
LIB_H     = $(wildcard $(LIB)/*.h $(LIB)/liblzma/*.h)

# NOAVX2=1 builds ./zpq-noavx2 instead of ./zpq: the JIT emits no AVX2 code
# (SSE/scalar fallback), the AVX2 startup check is compiled out, and the
# binary is compiled for a non-AVX2 baseline so it runs on older CPUs.
# Override NOAVX2_MARCH to pick a different baseline (needs SSE4.1 for the
# vector MIX paths, e.g. -march=penryn; x86-64-v2 = SSE4.2, 2008+ CPUs).
NOAVX2       ?= 0
NOAVX2_MARCH ?= -march=x86-64-v2
ifeq ($(NOAVX2),1)
TARGET     = zpq-noavx2
LIBZPAQ_O  = libzpaq-noavx2.o
CXXFLAGS  := $(filter-out -march=native,$(CXXFLAGS)) $(NOAVX2_MARCH) -DNOAVX2
else
TARGET     = zpq
LIBZPAQ_O  = libzpaq.o
endif

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

.PHONY: all clean install uninstall test

all: $(TARGET)

$(TARGET): zpq.cpp hashalgos.h $(LIBZPAQ_O) libsais.o shani.o $(LZMA_O) $(LIB_H)
	$(CXX) $(CXXFLAGS) $(WARN) -o $@ zpq.cpp $(LIBZPAQ_O) libsais.o shani.o $(LZMA_O)

libzpaq.o: $(LIB)/libzpaq.cpp $(LIB)/libzpaq.h $(LIB)/libsais.h hashalgos.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

libzpaq-noavx2.o: $(LIB)/libzpaq.cpp $(LIB)/libzpaq.h $(LIB)/libsais.h hashalgos.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

libsais.o: $(LIB)/libsais.c $(LIB)/libsais.h
	$(CC) $(CFLAGS) -I$(LIB) -c $< -o $@

# zpq-local (branch hash): SHA-NI glue + vendored public-domain Walton files
shani.o: shani.cpp $(LIB)/sha1-x86.c $(LIB)/sha256-x86.c
	$(CXX) $(CXXFLAGS) -c $< -o $@

%.o: $(LIB)/liblzma/%.c $(LIB_H)
	$(CC) $(CFLAGS) -c $< -o $@

# Round trip: compress, decompress, compare with the original
test: $(TARGET)
	@[ "$$(echo test | ./$(TARGET) -c | ./$(TARGET) -d)" = test ] && echo OK || { echo FAILED; exit 1; }

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

clean:
	rm -f zpq zpq-noavx2 libzpaq.o libzpaq-noavx2.o libsais.o shani.o $(LZMA_O)
