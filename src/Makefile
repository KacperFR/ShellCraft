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
UI_MOD_ELF := shellcraft_ui.elf

CFLAGS := -Wall -Wextra -Werror -Os -I.
CXXFLAGS := -Wall -Wextra -Os -std=c++17 -fPIC -fno-exceptions -fno-rtti -I. -Ithird_party/detour/include
SRCS := main.c \
        ps5/log.c ps5/tile.c ps5/shell_overlay.c ps5/shell_accent.c ps5/pt_inject.c \
        core/font_check.c \
        config/config.c config/web.c
UI_MOD_SRCS := ui_mod/ui_mod.cpp \
               third_party/detour/source/detour.cpp \
               third_party/detour/source/hde64.cpp \
               third_party/detour/source/hotpatch.cpp \
               third_party/detour/source/trampoline_arena.cpp \
               third_party/detour/source/x64_relocator.cpp
LIBS := -lSceIpmi -lSceAppInstUtil -lSceRegMgr

GEN_HDRS := gen_ui_blob.h gen_icon_blob.h gen_ui_mod_blob.h

all: $(ELF)

$(UI_MOD_ELF): $(UI_MOD_SRCS)
	$(CXX) $(CXXFLAGS) -pie -o "$@" $(UI_MOD_SRCS)

gen_ui_mod_blob.h: $(UI_MOD_ELF)
	{ echo '/* Auto-generated from shellcraft_ui.elf */'; \
	  echo 'static const uint8_t SC_UI_MOD_ELF[] = {'; \
	  od -An -tx1 -v $(UI_MOD_ELF) | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@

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
	rm -f $(ELF) $(UI_MOD_ELF) $(GEN_HDRS) *.o

.PHONY: all clean
