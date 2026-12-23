/*
 * hold_confirm.h - "hold for some seconds, let go, then confirm" for an action that cannot be undone (factory reset).
 *
 * A pure state machine: no drawing, no clock of its own, no I/O.  The main loop feeds it the finger and what else
 * happened; only HC_SENT means "do it now", and it is reached in one way: a hold kept to the end without a break, the
 * finger lifted, then a separate tap on the confirm button inside its time.  Everything else goes back to HC_IDLE.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ZWRT_DEVUI_HOLD_CONFIRM_H
#define ZWRT_DEVUI_HOLD_CONFIRM_H

#include <stdint.h>

#define HC_HOLD_MS     5000   /* the finger stays this long */
#define HC_STEP_MAX_MS 100    /* a loop that stood still counts as this much holding: a stall never completes a hold */
#define HC_GUARD_MS    700    /* taps this soon after the confirm step appears are not meant for it */
#define HC_CONFIRM_MS  10000  /* no answer: back to the start */
#define HC_SENT_MS     30000  /* sent and no answer */
#define HC_DONE_MS     90000  /* accepted, yet still running */

enum { HC_IDLE, HC_HOLD, HC_LIFT, HC_CONFIRM, HC_SENT, HC_DONE };

typedef struct {
    int      st;
    uint32_t held;       /* ms held so far */
    uint32_t at;         /* the last step of a hold, or when the state began */
} hold_confirm_t;

static inline void hc_reset(hold_confirm_t *h) { h->st = HC_IDLE; h->held = 0; h->at = 0; }

/* Screen off, lock, another page or a dialog on top, a second touch, no longer allowed: anything not yet sent stops.
 * 1 when something was under way. */
static inline int hc_cancel(hold_confirm_t *h)
{
    if (h->st == HC_IDLE || h->st >= HC_SENT) return 0;
    hc_reset(h);
    return 1;
}

/* The finger landed on the hold button. */
static inline int hc_press(hold_confirm_t *h, uint32_t now)
{
    if (h->st != HC_IDLE) return 0;
    h->st = HC_HOLD; h->held = 0; h->at = now;
    return 1;
}

/* The finger as it is now (inside: still on the button), every loop.  1 when the state changed. */
static inline int hc_finger(hold_confirm_t *h, int down, int inside, uint32_t now)
{
    if (h->st == HC_HOLD) {
        uint32_t dt = now - h->at;
        if (!down || !inside) { hc_reset(h); return 1; }
        h->held += dt > HC_STEP_MAX_MS ? HC_STEP_MAX_MS : dt;
        h->at = now;
        if (h->held >= HC_HOLD_MS) { h->st = HC_LIFT; h->held = HC_HOLD_MS; return 1; }
    } else if (h->st == HC_LIFT && !down) {
        h->st = HC_CONFIRM; h->at = now;
        return 1;
    }
    return 0;
}

/* A tap on the confirm button.  1: send it, exactly once. */
static inline int hc_confirm(hold_confirm_t *h, uint32_t now)
{
    if (h->st != HC_CONFIRM || now - h->at < HC_GUARD_MS || now - h->at >= HC_CONFIRM_MS) return 0;
    h->st = HC_SENT; h->at = now;
    return 1;
}

/* The backend's answer. */
static inline void hc_answer(hold_confirm_t *h, int ok, uint32_t now)
{
    if (h->st != HC_SENT) return;
    if (ok) { h->st = HC_DONE; h->at = now; }
    else hc_reset(h);
}

/* Time passing, every loop.  0, or the state that ran out (now HC_IDLE). */
static inline int hc_tick(hold_confirm_t *h, uint32_t now)
{
    int st = h->st;
    uint32_t age = now - h->at;
    if ((st == HC_CONFIRM && age >= HC_CONFIRM_MS) || (st == HC_SENT && age >= HC_SENT_MS) ||
        (st == HC_DONE && age >= HC_DONE_MS)) { hc_reset(h); return st; }
    return 0;
}

static inline int hc_percent(const hold_confirm_t *h) { return (int)(h->held * 100 / HC_HOLD_MS); }

#endif /* ZWRT_DEVUI_HOLD_CONFIRM_H */
