# Firmware del dongle (no incluido)

El RTL8761B arranca sin firmware: `btusb.irx` lo carga por USB en cada arranque.
Estos dos archivos **no estan en el repo** (son de Realtek, revisa su licencia en
linux-firmware) y hay que ponerlos aca antes de compilar:

```
driver/fw/rtl8761bu_fw.bin
driver/fw/rtl8761bu_config.bin
```

Donde conseguirlos:

- Repositorio `linux-firmware`, carpeta `rtl_bt/`:
  https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/rtl_bt
- En Linux ya estan instalados en `/lib/firmware/rtl_bt/` (si terminan en `.zst`,
  descomprimirlos con `zstd -d`).

Comprobacion rapida: `xxd rtl8761bu_fw.bin | head -1` tiene que empezar con
`5265 616c 7465 6368` ("Realtech").

Los archivos `.bin` estan en el `.gitignore` a proposito.
