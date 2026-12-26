# Precisa do PS2SDK (https://github.com/ps2dev/ps2dev): PS2DEV=/caminho/ps2dev make
export PS2SDK ?= $(PS2DEV)/ps2sdk
export PATH := $(PATH):$(PS2DEV)/bin:$(PS2DEV)/ee/bin:$(PS2DEV)/iop/bin:$(PS2SDK)/bin
EE_BIN = jogo-grande.elf
EE_OBJS = jogo.o
EE_LIBS = -lpad -lmc -laudsrv -lpatches -lm
MODULOS = SIO2MAN=freesio2 PADMAN=freepad MCMAN=mcman MCSERV=mcserv LIBSD=libsd AUDSRV=audsrv

all: jogo.elf modulos

jogo.elf: $(EE_BIN)
	$(EE_STRIP) --strip-all $< -o $@

modulos:
	for m in $(MODULOS); do cp $(PS2SDK)/iop/irx/$${m#*=}.irx $${m%%=*}.IRX; done
	cp $(PS2SDK)/LICENSE LICENCA-PS2SDK.txt

clean:
	rm -f $(EE_OBJS) $(EE_BIN)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
