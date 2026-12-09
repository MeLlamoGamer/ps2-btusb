/*
 * btusb_hci.h - constantes del protocolo Bluetooth usadas por btusb.c
 * (opcodes HCI, eventos HCI y comandos de senalizacion L2CAP).
 */
#ifndef BTUSB_HCI_H
#define BTUSB_HCI_H

/* ---- Opcodes HCI (OGF << 10 | OCF) ---- */
#define HCI_OP_INQUIRY              0x0401
#define HCI_OP_INQUIRY_CANCEL       0x0402
#define HCI_OP_CREATE_CONN          0x0405
#define HCI_OP_DISCONNECT           0x0406
#define HCI_OP_CREATE_CONN_CANCEL   0x0408
#define HCI_OP_ACCEPT_CONN_REQ      0x0409
#define HCI_OP_REJECT_CONN_REQ      0x040A
#define HCI_OP_LINK_KEY_REPLY       0x040B
#define HCI_OP_LINK_KEY_NEG_REPLY   0x040C
#define HCI_OP_AUTH_REQUESTED       0x0411
#define HCI_OP_SET_CONN_ENCRYPT     0x0413
#define HCI_OP_IO_CAP_REPLY         0x042B
#define HCI_OP_USER_CONFIRM_REPLY   0x042C
#define HCI_OP_SET_EVENT_MASK       0x0C01
#define HCI_OP_RESET                0x0C03
#define HCI_OP_WRITE_SCAN_ENABLE    0x0C1A
#define HCI_OP_WRITE_SSP_MODE       0x0C56
#define HCI_OP_READ_BD_ADDR         0x1009

/* ---- Comandos de vendor Realtek ---- */
#define RTL_OP_DOWNLOAD_FW          0xFC20
#define RTL_OP_READ_ROM_VERSION     0xFC6D

/* ---- Eventos HCI ---- */
#define HCI_EV_INQUIRY_COMPLETE     0x01
#define HCI_EV_INQUIRY_RESULT       0x02
#define HCI_EV_CONN_COMPLETE        0x03
#define HCI_EV_CONN_REQUEST         0x04
#define HCI_EV_DISCONN_COMPLETE     0x05
#define HCI_EV_AUTH_COMPLETE        0x06
#define HCI_EV_ENCRYPT_CHANGE       0x08
#define HCI_EV_CMD_COMPLETE         0x0E
#define HCI_EV_CMD_STATUS           0x0F
#define HCI_EV_NUM_COMP_PKTS        0x13
#define HCI_EV_LINK_KEY_REQ         0x17
#define HCI_EV_LINK_KEY_NOTIFY      0x18
#define HCI_EV_MAX_SLOTS_CHANGE     0x1B
#define HCI_EV_INQUIRY_RESULT_RSSI  0x22
#define HCI_EV_EXT_INQUIRY_RESULT   0x2F
#define HCI_EV_IO_CAP_REQ           0x31
#define HCI_EV_IO_CAP_RESP          0x32
#define HCI_EV_USER_CONFIRM_REQ     0x33
#define HCI_EV_SSP_COMPLETE         0x36

/* ---- L2CAP ---- */
#define L2CAP_CID_SIGNALLING        0x0001

#define L2CAP_CMD_REJECT            0x01
#define L2CAP_CONN_REQ              0x02
#define L2CAP_CONN_RSP              0x03
#define L2CAP_CONF_REQ              0x04
#define L2CAP_CONF_RSP              0x05
#define L2CAP_DISCONN_REQ           0x06
#define L2CAP_DISCONN_RSP           0x07
#define L2CAP_INFO_REQ              0x0A
#define L2CAP_INFO_RSP              0x0B

#endif
