CXX     ?= g++
CC      ?= cc
LIB      = lib
WARN      = -Wall -Wextra
CXXFLAGS  = -O3 -march=native -flto=auto -Wno-stringop-overflow -Dunix -pthread -I$(LIB)
CFLAGS    = -O3 -flto=auto -DZ7_ST
LZMA_C    = Alloc CpuArch LzFind LzFindOpt LzmaDec LzmaEnc LzmaLib
LZMA_O    = $(LZMA_C:=.o)
LIB_H     = $(wildcard $(LIB)/*.h $(LIB)/liblzma/*.h)

# NOAVX2=1 implies also -march=x86-64-v2 baseline for easier cross-compiling
NOAVX2       ?= 0
NOAVX2_MARCH ?= -march=x86-64-v2
ifeq ($(NOAVX2),1)
TARGET     = zpq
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

$(TARGET): zpq.cpp $(LIBZPAQ_O) libsais.o $(LZMA_O) $(LIB_H)
	$(CXX) $(CXXFLAGS) $(WARN) -o $@ zpq.cpp $(LIBZPAQ_O) libsais.o $(LZMA_O)

libzpaq.o: $(LIB)/libzpaq.cpp $(LIB)/libzpaq.h $(LIB)/libsais.h lxf.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

libzpaq-noavx2.o: $(LIB)/libzpaq.cpp $(LIB)/libzpaq.h $(LIB)/libsais.h lxf.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

libsais.o: $(LIB)/libsais.c $(LIB)/libsais.h
	$(CC) $(CFLAGS) -I$(LIB) -c $< -o $@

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
	rm -f zpq zpq-noavx2 libzpaq.o libzpaq-noavx2.o libsais.o $(LZMA_O)
