#pragma once

struct our_state;

void pulse_init(struct our_state *state);
void pulse_handle(struct our_state *state);
void pulse_cleanup(struct our_state *state);
