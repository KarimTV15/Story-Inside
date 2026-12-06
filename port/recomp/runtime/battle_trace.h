/* BISR 0.3.2: battle life cycle for the diagnostics (battle_trace.c) */
#pragma once
struct CPU;
void hle_battle_ctor(struct CPU *c);
void hle_battle_init3d(struct CPU *c);
void hle_battle_run(struct CPU *c);
void hle_battle_onvblank(struct CPU *c);
void hle_battle_queue_job(struct CPU *c);
void hle_battle_dtor(struct CPU *c);
