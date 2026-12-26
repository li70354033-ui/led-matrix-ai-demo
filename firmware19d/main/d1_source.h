#pragma once
#include "d1_power.h"

// This classifies observed traffic, not the type of appliance at the far end.
// Once SOF has been observed, disappearance may be host suspend. Never convert
// that session into a charger session. Require continuous monitor samples.
typedef struct {
    int64_t started, previous, quiet_since, active_since;
    bool cold_boot, host_seen;
} d1_source_monitor_t;

static inline d1_usb_state_t d1_source_step(d1_source_monitor_t *m, int64_t now, bool sof)
{
    bool gap = m->previous && (now <= m->previous || now-m->previous > 10000);
    m->previous=now;
    // The ESP-IDF 6.0.1 SOF hook initially reports true without a host.
    if (now-m->started < 20000) return D1_USB_UNKNOWN;
    if (gap) m->quiet_since=m->active_since=0;
    if (sof) {
        m->host_seen=true;
        m->quiet_since=0;
        if (!m->active_since) m->active_since=now;
        return now-m->active_since >= 50000 ? D1_USB_ACTIVE : D1_USB_UNKNOWN;
    }
    m->active_since=0;
    if (m->host_seen) return D1_USB_SUSPENDED;
    if (!m->cold_boot) return D1_USB_UNKNOWN;
    if (!m->quiet_since) m->quiet_since=now;
    return now-m->quiet_since >= 2000000 ? D1_USB_POWER_ONLY : D1_USB_UNKNOWN;
}

// The host can be declared present only by the standard USB monitor.
// Once active, check the age of two independent physical SOFs. Sampling
// around a tick boundary can give 1,1 or 2,0. Count hardware evidence,
// not runs of identical SDK indications. Never clear the driver's IRQ.
typedef struct {
    int64_t when, since, prior, moved;
    unsigned index;
    bool sdk, repeated, captured;
    uint32_t confirmed, conflicts, edge;
} d1_frame_monitor_t;

static inline bool d1_host_sample(d1_frame_monitor_t *f, int64_t t,
                                  bool sdk, unsigned index, bool was_active)
{
    unsigned delta=(index-f->index)&0x7ffu;
    int64_t dt=t-f->when;
    bool timely=f->when && dt>0 && dt<=1600;
    // D1-18: with 1 kHz CPU ticks a delayed tick may be followed by a
    // catch-up tick (e.g. 1800/200 us). The SDK tick hook can have spent
    // its allowance on earlier, non-consecutive misses. Keep a *positive*
    // observation of a bounded frame advance on the long tick, so the next
    // short tick can use the actual pair. Never grant a late SDK negative,
    // estimate unseen frame times, or shift the existing freshness limits.
    bool paired=was_active && sdk && f->when && dt>1600 && dt<=2200 &&
                delta>=1 && delta<=2;
    if ((!timely && !paired) || delta>2) f->since=f->prior=0;
    if (delta) {
        f->moved=t;
        if ((timely || paired) && delta<=2) {
            // Lower bound, not the time we noticed the SOF. If both of two
            // adjacent task ticks see the same index, some frames are sampled
            // as 2,0 instead of 1,1. Require two independent advances.
            f->prior=f->since;
            f->since=f->when;
            ++f->confirmed;
        }
    }
    // A valid repeating 2,0,2,0 cadence has a four-tick span. Keep the
    // latest evidence deadline unchanged, even during this alignment.
    bool fresh=f->prior && t-f->prior<=4500 && t-f->since<=2300;
    // No credit accumulates and no software edge renews either timestamp.
    // A single repeated index can only use an already observed, recent SOF.
    bool conflict=!sdk && was_active && timely && fresh && (delta || !f->repeated);
    f->repeated=!delta;
    // Independent stale-frame cut even if software still reports connected.
    bool stale=was_active && f->moved && t-f->moved>=3000;
    if (conflict) ++f->conflicts;
    bool active=(sdk || conflict) && !stale;
    if (!f->captured && was_active && (!sdk || stale)) {
        unsigned age=f->since && t-f->since<65535?(unsigned)(t-f->since):65535;
        f->edge=(delta<<16)|age|(stale?0x80000000u:0)|(!f->sdk?0x40000000u:0)|
            (!timely?0x20000000u:0)|(!fresh?0x10000000u:0);
        // SDK disagreements can continue after inhibition. Keep the first
        // actual loss of host proof, not a later harmless disagreement.
        if (!active) f->captured=true;
    }
    f->when=t;
    f->index=index;
    f->sdk=sdk;
    return active;
}
