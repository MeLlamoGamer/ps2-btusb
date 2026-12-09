# Dongle firmware (not included)

The RTL8761B boots up without firmware: `btusb.irx` loads it trough USB on every boot.
This two firmware files **aren't on this repo** and need to be put here before compiling:

```
driver/fw/rtl8761bu_fw.bin
driver/fw/rtl8761bu_config.bin
```

Where to get them:

- `linux-firmware` Repo, `rtl_bt/` folder:
  https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/rtl_bt
- On Linux they're already installed in `/lib/firmware/rtl_bt/` (must be uncompressed with `zstd -d`).

Fast check: `xxd rtl8761bu_fw.bin | head -1` has to start with
`5265 616c 7465 6368` ("Realtech").

