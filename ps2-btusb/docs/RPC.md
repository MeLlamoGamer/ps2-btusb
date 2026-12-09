# RPC and client API

`btusb.irx` runs a SIF RPC server (id `BTUSB_RPC_ID`, see [`include/btusb_rpc.h`](../include/btusb_rpc.h)).
The EE side talks to it through the small client library in [`client/`](../client), or directly with
`SifBindRpc` / `SifCallRpc` if you prefer.

## Module load order

1. *(optional)* memory card support so the driver can persist link keys: `rom0:XSIO2MAN`, `rom0:XMCMAN`
   (or any module set that exposes `mc0:` through `ioman`/`iomanX`).
2. `usbd.irx` (from ps2sdk).
3. `btusb.irx`.

The driver loads the dongle firmware by itself a few hundred milliseconds after it detects the dongle,
so `btclient_init()` can be called right after loading the module.

## Client API (`client/btclient.h`)

| Function | Description |
| --- | --- |
| `int btclient_init(int tries)` | Bind to the driver. Retries up to `tries` times. `0` = ok. |
| `int btclient_get_pads(bt_pads_t *out)` | Copy the current state of all pads. `0` = ok. |
| `int btclient_pair(unsigned int seconds)` | Enable pairing mode for N seconds (`0` cancels it). |
| `int btclient_forget(void)` | Forget all stored link keys. |
| `int btclient_read_log(char *dst, int max)` | Read new driver log text (`dst` ≥ 512 bytes). Returns the byte count. |

Pairing mode is only needed for **new** controllers. A controller that is already paired reconnects
by itself when you press its PS button, as long as the driver is loaded and its key is stored.

## Data format

```c
typedef struct {
    unsigned char  connected;   /* 1 = pad ready */
    unsigned char  special;     /* BTPAD_SP_PS, BTPAD_SP_TOUCH */
    unsigned short buttons;     /* BTPAD_* bits, 1 = PRESSED */
    unsigned char  rx, ry, lx, ly;   /* 0..255, 0x80 = centre, 0 = up/left */
    unsigned char  l2, r2;      /* analog triggers 0..255 */
    unsigned char  addr[6];     /* BD_ADDR */
} bt_pad_t;

typedef struct {
    unsigned int  seq;          /* increases on every change */
    unsigned char pairing;      /* 1 = pairing mode active */
    unsigned char nkeys;        /* stored link keys */
    unsigned char reserved[2];
    bt_pad_t      pad[BTUSB_MAX_PADS];   /* 4 slots */
} bt_pads_t;
```

- `pad[i]` is a **slot**. A controller keeps the same slot across reconnections when it is free, so
  player order is stable.
- `seq` changes whenever any pad changes (connect, disconnect, buttons, sticks). Poll it cheaply and
  only react when it differs from the last value you saw.
- Button bits use the same positions as libpad (`PAD_CROSS` = `0x4000`, ...) but **1 means pressed**.
  For libpad's active-low convention use `~buttons`.

### DualShock 4 mapping

| DS4 | PS2 / field |
| --- | --- |
| D-pad | `BTPAD_UP/DOWN/LEFT/RIGHT` (diagonals set two bits) |
| Cross, Circle, Square, Triangle | `BTPAD_CROSS/CIRCLE/SQUARE/TRIANGLE` |
| L1, R1, L2, R2 | `BTPAD_L1/R1/L2/R2` (and analog `l2`, `r2`) |
| L3, R3 | `BTPAD_L3/R3` |
| Share | `BTPAD_SELECT` |
| Options | `BTPAD_START` |
| PS button | `special & BTPAD_SP_PS` |
| Touchpad click | `special & BTPAD_SP_TOUCH` |
| Left / right stick | `lx, ly` / `rx, ry` |

## Raw RPC calls

For use without `btclient`:

| `fno` | Name | Send | Receive |
| --- | --- | --- | --- |
| 0 | `BTUSB_RPC_LOG` | `u32 offset, u32 epoch` (8 bytes) | 4×`u32` (`total`, `n`, `epoch`, `start`) + up to 496 bytes of text |
| 1 | `BTUSB_RPC_GET_PADS` | 4 bytes (ignored) | `bt_pads_t` (72 bytes; receive 128) |
| 2 | `BTUSB_RPC_PAIR` | `u32 seconds` | `u32` 1 |
| 3 | `BTUSB_RPC_FORGET` | 4 bytes (ignored) | `u32` 1 |

Buffers must be 64-byte aligned, as usual for SIF RPC. For the log, keep `epoch` and
`start + n` from the previous reply and send them back as the next `epoch` / `offset`; when the driver's
ring buffer wraps, `epoch` changes and reading restarts from zero.

## Minimal loop

```c
bt_pads_t pads;
unsigned int seq = ~0u;

btclient_init(300);
btclient_pair(30);

for (;;) {
    if (btclient_get_pads(&pads) == 0 && pads.seq != seq) {
        seq = pads.seq;
        /* something changed: update your input state from pads.pad[0..3] */
    }
}
```

See [`examples/minimal`](../examples/minimal/main.c) (shortest) and
[`examples/bttest`](../examples/bttest/main.c) (shows the driver log and pad events).
