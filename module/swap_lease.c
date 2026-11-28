/* SPDX-License-Identifier: GPL-3.0-or-later
 * The host obtains the device lease. This registry handles two threads
 * using that same binding. Its lock covers only stack-record insertion and
 * removal. No allocation, I/O or host callback runs in the critical section.
 */
#include "swap_internal.h"
#include <stdatomic.h>

static atomic_flag registry_lock = ATOMIC_FLAG_INIT;
static SwapLease *active;

static void lock_registry(void)
{
    while (atomic_flag_test_and_set_explicit(&registry_lock, memory_order_acquire)) {}
}

int swap_enter(SwapLease *lease, const IfsFsHostRuntimeV2 *host, int writing)
{
    if (!ifs_fs_host_v2_valid(host)) return IFS_FS_INVALID;
    if (writing && (host->capabilities & IFS_FS_HOST_READ_ONLY)) return IFS_FS_ACCESS;
    if (swap_cancelled(host)) return IFS_FS_BUSY;
    lock_registry();
    for (const SwapLease *other = active; other; other = other->next) {
        if (other->key == host->context && (writing || other->writing)) {
            atomic_flag_clear_explicit(&registry_lock, memory_order_release);
            return IFS_FS_BUSY;
        }
    }
    *lease = (SwapLease){.key=host->context, .writing=writing, .registered=1, .next=active};
    active = lease;
    atomic_flag_clear_explicit(&registry_lock, memory_order_release);
    return IFS_FS_OK;
}

void swap_leave(SwapLease *lease)
{
    if (!lease->registered) return;
    lock_registry();
    SwapLease **link = &active;
    while (*link != lease) link = &(*link)->next;
    *link = lease->next;
    lease->registered = 0;
    atomic_flag_clear_explicit(&registry_lock, memory_order_release);
}
