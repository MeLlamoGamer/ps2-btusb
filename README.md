# ps2-btusb

Bluetooth USB driver for the PlayStation 2 (IOP module) with **DualShock 4** support.
Plug a cheap Realtek RTL8761B Bluetooth dongle into the PS2 and use DS4 controllers
wirelessly, up to 4 at once.

[Español](README.es.md) · [Architecture](docs/ARCHITECTURE.md) · [RPC / client API](docs/RPC.md) · [Hardware notes](docs/HARDWARE.md)

## Features

- Loads the Realtek firmware into the dongle over USB (no host PC needed).
- Own minimal Bluetooth stack on the IOP: HCI, SSP "Just Works" pairing, L2CAP, HID.
- DualShock 4 pairing (Share + PS) and **automatic reconnection** (PS button).
- Up to **4 controllers at the same time**, with clean connect/disconnect handling.
- **Link keys stored by the driver** on the memory card (`mc0:/sys-conf/btkeys.bin`), so
  the application does not have to deal with pairing data.
- Pad state exposed to the EE over SIF RPC **in PS2 pad format** (same bit layout as libpad).
- Small EE client library (`btclient`) and two examples.

Status: working on real hardware (tested by the author with a DualShock 4 and a MERCUSYS
`2c4e:0115` dongle). Emulators cannot pass a Bluetooth dongle through, so PCSX2 is not useful here.

## Requirements

- A PS2 with a USB port and a **Realtek RTL8761B** USB Bluetooth dongle
  (tested: MERCUSYS Bluetooth Adapter, USB ID `2c4e:0115`). See [hardware notes](docs/HARDWARE.md)
  for other dongles.
- [ps2dev](https://github.com/ps2dev/ps2dev) toolchain (or its Docker image).
- The dongle firmware files from `linux-firmware` (not included, see
  [`driver/fw/README.md`](driver/fw/README.md)).
- Optional: memory card modules (`rom0:XSIO2MAN` + `rom0:XMCMAN`) loaded before the driver, so link keys
  survive reboots. Without them the driver still works, but pairing is lost on every boot.

## Building

```sh
# 1. put the firmware in driver/fw/ (see driver/fw/README.md)
# 2. build everything inside the ps2dev container
./build.sh                     # IMAGE=my-ps2dev-image ./build.sh to use another image
./build.sh clean all           # from scratch
```

Outputs:

| File | What it is |
| --- | --- |
| `driver/btusb.irx` | The IOP driver (firmware embedded) |
| `examples/minimal/minimal.elf` | Smallest possible use of the client API |
| `examples/bttest/bttest.elf` | Diagnostic tool: driver log + pad events on screen |

You can also run `make` yourself if `PS2SDK` is set (for example inside the container).

## Quick start

1. Plug the dongle into the PS2 and run `examples/bttest/bttest.elf`.
2. It opens 60 s of pairing mode. Put a new DS4 in pairing mode (hold **Share + PS** until the
   light bar double-blinks). The screen shows `pad0 CONECTADO`.
3. Reboot the program and press the **PS button**: the paired controller reconnects by itself
   (`[reconexion]` in the log) using the key saved on the memory card.

## Using it in your own program

Copy `client/btclient.c`, `client/btclient.h` and `include/btusb_rpc.h` (adjust the relative
`#include` paths if you flatten them), load the modules in this order, then talk to the driver:

```c
SifLoadModule("rom0:XSIO2MAN", 0, NULL);          /* optional: memory card for the link keys */
SifLoadModule("rom0:XMCMAN",   0, NULL);
SifExecModuleBuffer(usbd_irx,  size_usbd_irx,  0, NULL, &ret);   /* usbd first */
SifExecModuleBuffer(btusb_irx, size_btusb_irx, 0, NULL, &ret);

btclient_init(300);          /* bind to the driver's RPC server */
btclient_pair(30);           /* 30 s of pairing mode (only needed for NEW controllers) */

bt_pads_t pads;
while (1) {
    btclient_get_pads(&pads);
    if (pads.pad[0].connected) {
        unsigned short libpad_btns = ~pads.pad[0].buttons;   /* libpad is active-low */
        /* pads.pad[0].lx/ly/rx/ry, .l2/.r2 ... */
    }
}
```

Full API and data format: [docs/RPC.md](docs/RPC.md).

## Limitations

- Only DualShock 4 is parsed (reports `0x01` and `0x11`). No rumble / light bar output yet.
- One dongle model is supported out of the box (RTL8761B, `2c4e:0115`); other RTL8761B dongles only
  need a different USB ID (`-DBT_VID`/`-DBT_PID`).
- The PS2 USB port is USB 1.1: fine for HID, not for audio.
- The Bluetooth state lives in the IOP. Anything that resets the IOP (for example launching a game)
  drops the connections; the controllers reconnect after the driver is loaded again.
- Link keys: up to 8 devices are remembered.

## Roadmap

- Output reports for the DS4 (rumble, light bar as player indicator).
- Support for more controllers / dongles.

## Credits

[ps2sdk](https://github.com/ps2dev/ps2sdk) and the ps2dev community. The Realtek firmware loading
sequence follows the Linux kernel `btrtl` driver.

## Warning

This project was fully written with the use of generative AI. Feel free to fork it and re-do it by hand if you want.

## License

_GNU General Public License v3.0_
