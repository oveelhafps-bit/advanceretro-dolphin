// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: o que o modo integrado pede ao console e que só compila em C (veja advanceretro.h). Escrito com ajuda de IA (AI-assisted).

#include "qemu/osdep.h"
#include "block/block.h"
#include "block/snapshot.h"
#include "crypto/init.h"
#include "exec/cpu-common.h"
#include "hw/xbox/eeprom_generation.h"
#include "migration/snapshot.h"
#include "qapi/error.h"
#include "qemu/cutils.h"
#include "system/runstate-action.h"
#include "system/runstate.h"
#include "advanceretro.h"

void ar_console_read(unsigned address, void *data, unsigned size)
{
    cpu_physical_memory_read(address, data, size);
}

void ar_console_off(void)
{
    shutdown_action = SHUTDOWN_ACTION_POWEROFF;
    qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_UI);
}

bool ar_console_new_eeprom(const char *path)
{
    qcrypto_init(&error_fatal);
    return xbox_eeprom_generate(path, XBOX_EEPROM_VERSION_R1);
}

static unsigned states_in(BlockDriverState *bs, const char *prefix)
{
    QEMUSnapshotInfo *list = NULL;
    int count = bdrv_snapshot_list(bs, &list);
    unsigned mask = 0;

    for (int i = 0; i < count; i++) {
        const char *rest;
        if (strstart(list[i].name, prefix, &rest)) {
            int slot = atoi(rest);
            if (slot >= 1 && slot <= 10) {
                mask |= 1u << slot;
            }
        }
    }
    g_free(list);
    return mask;
}

unsigned ar_console_states(const char *prefix)
{
    // o estado são duas metades: a memória do console num arquivo à parte (AR_STATES) e o disco rígido daquele momento
    BlockDriverState *memory = bdrv_lookup_bs(AR_STATES, NULL, NULL);
    BlockDriverState *disk = bdrv_lookup_bs("ide0-hd0", NULL, NULL);

    return memory && disk ? states_in(memory, prefix) & states_in(disk, prefix) : 0;
}

bool ar_console_save(const char *name, Error **errp)
{
    return save_snapshot(name, true, AR_STATES "-no", false, NULL, errp);
}

bool ar_console_load(const char *name, Error **errp)
{
    vm_stop(RUN_STATE_RESTORE_VM);
    return load_snapshot(name, AR_STATES "-no", false, NULL, errp);
}

static uint8_t *eeprom;

void ar_console_eeprom(unsigned char *data, unsigned size)
{
    eeprom = size == 256 ? data : NULL;
}

void ar_console_set_eeprom(const unsigned char *data)
{
    if (eeprom) {
        memcpy(eeprom, data, 256);
    }
}
