/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * What tests/underrun_test.c looks up in tests/stub_card.c's library (dlsym).
 */
#ifndef THIMSY_STUB_CARD_H
#define THIMSY_STUB_CARD_H

/* What happens in the next wait; after it, STUB_PLAYS again (a period is played). */
enum stub_event { STUB_PLAYS, STUB_UNDERRUNS, STUB_GOES };

typedef struct {
    int opens, starts, polls, running;
    unsigned long queued, written, held_at_start;
} stub_info;

typedef void (*stub_play_fn)(unsigned long frames);
typedef void (*stub_next_fn)(enum stub_event event);
typedef stub_info (*stub_look_fn)(void);

void stub_play(unsigned long frames);
void stub_next(enum stub_event event);
stub_info stub_look(void);

#endif
