# Test unitari del nucleo portabile (eseguibili su Linux con gcc).
CC = gcc
CORE_FE = core/dib0700.c core/mn88472.c core/tda18250.c core/frontend.c core/ts_stats.c core/ts_sdt.c core/sha256.c
# Facoltativo: percorso di dvb-demod-mn88472-02.fw per verificarne l'hash
MN88472_FW ?=

test:
	@mkdir -p build
	$(CC) -std=c99 -Wall -Wextra -Werror -o build/test_core tests/test_core.c core/dib0700.c core/dib0700_fw.c core/chipid.c
	./build/test_core firmware/dvb-usb-dib0700-1.20.fw
	$(CC) -std=c99 -Wall -Wextra -Werror -o build/test_frontend tests/test_frontend.c $(CORE_FE)
	./build/test_frontend $(MN88472_FW)

xbtprobe:
	$(MAKE) -C tools/xbtprobe package

driver:
	$(MAKE) -C driver package

vlc:
	$(MAKE) -C vlc package

clean:
	rm -rf build
	$(MAKE) -C tools/xbtprobe clean
	$(MAKE) -C driver clean
	$(MAKE) -C vlc clean

.PHONY: test xbtprobe driver clean vlc
