# btusb.irx - driver Bluetooth USB para PS2 (ps2sdk, modulo IOP)
#
# Opciones utiles (se pasan con IOP_CFLAGS):
#   -DBT_VID=0x2c4e -DBT_PID=0x0115      dongle a soportar
#   -DKEY_DIR=\"mc0:/SYS-CONF\"           carpeta de las link keys en la memory card
# Ejemplo: make IOP_CFLAGS='-DKEY_DIR=\"mc0:/SYS-CONF\"'

IOP_BIN = btusb.irx
IOP_OBJS = btusb.o imports.o rtl8761bu_fw.o rtl8761bu_config.o

IOP_CFLAGS += -Wall

all: $(IOP_BIN)

clean:
	rm -f $(IOP_BIN) $(IOP_OBJS) rtl8761bu_fw.c rtl8761bu_config.c

# El firmware se convierte a un array C y queda embebido en el IRX
rtl8761bu_fw.c: fw/rtl8761bu_fw.bin
	$(PS2SDK)/bin/bin2c $< $@ rtl8761bu_fw

rtl8761bu_config.c: fw/rtl8761bu_config.bin
	$(PS2SDK)/bin/bin2c $< $@ rtl8761bu_config

# Si falta el firmware, avisar claro en vez de un error de make
fw/rtl8761bu_fw.bin fw/rtl8761bu_config.bin:
	@echo "Falta $@ - ver driver/fw/README.md"; exit 1

include $(PS2SDK)/Defs.make
include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
