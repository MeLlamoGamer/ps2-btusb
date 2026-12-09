# Compila el driver y los ejemplos (hay que correrlo con ps2sdk, ver build.sh)
SUBDIRS = driver examples/bttest examples/minimal

all clean:
	@for d in $(SUBDIRS); do $(MAKE) -C $$d $@ || exit 1; done

.PHONY: all clean
