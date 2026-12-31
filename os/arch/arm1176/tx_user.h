#ifndef EM1D_TX_USER_H
#define EM1D_TX_USER_H

/* ThreadX configuration for Olympus DM-5 / LS-100 (EM1-D512, ARM1176JZF-S) */

#define TX_TIMER_TICKS_PER_SECOND       1000UL
#define TX_MAX_PRIORITIES               32
#define TX_MINIMUM_STACK                512
#define TX_TIMER_THREAD_STACK_SIZE      4096
#define TX_TIMER_THREAD_PRIORITY        0

#define TX_ENABLE_STACK_CHECKING        1
#define TX_ENABLE_VFP_SUPPORT           1
#define TX_THREAD_USER_EXTENSION        ULONG tx_thread_user_id;

/* Enable idle WFI inside _tx_thread_schedule loop */
#define EM1D_ENABLE_IDLE_WFI            1

/* Keep IRQ stack clean; avoid nested IRQ complexity on initial bring-up */
#define TX_DISABLE_PREEMPTION_THRESHOLD 0

#endif /* EM1D_TX_USER_H */
