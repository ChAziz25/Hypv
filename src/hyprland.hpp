#pragma once

struct our_state;

void hyprland_init(struct our_state *state);
void hyprland_handle(struct our_state *state);
void hyprland_cleanup(struct our_state *state);
