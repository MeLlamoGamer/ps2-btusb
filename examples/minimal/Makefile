EE_BIN = minimal.elf
EE_OBJS = main.o btclient.o usbd_irx.o btusb_irx.o
EE_LIBS = -ldebug -lpatches -lc -lkernel

# btclient.c vive en client/
vpath %.c ../../client

all: $(EE_BIN)

clean:
	rm -f $(EE_BIN) $(EE_OBJS) usbd_irx.c btusb_irx.c

usbd_irx.c: $(PS2SDK)/iop/irx/usbd.irx
	$(PS2SDK)/bin/bin2c $< $@ usbd_irx

btusb_irx.c: ../../driver/btusb.irx
	$(PS2SDK)/bin/bin2c $< $@ btusb_irx

include $(PS2SDK)/Defs.make
include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
