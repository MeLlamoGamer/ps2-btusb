# Hardware notes

## Dongle

| Dongle | USB ID | Chip | Status |
| --- | --- | --- | --- |
| MERCUSYS Bluetooth Adapter | `2c4e:0115` | Realtek RTL8761B | tested |

The driver matches a single USB ID, set at build time:

```sh
make IOP_CFLAGS='-DBT_VID=0x2c4e -DBT_PID=0x0115'
```

Another dongle with the **same chip** (RTL8761B) should work by changing only the ID. To check what a
dongle really is, plug it into a Linux machine and look at `dmesg`:

```
Bluetooth: hci0: RTL: examining hci_ver=0a hci_rev=000b lmp_ver=0a lmp_subver=8761
Bluetooth: hci0: RTL: loading rtl_bt/rtl8761bu_fw.bin
```

`lmp_subver=8761` and `rtl8761bu_fw.bin` mean it is an RTL8761B. Other Realtek chips use different firmware
files and sometimes a different firmware format, so they would need changes in the firmware loader.

## Firmware

The chip has no firmware of its own at power-up. The driver downloads it every time:

1. `0xFC6D` (vendor) reads the ROM version (`1` on the tested dongle).
2. The patch whose `chip_id == rom_version + 1` is picked from `rtl8761bu_fw.bin` (format signature
   `Realtech`), its firmware version is appended, then the config file is appended.
3. The image is sent with `0xFC20` in 252-byte fragments; the last one is flagged.
4. After about a second the chip runs the new firmware and accepts an HCI Reset.

Get the files as described in [`driver/fw/README.md`](../driver/fw/README.md).

## Controller

- DualShock 4 (class of device `0x002508`). Pairing mode: hold **Share + PS** until the light bar
  double-blinks. Reconnection: press **PS**.
- The DS4 starts in a reduced HID report (`0x01`). The driver requests feature report `0x02` once the HID
  channels are open, which makes it switch to the full report (`0x11`).

## USB

The PS2 USB host is USB 1.1 (OHCI). That is plenty for HID. Bluetooth audio over this link is not realistic.
