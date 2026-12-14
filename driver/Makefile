# Driver kernel BDA (x64) con mingw-w64. Produce bin/xboxtuner.sys (NON firmato).
# La firma di test si fa su Windows (sign-test.ps1, WDK: Inf2Cat + signtool).
CC      = x86_64-w64-mingw32-gcc
DLLTOOL = x86_64-w64-mingw32-dlltool
DDK     = /usr/x86_64-w64-mingw32/include/ddk

CFLAGS  = -std=gnu99 -O2 -Wall -Wextra -Werror -Wno-missing-braces -Wno-unused-parameter \
          -Wno-missing-field-initializers -Wno-cast-function-type -Wno-multichar \
          -I$(DDK) -D_KERNEL_MODE -DNTDDI_VERSION=0x0A000000 -D_WIN32_WINNT=0x0A00 \
          -fno-stack-protector -mno-stack-arg-probe -ffreestanding -fno-builtin \
          -mno-red-zone -Wframe-larger-than=2048
LDFLAGS = -nostdlib -shared -Wl,--subsystem,native -Wl,--entry,DriverEntry \
          -Wl,--image-base,0x140000000 -Wl,--dynamicbase -Wl,--nxcompat \
          -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 \
          -Wl,--enable-reloc-section -Wl,--gc-sections -Wl,--exclude-all-symbols \
          -Wl,--major-subsystem-version,10 -Wl,--minor-subsystem-version,0 \
          -Wl,--major-os-version,10 -Wl,--minor-os-version,0
LIBS    = -L build -lks -lbdasup -lusbd -lntoskrnl -lhal

CORE = ../core/dib0700.c ../core/dib0700_fw.c ../core/chipid.c ../core/mn88472.c \
       ../core/tda18250.c ../core/frontend.c ../core/sha256.c
SRCS = guids.c klog.c kfw.c kusb.c device.c tuner_filter.c capture_filter.c $(CORE)
OBJS = $(patsubst %.c,build/%.o,$(notdir $(SRCS)))

vpath %.c . ../core

all: bin/xboxtuner.sys

build/libbdasup.a: bdasup.def
	@mkdir -p build
	$(DLLTOOL) -d $< -l $@

build/%.o: %.c xbt_drv.h kshdrs.h
	@mkdir -p build
	@echo "  CC $<"
	@$(CC) $(CFLAGS) -c -o $@ $<

bin/xboxtuner.sys: $(OBJS) build/libbdasup.a
	@mkdir -p bin
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBS)
	python3 pe_checksum.py $@
	@x86_64-w64-mingw32-objdump -p $@ | grep -E "DLL Name|Subsystem|DllCharacteristics" || true

clean:
	rm -rf build bin

.PHONY: all clean package

PKG = bin/xboxtuner-driver-$(shell sed -n 's/.*XBT_DRV_VERSION "\(.*\)"/\1/p' xbt_drv.h)
package: bin/xboxtuner.sys
	rm -rf $(PKG) $(PKG).zip
	mkdir -p $(PKG)
	cp bin/xboxtuner.sys xboxtuner.inf $(wildcard sign-test.ps1 README.md) $(PKG)/
	cp ../firmware/dvb-usb-dib0700-1.20.fw ../firmware/LICENSE.dib0700 $(PKG)/
	cp ../LICENSE $(PKG)/LICENSE.txt 2>/dev/null || true
	cd bin && zip -q -r $(notdir $(PKG)).zip $(notdir $(PKG)) && rm -rf $(notdir $(PKG))
	@ls -l $(PKG).zip
