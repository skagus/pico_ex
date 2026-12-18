#pragma once

#include <stdint.h>
#include <stdbool.h>

void task_add(void (*fn)(void), uint32_t *stack, unsigned words);
void scheduler_run(void);
void yield(void);
void event_trigger(unsigned id);
bool event_wait(unsigned id, uint64_t timeout_us);
void sleep_us_coop(uint64_t us);
