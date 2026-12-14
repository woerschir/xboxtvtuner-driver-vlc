# Cross-compilazione con mingw-w64 (Linux) oppure MSYS2/mingw su Windows.
WINCC   ?= x86_64-w64-mingw32-gcc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror
LDFLAGS ?= -static
LIBS     = -lwinusb -lsetupapi -lwinmm

ROOT  = ../..
CORE  = dib0700.c dib0700_fw.c chipid.c mn88472.c tda18250.c frontend.c ts_stats.c ts_sdt.c sha256.c
SRCS  = main.c hal_winusb.c $(addprefix $(ROOT)/core/,$(CORE))
OUT   = bin/xbtprobe.exe
PKG   = bin/xbtprobe-fase2

all: $(OUT)

$(OUT): $(SRCS) hal_winusb.h $(wildcard $(ROOT)/core/*.h)
	@mkdir -p bin
	$(WINCC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS) $(LIBS)

package: $(OUT)
	rm -rf $(PKG) $(PKG).zip
	mkdir -p $(PKG)
	cp $(OUT) $(wildcard README.md) $(ROOT)/firmware/dvb-usb-dib0700-1.20.fw $(ROOT)/firmware/LICENSE.dib0700 $(PKG)/
	cd bin && zip -q -r xbtprobe-fase2.zip xbtprobe-fase2 && rm -rf xbtprobe-fase2

clean:
	rm -rf bin

.PHONY: all package clean
