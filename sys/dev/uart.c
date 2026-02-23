// uart.c -  NS8250-compatible serial port
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//

#ifdef UART_TRACE
#define TRACE
#endif

#ifdef UART_DEBUG
#define DEBUG
#endif

#include "conf.h"
#include "misc.h"
#include "uart.h"
#include "devimpl.h"
#include "intr.h"
#include "heap.h"
#include "thread.h"
#include "console.h"

#include "error.h"

#include <stdint.h>

// COMPILE-TIME CONSTANT DEFINITIONS
//

#ifndef UART_RBUFSZ
#define UART_RBUFSZ 64
#endif

#ifndef UART_INTR_PRIO
#define UART_INTR_PRIO 1
#endif

#ifndef UART_DEVNAME
#define UART_DEVNAME "uart"
#endif


// INTERNAL TYPE DEFINITIONS
// 

struct uart_regs {
    union {
        char rbr; // DLAB=0 read
        char thr; // DLAB=0 write
        uint8_t dll; // DLAB=1
    };
    
    union {
        uint8_t ier; // DLAB=0
        uint8_t dlm; // DLAB=1
    };
    
    union {
        uint8_t iir; // read
        uint8_t fcr; // write
    };

    uint8_t lcr;
    uint8_t mcr;
    uint8_t lsr;
    uint8_t msr;
    uint8_t scr;
};

#define LCR_DLAB (1 << 7)
#define LSR_OE (1 << 1)
#define LSR_DR (1 << 0)
#define LSR_THRE (1 << 5)
#define IER_DRIE (1 << 0)
#define IER_THREIE (1 << 1)

// Simple fixed-size ring buffer

struct ringbuf {
    unsigned int hpos; // head of queue (from where elements are removed)
    unsigned int tpos; // tail of queue (where elements are inserted)
    char data[UART_RBUFSZ];
};

// UART device structure

struct uart_serial {
    struct serial base;
    volatile struct uart_regs * regs;
    int irqno;
    char opened;

    unsigned long rxovrcnt; ///< number of times OE was set
    
    struct condition rxbnotempty; ///< signalled when rxbuf becomes not empty
    struct condition txbnotfull;  ///< signalled when txbuf becomes not full

    struct ringbuf rxbuf;
    struct ringbuf txbuf;
};

// INTERNAL FUNCTION DEFINITIONS
//

static int uart_serial_open(struct serial * ser);
static void uart_serial_close(struct serial * ser);
static int uart_serial_recv(struct serial * ser, void * buf, unsigned int bufsz);
static int uart_serial_send(struct serial * ser, const void * buf, unsigned int bufsz);

static void uart_isr(int srcno, void * aux);

// Ring buffer (struct rbuf) functions

static void rbuf_init(struct ringbuf * rbuf);
static int rbuf_empty(const struct ringbuf * rbuf);
static int rbuf_full(const struct ringbuf * rbuf);
static void rbuf_putc(struct ringbuf * rbuf, char c);
static char rbuf_getc(struct ringbuf * rbuf);

// INTERNAL GLOBAL VARIABLES
//

static const struct serial_intf uart_serial_intf = {
    .blksz = 1,
    .open = &uart_serial_open,
    .close = &uart_serial_close,
    .recv = &uart_serial_recv,
    .send = &uart_serial_send
};

// EXPORTED FUNCTION DEFINITIONS
// 


void attach_uart(void * mmio_base, int irqno) {
    struct uart_serial * uart;

    trace("%s(%p,%d)", __func__, mmio_base, irqno);
    
    // UART0 is used for the console and should not be attached as a normal
    // device. It should already be initialized by console_init(). We still
    // register the device (to reserve the name uart0), but pass a NULL device
    // pointer, so that find_serial("uart", 0) returns NULL.
    if (mmio_base == (void*)UART0_MMIO_BASE) {
        register_device(UART_DEVNAME, DEV_SERIAL, NULL);
        return;
    }
    
    uart = kcalloc(1, sizeof(struct uart_serial));

    uart->regs = mmio_base;
    uart->irqno = irqno;
    uart->opened = 0;

    // Initialize condition variables. The ISR is registered when our interrupt
    // source is enabled in uart_serial_open().

    condition_init(&uart->rxbnotempty, "uart.rxnotempty");
    condition_init(&uart->txbnotfull, "uart.txnotfull");


    // Initialize hardware

    uart->regs->ier = 0;
    uart->regs->lcr = LCR_DLAB;
    // fence o,o ?
    uart->regs->dll = 0x01;
    uart->regs->dlm = 0x00;
    // fence o,o ?
    uart->regs->lcr = 0; // DLAB=0

    serial_init(&uart->base, &uart_serial_intf);
    register_device(UART_DEVNAME, DEV_SERIAL, uart);
}

/*
* open the uart serial device by initializing the uart ring buffer, reading rbr, enabling DRIE, and registering the isr 
*/
int uart_serial_open(struct serial * ser) {
    struct uart_serial* uart = (struct uart_serial*)ser;

    trace("%s()", __func__);

    if (uart->opened)
        return -EBUSY;
    
    // Reset receive and transmit buffers
    
    rbuf_init(&uart->rxbuf);
    rbuf_init(&uart->txbuf);

    // Read receive buffer register to flush any stale data in hardware buffer

    uart->regs->rbr; // forces a read because uart->regs is volatile

    // Enable interrupts when data ready (DR) status asserted

    // Clear error counters
    uart->rxovrcnt = 0;

    // Enable interrupts when data ready (DR) asserted
    uart->regs->ier = IER_DRIE;         

    enable_intr_source(uart->irqno, UART_INTR_PRIO, uart_isr, uart);
    uart->opened = 1;
    return 0;
}

/*
* close the uart serial device by clearing ier, drains rbr and disabling uart interrupt
*/
void uart_serial_close(struct serial * ser) {
    struct uart_serial* uart = (struct uart_serial*)ser;

    trace("%s()", __func__);

    // FIXME your code goes here
    if(!ser) return;
    if (!uart->opened) return;

    uart->regs->ier = 0;
    (void)uart->regs->rbr;      
    disable_intr_source(uart->irqno);
    uart->opened = 0;
}

/*
* uart serial receive function
* condition wait until the rxbuf is not empty 
* then copy bytes from rxbuf to the the given buffer
*/
int uart_serial_recv(struct serial *ser, void *buf, unsigned int bufsz) {
    struct uart_serial* uart = (struct uart_serial*)ser;
    char *dst = buf;
    unsigned int n = 0;

    if (!uart->opened) return -EINVAL;
    if (bufsz == 0)     return 0;
    if (!ser || !buf) return -EINVAL;

    while (n < bufsz) {
        int pie = disable_interrupts();
        if (!rbuf_empty(&uart->rxbuf)) {
            dst[n++] = rbuf_getc(&uart->rxbuf);
            // Re-enable DRIE after removing a byte in case it was disabled when buffer was full
            // The ISR will disable it again if buffer becomes full
            uart->regs->ier |= IER_DRIE;
            restore_interrupts(pie);
            continue;
        }

        // Wait with interrupts disabled to avoid race with ISR
        // condition_wait will handle interrupt state properly
        while(rbuf_empty(&uart->rxbuf))
            condition_wait(&uart->rxbnotempty);
        // After wait returns, buffer should not be empty, but check anyway
        if (!rbuf_empty(&uart->rxbuf)) {
            dst[n++] = rbuf_getc(&uart->rxbuf);
        }
        restore_interrupts(pie);
    }
    return (int)n;
}

/*
* Uart serial send function
* condition wait if txbuf is full
* copy bytes from the given buf to the txbuf to send out
*/
int uart_serial_send(struct serial *ser, const void *buf, unsigned int bufsz) {
    struct uart_serial* uart = (struct uart_serial*)ser;
    unsigned int n = 0;

    if (!uart->opened) return -EINVAL;
    if (bufsz == 0)     return 0; // not an error, just read nothing
    if (buf == 0 || ser == 0) return -EINVAL; 

    while (n < bufsz) {
        int pie = disable_interrupts();

        // Wait with interrupts disabled to avoid race with ISR
        // condition_wait will handle interrupt state properly
        while(rbuf_full(&uart->txbuf)) {
            condition_wait(&uart->txbnotfull);
        }

        // Copy as many bytes as we can without filling the buffer
        while(!rbuf_full(&uart->txbuf) && n < bufsz) {
            rbuf_putc(&uart->txbuf, ((const char*)buf)[n++]);
        }
        
        // Enable THRE interrupt to start transmission
        uart->regs->ier |= IER_THREIE;
        restore_interrupts(pie);
    }
    return (int)n;
}

/*
* uart isr
* if DR=1 and rxbuf is not full, copy bytes from rbr to rxbuf and condition broadcast
* if THRE=1 and txbuf is not empty, copy bytes from txbuf to thr and condition broadcast
* enabling/disabling DRIE/THREIE depending on the ring buffer condition
*/
void uart_isr(int srcno, void *aux) {
    struct uart_serial *uart = aux;

    uint8_t lsr = uart->regs->lsr;

    if ((lsr & LSR_DR) && !rbuf_full(&uart->rxbuf)) {
        char c = uart->regs->rbr;          
        rbuf_putc(&uart->rxbuf, c);
        condition_broadcast(&uart->rxbnotempty);
    }

    if ((lsr & LSR_THRE) && !rbuf_empty(&uart->txbuf)) {
        uart->regs->thr = rbuf_getc(&uart->txbuf);
        condition_broadcast(&uart->txbnotfull);
    }

    if (rbuf_full(&uart->rxbuf))
        uart->regs->ier &= ~IER_DRIE;  
    else
        uart->regs->ier |=  IER_DRIE; 

    if (rbuf_empty(&uart->txbuf))
        uart->regs->ier &= ~IER_THREIE; 
    else
        uart->regs->ier |=  IER_THREIE;

}


void rbuf_init(struct ringbuf * rbuf) {
    rbuf->hpos = 0;
    rbuf->tpos = 0;
}

int rbuf_empty(const struct ringbuf * rbuf) {
    return (rbuf->hpos == rbuf->tpos);
}


int rbuf_full(const struct ringbuf * rbuf) {
    return (rbuf->tpos - rbuf->hpos == UART_RBUFSZ);
}


void rbuf_putc(struct ringbuf * rbuf, char c) {
    uint_fast16_t tpos;

    tpos = rbuf->tpos;
    rbuf->data[tpos % UART_RBUFSZ] = c;
    asm volatile ("" ::: "memory");
    rbuf->tpos = tpos + 1;
}

char rbuf_getc(struct ringbuf * rbuf) {
    uint_fast16_t hpos;
    char c;

    hpos = rbuf->hpos;
    c = rbuf->data[hpos % UART_RBUFSZ];
    asm volatile ("" ::: "memory");
    rbuf->hpos = hpos + 1;
    return c;
}

// The functions below provide polled uart input and output for the console.

#define UART0 (*(volatile struct uart_regs*)UART0_MMIO_BASE)

void console_device_init(void) {
    UART0.ier = 0x00;

    // Configure UART0. We set the baud rate divisor to 1, the lowest value,
    // for the fastest baud rate. In a physical system, the actual baud rate
    // depends on the attached oscillator frequency. In a virtualized system,
    // it doesn't matter.
    
    UART0.lcr = LCR_DLAB;
    UART0.dll = 0x01;
    UART0.dlm = 0x00;

    // The com0_putc and com0_getc functions assume DLAB=0.

    UART0.lcr = 0;
}

void console_device_putc(char c) {
    // Spin until THR is empty
    while (!(UART0.lsr & LSR_THRE))
        continue;

    UART0.thr = c;
}

char console_device_getc(void) {
    // Spin until RBR contains a byte
    while (!(UART0.lsr & LSR_DR))
        continue;
    
    return UART0.rbr;
}