/*
 * bttest - ELF minimo para probar btusb.irx sin el kernel.
 * Resetea el IOP, carga usbd.irx + btusb.irx (embebidos) y muestra
 * en pantalla el log del driver (leido por RPC), con scroll.
 */
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <sbv_patches.h>
#include <debug.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "../../client/btclient.h"

extern unsigned char usbd_irx[];
extern unsigned int  size_usbd_irx;
extern unsigned char btusb_irx[];
extern unsigned int  size_btusb_irx;

/* ---------- consola con scroll (la de debug.h no scrollea) ---------- */

#define CON_ROWS 26
#define CON_COLS 78

static char con_buf[CON_ROWS][CON_COLS + 1];
static int  con_row;        /* indice de la linea actual dentro del anillo */
static int  con_len;        /* largo de la linea actual */
static int  con_total;      /* lineas completas escritas hasta ahora */

static void con_newline(void)
{
    con_row = (con_row + 1) % CON_ROWS;
    con_len = 0;
    con_buf[con_row][0] = 0;
    con_total++;
}

static void con_redraw(void)
{
    int n = (con_total + 1 < CON_ROWS) ? con_total + 1 : CON_ROWS;
    int i;

    scr_clear();
    scr_setXY(0, 0);
    for (i = n - 1; i >= 0; i--) {
        const char *l = con_buf[(con_row - i + CON_ROWS) % CON_ROWS];
        if (i > 0) scr_printf("%s\n", l);
        else       scr_printf("%s", l);
    }
}

static void con_write(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n') {
            con_newline();
        } else {
            if (con_len >= CON_COLS) con_newline();
            con_buf[con_row][con_len++] = *s;
            con_buf[con_row][con_len] = 0;
        }
    }
    con_redraw();
}

static void con_printf(const char *fmt, ...)
{
    char tmp[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    con_write(tmp);
}

/* ---------- main ---------- */

static void delay(int n)
{
    while (n-- > 0)
        nopdelay();
}

static int load_irx(const char *name, void *buf, unsigned int size)
{
    int ret = 0;
    int id = SifExecModuleBuffer(buf, size, 0, NULL, &ret);

    con_printf("%s: id=%d ret=%d\n", name, id, ret);
    return id >= 0 && ret != 1;     /* ret 1 = MODULE_NO_RESIDENT_END (fallo) */
}

/* Modulos de la ROM (SIO2MAN + MCMAN) para que el driver pueda usar mc0: */
static void load_rom(const char *name)
{
    int id = SifLoadModule(name, 0, NULL);

    con_printf("%s: id=%d\n", name, id);
}

static void show_pad_changes(const bt_pads_t *now, bt_pads_t *prev)
{
    int i;

    for (i = 0; i < BTUSB_MAX_PADS; i++) {
        const bt_pad_t *a = &now->pad[i];
        bt_pad_t *b = &prev->pad[i];

        if (a->connected != b->connected) {
            con_printf("pad%d %s\n", i, a->connected ? "CONECTADO" : "desconectado");
        } else if (a->connected && (a->buttons != b->buttons || a->special != b->special)) {
            con_printf("pad%d btn=%04x sp=%d L(%d,%d) R(%d,%d) l2=%d r2=%d\n", i,
                       a->buttons, a->special, a->lx, a->ly, a->rx, a->ry, a->l2, a->r2);
        }
        *b = *a;
    }
}

int main(void)
{
    static bt_pads_t pads, prev;
    char tmp[512];
    u32 last_seq = 0xFFFFFFFF;
    int n;

    SifInitRpc(0);
    init_scr();
    con_buf[0][0] = 0;
    con_printf("bttest: reiniciando IOP...\n");

    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}
    SifInitRpc(0);
    sbv_patch_enable_lmb();

    load_rom("rom0:XSIO2MAN");
    load_rom("rom0:XMCMAN");
    if (!load_irx("usbd.irx", usbd_irx, size_usbd_irx)) goto hang;
    if (!load_irx("btusb.irx", btusb_irx, size_btusb_irx)) goto hang;

    if (btclient_init(300) < 0) {
        con_printf("No pude conectar al RPC del driver\n");
        goto hang;
    }
    con_printf("RPC ok. Enchufa el dongle si no lo hiciste.\n");

    btclient_pair(60);
    con_printf("Pairing 60 s: DS4 nuevo = Share+PS. Uno ya emparejado = boton PS.\n\n");

    for (;;) {
        int busy = 0;

        n = btclient_read_log(tmp, sizeof(tmp));
        if (n < 0) {
            con_printf("RPC error\n");
            break;
        }
        if (n > 0) {
            con_write(tmp);
            busy = 1;
        }
        if (btclient_get_pads(&pads) == 0 && pads.seq != last_seq) {
            last_seq = pads.seq;
            show_pad_changes(&pads, &prev);
            busy = 1;
        }
        if (!busy)
            delay(500);
    }

hang:
    SleepThread();
    return 0;
}
