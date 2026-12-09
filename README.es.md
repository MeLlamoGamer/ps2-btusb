# ps2-btusb

Driver Bluetooth USB para la PlayStation 2 (modulo IOP) con soporte de **DualShock 4**.
Conectas un dongle Bluetooth Realtek RTL8761B a la PS2 y usas controles DS4 de forma inalambrica,
hasta 4 a la vez.

[English](README.md) · [Arquitectura](docs/ARCHITECTURE.md) · [RPC / API del cliente](docs/RPC.md) · [Notas de hardware](docs/HARDWARE.md)

## Caracteristicas

- Carga el firmware de Realtek al dongle por USB (sin necesitar una PC).
- Stack Bluetooth minimo propio en el IOP: HCI, pairing SSP "Just Works", L2CAP y HID.
- Pairing del DualShock 4 (Share + PS) y **reconexion automatica** (boton PS).
- Hasta **4 controles a la vez**, con manejo limpio de conexiones y desconexiones.
- **Las link keys las guarda el propio driver** en la memory card (`mc0:/sys-conf/btkeys.bin`),
  asi la aplicacion no tiene que ocuparse de los datos de pairing.
- Estado de los pads expuesto al EE por SIF RPC **en formato de pad PS2** (mismos bits que libpad).
- Pequena libreria cliente para el EE (`btclient`) y dos ejemplos.

Estado: funcionando en hardware real (probado por el autor con un DualShock 4 y un dongle MERCUSYS
`2c4e:0115`). Los emuladores no pueden pasar un dongle Bluetooth, asi que PCSX2 no sirve para esto.

## Requisitos

- Una PS2 con puerto USB y un dongle Bluetooth USB **Realtek RTL8761B**
  (probado: MERCUSYS Bluetooth Adapter, ID USB `2c4e:0115`). Para otros dongles ver las
  [notas de hardware](docs/HARDWARE.md).
- Toolchain de [ps2dev](https://github.com/ps2dev/ps2dev) (o su imagen de Docker).
- Los archivos de firmware del dongle, de `linux-firmware` (no incluidos, ver
  [`driver/fw/README.md`](driver/fw/README.md)).
- Opcional: modulos de memory card (`rom0:XSIO2MAN` + `rom0:XMCMAN`) cargados antes del driver, para que
  las link keys sobrevivan a los reinicios. Sin ellos el driver funciona, pero el pairing se pierde en cada arranque.

## Compilar

```sh
# 1. poner el firmware en driver/fw/ (ver driver/fw/README.md)
# 2. compilar todo dentro del contenedor de ps2dev
./build.sh                     # IMAGE=mi-imagen ./build.sh para usar otra imagen
./build.sh clean all           # desde cero
```

Salidas:

| Archivo | Que es |
| --- | --- |
| `driver/btusb.irx` | El driver del IOP (con el firmware embebido) |
| `examples/minimal/minimal.elf` | El uso mas simple posible de la API cliente |
| `examples/bttest/bttest.elf` | Herramienta de diagnostico: log del driver y eventos de pads en pantalla |

Tambien podes correr `make` directamente si tenes `PS2SDK` definido (por ejemplo dentro del contenedor).

## Inicio rapido

1. Conecta el dongle a la PS2 y ejecuta `examples/bttest/bttest.elf`.
2. Abre 60 s de modo pairing. Pone un DS4 nuevo en modo pairing (mantene **Share + PS** hasta que la barra
   de luz parpadee dos veces). En pantalla aparece `pad0 CONECTADO`.
3. Reinicia el programa y apreta el **boton PS**: el control ya emparejado reconecta solo
   (`[reconexion]` en el log) usando la key guardada en la memory card.

## Usarlo en tu programa

Copia `client/btclient.c`, `client/btclient.h` e `include/btusb_rpc.h` (ajusta los `#include` relativos
si los dejas en la misma carpeta), carga los modulos en este orden y habla con el driver:

```c
SifLoadModule("rom0:XSIO2MAN", 0, NULL);          /* opcional: memory card para las link keys */
SifLoadModule("rom0:XMCMAN",   0, NULL);
SifExecModuleBuffer(usbd_irx,  size_usbd_irx,  0, NULL, &ret);   /* usbd primero */
SifExecModuleBuffer(btusb_irx, size_btusb_irx, 0, NULL, &ret);

btclient_init(300);          /* conectar con el servidor RPC del driver */
btclient_pair(30);           /* 30 s de pairing (solo hace falta para controles NUEVOS) */

bt_pads_t pads;
while (1) {
    btclient_get_pads(&pads);
    if (pads.pad[0].connected) {
        unsigned short libpad_btns = ~pads.pad[0].buttons;   /* libpad es activo en bajo */
        /* pads.pad[0].lx/ly/rx/ry, .l2/.r2 ... */
    }
}
```

API completa y formato de datos: [docs/RPC.md](docs/RPC.md).

## Limitaciones

- Solo se interpreta el DualShock 4 (reportes `0x01` y `0x11`). Todavia no hay salida de vibracion ni de la barra de luz.
- Un solo modelo de dongle soportado de fabrica (RTL8761B, `2c4e:0115`); otros dongles RTL8761B solo
  necesitan otro ID USB (`-DBT_VID`/`-DBT_PID`).
- El USB de la PS2 es 1.1: sirve para HID, no para audio.
- El estado de Bluetooth vive en el IOP. Todo lo que resetee el IOP (por ejemplo lanzar un juego)
  corta las conexiones; los controles reconectan cuando el driver se vuelve a cargar.
- Link keys: se recuerdan hasta 8 dispositivos.

## Hoja de ruta

- Reportes de salida del DS4 (vibracion, barra de luz como indicador de jugador).
- Soporte de mas controles y dongles.

## Creditos

[ps2sdk](https://github.com/ps2dev/ps2sdk) y la comunidad de ps2dev. La secuencia de carga del firmware de
Realtek sigue el driver `btrtl` del kernel de Linux.

## Advertencia

Este proyecto se hizo en su totalidad con el uso de IA generativa. Sientete libre de re hacer el proyecto a mano si asi lo deseas.

## Licencia

_GNU General Public License v3.0_
