# Architecture

```
 EE (your program)                       IOP
┌───────────────────┐   SIF RPC   ┌────────────────────────────────────────────┐
│ btclient          │◄───────────►│ btusb.irx                                  │
│  get_pads / pair  │             │  RPC server ── pad state ◄── HID (DS4)     │
└───────────────────┘             │                              ▲             │
                                  │  worker (100 ms tick)        │ L2CAP       │
                                  │  keys ◄─► mc0:/sys-conf      │ ACL         │
                                  │  HCI events + commands ──────┘             │
                                  │  USB transport (usbd.irx)                  │
                                  └──────────────┬─────────────────────────────┘
                                                 │ USB
                                           RTL8761B dongle ⇄ DualShock 4
```

## Source layout

| Path | Contents |
| --- | --- |
| `driver/btusb.c` | The whole IOP module (sections below) |
| `driver/btusb_hci.h` | Named constants: HCI opcodes, HCI events, L2CAP codes |
| `driver/imports.lst`, `driver/irx_imports.h` | IOP imports (ps2sdk module import tables) |
| `include/btusb_rpc.h` | RPC contract shared by the driver and the EE client |
| `client/` | EE client library (`btclient`) |
| `examples/` | `minimal` and `bttest` |

## Sections of `btusb.c`

1. **Log**: `printf` plus a ring buffer the EE can read through RPC.
2. **HCI command queue**: commands go out as USB control transfers, one at a time. The next one is
   sent when the previous transfer completes, so event handlers can send several commands in a row.
3. **Link keys**: in-RAM table (8 entries) saved to / loaded from the memory card through `ioman`.
4. **Pad slots**: one `bt_dev_t` per connected controller (handle, address, L2CAP state).
5. **ACL + L2CAP + HID**: ACL queue on the bulk OUT endpoint, bulk IN read loop, L2CAP signalling
   (connection and configuration in both directions) and the DS4 report parser.
6. **Pairing and outgoing connections**: inquiry, gamepad detection by class of device, `Create Connection`.
7. **HCI events**: the per-controller state machine (below).
8. **Realtek firmware loader** and HCI setup (event mask, SSP on, page scan only).
9. **Worker thread**: every 100 ms it loads/saves keys, runs the pairing timer, and handles timeouts.
10. **USB driver glue** (`probe`/`connect`/`disconnect`) and the **RPC server**.

## Threads and concurrency

- *usbd callbacks*: HCI events, ACL reception and transfer completions. Everything that reacts to a
  Bluetooth event runs here and never blocks.
- *Worker thread*: firmware download, then the 100 ms tick. File I/O on the memory card only happens here.
- *RPC thread*: answers the EE.
- Shared data (queues, key table, pad state, log) is modified with interrupts suspended
  (`CpuSuspendIntr`) for very short sections.

## Pairing (new controller)

```mermaid
sequenceDiagram
    participant EE as EE program
    participant D as btusb.irx
    participant P as DualShock 4
    EE->>D: btclient_pair(60)
    D->>P: Inquiry
    P-->>D: Inquiry Result (class 0x002508)
    D->>P: Create Connection
    D->>P: Authentication Requested
    P-->>D: IO capability / SSP (Just Works)
    P-->>D: Link Key Notification (stored, saved to the memory card)
    D->>P: Set Connection Encryption
    D->>P: L2CAP connect PSM 0x11, then 0x13
    D->>P: HID GET_REPORT feature 0x02
    P-->>D: input reports 0x11 -> pad state
```

## Reconnection (known controller)

The dongle only has *page scan* enabled, so unknown devices cannot even discover it. When a controller
that has a stored key (or any gamepad, while pairing mode is on) sends a connection request, it is accepted.
The controller authenticates with the stored key and opens the L2CAP channels itself; if it has not done so
after 2 s, the driver opens them. If the controller does not authenticate within 5 s, the driver does it.
If authentication fails because the controller forgot the key, the stored key is deleted and the controller
has to be paired again.

## Disconnection

On `Disconnection Complete` the pad slot is released and published as disconnected with centred sticks.
If the dongle itself is unplugged, every slot is released and the queues are reset.

## Memory

The IRX needs roughly 100 KB of IOP RAM (the dominant parts are the 30 KB firmware, a 32 KB firmware
assembly buffer and an 8 KB log ring).
