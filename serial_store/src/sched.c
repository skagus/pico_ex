#include "sched.h"
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include <assert.h>

#define N 8

static struct
{
    uint32_t *sp;
    uint64_t deadline;
    int event;
    bool ready;
} tasks[N];

static uint32_t *root;
static unsigned count, current;
static volatile uint32_t pending;
extern void context_switch(uint32_t **old, uint32_t *next);
static void (*entries[N])(void);

static void boot_task(void)
{
    entries[current]();
    panic("task returned");
}

void task_add(void (*fn)(void), uint32_t *stack, unsigned words)
{
    assert(count < N && words >= 32);
    uint32_t *p = (uint32_t *)((uintptr_t)(stack + words) & ~7u);
    p -= 10;
    for (int i = 0; i < 10; i++)
        p[i] = 0;
    p[9] = (uintptr_t)boot_task | 1u;
    entries[count] = fn;
    p++;
    tasks[count].sp = p;
    tasks[count].ready = true;
    count++;
}

void yield(void)
{
    context_switch(&tasks[current].sp, root);
}

void event_trigger(unsigned id)
{
    assert(id < 32);
    uint32_t s = save_and_disable_interrupts();
    pending |= 1u << id;
    restore_interrupts(s);
    __sev();
}

static bool take(unsigned id)
{
    uint32_t s = save_and_disable_interrupts();
    bool b = pending & (1u << id);
    pending &= ~(1u << id);
    restore_interrupts(s);
    return b;
}

bool event_wait(unsigned id, uint64_t timeout)
{
    assert(id < 32);
    uint64_t end = timeout == UINT64_MAX ? UINT64_MAX : time_us_64() + timeout;
    while (!take(id))
    {
        if (time_us_64() >= end)
            return false;
        tasks[current].event = id;
        tasks[current].deadline = end;
        tasks[current].ready = false;
        yield();
    }
    return true;
}

void sleep_us_coop(uint64_t us)
{
    tasks[current].event = -1;
    tasks[current].deadline = time_us_64() + us;
    tasks[current].ready = false;
    yield();
}

void scheduler_run(void)
{
    while (1)
    {
        bool ran = false;
        for (current = 0; current < count; current++)
        {
            if (tasks[current].ready || time_us_64() >= tasks[current].deadline ||
                (tasks[current].event >= 0 && (pending & (1u << tasks[current].event))))
            {
                tasks[current].ready = true;
                context_switch(&root, tasks[current].sp);
                ran = true;
            }
        }
        if (!ran)
            sleep_us(100);
    }
}
