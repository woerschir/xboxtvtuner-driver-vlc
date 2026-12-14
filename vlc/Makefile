# Plugin di accesso per VLC 3.0.x (Windows x64), cross-compilato con mingw-w64.
# VLC 3.0 per Windows usa msvcrt, come il mingw-w64 predefinito.
WINCC   ?= x86_64-w64-mingw32-gcc
DLLTOOL ?= x86_64-w64-mingw32-dlltool
ROOT     = ..
B        = build
CFLAGS   = -std=gnu99 -O2 -Wall -Wextra -Werror -D_WIN32_WINNT=0x0601 -Isdk/include
LDFLAGS  = -shared -static-libgcc -Wl,--exclude-all-symbols -Wl,--dynamicbase -Wl,--nxcompat
LIBS     = $(B)/libvlccore.a -lwinusb -lsetupapi -lws2_32
CORE     = dib0700.c dib0700_fw.c chipid.c mn88472.c tda18250.c frontend.c sha256.c
SRCS     = xbt_access.c $(ROOT)/tools/xbtprobe/hal_winusb.c $(addprefix $(ROOT)/core/,$(CORE))
VER      = $(shell sed -n 's/.*XBT_VLC_VERSION "\(.*\)"/\1/p' xbt_access.c)
OUT      = bin/libxboxtuner_plugin.dll
HELPER   = setup/xbt-setup.exe
SETUP    = bin/xboxtuner-vlc-setup-$(VER).exe
HCFLAGS  = -std=gnu99 -O2 -Wall -Wextra -Werror -municode -mwindows -D_WIN32_WINNT=0x0A00 \
           -static -Wl,--dynamicbase -Wl,--nxcompat
HLIBS    = -lsetupapi -lnewdev -lcfgmgr32 -lcrypt32 -lwintrust -lole32 -lshell32

all: $(OUT)

sdk/include/vlc_common.h:
	./fetch-sdk.sh

$(B)/libvlccore.a: libvlccore.def
	@mkdir -p $(B)
	$(DLLTOOL) -d $< -l $@

$(OUT): sdk/include/vlc_common.h $(B)/libvlccore.a $(SRCS) $(wildcard $(ROOT)/core/*.h)
	@mkdir -p bin
	$(WINCC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS) $(LIBS)

# Helper dell'installer: driver WinUSB, controllo firmware, VLC aperto.
$(HELPER): setup/xbt-setup.c $(ROOT)/core/sha256.c $(ROOT)/core/sha256.h
	$(WINCC) $(HCFLAGS) -o $@ setup/xbt-setup.c $(ROOT)/core/sha256.c $(HLIBS)

# Setup.exe unico (NSIS 3: apt install nsis).
setup: $(OUT) $(HELPER) setup/installer.nsi setup/GPL-2.0.txt $(wildcard setup/README.txt setup/LEGGIMI.txt)
	cd setup && makensis -V2 -DVERSION=$(VER) -DOUTFILE=../$(SETUP) installer.nsi
	@ls -l $(SETUP)

package: setup

clean:
	rm -rf $(B) bin $(HELPER)

.PHONY: all setup package clean
