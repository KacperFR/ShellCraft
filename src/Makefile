# ShellCraft PS5 Payload Makefile (ps5-payload-sdk, FW 14.00-14.42)
ifeq ($(PS5_PAYLOAD_SDK),)
    ifneq ($(MAKECMDGOALS),clean)
        $(error PS5_PAYLOAD_SDK is undefined)
    endif
else
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

SC_VERSION := $(shell sed -n 's/^\#define SC_VERSION[ \t]*"\(.*\)"/\1/p' config/config.h)
ELF := ShellCraft_v$(SC_VERSION).elf

CFLAGS := -Wall -Wextra -Werror -Os -I.
SRCS := main.c \
        ps5/log.c ps5/tile.c ps5/shell_overlay.c ps5/shell_accent.c \
        core/font_check.c \
        config/config.c config/web.c
LIBS := -lSceIpmi -lSceAppInstUtil -lSceRegMgr

GEN_HDRS := gen_ui_blob.h gen_icon_blob.h

all: $(ELF)

gen_ui_blob.h: ../ui/index.html
	{ echo '/* Auto-generated from ui/index.html */'; \
	  echo 'static const uint8_t SC_UI_HTML[] = {'; \
	  od -An -tx1 -v ../ui/index.html | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@

gen_icon_blob.h: ../ui/icon.png
	{ echo '/* Auto-generated from ui/icon.png */'; \
	  echo 'static const uint8_t SC_ICON_PNG[] = {'; \
	  od -An -tx1 -v ../ui/icon.png | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@

$(ELF): $(GEN_HDRS) $(SRCS)
	$(CC) $(CFLAGS) -o "$@" $(SRCS) $(LIBS)

clean:
	rm -f $(ELF) $(GEN_HDRS) *.o

.PHONY: all clean
