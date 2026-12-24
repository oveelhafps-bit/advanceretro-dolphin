# Pede o PSPSDK livre (github.com/pspdev/pspdev). Gera EBOOT.PBP; o disco (.iso) é montado pelo monta.sh
TARGET = teste
OBJS = teste.o
CFLAGS = -O2 -G0 -Wall -std=gnu11
LIBS = -lpspgu -lpspaudio -lpspctrl -lpspdisplay -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Teste do PSP
PSP_EBOOT_SFO = PARAM.SFO
SFOFLAGS = -d MEMSIZE=1 -s APP_VER=01.00 -s DISC_ID=ARTE00001 -s DISC_VERSION=1.00
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
