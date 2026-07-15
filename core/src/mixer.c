#include "omi/mixer.h"

#include <stdlib.h>
#include <string.h>

omi_mixer *omi_mixer_create(void)
{
    omi_mixer *m = calloc(1, sizeof(*m));
    if (m == NULL) {
        return NULL;
    }
    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        m->talker[i].dec = omi_opus_decoder_create();
        if (m->talker[i].dec == NULL) {
            /* No half-built mixer: unwind the decoders already made and fail. */
            for (int j = 0; j < i; j++) {
                omi_opus_decoder_destroy(m->talker[j].dec);
            }
            free(m);
            return NULL;
        }
        omi_jitter_init(&m->talker[i].jb);
    }
    return m;
}

void omi_mixer_destroy(omi_mixer *m)
{
    if (m == NULL) {
        return;
    }
    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        omi_opus_decoder_destroy(m->talker[i].dec);
    }
    free(m);
}

/* Reset a talker slot to unclaimed, keeping its decoder (state cleared for the next owner). */
static void talker_release(omi_mixer_talker *t)
{
    omi_opus_decoder_reset(t->dec);
    omi_jitter_init(&t->jb);
    t->used = false;
    t->uid = 0;
    t->started = false;
    t->pushes = 0;
    t->idle_ticks = 0;
}

/* (Re-)prime a slot for a stream: fresh jitter buffer, nothing played yet. */
static void talker_prime(omi_mixer_talker *t, uint8_t uid, uint16_t session)
{
    t->used = true;
    t->uid = uid;
    t->session = session;
    t->started = false;
    t->pushes = 0;
    t->idle_ticks = 0;
    omi_jitter_init(&t->jb);
}

/* Return the talker for uid, claiming a free slot on first sight. NULL if the table is full.
 * A known uid arriving with a NEW session re-primes its slot (the sender rebooted: its seq
 * restarted, so the locked playout position and the decoder's PLC state are both stale). */
static omi_mixer_talker *talker_for(omi_mixer *m, uint8_t uid, uint16_t session)
{
    omi_mixer_talker *free_slot = NULL;
    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        if (m->talker[i].used && m->talker[i].uid == uid) {
            if (m->talker[i].session != session) {
                omi_opus_decoder_reset(m->talker[i].dec);
                talker_prime(&m->talker[i], uid, session);
            }
            return &m->talker[i];
        }
        if (!m->talker[i].used && free_slot == NULL) {
            free_slot = &m->talker[i];
        }
    }
    if (free_slot == NULL) {
        return NULL;   /* table full — caller reports, does not merge into an occupied slot */
    }
    talker_prime(free_slot, uid, session);
    return free_slot;
}

bool omi_mixer_push(omi_mixer *m, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *payload, uint8_t len)
{
    if (m == NULL || payload == NULL) {
        return false;
    }
    omi_mixer_talker *t = talker_for(m, originator, session);
    if (t == NULL) {
        return false;
    }
    if (!omi_jitter_push(&t->jb, seq, payload, len)) {
        return false;
    }
    t->pushes++;
    if (!t->started && t->pushes >= OMI_MIXER_START_DEPTH) {
        t->started = true;
    }
    return true;
}

/* Sum bus -> int16 with a soft knee, so several full-scale talkers don't hard-clip harshly. */
static int16_t soft_mix(int32_t s)
{
    const int32_t knee = 24000, ceil_ = 32000;
    int32_t a = s < 0 ? -s : s;
    if (a <= knee) {
        return (int16_t)s;
    }
    int32_t comp = knee + (a - knee) / 4;   /* 4:1 above the knee */
    if (comp > ceil_) {
        comp = ceil_;
    }
    return (int16_t)(s < 0 ? -comp : comp);
}

int omi_mixer_tick(omi_mixer *m, int16_t *out, unsigned *decodes, unsigned *conceals)
{
    if (m == NULL || out == NULL) {
        return -1;
    }

    int32_t bus[OMI_FRAME_SAMPLES];
    memset(bus, 0, sizeof(bus));
    int16_t tmp[OMI_FRAME_SAMPLES];
    int contributed = 0;
    unsigned dec_n = 0, con_n = 0;

    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        omi_mixer_talker *t = &m->talker[i];
        if (!t->used || !t->started) {
            continue;
        }
        uint8_t pl[OMI_VOICE_MAX_PAYLOAD];
        uint8_t pll = 0;
        omi_jb_status s = omi_jitter_pop(&t->jb, pl, &pll);
        if (s == OMI_JB_OK) {
            if (omi_opus_decode(t->dec, pl, pll, tmp) == OMI_FRAME_SAMPLES) {
                for (int k = 0; k < OMI_FRAME_SAMPLES; k++) bus[k] += tmp[k];
                contributed++;
                dec_n++;
            }
            t->idle_ticks = 0;
        } else if (s == OMI_JB_LOSS) {
            if (omi_opus_conceal(t->dec, tmp) == OMI_FRAME_SAMPLES) {
                for (int k = 0; k < OMI_FRAME_SAMPLES; k++) bus[k] += tmp[k];
                contributed++;
                con_n++;
            }
            t->idle_ticks = 0;
        } else { /* OMI_JB_UNDERRUN — talker produced nothing this tick */
            if (++t->idle_ticks > OMI_MIXER_IDLE_RECLAIM) {
                talker_release(t);   /* silent past the timeout → free the slot (self-heal) */
            }
        }
    }

    for (int k = 0; k < OMI_FRAME_SAMPLES; k++) {
        out[k] = soft_mix(bus[k]);
    }
    if (decodes)  *decodes  = dec_n;
    if (conceals) *conceals = con_n;
    return contributed;
}

int omi_mixer_active(const omi_mixer *m)
{
    if (m == NULL) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < OMI_MIXER_MAX_TALKERS; i++) {
        if (m->talker[i].used) n++;
    }
    return n;
}
