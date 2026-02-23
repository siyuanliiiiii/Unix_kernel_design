// timer.c - A timer system
// 
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//


#ifdef TIMER_TRACE
#define TRACE
#endif

#ifdef TIMER_DEBUG
#define DEBUG
#endif

#include "timer.h"
#include "thread.h"
#include "riscv.h"
#include "misc.h"
#include "intr.h"
#include "conf.h"
#include "see.h" // for set_stcmp

#include <stddef.h>

// EXPORTED GLOBAL VARIABLE DEFINITIONS
// 

char timer_initialized = 0;

// INTERNVAL GLOBAL VARIABLE DEFINITIONS
//

static struct alarm * sleep_list;

// INTERNAL FUNCTION DECLARATIONS
//

// EXPORTED FUNCTION DEFINITIONS
//

void timer_init(void) {
    set_stcmp(UINT64_MAX);
    timer_initialized = 1;
    
    uint64_t now = rdtime();
    set_stcmp(now + TIMER_FREQ / 100);
    csrs_sie(RISCV_SIE_STIE);
}

/*
* alarm initialization
* initialize the twake to the proper time
* set next alarm to NULL
* initialize the alarm condition
*/
void alarm_init(struct alarm * al, const char * name) {
    // FIXME your code goes here
    al->twake = rdtime();          
    al->next  = NULL;
    condition_init(&al->cond, name);
}

/*
* alarm sleep function
* Check the alarm sleep duration
* add alarm to sleep_list and update the twake for next wake-up
*/
void alarm_sleep(struct alarm * al, unsigned long long tcnt) {
    unsigned long long now;
    struct alarm * prev;
    int pie;

    now = rdtime();

    if (UINT64_MAX - al->twake < tcnt)
        al->twake = UINT64_MAX;
    else
        al->twake += tcnt;
    
    if (al->twake < now)
        return;
    
    // FIXME your code goes here
    pie = disable_interrupts();

    if (sleep_list == NULL || al->twake < sleep_list->twake) {
        al->next = sleep_list;
        sleep_list = al;
        set_stcmp(al->twake);
    } else {
        prev = sleep_list;
        while (prev->next != NULL && prev->next->twake <= al->twake)
            prev = prev->next;
        al->next = prev->next;
        prev->next = al;
    }
    restore_interrupts(pie);
    csrs_sie(RISCV_SIE_STIE); // enable the timer interrupt
    
    // Wait until wake time - disable interrupts before loop since condition_wait must be called
    // with interrupts disabled to avoid race with timer ISR
    int pie_wait = disable_interrupts();
    while (rdtime() < al->twake) {
        condition_wait(&al->cond);  // Restores interrupt state when it returns
    }
    restore_interrupts(pie_wait);
}

// Resets the alarm so that the next sleep increment is relative to the time
// alarm_reset is called.

void alarm_reset(struct alarm * al) {
    al->twake = rdtime();
}

void alarm_sleep_sec(struct alarm * al, unsigned int sec) {
    alarm_sleep(al, sec * TIMER_FREQ);
}

void alarm_sleep_ms(struct alarm * al, unsigned long ms) {
    alarm_sleep(al, ms * (TIMER_FREQ / 1000));
}

void alarm_sleep_us(struct alarm * al, unsigned long us) {
    alarm_sleep(al, us * (TIMER_FREQ / 1000 / 1000));
}

void sleep_sec(unsigned int sec) {
    sleep_ms(1000UL * sec);
}

void sleep_ms(unsigned long ms) {
    sleep_us(1000UL * ms);
}

void sleep_us(unsigned long us) {
    struct alarm al;

    alarm_init(&al, "sleep");
    alarm_sleep_us(&al, us);
}

/*
* timer isr
* waking up all threads waiting for said alarm conditions and update the sleep_list
*/
void handle_timer_interrupt(void) {
    struct alarm * head = sleep_list;
    struct alarm * next;
    uint64_t now;
    uint64_t next_timer;

    now = rdtime();

    trace("[%lu] %s()", now, __func__);
    debug("[%lu] mtcmp = %lu", now, rdtime());

    // FIXME your code goes here
    while (head != NULL && head->twake <= now) {
        next = head->next;

        sleep_list = next;
        head->next = NULL;
        condition_broadcast(&head->cond);
        head = sleep_list;
    }

    if (sleep_list != NULL) {
        next_timer = sleep_list->twake;
    } else {
        //csrc_sie(RISCV_SIE_STIE);
        next_timer = now + TIMER_FREQ / 100;
    }
    
    set_stcmp(next_timer);
    csrs_sie(RISCV_SIE_STIE);
}