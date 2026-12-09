/*
 * btusb_rpc.h - interfaz SIF RPC entre btusb.irx (IOP) y el EE.
 * Se incluye tanto en el driver como en el cliente (btclient.c).
 */
#ifndef BTUSB_RPC_H
#define BTUSB_RPC_H

#define BTUSB_RPC_ID        0x0B7B7B01
#define BTUSB_MAX_PADS      4

/* numeros de funcion RPC */
#define BTUSB_RPC_LOG       0   /* in: u32 off, u32 epoch   out: 4 u32 (total,n,epoch,start) + texto */
#define BTUSB_RPC_GET_PADS  1   /* out: bt_pads_t */
#define BTUSB_RPC_PAIR      2   /* in: u32 segundos (0 = cancelar)   out: u32 1 */
#define BTUSB_RPC_FORGET    3   /* borra todas las link keys         out: u32 1 */

/* Botones en formato PS2 (mismas posiciones que libpad), bit en 1 = PRESIONADO.
 * Para libpad (activo en bajo) usar ~buttons. */
#define BTPAD_SELECT    0x0001
#define BTPAD_L3        0x0002
#define BTPAD_R3        0x0004
#define BTPAD_START     0x0008
#define BTPAD_UP        0x0010
#define BTPAD_RIGHT     0x0020
#define BTPAD_DOWN      0x0040
#define BTPAD_LEFT      0x0080
#define BTPAD_L2        0x0100
#define BTPAD_R2        0x0200
#define BTPAD_L1        0x0400
#define BTPAD_R1        0x0800
#define BTPAD_TRIANGLE  0x1000
#define BTPAD_CIRCLE    0x2000
#define BTPAD_CROSS     0x4000
#define BTPAD_SQUARE    0x8000

/* bt_pad_t.special */
#define BTPAD_SP_PS     0x01    /* boton PS */
#define BTPAD_SP_TOUCH  0x02    /* click del touchpad */

typedef struct {
    unsigned char  connected;   /* 1 = pad listo */
    unsigned char  special;     /* BTPAD_SP_* */
    unsigned short buttons;     /* BTPAD_*, 1 = presionado */
    unsigned char  rx, ry, lx, ly;   /* 0..255, 0x80 = centro, 0 = arriba/izquierda (como PS2) */
    unsigned char  l2, r2;      /* analogicos 0..255 */
    unsigned char  addr[6];     /* BD_ADDR (orden HCI) */
} bt_pad_t;                     /* 16 bytes */

typedef struct {
    unsigned int  seq;          /* sube con cada cambio de estado */
    unsigned char pairing;      /* 1 = modo pairing activo */
    unsigned char nkeys;        /* link keys guardadas */
    unsigned char reserved[2];
    bt_pad_t      pad[BTUSB_MAX_PADS];
} bt_pads_t;                    /* 72 bytes */

#endif
