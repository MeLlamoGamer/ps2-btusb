#include <kernel.h>
#include <sifrpc.h>
#include <string.h>
#include "btclient.h"

static SifRpcClientData_t g_cd;
static unsigned char g_sbuf[64]  __attribute__((aligned(64)));
static unsigned char g_rbuf[512] __attribute__((aligned(64)));
static unsigned int g_log_off, g_log_epoch;

static void delay(int n)
{
    while (n-- > 0)
        nopdelay();
}

int btclient_init(int tries)
{
    int i;

    g_cd.server = NULL;
    for (i = 0; i < tries && g_cd.server == NULL; i++) {
        if (SifBindRpc(&g_cd, BTUSB_RPC_ID, 0) < 0)
            return -1;
        if (g_cd.server == NULL)
            delay(2000);
    }
    return g_cd.server ? 0 : -1;
}

int btclient_get_pads(bt_pads_t *out)
{
    if (SifCallRpc(&g_cd, BTUSB_RPC_GET_PADS, 0, g_sbuf, 4, g_rbuf, 128, NULL, NULL) < 0)
        return -1;
    memcpy(out, g_rbuf, sizeof(*out));
    return 0;
}

int btclient_pair(unsigned int seconds)
{
    *(unsigned int *)g_sbuf = seconds;
    if (SifCallRpc(&g_cd, BTUSB_RPC_PAIR, 0, g_sbuf, 4, g_rbuf, 16, NULL, NULL) < 0)
        return -1;
    return 0;
}

int btclient_forget(void)
{
    *(unsigned int *)g_sbuf = 0;
    if (SifCallRpc(&g_cd, BTUSB_RPC_FORGET, 0, g_sbuf, 4, g_rbuf, 16, NULL, NULL) < 0)
        return -1;
    return 0;
}

int btclient_read_log(char *dst, int max)
{
    unsigned int *s = (unsigned int *)g_sbuf;
    unsigned int *r = (unsigned int *)g_rbuf;
    unsigned int n;

    if (max < 497)
        return -1;
    s[0] = g_log_off;
    s[1] = g_log_epoch;
    if (SifCallRpc(&g_cd, BTUSB_RPC_LOG, 0, g_sbuf, 8, g_rbuf, 512, NULL, NULL) < 0)
        return -1;

    n = r[1];
    if (n > 496) n = 496;
    g_log_epoch = r[2];
    g_log_off = r[3] + n;
    memcpy(dst, g_rbuf + 16, n);
    dst[n] = 0;
    return (int)n;
}
