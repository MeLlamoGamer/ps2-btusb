/*
 * btclient - cliente EE de btusb.irx (SIF RPC).
 * Para usarlo en tu kernel o en PS2Launcher copia: btclient.c, btclient.h y btusb_rpc.h
 * (y cambia el include de abajo si los pones en la misma carpeta).
 */
#ifndef BTCLIENT_H
#define BTCLIENT_H

#include "../include/btusb_rpc.h"

/* Conecta con el RPC del driver (btusb.irx ya cargado). 0 = ok, <0 = no se pudo. */
int btclient_init(int tries);

/* Copia el estado actual de los pads (ver btusb_rpc.h). 0 = ok. */
int btclient_get_pads(bt_pads_t *out);

/* Activa el modo pairing por "seconds" segundos (0 = cancelar). */
int btclient_pair(unsigned int seconds);

/* Borra todas las link keys guardadas. */
int btclient_forget(void);

/* Lee texto nuevo del log del driver en dst (dst debe tener al menos 512 bytes).
 * Devuelve la cantidad de bytes (0 si no hay nada nuevo), <0 si falla el RPC. */
int btclient_read_log(char *dst, int max);

#endif
