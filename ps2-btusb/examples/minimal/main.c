/*
 * minimal - uso minimo de btclient.
 *
 * Resetea el IOP, carga el driver, abre 30 s de pairing y muestra en pantalla
 * el estado de los pads cada vez que cambia.
 */
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <sbv_patches.h>
#include <debug.h>
#include "../../client/btclient.h"

extern unsigned char usbd_irx[];
extern unsigned int  size_usbd_irx;
extern unsigned char btusb_irx[];
extern unsigned int  size_btusb_irx;

static void load_irx(void *irx, unsigned int size)
{
    int ret;

    SifExecModuleBuffer(irx, size, 0, NULL, &ret);
}

static void delay(int n)
{
    while (n-- > 0)
        nopdelay();
}

int main(void)
{
    bt_pads_t pads;
    unsigned int seq = 0xFFFFFFFF;
    int i;

    SifInitRpc(0);
    init_scr();

    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}
    SifInitRpc(0);
    sbv_patch_enable_lmb();

    /* Memory card: el driver guarda ahi las link keys (opcional, sin esto quedan en RAM) */
    SifLoadModule("rom0:XSIO2MAN", 0, NULL);
    SifLoadModule("rom0:XMCMAN", 0, NULL);

    /* usbd primero, despues el driver */
    load_irx(usbd_irx, size_usbd_irx);
    load_irx(btusb_irx, size_btusb_irx);

    if (btclient_init(300) < 0) {
        scr_printf("btusb no responde\n");
        SleepThread();
    }
    btclient_pair(30);            /* 30 s de pairing; un pad ya emparejado reconecta con el boton PS */

    for (;;) {
        if (btclient_get_pads(&pads) == 0 && pads.seq != seq) {
            seq = pads.seq;
            scr_clear();
            scr_setXY(0, 0);
            scr_printf("pairing: %s   keys guardadas: %d\n\n", pads.pairing ? "si" : "no", pads.nkeys);

            for (i = 0; i < BTUSB_MAX_PADS; i++) {
                const bt_pad_t *p = &pads.pad[i];

                if (!p->connected) {
                    scr_printf("pad %d: --\n", i);
                    continue;
                }
                /* p->buttons: 1 = presionado. Para libpad (activo en bajo): ~p->buttons */
                scr_printf("pad %d: btn=%04x L(%3d,%3d) R(%3d,%3d) L2=%3d R2=%3d\n", i,
                           p->buttons, p->lx, p->ly, p->rx, p->ry, p->l2, p->r2);
            }
        }
        delay(300);
    }
    return 0;
}
