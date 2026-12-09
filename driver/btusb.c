/*
 * btusb.irx - Driver Bluetooth USB (Realtek RTL8761B) para PS2, con soporte de
 * gamepads DualShock 4 (HID sobre L2CAP), varios a la vez.
 *
 *  - Carga el firmware del dongle, hace el pairing SSP "Just Works" y reconecta
 *    solos los pads ya emparejados (las link keys se guardan en la memory card).
 *  - Expone por SIF RPC (btusb_rpc.h) el estado de los pads en formato PS2.
 */
#include "irx_imports.h"
#include "../include/btusb_rpc.h"
#include "btusb_hci.h"

IRX_ID("btusb", 2, 0);

/* Dongle soportado y ubicacion de las link keys (se pueden cambiar con -D en el Makefile) */
#ifndef BT_VID
#define BT_VID          0x2c4e
#endif
#ifndef BT_PID
#define BT_PID          0x0115
#endif
#define RTL_FRAG_LEN    252
#define HCI_TIMEOUT_MS  1000

#define MAX_PADS        BTUSB_MAX_PADS
#define MAX_KEYS        8
#ifndef KEY_DIR
#define KEY_DIR         "mc0:/sys-conf"
#endif
#ifndef KEY_FILE
#define KEY_FILE        KEY_DIR "/btkeys.bin"
#endif

/* Generados por bin2c desde los .bin de la carpeta fw */
extern u8 rtl8761bu_fw[];
extern unsigned int size_rtl8761bu_fw;
extern u8 rtl8761bu_config[];
extern unsigned int size_rtl8761bu_config;

static int g_devid = -1;
static int g_sema = -1;
static int g_ep_ctrl = -1, g_ep_evt = -1, g_ep_acl_in = -1, g_ep_acl_out = -1;

static u8 g_cmd_buf[260] __attribute__((aligned(16)));
static UsbDeviceRequest g_req __attribute__((aligned(16)));
static u8 g_evt_buf[260] __attribute__((aligned(16)));
static u8 g_last_evt[260];
static u8 g_img[32 * 1024];
static int g_img_len;

static u16 le16(const u8 *p) { return p[0] | (p[1] << 8); }
static u32 le32(const u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }

/* ---------- log (printf del IOP + buffer que el EE lee por RPC) ---------- */

static char g_log[8192];
static int  g_log_len;
static u32  g_log_epoch;            /* sube cada vez que el buffer da la vuelta */

static void log_add(const char *s)
{
    int n = strlen(s), old;

    printf("%s", s);
    CpuSuspendIntr(&old);
    if (g_log_len + n >= (int)sizeof(g_log)) {
        g_log_len = 0;
        g_log_epoch++;
    }
    memcpy(g_log + g_log_len, s, n);
    g_log_len += n;
    CpuResumeIntr(old);
}

/* mensajes cortos (< 96 bytes) */
#define LOG(...) do { char _t[96]; sprintf(_t, __VA_ARGS__); log_add(_t); } while (0)

/* ---------- cola de comandos HCI (un control transfer a la vez) ---------- */

#define CMDQ_N   8
#define CMD_MAX  260

static u8  g_cmdq[CMDQ_N][CMD_MAX];
static int g_cmdq_len[CMDQ_N];
static int g_q_head, g_q_tail, g_q_busy;

static void ctrl_done_cb(int result, int count, void *arg);

static void cmdq_kick(void)
{
    int old, len = 0, go = 0;

    CpuSuspendIntr(&old);
    if (!g_q_busy && g_q_head != g_q_tail) {
        len = g_cmdq_len[g_q_head];
        memcpy(g_cmd_buf, g_cmdq[g_q_head], len);
        g_q_head = (g_q_head + 1) % CMDQ_N;
        g_q_busy = 1;
        go = 1;
    }
    CpuResumeIntr(old);
    if (!go) return;

    /* Control transfer: TransferPipe sobre el pipe de control, con el
     * setup packet (8 bytes) en "option". */
    g_req.requesttype = USB_TYPE_CLASS | USB_RECIP_INTERFACE;   /* 0x20 */
    g_req.request     = 0;
    g_req.value       = 0;
    g_req.index       = 0;
    g_req.length      = len;
    if (sceUsbdTransferPipe(g_ep_ctrl, g_cmd_buf, len, &g_req, ctrl_done_cb, NULL) < 0) {
        LOG("btusb: no pude enviar comando\n");
        g_q_busy = 0;
    }
}

static void ctrl_done_cb(int result, int count, void *arg)
{
    if (result != 0)
        LOG("btusb: control transfer fallo (%d)\n", result);
    g_q_busy = 0;
    cmdq_kick();
}

static int hci_send_cmd(u16 opcode, const u8 *params, u8 plen)
{
    int old, slot = 0, full = 0, i;

    CpuSuspendIntr(&old);
    if ((g_q_tail + 1) % CMDQ_N == g_q_head) {
        full = 1;
    } else {
        slot = g_q_tail;
        g_cmdq[slot][0] = opcode & 0xFF;
        g_cmdq[slot][1] = opcode >> 8;
        g_cmdq[slot][2] = plen;
        for (i = 0; i < plen; i++)
            g_cmdq[slot][3 + i] = params[i];
        g_cmdq_len[slot] = plen + 3;
        g_q_tail = (g_q_tail + 1) % CMDQ_N;
    }
    CpuResumeIntr(old);

    if (full) {
        LOG("btusb: cola de comandos llena\n");
        return -1;
    }
    cmdq_kick();
    return 0;
}

static void hci_disconnect(u16 handle, u8 reason)
{
    u8 p[3];

    p[0] = handle;
    p[1] = handle >> 8;
    p[2] = reason;
    hci_send_cmd(HCI_OP_DISCONNECT, p, 3);
}

/* ---------- link keys (en RAM y en la memory card) ---------- */

typedef struct { u8 addr[6]; u8 key[16]; } bt_key_t;

static bt_key_t g_keys[MAX_KEYS];
static int g_nkeys;
static volatile int g_keys_dirty;
static int g_keys_loaded;

static bt_pads_t g_pads;                          /* estado visible por RPC */

static int key_find(const u8 *addr)
{
    int i;

    for (i = 0; i < g_nkeys; i++)
        if (memcmp(g_keys[i].addr, addr, 6) == 0)
            return i;
    return -1;
}

static void key_store(const u8 *addr, const u8 *key)
{
    int old, i, j;

    CpuSuspendIntr(&old);
    i = key_find(addr);
    if (i < 0) {
        if (g_nkeys == MAX_KEYS) {                /* lleno: descarto la mas vieja */
            for (j = 1; j < MAX_KEYS; j++)
                g_keys[j - 1] = g_keys[j];
            g_nkeys--;
        }
        i = g_nkeys++;
        memcpy(g_keys[i].addr, addr, 6);
    }
    memcpy(g_keys[i].key, key, 16);
    g_pads.nkeys = g_nkeys;
    g_keys_dirty = 1;
    CpuResumeIntr(old);
}

static void key_remove(const u8 *addr)
{
    int old, i, j;

    CpuSuspendIntr(&old);
    i = key_find(addr);
    if (i >= 0) {
        for (j = i + 1; j < g_nkeys; j++)
            g_keys[j - 1] = g_keys[j];
        g_nkeys--;
        g_pads.nkeys = g_nkeys;
        g_keys_dirty = 1;
    }
    CpuResumeIntr(old);
}

/* Formato del archivo: "BTK1", u8 cantidad, 3 bytes en 0, y por cada key: addr[6] + key[16] */
#define KEYFILE_MAX (8 + MAX_KEYS * 22)

static int keys_save(void)
{
    u8 buf[KEYFILE_MAX];
    int old, len, i, fd, wr;

    CpuSuspendIntr(&old);
    memcpy(buf, "BTK1", 4);
    buf[4] = g_nkeys;
    buf[5] = buf[6] = buf[7] = 0;
    len = 8;
    for (i = 0; i < g_nkeys; i++) {
        memcpy(buf + len, g_keys[i].addr, 6);
        memcpy(buf + len + 6, g_keys[i].key, 16);
        len += 22;
    }
    g_keys_dirty = 0;
    CpuResumeIntr(old);

    mkdir(KEY_DIR);                               /* si ya existe falla, no importa */
    fd = open(KEY_FILE, FIO_O_WRONLY | FIO_O_CREAT | FIO_O_TRUNC);
    if (fd < 0) {
        g_keys_dirty = 1;
        return -1;
    }
    wr = write(fd, buf, len);
    close(fd);
    if (wr != len) {
        g_keys_dirty = 1;
        return -1;
    }
    return 0;
}

/* Devuelve la cantidad de keys cargadas, o -1 si no se pudo abrir el archivo */
static int keys_load(void)
{
    u8 buf[KEYFILE_MAX];
    int fd, rd, n, i, old;

    fd = open(KEY_FILE, FIO_O_RDONLY);
    if (fd < 0) return -1;
    rd = read(fd, buf, sizeof(buf));
    close(fd);

    if (rd < 8 || memcmp(buf, "BTK1", 4) != 0) return 0;
    n = buf[4];
    if (n > MAX_KEYS || rd < 8 + n * 22) return 0;

    CpuSuspendIntr(&old);
    for (i = 0; i < n; i++) {
        memcpy(g_keys[i].addr, buf + 8 + i * 22, 6);
        memcpy(g_keys[i].key, buf + 8 + i * 22 + 6, 16);
    }
    g_nkeys = n;
    g_pads.nkeys = n;
    CpuResumeIntr(old);
    return n;
}

/* ---------- pads conectados (un slot por pad) ---------- */

enum { ST_AUTH = 1, ST_ENC, ST_HID };

typedef struct {
    u8  used;
    u8  initiator;       /* la conexion/autenticacion la llevamos nosotros */
    u8  l2_local;        /* nosotros abrimos los canales L2CAP */
    u8  state;
    u8  addr[6];
    u16 handle;
    int wait;            /* ticks de 100 ms antes de tomar la iniciativa */
    u16 rcid[2];         /* CIDs del pad: control, interrupt */
    u8  cfg[2];          /* bit0: nuestro Config Req aceptado, bit1: aceptamos el del pad */
    u8  chan_open[2];
    u8  last_rid;
} bt_dev_t;

static bt_dev_t g_dev[MAX_PADS];
static u8 g_slot_addr[MAX_PADS][6];               /* ultimo pad de cada slot (orden estable) */
static u8 g_slot_known[MAX_PADS];

static int dev_idx(const bt_dev_t *d) { return (int)(d - g_dev); }
static u16 lcid_of(const bt_dev_t *d, int ch) { return 0x0040 + dev_idx(d) * 2 + ch; }

static int ch_of(const bt_dev_t *d, u16 lcid)
{
    u16 base = lcid_of(d, 0);

    if (lcid == base) return 0;
    if (lcid == base + 1) return 1;
    return -1;
}

static bt_dev_t *dev_by_handle(u16 handle)
{
    int i;

    handle &= 0x0FFF;
    for (i = 0; i < MAX_PADS; i++)
        if (g_dev[i].used && g_dev[i].handle == handle)
            return &g_dev[i];
    return NULL;
}

static bt_dev_t *dev_by_addr(const u8 *addr)
{
    int i;

    for (i = 0; i < MAX_PADS; i++)
        if (g_dev[i].used && memcmp(g_dev[i].addr, addr, 6) == 0)
            return &g_dev[i];
    return NULL;
}

static int dev_free_count(void)
{
    int i, n = 0;

    for (i = 0; i < MAX_PADS; i++)
        if (!g_dev[i].used) n++;
    return n;
}

static bt_dev_t *dev_alloc(const u8 *addr)
{
    int i, k = -1;

    for (i = 0; i < MAX_PADS; i++)                /* mismo slot que la ultima vez */
        if (!g_dev[i].used && g_slot_known[i] && memcmp(g_slot_addr[i], addr, 6) == 0) {
            k = i;
            break;
        }
    if (k < 0)
        for (i = 0; i < MAX_PADS; i++)
            if (!g_dev[i].used) {
                k = i;
                break;
            }
    if (k < 0) return NULL;

    memset(&g_dev[k], 0, sizeof(g_dev[k]));
    g_dev[k].used = 1;
    memcpy(g_dev[k].addr, addr, 6);
    memcpy(g_slot_addr[k], addr, 6);
    g_slot_known[k] = 1;
    return &g_dev[k];
}

static void pad_publish(int idx, int on, const u8 *addr)
{
    int old;

    CpuSuspendIntr(&old);
    memset(&g_pads.pad[idx], 0, sizeof(bt_pad_t));
    g_pads.pad[idx].connected = on;
    g_pads.pad[idx].rx = g_pads.pad[idx].ry = 0x80;
    g_pads.pad[idx].lx = g_pads.pad[idx].ly = 0x80;
    if (on && addr)
        memcpy(g_pads.pad[idx].addr, addr, 6);
    g_pads.seq++;
    CpuResumeIntr(old);
}

static void dev_release(bt_dev_t *d)
{
    int idx = dev_idx(d);

    if (g_pads.pad[idx].connected)
        pad_publish(idx, 0, NULL);
    memset(d, 0, sizeof(*d));
}

/* ---------- ACL / L2CAP / HID ---------- */

#define ACLQ_N   8
#define ACL_MAX  128

#define PSM_HID_CTRL 0x0011
#define PSM_HID_INTR 0x0013

static u8  g_aclq[ACLQ_N][ACL_MAX];
static int g_aclq_len[ACLQ_N];
static int g_aq_head, g_aq_tail, g_aq_busy;
static u8  g_acl_tx[ACL_MAX] __attribute__((aligned(16)));
static u8  g_acl_rx[1032] __attribute__((aligned(16)));
static int g_acl_rx_on;
static u8  g_sig_id;

static void acl_tx_done_cb(int result, int count, void *arg);
static void acl_rx_cb(int result, int count, void *arg);

static void aclq_kick(void)
{
    int old, len = 0, go = 0;

    CpuSuspendIntr(&old);
    if (!g_aq_busy && g_aq_head != g_aq_tail) {
        len = g_aclq_len[g_aq_head];
        memcpy(g_acl_tx, g_aclq[g_aq_head], len);
        g_aq_head = (g_aq_head + 1) % ACLQ_N;
        g_aq_busy = 1;
        go = 1;
    }
    CpuResumeIntr(old);
    if (!go) return;

    if (sceUsbdTransferPipe(g_ep_acl_out, g_acl_tx, len, NULL, acl_tx_done_cb, NULL) < 0) {
        LOG("btusb: no pude enviar ACL\n");
        g_aq_busy = 0;
    }
}

static void acl_tx_done_cb(int result, int count, void *arg)
{
    if (result != 0)
        LOG("btusb: acl tx fallo (%d)\n", result);
    g_aq_busy = 0;
    aclq_kick();
}

/* Encola un PDU L2CAP (cabecera L2CAP + datos) dentro de un paquete ACL del pad */
static int l2cap_send(const bt_dev_t *dv, u16 cid, const u8 *data, int dlen)
{
    int old, slot = 0, full = 0, i;
    int total = 8 + dlen;

    if (total > ACL_MAX) return -1;

    CpuSuspendIntr(&old);
    if ((g_aq_tail + 1) % ACLQ_N == g_aq_head) {
        full = 1;
    } else {
        u8 *b;

        slot = g_aq_tail;
        b = g_aclq[slot];
        b[0] = dv->handle & 0xFF;
        b[1] = (dv->handle >> 8) & 0x0F;          /* PB=00 (inicio), BC=00 */
        b[2] = (dlen + 4) & 0xFF;                 /* largo ACL */
        b[3] = (dlen + 4) >> 8;
        b[4] = dlen & 0xFF;                       /* largo L2CAP */
        b[5] = dlen >> 8;
        b[6] = cid & 0xFF;
        b[7] = cid >> 8;
        for (i = 0; i < dlen; i++)
            b[8 + i] = data[i];
        g_aclq_len[slot] = total;
        g_aq_tail = (g_aq_tail + 1) % ACLQ_N;
    }
    CpuResumeIntr(old);

    if (full) {
        LOG("btusb: cola ACL llena\n");
        return -1;
    }
    aclq_kick();
    return 0;
}

static void l2cap_sig(const bt_dev_t *dv, u8 code, u8 id, const u8 *data, int dlen)
{
    u8 b[40];
    int i;

    if (dlen > 36) return;
    b[0] = code;
    b[1] = id;
    b[2] = dlen;
    b[3] = 0;
    for (i = 0; i < dlen; i++)
        b[4 + i] = data[i];
    l2cap_send(dv, L2CAP_CID_SIGNALLING, b, 4 + dlen);
}

static void l2cap_connect(bt_dev_t *dv, int ch)
{
    u8 d[4];
    u16 psm = (ch == 0) ? PSM_HID_CTRL : PSM_HID_INTR;
    u16 lcid = lcid_of(dv, ch);

    d[0] = psm;   d[1] = psm >> 8;
    d[2] = lcid;  d[3] = lcid >> 8;
    LOG("l2cap: pad %d connect psm 0x%02x\n", dev_idx(dv), psm);
    l2cap_sig(dv, L2CAP_CONN_REQ, ++g_sig_id, d, 4);
}

static void l2cap_config_req(bt_dev_t *dv, int ch)
{
    u8 d[4];

    d[0] = dv->rcid[ch];   d[1] = dv->rcid[ch] >> 8;     /* dcid */
    d[2] = 0;              d[3] = 0;                     /* flags, sin opciones */
    l2cap_sig(dv, L2CAP_CONF_REQ, ++g_sig_id, d, 4);
}

static void hid_start(bt_dev_t *dv)
{
    /* GET_REPORT, tipo feature, id 0x02: hace que el DS4 pase a reportes completos */
    static const u8 get_feat02[2] = { 0x43, 0x02 };

    l2cap_send(dv, dv->rcid[0], get_feat02, 2);
}

static void chan_check_open(bt_dev_t *dv, int ch)
{
    if (dv->chan_open[ch] || dv->cfg[ch] != 3) return;
    dv->chan_open[ch] = 1;
    LOG("l2cap: pad %d canal %d abierto\n", dev_idx(dv), ch);
    if (ch == 0) {
        if (dv->l2_local && !dv->rcid[1])
            l2cap_connect(dv, 1);
    } else {
        dv->state = ST_HID;
        pad_publish(dev_idx(dv), 1, dv->addr);
        LOG("btusb: pad %d listo\n", dev_idx(dv));
        hid_start(dv);
    }
}

static void l2cap_reset(bt_dev_t *dv)
{
    int i;

    for (i = 0; i < 2; i++) {
        dv->rcid[i] = 0;
        dv->cfg[i] = 0;
        dv->chan_open[i] = 0;
    }
    dv->last_rid = 0;
}

static void l2cap_start(bt_dev_t *dv)
{
    l2cap_reset(dv);
    dv->l2_local = 1;
    l2cap_connect(dv, 0);
}

static void l2cap_sig_rx(bt_dev_t *dv, const u8 *s, int len)
{
    u8 code = s[0], id = s[1];
    const u8 *d = s + 4;
    int ch;

    if (len < 4) return;

    switch (code) {
    case L2CAP_CMD_REJECT:                                       /* Command Reject */
        LOG("l2cap: pad %d command reject\n", dev_idx(dv));
        break;

    case L2CAP_CONN_REQ: {                                     /* Connection Request del pad: psm, scid */
        u16 psm = le16(d), scid = le16(d + 2);
        u8 r[8];

        ch = (psm == PSM_HID_CTRL) ? 0 : (psm == PSM_HID_INTR) ? 1 : -1;
        r[2] = scid; r[3] = scid >> 8;
        r[4] = 0; r[5] = 0; r[6] = 0; r[7] = 0;
        if (ch < 0) {
            r[0] = 0; r[1] = 0;
            r[4] = 2;                                /* PSM no soportado */
        } else {
            dv->rcid[ch] = scid;
            dv->cfg[ch] = 0;
            dv->chan_open[ch] = 0;
            r[0] = lcid_of(dv, ch);
            r[1] = lcid_of(dv, ch) >> 8;
        }
        LOG("l2cap: pad %d pide psm 0x%02x\n", dev_idx(dv), psm);
        l2cap_sig(dv, L2CAP_CONN_RSP, id, r, 8);
        if (ch >= 0) l2cap_config_req(dv, ch);
        break;
    }

    case L2CAP_CONN_RSP: {                                     /* Connection Response: dcid, scid, result */
        u16 dcid = le16(d), scid = le16(d + 2), res = le16(d + 4);

        ch = ch_of(dv, scid);
        if (ch < 0) break;
        if (res == 0) {
            dv->rcid[ch] = dcid;
            l2cap_config_req(dv, ch);
        } else if (res == 1) {
            LOG("l2cap: pad %d conexion pendiente\n", dev_idx(dv));
        } else {
            LOG("l2cap: pad %d conexion rechazada res=%d\n", dev_idx(dv), res);
        }
        break;
    }

    case L2CAP_CONF_REQ: {                                     /* Config Request del pad: dcid, flags */
        u16 dcid = le16(d), flags = le16(d + 2);
        u8 r[6];

        ch = ch_of(dv, dcid);
        if (ch < 0) break;
        r[0] = dv->rcid[ch]; r[1] = dv->rcid[ch] >> 8;   /* source cid = CID del pad */
        r[2] = flags;        r[3] = flags >> 8;
        r[4] = 0;            r[5] = 0;                   /* exito */
        l2cap_sig(dv, L2CAP_CONF_RSP, id, r, 6);
        if (!(flags & 1)) {
            dv->cfg[ch] |= 2;
            chan_check_open(dv, ch);
        }
        break;
    }

    case L2CAP_CONF_RSP: {                                     /* Config Response: scid, flags, result */
        u16 scid = le16(d), res = le16(d + 4);

        ch = ch_of(dv, scid);
        if (ch < 0) break;
        if (res == 0) {
            dv->cfg[ch] |= 1;
            chan_check_open(dv, ch);
        } else {
            LOG("l2cap: pad %d config rechazada res=%d\n", dev_idx(dv), res);
        }
        break;
    }

    case L2CAP_DISCONN_REQ: {                                     /* Disconnection Request: dcid, scid */
        u8 r[4];

        ch = ch_of(dv, le16(d));
        r[0] = d[0]; r[1] = d[1]; r[2] = d[2]; r[3] = d[3];
        l2cap_sig(dv, L2CAP_DISCONN_RSP, id, r, 4);
        if (ch >= 0) {
            dv->chan_open[ch] = 0;
            dv->cfg[ch] = 0;
            dv->rcid[ch] = 0;
        }
        LOG("l2cap: pad %d cierra canal\n", dev_idx(dv));
        break;
    }

    case L2CAP_DISCONN_RSP:                                       /* Disconnection Response */
        break;

    case L2CAP_INFO_REQ: {                                     /* Information Request: no soportado */
        u8 r[4];

        r[0] = d[0]; r[1] = d[1];
        r[2] = 1;    r[3] = 0;
        l2cap_sig(dv, L2CAP_INFO_RSP, id, r, 4);
        break;
    }

    default:
        LOG("l2cap: pad %d sig 0x%02x\n", dev_idx(dv), code);
        break;
    }
}

/* DS4 -> formato PS2. b[0..3]=LX LY RX RY, b[4]=dpad+botones, b[5]=botones, b[6]=PS/touch, b[7],b[8]=L2,R2 */
static void ds4_update(bt_dev_t *dv, const u8 *b)
{
    bt_pad_t np;
    u16 btn = 0;
    int idx = dev_idx(dv), old;

    switch (b[4] & 0x0F) {                           /* hat: 0=N, 1=NE, ... 7=NO, 8=suelto */
    case 0: btn |= BTPAD_UP;                  break;
    case 1: btn |= BTPAD_UP   | BTPAD_RIGHT;  break;
    case 2: btn |= BTPAD_RIGHT;               break;
    case 3: btn |= BTPAD_RIGHT | BTPAD_DOWN;  break;
    case 4: btn |= BTPAD_DOWN;                break;
    case 5: btn |= BTPAD_DOWN | BTPAD_LEFT;   break;
    case 6: btn |= BTPAD_LEFT;                break;
    case 7: btn |= BTPAD_LEFT | BTPAD_UP;     break;
    default: break;
    }
    if (b[4] & 0x10) btn |= BTPAD_SQUARE;
    if (b[4] & 0x20) btn |= BTPAD_CROSS;
    if (b[4] & 0x40) btn |= BTPAD_CIRCLE;
    if (b[4] & 0x80) btn |= BTPAD_TRIANGLE;
    if (b[5] & 0x01) btn |= BTPAD_L1;
    if (b[5] & 0x02) btn |= BTPAD_R1;
    if (b[5] & 0x04) btn |= BTPAD_L2;
    if (b[5] & 0x08) btn |= BTPAD_R2;
    if (b[5] & 0x10) btn |= BTPAD_SELECT;            /* Share */
    if (b[5] & 0x20) btn |= BTPAD_START;             /* Options */
    if (b[5] & 0x40) btn |= BTPAD_L3;
    if (b[5] & 0x80) btn |= BTPAD_R3;

    np.connected = 1;
    np.special = b[6] & 3;
    np.buttons = btn;
    np.lx = b[0];
    np.ly = b[1];
    np.rx = b[2];
    np.ry = b[3];
    np.l2 = b[7];
    np.r2 = b[8];
    memcpy(np.addr, dv->addr, 6);

    CpuSuspendIntr(&old);
    if (memcmp(&g_pads.pad[idx], &np, sizeof(np)) != 0) {
        memcpy(&g_pads.pad[idx], &np, sizeof(np));
        g_pads.seq++;
    }
    CpuResumeIntr(old);
}

/* d: HIDP header (0xA1), report id, datos */
static void hid_input(bt_dev_t *dv, const u8 *d, int len)
{
    const u8 *b;

    if (len < 2 || d[0] != 0xA1) {
        LOG("hid: pad %d intr hdr=0x%02x len=%d\n", dev_idx(dv), d[0], len);
        return;
    }
    if (d[1] == 0x11 && len >= 13) {
        b = d + 4;                                   /* 0xA1, 0x11, 2 bytes de cabecera */
    } else if (d[1] == 0x01 && len >= 11) {
        b = d + 2;                                   /* modo simple */
    } else {
        if (d[1] != dv->last_rid) {
            dv->last_rid = d[1];
            LOG("hid: pad %d report 0x%02x len=%d\n", dev_idx(dv), d[1], len);
        }
        return;
    }
    if (d[1] != dv->last_rid) {
        dv->last_rid = d[1];
        LOG("hid: pad %d modo report 0x%02x\n", dev_idx(dv), d[1]);
    }
    ds4_update(dv, b);
}

static void acl_rx(const u8 *p, int count)
{
    u16 hf = le16(p), dl = le16(p + 2);
    int pb = (hf >> 12) & 3;
    bt_dev_t *dv;
    const u8 *l2;
    int l2len, cid, ch;

    if (dl + 4 > count || dl < 4) {
        LOG("acl: paquete raro len=%d dl=%d\n", count, dl);
        return;
    }
    if (pb == 1) {
        LOG("acl: fragmento ignorado\n");
        return;
    }
    dv = dev_by_handle(hf);
    if (!dv) {
        LOG("acl: handle 0x%03x sin pad\n", hf & 0x0FFF);
        return;
    }

    l2    = p + 4;
    l2len = le16(l2);
    cid   = le16(l2 + 2);
    if (l2len + 4 > dl) {
        LOG("acl: pdu fragmentado\n");
        return;
    }
    l2 += 4;

    if (cid == 0x0001) {
        int off = 0;

        while (off + 4 <= l2len) {                   /* puede haber varios comandos juntos */
            int clen = le16(l2 + off + 2);

            if (off + 4 + clen > l2len) break;
            l2cap_sig_rx(dv, l2 + off, 4 + clen);
            off += 4 + clen;
        }
        return;
    }
    ch = ch_of(dv, cid);
    if (ch == 0)
        LOG("hid: pad %d ctrl hdr=0x%02x len=%d\n", dev_idx(dv), l2len ? l2[0] : 0, l2len);
    else if (ch == 1)
        hid_input(dv, l2, l2len);
    else
        LOG("acl: cid 0x%04x desconocido\n", cid);
}

static void acl_rx_arm(void)
{
    if (g_devid < 0) return;
    sceUsbdTransferPipe(g_ep_acl_in, g_acl_rx, sizeof(g_acl_rx), NULL, acl_rx_cb, NULL);
}

static void acl_rx_cb(int result, int count, void *arg)
{
    if (result != 0) {
        LOG("btusb: acl rx fallo (%d)\n", result);
        g_acl_rx_on = 0;
        return;
    }
    if (count >= 4)
        acl_rx(g_acl_rx, count);
    acl_rx_arm();
}

static void acl_rx_start(void)
{
    if (!g_acl_rx_on) {
        g_acl_rx_on = 1;
        acl_rx_arm();
    }
}

/* ---------- pairing y conexiones salientes ---------- */

static volatile int g_pair_req = -1;                 /* segundos pedidos por RPC; -1 = nada */
static int g_pairing, g_pair_left;                   /* ticks de 100 ms */
static int g_connecting, g_connect_left;
static int g_inq_active, g_inq_left;
static u8  g_out_addr[6];

/* cod en orden de bytes HCI (LSB primero): periferico (major 5), minor gamepad */
static int is_gamepad(const u8 *cod)
{
    return (cod[1] & 0x1F) == 0x05 && (cod[0] & 0xFC) == 0x08;
}

static void start_inquiry(void)
{
    static const u8 inq[5] = { 0x33, 0x8B, 0x9E, 0x08, 0x00 };   /* GIAC, 8*1.28 s */

    g_inq_active = 1;
    g_inq_left = 125;
    hci_send_cmd(HCI_OP_INQUIRY, inq, 5);
}

static void pairing_stop(void)
{
    g_pairing = 0;
    g_pads.pairing = 0;
    if (g_inq_active) {
        hci_send_cmd(HCI_OP_INQUIRY_CANCEL, NULL, 0);               /* Inquiry Cancel */
        g_inq_active = 0;
    }
    LOG("btusb: pairing terminado\n");
}

static void connect_pad(const u8 *addr)
{
    u8 p[13];
    int i;

    if (!g_pairing || g_connecting || dev_by_addr(addr)) return;
    if (dev_free_count() == 0) return;

    g_connecting = 1;
    g_connect_left = 150;                            /* 15 s */
    for (i = 0; i < 6; i++) g_out_addr[i] = addr[i];
    LOG("btusb: pad encontrado, conectando\n");

    if (g_inq_active) {
        hci_send_cmd(HCI_OP_INQUIRY_CANCEL, NULL, 0);               /* Inquiry Cancel */
        g_inq_active = 0;
    }
    for (i = 0; i < 6; i++) p[i] = addr[i];
    p[6]  = 0x18; p[7] = 0xCC;                       /* tipos de paquete 0xCC18 (little endian) */
    p[8]  = 0x01;                                    /* page scan rep mode R1 */
    p[9]  = 0x00;                                    /* reservado */
    p[10] = 0x00; p[11] = 0x00;                      /* clock offset */
    p[12] = 0x01;                                    /* permitir role switch */
    hci_send_cmd(HCI_OP_CREATE_CONN, p, 13);                     /* Create Connection */
}

/* ---------- eventos HCI (todo lo que no es Command Complete) ---------- */

static void dev_found(const u8 *a, const u8 *cod)
{
    if (!is_gamepad(cod)) return;
    LOG("dev %02x:%02x:%02x:%02x:%02x:%02x cod=%02x%02x%02x\n",
        a[5], a[4], a[3], a[2], a[1], a[0], cod[2], cod[1], cod[0]);
    connect_pad(a);
}

static void bt_handle_event(const u8 *e, int count)
{
    const u8 *p = e + 2;                             /* parametros del evento */
    bt_dev_t *dv;
    int i, n;

    switch (e[0]) {
    case HCI_EV_INQUIRY_COMPLETE:                                       /* Inquiry Complete */
        g_inq_active = 0;
        break;

    case HCI_EV_INQUIRY_RESULT:                                       /* Inquiry Result: 14 bytes c/u, CoD en +9 */
        n = p[0];
        for (i = 0; i < n && 1 + (i + 1) * 14 <= count - 2; i++)
            dev_found(p + 1 + i * 14, p + 1 + i * 14 + 9);
        break;
    case HCI_EV_INQUIRY_RESULT_RSSI:                                       /* Inquiry Result con RSSI: CoD en +8 */
        n = p[0];
        for (i = 0; i < n && 1 + (i + 1) * 14 <= count - 2; i++)
            dev_found(p + 1 + i * 14, p + 1 + i * 14 + 8);
        break;
    case HCI_EV_EXT_INQUIRY_RESULT:                                       /* Extended Inquiry Result: CoD en +8 */
        if (count >= 2 + 1 + 14)
            dev_found(p + 1, p + 1 + 8);
        break;

    case HCI_EV_CONN_COMPLETE: {                                     /* Connection Complete */
        const u8 *addr = p + 3;
        int ours = g_connecting && memcmp(addr, g_out_addr, 6) == 0;

        if (ours) g_connecting = 0;
        if (p[0] != 0) {
            LOG("evt: conexion fallo st=0x%02x\n", p[0]);
            break;
        }
        dv = dev_by_addr(addr);
        if (dv) dev_release(dv);                     /* conexion vieja del mismo pad */
        dv = dev_alloc(addr);
        if (!dv) {
            LOG("btusb: sin slots libres, corto\n");
            hci_disconnect(le16(p + 1), 0x13);
            break;
        }
        dv->handle = le16(p + 1) & 0x0FFF;
        dv->initiator = ours;
        dv->state = ST_AUTH;
        LOG("evt: pad %d conectado (handle %d)%s\n", dev_idx(dv), dv->handle,
            ours ? "" : " [reconexion]");
        if (ours)
            hci_send_cmd(HCI_OP_AUTH_REQUESTED, p + 1, 2);          /* Authentication Requested */
        else
            dv->wait = 50;                           /* si no autentica solo, lo hacemos nosotros */
        break;
    }

    case HCI_EV_CONN_REQUEST: {                                     /* Connection Request */
        u8 r[7];

        for (i = 0; i < 6; i++) r[i] = p[i];
        if (is_gamepad(p + 6) && (key_find(p) >= 0 || g_pairing)) {
            r[6] = 0x00;                             /* ser master */
            LOG("evt: connection request, acepto\n");
            hci_send_cmd(HCI_OP_ACCEPT_CONN_REQ, r, 7);              /* Accept Connection Request */
        } else {
            r[6] = 0x0F;                             /* BD_ADDR no aceptable */
            LOG("evt: connection request rechazada\n");
            hci_send_cmd(HCI_OP_REJECT_CONN_REQ, r, 7);              /* Reject Connection Request */
        }
        break;
    }

    case HCI_EV_DISCONN_COMPLETE:                                       /* Disconnection Complete */
        dv = dev_by_handle(le16(p + 1));
        LOG("evt: desconexion pad %d st=%d razon=0x%02x\n", dv ? dev_idx(dv) : -1, p[0], p[3]);
        if (p[0] == 0 && dv)
            dev_release(dv);
        break;

    case HCI_EV_AUTH_COMPLETE:                                       /* Authentication Complete */
        dv = dev_by_handle(le16(p + 1));
        if (!dv) break;
        LOG("evt: pad %d auth st=0x%02x\n", dev_idx(dv), p[0]);
        if (p[0] == 0) {
            if (dv->initiator) {
                u8 en[3];

                en[0] = p[1]; en[1] = p[2]; en[2] = 0x01;
                hci_send_cmd(HCI_OP_SET_CONN_ENCRYPT, en, 3);         /* Set Connection Encryption */
            }
        } else {
            if (p[0] == 0x05 || p[0] == 0x06) {      /* la key guardada ya no sirve */
                key_remove(dv->addr);
                LOG("btusb: pad %d key vieja, hay que emparejar de nuevo\n", dev_idx(dv));
            }
            hci_disconnect(dv->handle, 0x13);
        }
        break;

    case HCI_EV_ENCRYPT_CHANGE:                                       /* Encryption Change */
        dv = dev_by_handle(le16(p + 1));
        if (!dv) break;
        LOG("evt: pad %d cifrado st=0x%02x on=%d\n", dev_idx(dv), p[0], p[3]);
        if (p[0] == 0 && p[3] && dv->state < ST_ENC) {
            dv->state = ST_ENC;
            if (dv->initiator)
                l2cap_start(dv);
            else
                dv->wait = 20;                       /* 2 s para que el pad abra L2CAP solo */
        }
        break;

    case HCI_EV_CMD_STATUS:                                       /* Command Status */
        if (p[0] != 0) {
            u16 op = le16(p + 2);

            LOG("evt: cmd status st=0x%02x op=%04x\n", p[0], op);
            if (op == HCI_OP_CREATE_CONN) g_connecting = 0;      /* Create Connection rechazado */
            if (op == HCI_OP_INQUIRY) g_inq_active = 0;
        }
        break;

    case HCI_EV_LINK_KEY_REQ:                                       /* Link Key Request */
        i = key_find(p);
        if (i >= 0) {
            u8 r[22];

            memcpy(r, p, 6);
            memcpy(r + 6, g_keys[i].key, 16);
            LOG("evt: link key request, uso la guardada\n");
            hci_send_cmd(HCI_OP_LINK_KEY_REPLY, r, 22);             /* Link Key Request Reply */
        } else {
            LOG("evt: link key request, no tengo\n");
            hci_send_cmd(HCI_OP_LINK_KEY_NEG_REPLY, p, 6);              /* Link Key Request Negative Reply */
        }
        break;

    case HCI_EV_LINK_KEY_NOTIFY:                                       /* Link Key Notification */
        key_store(p, p + 6);
        LOG("evt: link key nueva (tipo %d)\n", p[22]);
        break;

    case HCI_EV_IO_CAP_REQ: {                                     /* IO Capability Request */
        u8 r[9];

        for (i = 0; i < 6; i++) r[i] = p[i];
        r[6] = 0x03;                                 /* NoInputNoOutput */
        r[7] = 0x00;                                 /* sin OOB */
        r[8] = 0x04;                                 /* general bonding, sin MITM */
        hci_send_cmd(HCI_OP_IO_CAP_REPLY, r, 9);                  /* IO Capability Request Reply */
        break;
    }

    case HCI_EV_USER_CONFIRM_REQ:                                       /* User Confirmation Request */
        hci_send_cmd(HCI_OP_USER_CONFIRM_REPLY, p, 6);                  /* User Confirmation Request Reply */
        break;

    case HCI_EV_IO_CAP_RESP:                                       /* IO Capability Response */
    case HCI_EV_SSP_COMPLETE:                                       /* Simple Pairing Complete */
    case HCI_EV_NUM_COMP_PKTS:                                       /* Number of Completed Packets */
    case HCI_EV_MAX_SLOTS_CHANGE:                                       /* Max Slots Change */
        break;

    default:
        LOG("evt: 0x%02x len %d\n", e[0], e[1]);
        break;
    }
}

static void evt_cb(int result, int count, void *arg)
{
    if (result != 0) {
        LOG("btusb: evento fallo (%d), dejo de leer\n", result);
        return;
    }
    if (count > 260) count = 260;

    if (count >= 6 && g_evt_buf[0] == HCI_EV_CMD_COMPLETE) {        /* Command Complete */
        memcpy(g_last_evt, g_evt_buf, count);
        SignalSema(g_sema);
    } else if (count >= 2) {
        bt_handle_event(g_evt_buf, count);
    }
    if (g_devid >= 0)
        sceUsbdTransferPipe(g_ep_evt, g_evt_buf, sizeof(g_evt_buf), NULL, evt_cb, NULL);
}

/* Manda un comando y espera su Command Complete.
 * Devuelve el status HCI (0 = OK) o -1 si hubo timeout/error.
 * Los parametros de retorno quedan en g_last_evt[6..]. */
static int hci_cmd_wait(u16 opcode, const u8 *params, u8 plen)
{
    int left = HCI_TIMEOUT_MS;

    while (PollSema(g_sema) == 0) {}                   /* limpiar senales viejas */

    if (hci_send_cmd(opcode, params, plen) < 0)
        return -1;

    while (left > 0) {
        if (PollSema(g_sema) == 0) {
            if (le16(&g_last_evt[3]) == opcode)
                return g_last_evt[5];
        } else {
            DelayThread(1000);
            left--;
        }
    }
    return -1;
}

/* ---------- firmware Realtek ---------- */

static int rtl_build_image(u8 rom_ver)
{
    const u8 *fw = rtl8761bu_fw;
    const u8 *chip_id, *plen, *poff;
    u32 fw_version;
    u16 n;
    int i;

    if (size_rtl8761bu_fw < 14 || memcmp(fw, "Realtech", 8) != 0) {
        LOG("btusb: firmware sin firma 'Realtech'\n");
        return -1;
    }

    fw_version = le32(fw + 8);
    n          = le16(fw + 12);
    chip_id    = fw + 14;
    plen       = chip_id + 2 * n;
    poff       = plen + 2 * n;

    for (i = 0; i < n; i++) {
        u16 len;
        u32 off;

        if (le16(chip_id + 2 * i) != (u16)(rom_ver + 1))
            continue;

        len = le16(plen + 2 * i);
        off = le32(poff + 4 * i);

        if (len < 4 || off + len > size_rtl8761bu_fw ||
            len + size_rtl8761bu_config > sizeof(g_img)) {
            LOG("btusb: parche fuera de rango\n");
            return -1;
        }

        memcpy(g_img, fw + off, len - 4);
        g_img[len - 4] = fw_version;
        g_img[len - 3] = fw_version >> 8;
        g_img[len - 2] = fw_version >> 16;
        g_img[len - 1] = fw_version >> 24;
        memcpy(g_img + len, rtl8761bu_config, size_rtl8761bu_config);
        g_img_len = len + size_rtl8761bu_config;
        return 0;
    }

    LOG("btusb: no hay parche para rom_version %d\n", rom_ver);
    return -1;
}

static int rtl_download(void)
{
    static u8 p[1 + RTL_FRAG_LEN];
    int frags = (g_img_len + RTL_FRAG_LEN - 1) / RTL_FRAG_LEN;
    int i;

    for (i = 0; i < frags; i++) {
        int len = (i == frags - 1) ? g_img_len - i * RTL_FRAG_LEN : RTL_FRAG_LEN;
        u8 idx = i;

        if (i > 0x7F) idx = (i & 0x7F) + 1;
        if (i == frags - 1) idx |= 0x80;               /* ultimo fragmento */

        p[0] = idx;
        memcpy(p + 1, g_img + i * RTL_FRAG_LEN, len);

        if (hci_cmd_wait(RTL_OP_DOWNLOAD_FW, p, len + 1) != 0) {
            LOG("btusb: fragmento %d/%d fallo\n", i, frags);
            return -1;
        }
    }
    return 0;
}


/* ---------- inicializacion del dongle y tareas periodicas ---------- */

static void bt_hci_setup(void)
{
    static const u8 evmask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F };
    static const u8 ssp_on[1] = { 0x01 };
    static const u8 scan_page[1] = { 0x02 };        /* solo page scan: los pads ya emparejados reconectan solos */

    if (hci_cmd_wait(HCI_OP_READ_BD_ADDR, NULL, 0) == 0)         /* Read BD_ADDR */
        LOG("btusb: BD_ADDR %02x:%02x:%02x:%02x:%02x:%02x\n",
            g_last_evt[11], g_last_evt[10], g_last_evt[9],
            g_last_evt[8], g_last_evt[7], g_last_evt[6]);

    LOG("btusb: event mask -> %d\n", hci_cmd_wait(HCI_OP_SET_EVENT_MASK, evmask, 8));
    LOG("btusb: SSP -> %d\n", hci_cmd_wait(HCI_OP_WRITE_SSP_MODE, ssp_on, 1));
    LOG("btusb: scan enable -> %d\n", hci_cmd_wait(HCI_OP_WRITE_SCAN_ENABLE, scan_page, 1));

    acl_rx_start();
    LOG("btusb: listo\n");
}

/* Se llama cada 100 ms desde el hilo principal */
static void worker_tick(void)
{
    static int load_wait, load_tries, save_wait, save_fails;
    int i, req;

    /* link keys: cargar al inicio (la memory card puede tardar en estar lista) */
    if (!g_keys_loaded) {
        if (load_wait > 0) {
            load_wait--;
        } else {
            int r = keys_load();

            if (r >= 0) {
                g_keys_loaded = 1;
                LOG("btusb: %d link keys cargadas\n", r);
            } else if (++load_tries >= 8) {
                g_keys_loaded = 1;
                LOG("btusb: sin memory card o sin keys, empiezo vacio\n");
            }
            load_wait = 10;
        }
    }

    /* pedidos de pairing que llegan por RPC */
    req = g_pair_req;
    if (req >= 0) {
        g_pair_req = -1;
        if (req > 0) {
            g_pairing = 1;
            g_pads.pairing = 1;
            g_pair_left = req * 10;
            LOG("btusb: pairing activo %d s\n", req);
        } else if (g_pairing) {
            pairing_stop();
        }
    }
    if (g_pairing) {
        if (--g_pair_left <= 0)
            pairing_stop();
        else if (g_inq_active && --g_inq_left <= 0)
            g_inq_active = 0;
        else if (!g_inq_active && !g_connecting && dev_free_count() > 0)
            start_inquiry();
    }

    /* conexion saliente que no termina */
    if (g_connecting && --g_connect_left <= 0) {
        hci_send_cmd(HCI_OP_CREATE_CONN_CANCEL, g_out_addr, 6);         /* Create Connection Cancel */
        g_connecting = 0;
        LOG("btusb: timeout de conexion\n");
    }

    /* pads que no toman la iniciativa */
    for (i = 0; i < MAX_PADS; i++) {
        bt_dev_t *dv = &g_dev[i];

        if (!dv->used || dv->wait <= 0 || --dv->wait > 0)
            continue;
        if (dv->state == ST_AUTH) {
            u8 h[2];

            LOG("btusb: pad %d no autentica, lo hago yo\n", i);
            dv->initiator = 1;
            h[0] = dv->handle;
            h[1] = dv->handle >> 8;
            hci_send_cmd(HCI_OP_AUTH_REQUESTED, h, 2);              /* Authentication Requested */
        } else if (dv->state == ST_ENC && !dv->rcid[0]) {
            LOG("btusb: pad %d no abre L2CAP, abro yo\n", i);
            l2cap_start(dv);
        }
    }

    /* guardar link keys nuevas en la memory card */
    if (g_keys_loaded && g_keys_dirty) {
        if (save_wait > 0) {
            save_wait--;
        } else if (keys_save() == 0) {
            save_fails = 0;
            LOG("btusb: link keys guardadas en la memory card\n");
        } else {
            save_wait = 30;
            if (save_fails++ < 3)
                LOG("btusb: no pude guardar las keys (reintento)\n");
        }
    }
}

static void bt_worker(void *arg)
{
    u8 rom;

    DelayThread(500 * 1000);                         /* que termine de enumerar */

    if (hci_cmd_wait(RTL_OP_READ_ROM_VERSION, NULL, 0) != 0) {
        LOG("btusb: rom_version fallo\n");
        ExitDeleteThread();
        return;
    }
    rom = g_last_evt[6];
    LOG("btusb: rom_version=%d\n", rom);

    if (rtl_build_image(rom) < 0 || rtl_download() < 0) {
        ExitDeleteThread();
        return;
    }
    LOG("btusb: firmware cargado (%d bytes)\n", g_img_len);

    DelayThread(1000 * 1000);                        /* el chip reinicia con el fw nuevo */
    LOG("btusb: HCI Reset -> %d\n", hci_cmd_wait(HCI_OP_RESET, NULL, 0));
    bt_hci_setup();

    while (g_devid >= 0) {
        worker_tick();
        DelayThread(100 * 1000);
    }
    ExitDeleteThread();
}

/* ---------- driver USB ---------- */

static int bt_probe(int devId)
{
    UsbDeviceDescriptor *d = sceUsbdScanStaticDescriptor(devId, NULL, USB_DT_DEVICE);

    if (!d) return 0;
    return d->idVendor == BT_VID && d->idProduct == BT_PID;
}

static int bt_connect(int devId)
{
    UsbEndpointDescriptor *ep = NULL;
    iop_thread_t t;
    int tid;

    if (g_devid >= 0) return -1;
    g_devid = devId;

    g_ep_ctrl = sceUsbdOpenPipe(devId, NULL);

    while ((ep = sceUsbdScanStaticDescriptor(devId, ep, USB_DT_ENDPOINT)) != NULL) {
        u8 type = ep->bmAttributes & 0x03;           /* 2=bulk, 3=interrupt */
        int dir_in = ep->bEndpointAddress & 0x80;

        if (type == 3 && dir_in)       g_ep_evt     = sceUsbdOpenPipe(devId, ep);
        else if (type == 2 && dir_in)  g_ep_acl_in  = sceUsbdOpenPipe(devId, ep);
        else if (type == 2 && !dir_in) g_ep_acl_out = sceUsbdOpenPipe(devId, ep);
        /* isocronos (SCO) ignorados */
    }

    if (g_ep_evt < 0 || g_ep_acl_in < 0 || g_ep_acl_out < 0) {
        LOG("btusb: faltan endpoints\n");
        g_devid = -1;
        return -1;
    }
    LOG("btusb: conectado (ctrl=%d evt=%d acl_in=%d acl_out=%d)\n",
        g_ep_ctrl, g_ep_evt, g_ep_acl_in, g_ep_acl_out);

    g_q_head = g_q_tail = g_q_busy = 0;
    g_aq_head = g_aq_tail = g_aq_busy = 0;
    g_acl_rx_on = 0;

    sceUsbdTransferPipe(g_ep_evt, g_evt_buf, sizeof(g_evt_buf), NULL, evt_cb, NULL);

    t.attr      = TH_C;
    t.option    = 0;
    t.thread    = bt_worker;
    t.stacksize = 0x2000;
    t.priority  = 0x28;
    tid = CreateThread(&t);
    if (tid > 0) StartThread(tid, NULL);
    return 0;
}

static int bt_disconnect(int devId)
{
    int i;

    if (devId != g_devid) return 0;
    g_devid = -1;
    g_ep_ctrl = g_ep_evt = g_ep_acl_in = g_ep_acl_out = -1;

    for (i = 0; i < MAX_PADS; i++)                   /* sin dongle no hay pads */
        if (g_dev[i].used)
            dev_release(&g_dev[i]);

    g_pairing = g_connecting = g_inq_active = 0;
    g_pads.pairing = 0;
    g_acl_rx_on = 0;
    LOG("btusb: dongle desconectado\n");
    return 0;
}

static UsbDriver g_drv = {
    NULL, NULL, "btusb", bt_probe, bt_connect, bt_disconnect
};

/* ---------- servidor RPC para el EE ---------- */

static SifRpcDataQueue_t  g_qd;
static SifRpcServerData_t g_sd;
static u8 g_rpc_in[64]   __attribute__((aligned(64)));
static u8 g_rpc_out[512] __attribute__((aligned(64)));

static void *rpc_handler(int fno, void *data, int size)
{
    u32 *in = (u32 *)data;
    u32 *out = (u32 *)g_rpc_out;
    int old;

    switch (fno) {
    case BTUSB_RPC_LOG: {
        u32 off = in[0], total, n;

        CpuSuspendIntr(&old);
        total = g_log_len;
        if (in[1] != g_log_epoch || off > total)
            off = 0;                                 /* el log dio la vuelta: arrancar de cero */
        n = total - off;
        if (n > 496) n = 496;
        out[0] = total;
        out[1] = n;
        out[2] = g_log_epoch;
        out[3] = off;
        memcpy(g_rpc_out + 16, g_log + off, n);
        CpuResumeIntr(old);
        break;
    }

    case BTUSB_RPC_GET_PADS:
        CpuSuspendIntr(&old);
        memcpy(g_rpc_out, &g_pads, sizeof(g_pads));
        CpuResumeIntr(old);
        break;

    case BTUSB_RPC_PAIR:
        g_pair_req = (int)in[0];
        out[0] = 1;
        break;

    case BTUSB_RPC_FORGET:
        CpuSuspendIntr(&old);
        g_nkeys = 0;
        g_pads.nkeys = 0;
        g_keys_dirty = 1;
        CpuResumeIntr(old);
        out[0] = 1;
        break;

    default:
        out[0] = 0;
        break;
    }
    return g_rpc_out;
}

static void rpc_thread(void *arg)
{
    sceSifInitRpc(0);
    sceSifSetRpcQueue(&g_qd, GetThreadId());
    sceSifRegisterRpc(&g_sd, BTUSB_RPC_ID, rpc_handler, g_rpc_in, NULL, NULL, &g_qd);
    sceSifRpcLoop(&g_qd);
}

int _start(int argc, char *argv[])
{
    iop_sema_t s;
    iop_thread_t rt;
    int rtid, i;

    s.attr    = 0;
    s.option  = 0;
    s.initial = 0;
    s.max     = 16;
    g_sema = CreateSema(&s);
    if (g_sema < 0) return MODULE_NO_RESIDENT_END;

    for (i = 0; i < MAX_PADS; i++)
        pad_publish(i, 0, NULL);                     /* sticks centrados, desconectados */

    rt.attr      = TH_C;
    rt.option    = 0;
    rt.thread    = rpc_thread;
    rt.stacksize = 0x1000;
    rt.priority  = 0x28;
    rtid = CreateThread(&rt);
    if (rtid > 0) StartThread(rtid, NULL);

    if (sceUsbdRegisterLdd(&g_drv) != 0) {
        LOG("btusb: no pude registrar el driver\n");
        return MODULE_NO_RESIDENT_END;
    }
    LOG("btusb: cargado\n");
    return MODULE_RESIDENT_END;
}
