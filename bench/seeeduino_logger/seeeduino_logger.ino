/* Seeeduino V4.2 logger: INA219 meter, event generator and time reference for the sleep-selection bench.
   Section and table numbers in the comments refer to the ATmega328P data sheet, Atmel 8271D-AVR-05/11. */
#include <Arduino.h>
#include <string.h>
#include <stdlib.h>
#include <util/delay.h>

/* Everything runs on Timer1 at 16 MHz, so TPU is timer ticks per microsecond and the delays below are in
   those ticks. */
#define TPU             16UL
#define LEAD_TICKS      (16UL * TPU)  /* arming takes about 100 cycles from reading the timer to OCR1A (simulated);
                                        16 us is 256 cycles, room for a compiler that makes slower code */
#define PULSE_TICKS     (4UL * TPU)
#define ARM_WINDOW      (65536L - 512L)
#define HALF            0x8000U
#define POLL_TICKS      (1000UL * TPU)
#define GUARD_TICKS     (1000UL * TPU)
#define HOLD_TICKS      (50000UL * TPU)
#define BACKOFF_TICKS   (100000UL * TPU)  /* a meter that does not answer is tried again after 100 ms */
#define TWI_SPIN        2000U     /* about 1 ms of waiting for TWINT; a byte at 400 kHz takes 23 us */
#define SYNC_LAT_TICKS  82U       /* cycles from a SYNC edge to INT0's timer read: 78 in simavr for the Arduino IDE */
#define SLEEP_LAT_TICKS 74U       /* build, 70 for SLEEP, plus the 4-cycle interrupt response simavr leaves out (§7.7.1) */

#define INA_REG_CONFIG  0x00
#define INA_REG_SHUNT   0x01
#define INA_REG_BUS     0x02
#define INA_REG_POWER   0x03
#define INA_REG_CURRENT 0x04
#define INA_REG_CAL     0x05
#define INA_BUS_CNVR    0x0002u   /* INA219 datasheet: Bus Voltage Register bit 1 CNVR */

#define TW_START        0x08      /* Table 22-2: START transmitted */
#define TW_REP_START    0x10      /* Table 22-2: repeated START transmitted */
#define TW_MT_SLA_ACK   0x18      /* Table 22-2: SLA+W transmitted, ACK received */
#define TW_MT_DATA_ACK  0x28      /* Table 22-2: data byte transmitted, ACK received */
#define TW_MR_SLA_ACK   0x40      /* Table 22-3: SLA+R transmitted, ACK received */
#define TW_MR_DATA_ACK  0x50      /* Table 22-3: data byte received, ACK returned */
#define TW_MR_DATA_NACK 0x58      /* Table 22-3: data byte received, NOT ACK returned */

/* Buffer sizes: the timestamp ring, the queue of events waiting to fire, the trace queue, the boundary
   offsets, the serial input and the longest command line. */
#define RING            48
#define EVQ             8
#define TRQ             64
#define BOUNDS          64
#define RXQ             128
#define LINE_MAX        96
#define RX_MARK         0xFF      /* stands in the input ring where a received byte was lost */

/* One timestamp waiting to go out on the serial port: which signal, and when. */
struct cap { uint8_t ch; uint32_t t; };

/* The upper 16 bits of our 32-bit time, counted by the Timer1 overflow interrupt. */
static volatile uint16_t ovf_hi;
static volatile struct cap ring[RING];
static volatile uint8_t r_head, r_tail;
static volatile uint32_t r_drop, late_events, skipped, ev_index;

static volatile uint32_t evq[EVQ];
static volatile uint8_t evq_head, evq_tail;
static volatile uint8_t ev_state;
static volatile uint32_t ev_target;

static volatile uint16_t trace_p0;
static volatile uint16_t sync_count;
static volatile uint32_t sync_prev;
static volatile uint32_t cal_iv;      /* latest SYNC interval, handed from INT0 to the main loop */
static volatile uint8_t cal_new;
static volatile int16_t scale_delta;   /* Q16 ticks per us beyond 16; |d| <= 16384 by the 1/64 window */
static uint32_t cal_sum;
static uint8_t cal_n;
static volatile uint16_t tr_k[TRQ];
static volatile uint16_t tr_off[TRQ];
static volatile uint8_t tr_head, tr_tail;

static volatile uint16_t bound_off[BOUNDS];
static volatile uint8_t bound_n, bound_i, bound_hold, mode_bound, have_last, have_guard;
static volatile uint32_t bound_guard, bound_last, bound_gap;

static volatile uint16_t rand_left;
static uint32_t rand_next, rand_x, rand_lo, rand_hi;

static volatile uint8_t rxq[RXQ];
static volatile uint8_t rx_head, rx_tail, rx_lost;

static uint8_t ina_addr = 0x45;
static uint8_t logging;
static uint32_t last_poll, poll_wait = POLL_TICKS;
static uint16_t twi_fail;
static char line[LINE_MAX];
static uint8_t n_line, line_long, line_bad;

/* Ring index arithmetic without division: the ATmega328P has no divide instruction,
   and a % on a non-power-of-two size costs a few hundred cycles inside an interrupt. */
static inline uint8_t next_i(uint8_t i, uint8_t size) {
  return (uint8_t)(i + 1 == size ? 0 : i + 1);
}

/* The current 32-bit time. If the timer has just overflowed and the interrupt has not run yet, we add the
   missing overflow ourselves. Call it with interrupts off. */
static uint32_t now_locked(void) {
  uint16_t lo = TCNT1;
  uint16_t hi = ovf_hi;
  if ((TIFR1 & _BV(TOV1)) && lo < HALF) {
    hi++;
  }
  return ((uint32_t)hi << 16) | lo;
}

/* The same, safe to call with interrupts on. */
static uint32_t now32(void) {
  uint8_t s = SREG;
  cli();
  uint32_t t = now_locked();
  SREG = s;
  return t;
}

/* Puts a timestamp in the ring for the main loop to print. When the ring is full the new entry is dropped
   and counted, and the S line reports the count. */
static void push(uint8_t ch, uint32_t t) {
  uint8_t n = next_i(r_head, RING);
  if (n == r_tail) {
    r_drop++;
    return;
  }
  ring[r_head].ch = ch;
  ring[r_head].t = t;
  r_head = n;
}

/* Stops the event output and makes sure the EVENT pin is low. */
static void pin_low_locked(void) {
  TIMSK1 &= (uint8_t)~_BV(OCIE1A);
  TCCR1A = _BV(COM1A1);   /* Table 16-1: COM1A1:0 = 10, clear OC1A on compare match */
  TCCR1C = _BV(FOC1A);    /* §16.11.3: FOC1A forces a compare match on OC1A without an interrupt */
  ev_state = 0;
}

/* Arms the next queued event on Timer1's compare unit, so the hardware raises EVENT at exactly the right
   tick. An event that is already too close goes out as soon as it can and is counted as late. One that is
   still far off waits, and the overflow and compare B interrupts try again later. */
static void arm_locked(void) {
  if (ev_state != 0 || evq_head == evq_tail) {
    return;
  }
  uint32_t now = now_locked();
  uint32_t t = evq[evq_tail];
  int32_t dist = (int32_t)(t - now);
  if (dist < (int32_t)LEAD_TICKS) {
    late_events++;   /* cannot go out at the time asked for: it goes out now + LEAD, and X,0 says when */
    t = now + LEAD_TICKS;
    dist = (int32_t)LEAD_TICKS;
  }
  if (dist >= ARM_WINDOW) {
    return;
  }
  ev_target = t;
  TCCR1A = _BV(COM1A1);   /* Table 16-1: COM1A1:0 = 10, clear OC1A on compare match */
  TCCR1C = _BV(FOC1A);    /* §16.11.3: force OC1A low, so the match below always makes a rising edge */
  OCR1A = (uint16_t)t;
  TCCR1A = _BV(COM1A1) | _BV(COM1A0);   /* Table 16-1: COM1A1:0 = 11, set OC1A on compare match */
  TIFR1 = _BV(OCF1A);
  TIMSK1 |= _BV(OCIE1A);
  ev_state = 1;
}

/* Adds an event time to the queue and arms it if nothing is armed yet. */
static void queue_locked(uint32_t t) {
  uint8_t n = next_i(evq_head, EVQ);
  if (n == evq_tail) {
    late_events++;
    return;
  }
  evq[evq_head] = t;
  evq_head = n;
  arm_locked();
}

/* How many events are waiting. */
static uint8_t queued_locked(void) {
  uint8_t d = (uint8_t)(evq_head - evq_tail);
  return evq_head >= evq_tail ? d : (uint8_t)(d + EVQ);
}

/* Counts overflows for the upper half of the time, and arms an event that has come within reach. */
ISR(TIMER1_OVF_vect) {
  ovf_hi++;
  arm_locked();
}

/* Compare B fires halfway around the timer, which gives a far-off event a second chance to be armed. */
ISR(TIMER1_COMPB_vect) {
  arm_locked();
}

/* Fires twice per event. On the first match the hardware has just raised EVENT, so we set up the fall and
   log the event. On the second the pulse is over and we arm the next one. */
ISR(TIMER1_COMPA_vect) {
  if (ev_state == 1) {
    /* The rising edge already happened in hardware. Program the falling edge
       before the slow work: clear mode first, then a compare value read from
       the running timer, so the match cannot pass while the mode is still set. */
    TCCR1A = _BV(COM1A1);   /* Table 16-1: COM1A1:0 = 10, clear OC1A on compare match */
    uint16_t fall = (uint16_t)(TCNT1 + PULSE_TICKS);
    OCR1A = fall;
    if ((int16_t)(TCNT1 - fall) >= 0) {
      TCCR1C = _BV(FOC1A);   /* §16.11.3: the match was already passed, so force OC1A low now */
    }
    push(0, ev_target);
    ev_index++;
    evq_tail = next_i(evq_tail, EVQ);
    ev_state = 2;
  } else {
    TIMSK1 &= (uint8_t)~_BV(OCIE1A);
    ev_state = 0;
    arm_locked();
  }
}

/* DONE from the DUT, caught by the input-capture unit, so its timestamp is exact. In bound mode a DONE
   also ends the hold and starts the guard time before the next aimed event. */
ISR(TIMER1_CAPT_vect) {
  uint16_t lo = ICR1;
  uint16_t hi = ovf_hi;
  if ((TIFR1 & _BV(TOV1)) && lo < HALF) {
    hi++;
  }
  uint32_t t = ((uint32_t)hi << 16) | lo;
  push(1, t);
  if (mode_bound) {
    bound_hold = 0;
    bound_guard = t + GUARD_TICKS;
    have_guard = 1;
  }
}

/* INT0 and INT1 take their timestamp and log it with interrupts off, then mask their own input and
   reopen interrupts for the rest, so the UART (3 bytes of buffering, 30 us at 1 Mbaud), the compare
   and the capture are not held off. Only the event queue and arming, shared with the Timer1
   interrupts, run with interrupts off again. Each timestamp is the timer read minus the fixed cycles
   from the edge to that read, so it is the time of the edge. In trace mode INT1 is masked: a SLEEP
   fall just before a SYNC would otherwise hold INT0, and its timestamp, the anchor of every trace
   event, for up to 14 us, more for a policy that wakes just before p0 than for one that wakes early. */
ISR(INT0_vect) {
  uint32_t t = now_locked() - SYNC_LAT_TICKS;   /* the time of the edge itself */
  push(11, t);
  uint16_t k = sync_count++;
  if (!trace_p0) {
    return;
  }
  EIMSK &= (uint8_t)~_BV(INT0);
  sei();
  if (k) {
    cal_iv = t - sync_prev;   /* calib_update() in the main loop does the arithmetic */
    cal_new = 1;
  }
  sync_prev = t;
  uint8_t tail = tr_tail, head = tr_head;
  int16_t d = scale_delta;
  while (tail != head && tr_k[tail] < k) {
    tail = next_i(tail, TRQ);
    skipped++;
  }
  while (tail != head && tr_k[tail] == k) {
    uint16_t off = tr_off[tail];
    uint32_t te = t + (uint32_t)off * TPU + (uint32_t)(((int32_t)off * d) >> 16);
    cli();
    queue_locked(te);
    sei();
    tail = next_i(tail, TRQ);
  }
  tr_tail = tail;
  cli();
  EIMSK |= _BV(INT0);
}

/* A SLEEP fall means the DUT just woke. In bound mode it also aims the next event at a set offset from
   this wake, which is how the boundary runs land events right at the edges of a sleep. A wake is skipped
   while the last aimed event still waits for its DONE, during the guard time after a DONE, or when the gap
   since the last event is too short. */
ISR(INT1_vect) {
  uint32_t t = now_locked() - SLEEP_LAT_TICKS;
  push(12, t);
  if (!mode_bound) {
    return;
  }
  uint8_t hold = bound_hold, guarded = have_guard;   /* shared with TIMER1_CAPT: read together here */
  uint32_t guard = bound_guard;
  EIMSK &= (uint8_t)~_BV(INT1);
  sei();
  uint8_t n = bound_n, i = bound_i;
  uint32_t last = bound_last;
  if (hold && (int32_t)(t - last) <= (int32_t)HOLD_TICKS) {
    hold = 1;
  } else {
    hold = 0;
  }
  uint32_t te = t + (uint32_t)bound_off[i] * TPU;
  uint8_t go = n && !hold && !(guarded && (int32_t)(t - guard) < 0)
               && !(have_last && (int32_t)(te - (last + bound_gap)) < 0);
  cli();
  if (go && mode_bound) {
    bound_hold = 1;
    bound_last = te;
    have_last = 1;
    bound_i = next_i(i, n);
    queue_locked(te);
  } else if (!hold) {
    bound_hold = 0;   /* a DONE that never came: let go after HOLD */
  }
  EIMSK |= _BV(INT1);
}

/* Adds a received byte to the input ring. */
static void rx_put(uint8_t c) {
  uint8_t n = next_i(rx_head, RXQ);
  if (n == rx_tail) {
    rxq[rx_head ? rx_head - 1 : RXQ - 1] = RX_MARK;   /* full: spoil the newest byte so its line is refused */
    if (rx_lost != 255) {
      rx_lost++;
    }
    return;
  }
  rxq[rx_head] = c;
  rx_head = n;
}

/* Every received byte lands in the ring here, so a long command never makes us miss input while the main
   loop is busy. */
ISR(USART_RX_vect) {
  uint8_t st = UCSR0A;   /* §20.7.4: the error flags travel with the byte, so read UCSR0A before UDR0 */
  uint8_t c = UDR0;
  if ((st & (_BV(FE0) | _BV(DOR0))) && rx_lost != 255) {
    rx_lost++;
  }
  if (st & _BV(DOR0)) {
    rx_put(RX_MARK);   /* DOR0: frames were lost between the last byte read and this one (§20.7.4) */
  }
  rx_put((st & _BV(FE0)) ? RX_MARK : c);   /* FE0: this byte arrived damaged */
  if (st & _BV(DOR0)) {
    rx_put(RX_MARK);   /* and spoil the next line too: a line that ends here is refused either way */
  }
}

/* Serial output helpers: one character, a string, unsigned and signed numbers, and a line end. */
static void tx(char c) {
  while (!(UCSR0A & _BV(UDRE0))) {
  }
  UDR0 = (uint8_t)c;
}

static void txs(const char* s) {
  while (*s) {
    tx(*s++);
  }
}

static void txu(uint32_t v) {
  char b[11];
  ultoa(v, b, 10);
  txs(b);
}

static void txi(int32_t v) {
  char b[12];
  ltoa(v, b, 10);
  txs(b);
}

static void crlf(void) {
  tx('\r');
  tx('\n');
}

/* The I2C helpers talk to the INA219 through the TWI registers directly. The ones that wait give up after
   about a millisecond instead of hanging, and they return non-zero when something went wrong. */
static uint8_t twi_wait(void) {
  for (uint16_t n = 0; n < TWI_SPIN; n++) {
    if (TWCR & _BV(TWINT)) {
      return 0;
    }
  }
  return 1;
}

static uint8_t twi_start(uint8_t sla) {
  TWCR = _BV(TWINT) | _BV(TWSTA) | _BV(TWEN);
  if (twi_wait()) {
    return 1;
  }
  uint8_t st = TWSR & 0xF8;
  if (st != TW_START && st != TW_REP_START) {
    return 2;
  }
  TWDR = sla;
  TWCR = _BV(TWINT) | _BV(TWEN);
  if (twi_wait()) {
    return 3;
  }
  st = TWSR & 0xF8;
  return (st == TW_MT_SLA_ACK || st == TW_MR_SLA_ACK) ? 0 : 4;
}

static uint8_t twi_write(uint8_t b) {
  TWDR = b;
  TWCR = _BV(TWINT) | _BV(TWEN);
  if (twi_wait()) {
    return 1;
  }
  return (TWSR & 0xF8) == TW_MT_DATA_ACK ? 0 : 2;
}

static uint8_t twi_read(uint8_t ack, uint8_t* b) {
  TWCR = _BV(TWINT) | _BV(TWEN) | (ack ? _BV(TWEA) : 0);
  if (twi_wait()) {
    return 1;
  }
  if ((TWSR & 0xF8) != (ack ? TW_MR_DATA_ACK : TW_MR_DATA_NACK)) {
    return 2;
  }
  *b = TWDR;
  return 0;
}

static void twi_stop(void) {
  TWCR = _BV(TWINT) | _BV(TWSTO) | _BV(TWEN);
  for (uint16_t n = 0; n < TWI_SPIN && (TWCR & _BV(TWSTO)); n++) {
  }
}

/* A reset in the middle of a read can leave the INA219 driving SDA low. Up to nine clocks on SCL, while
   SDA stays low, let it finish its byte; then a STOP (SDA low while SCL is low, SCL released, then SDA
   released) frees the bus: the bus clear of the I2C specification, NXP UM10204 section 3.1.16. Runs
   before the TWI takes the pins. */
static void twi_unstick(void) {
  PORTC &= (uint8_t)~(_BV(PC4) | _BV(PC5));   /* a pin set as output drives low; released, the pull-ups lift it */
  DDRC &= (uint8_t)~(_BV(PC4) | _BV(PC5));
  _delay_us(5);
  for (uint8_t i = 0; i < 9 && !(PINC & _BV(PC4)); i++) {
    DDRC |= _BV(PC5);
    _delay_us(5);
    DDRC &= (uint8_t)~_BV(PC5);
    _delay_us(5);
  }
  DDRC |= _BV(PC5);
  _delay_us(5);
  DDRC |= _BV(PC4);
  _delay_us(5);
  DDRC &= (uint8_t)~_BV(PC5);
  _delay_us(5);
  DDRC &= (uint8_t)~_BV(PC4);
  _delay_us(5);
}

/* Reads a 16-bit INA219 register: write the register number, then read two bytes back. */
static int ina_rd(uint8_t reg, uint16_t* v) {
  uint8_t hi = 0, lo = 0;
  int rc = (twi_start((uint8_t)(ina_addr << 1)) || twi_write(reg) || twi_start((uint8_t)((ina_addr << 1) | 1))
            || twi_read(1, &hi) || twi_read(0, &lo)) ? -1 : 0;
  twi_stop();
  if (rc == 0) {
    *v = (uint16_t)(((uint16_t)hi << 8) | lo);
  }
  return rc;
}

/* Writes a 16-bit INA219 register. */
static int ina_wr(uint8_t reg, uint16_t v) {
  int rc = (twi_start((uint8_t)(ina_addr << 1)) || twi_write(reg) || twi_write((uint8_t)(v >> 8))
            || twi_write((uint8_t)(v & 0xFF))) ? -1 : 0;
  twi_stop();
  return rc;
}

/* Prints up to most timestamps from the ring: X lines for events and DONE, Q for SYNC and L for SLEEP. */
static void drain(uint8_t most) {
  while (most-- && r_tail != r_head) {
    cli();
    uint8_t ch = ring[r_tail].ch;
    uint32_t t = ring[r_tail].t;
    r_tail = next_i(r_tail, RING);
    sei();
    if (ch < 2) {
      txs(ch ? "X,1," : "X,0,");
    } else if (ch == 11) {
      txs("Q,0,");
    } else {
      txs("L,0,");
    }
    txu(t);
    crlf();
  }
}

/* Reads the meter about once a millisecond while logging. A P line goes out only when the INA219 has a
   fresh conversion, with the bus voltage, shunt voltage, current, power and a read status. */
static void poll_ina(void) {
  if (!logging) {
    return;
  }
  uint32_t now = now32();
  if ((uint32_t)(now - last_poll) < poll_wait) {
    return;
  }
  last_poll = now;
  poll_wait = POLL_TICKS;
  uint16_t bus;
  if (ina_rd(INA_REG_BUS, &bus) != 0) {
    if (twi_fail != 0xFFFF) {
      twi_fail++;
    }
    poll_wait = BACKOFF_TICKS;   /* not every pass of the loop: each failed read costs up to 2 ms */
    return;
  }
  if (!(bus & INA_BUS_CNVR)) {
    return;
  }
  uint32_t t = now32();
  uint16_t sh = 0, cur = 0, pw = 0;
  int rc = ina_rd(INA_REG_SHUNT, &sh) | ina_rd(INA_REG_CURRENT, &cur) | ina_rd(INA_REG_POWER, &pw);
  if (rc && twi_fail != 0xFFFF) {
    twi_fail++;
  }
  txs("P,");
  txu(t);
  tx(',');
  txu(bus);
  tx(',');
  txi((int16_t)sh);
  tx(',');
  txi((int16_t)cur);
  tx(',');
  txu(pw);
  tx(',');
  txi(rc);
  crlf();
}

/* Keeps the random event generator topped up. Whenever fewer than two events are queued, it adds the next
   one after a random gap between lo and hi microseconds. */
static void rand_refill(void) {
  if (!rand_left) {
    return;
  }
  cli();
  uint8_t q = queued_locked();
  sei();
  if (q >= 2) {
    return;
  }
  rand_x = rand_x * 1664525UL + 1013904223UL;   /* Numerical Recipes LCG constants */
  rand_next += (rand_lo + (rand_x >> 8) % (rand_hi - rand_lo + 1)) * TPU;
  cli();
  if (rand_left) {
    rand_left--;
    queue_locked(rand_next);
  }
  sei();
}

/* In trace mode the DUT pulses SYNC every p0 period, so the spacing of those pulses tells us how fast our
   clock runs against the DUT's. We keep a smoothed correction and use it to place traced events on the
   DUT's time scale. */
static void calib_update(void) {
  cli();
  uint8_t fresh = cal_new;
  uint32_t iv = cal_iv;
  uint16_t p0 = trace_p0;
  cal_new = 0;
  sei();
  if (!fresh || !p0) {
    return;
  }
  uint32_t nom = (uint32_t)p0 * TPU;
  if (iv <= nom - (nom >> 6) || iv >= nom + (nom >> 6)) {
    return;   /* a missed or extra SYNC, not a clock measurement */
  }
  if (cal_n < 16) {
    cal_sum += iv;
    cal_n++;
  } else {
    cal_sum = cal_sum - (cal_sum >> 4) + iv;   /* sum of the last 16, smoothed */
  }
  int64_t q16 = (int64_t)(((uint64_t)cal_sum << 16) / ((uint64_t)cal_n * p0)) - (int64_t)(TPU << 16);
  int16_t d = (int16_t)(q16 > 32767 ? 32767 : (q16 < -32767 ? -32767 : q16));
  cli();
  scale_delta = d;
  sei();
}

/* Command parsing helpers: the next number on the line, and whether a line starts with a given command. */
static uint32_t arg_u(char** p) {
  while (**p == ' ') {
    (*p)++;
  }
  return strtoul(*p, p, 0);
}

static uint8_t is_cmd(const char* s, const char* name) {
  size_t n = strlen(name);
  return strncmp(s, name, n) == 0 && (s[n] == 0 || s[n] == ' ');
}

/* Leaving trace mode: unmask INT1, dropping a SLEEP fall latched while it was masked. A fall latched
   while INT1 was already enabled is real and stays pending. */
static void int1_on_locked(void) {
  if (!(EIMSK & _BV(INT1))) {
    EIFR = _BV(INTF1);
    EIMSK |= _BV(INT1);
  }
}

/* Stops every event source and brings the EVENT pin low. */
static void stop_locked(void) {
  trace_p0 = 0;
  int1_on_locked();
  mode_bound = 0;
  rand_left = 0;
  evq_head = evq_tail = 0;
  tr_head = tr_tail = 0;
  pin_low_locked();
}

/* Reads boundary offsets from the command line into the table. */
static void add_bounds(char* p) {
  while (bound_n < BOUNDS) {
    char* before = p;
    uint32_t v = arg_u(&p);
    if (p == before) {
      break;
    }
    uint8_t n = bound_n;
    bound_off[n] = (uint16_t)(v > 65535UL ? 65535UL : v);
    bound_n = (uint8_t)(n + 1);   /* the entry first, then the count: INT1 may be reading the table */
  }
}

/* Runs one command from the host. Every reply starts with a letter that run.py looks for, and rx_lines
   sends OK after each command. scan lists the I2C addresses that answer, ina sets up the meter and reads
   its settings back, log turns the meter readings on and off, clear and zero reset the event modes and the
   counters, rand and pulse fire events, stat reports the counters and time prints our clock. */
static void command(char* s) {
  char* p = s;
  while (*p && *p != ' ') {
    p++;
  }
  if (is_cmd(s, "scan")) {
    for (uint8_t a = 1; a < 127; a++) {
      uint8_t ok = twi_start((uint8_t)(a << 1)) == 0;
      twi_stop();
      if (ok) {
        char b[4];
        utoa(a, b, 16);
        txs("F,");
        txs(b);
        crlf();
      }
    }
  } else if (is_cmd(s, "ina")) {
    ina_addr = (uint8_t)arg_u(&p);
    uint16_t cal = (uint16_t)arg_u(&p);
    uint16_t cfg = (uint16_t)arg_u(&p);
    int rc = ina_wr(INA_REG_CONFIG, 0x8000) | ina_wr(INA_REG_CAL, cal) | ina_wr(INA_REG_CONFIG, cfg);
    uint16_t back_cal = 0, back_cfg = 0;
    rc |= ina_rd(INA_REG_CAL, &back_cal) | ina_rd(INA_REG_CONFIG, &back_cfg);
    txs("A,");
    txi(rc);
    tx(',');
    txu(back_cal);
    tx(',');
    txu(back_cfg);
    crlf();
  } else if (is_cmd(s, "log")) {
    logging = (uint8_t)arg_u(&p);
  } else if (is_cmd(s, "clear")) {
    cli();
    stop_locked();
    bound_n = bound_i = bound_hold = 0;
    have_last = have_guard = 0;
    bound_gap = 0;
    sync_count = 0;
    cal_new = 0;
    scale_delta = 0;
    sei();
    cal_n = 0;
    cal_sum = 0;
  } else if (is_cmd(s, "zero")) {
    cli();
    ev_index = late_events = skipped = r_drop = 0;
    sync_count = 0;
    rx_lost = 0;
    sei();
    twi_fail = 0;
  } else if (is_cmd(s, "stop")) {
    cli();
    stop_locked();
    sei();
  } else if (is_cmd(s, "trace")) {
    /* trace p0 turns trace mode on, where p0 is the DUT's p0 period in microseconds, and trace 0 turns it
       off. Each e line that follows gives a SYNC pulse number and an offset, and INT0 schedules that event
       when the pulse arrives. */
    uint16_t p0 = (uint16_t)arg_u(&p);
    cli();
    tr_head = tr_tail = 0;
    sync_count = 0;
    cal_new = 0;
    scale_delta = 0;
    trace_p0 = p0;
    mode_bound = 0;
    if (p0) {
      EIMSK &= (uint8_t)~_BV(INT1);   /* no SLEEP interrupt in trace mode: see INT0 */
    } else {
      int1_on_locked();
    }
    sei();
    cal_n = 0;
    cal_sum = 0;
  } else if (s[0] == 'e' && s[1] == ' ') {
    uint16_t k = (uint16_t)arg_u(&p);
    uint32_t off = arg_u(&p);
    uint8_t n = next_i(tr_head, TRQ);
    if (n != tr_tail && off <= 65535UL) {
      tr_k[tr_head] = k;
      tr_off[tr_head] = (uint16_t)off;
      tr_head = n;
    } else {
      txs(off > 65535UL ? "E,offset" : "E,trace_full");
      crlf();
    }
  } else if (is_cmd(s, "bound") || is_cmd(s, "bound+")) {
    /* bound loads a table of offsets and aims one event at each offset after a SLEEP fall. bound+ adds to
       the table without starting it over. */
    uint8_t more = s[5] == '+';
    cli();
    trace_p0 = 0;   /* bound mode ends trace mode */
    int1_on_locked();
    if (!more) {
      mode_bound = 0;   /* a new table: INT1 leaves it alone while it changes; parsing runs with interrupts on */
    }
    sei();
    if (!more) {
      bound_n = 0;
    }
    add_bounds(p);
    cli();
    if (!more) {   /* bound+ only extends the table: an event waiting for DONE keeps waiting */
      bound_i = 0;
      bound_hold = 0;
      have_last = have_guard = 0;
    }
    mode_bound = bound_n > 0;
    sei();
    txs("B,");
    txu(bound_n);
    crlf();
  } else if (is_cmd(s, "gap")) {
    uint32_t us = arg_u(&p);
    cli();
    bound_gap = us * TPU;
    sei();
  } else if (is_cmd(s, "rand")) {
    uint16_t n = (uint16_t)arg_u(&p);
    uint32_t lo = arg_u(&p);
    uint32_t hi = arg_u(&p);
    uint32_t x = arg_u(&p) | 1UL;
    if (hi < lo) {
      hi = lo;
    }
    cli();
    rand_lo = lo;
    rand_hi = hi;
    rand_x = x;
    rand_next = now_locked() + 10000UL * TPU;
    rand_left = n;
    sei();
  } else if (is_cmd(s, "pulse")) {
    cli();
    queue_locked(now_locked() + 100UL * TPU);
    sei();
  } else if (is_cmd(s, "stat")) {
    cli();
    uint32_t a = ev_index, b = late_events, c = r_drop, d = skipped;
    uint16_t e = sync_count;
    uint8_t f = rx_lost;
    int16_t g = scale_delta;
    sei();
    txs("S,");
    txu(a);
    tx(',');
    txu(b);
    tx(',');
    txu(c);
    tx(',');
    txu(f);
    tx(',');
    txu(e);
    tx(',');
    txu(d);
    tx(',');
    txu(cal_n);
    tx(',');
    txi(g);
    tx(',');
    txu(twi_fail);
    crlf();
  } else if (is_cmd(s, "time")) {
    txs("N,");
    txu(now32());
    crlf();
  } else {
    txs("E,cmd");
    crlf();
  }
}

/* Turns received bytes into lines and runs each one. A line with a lost byte, or one that is too long, is
   refused with an error instead of being guessed at. */
static void rx_lines(void) {
  while (rx_tail != rx_head) {
    uint8_t c = rxq[rx_tail];
    rx_tail = next_i(rx_tail, RXQ);
    if (c == '\n' || c == '\r') {
      line[n_line] = 0;
      if (line_bad) {
        txs("E,rx_lost");
        crlf();
        txs("OK");
        crlf();
      } else if (line_long) {
        txs("E,line_too_long");
        crlf();
        txs("OK");
        crlf();
      } else if (n_line) {
        command(line);
        txs("OK");
        crlf();
      }
      n_line = 0;
      line_long = 0;
      line_bad = 0;
    } else if (c == RX_MARK) {
      line_bad = 1;
    } else if ((uint8_t)(n_line + 1) < LINE_MAX) {
      line[n_line++] = (char)c;
    } else {
      line_long = 1;
    }
  }
}

/* One-time setup: Timer1 free-running at 16 MHz with input capture on DONE, INT0 on rising SYNC edges and
   INT1 on falling SLEEP edges, the serial port at 1 Mbaud and I2C at 400 kHz. Timer0's interrupt is
   switched off, so the Arduino core's millis interrupt never delays our timestamps. R,ready tells run.py
   we are up. */
void setup(void) {
  cli();
  TIMSK0 = 0;
  DDRB |= _BV(PB1);
  PORTB &= (uint8_t)~_BV(PB1);
  DDRB &= (uint8_t)~_BV(PB0);
  DDRD &= (uint8_t)~(_BV(PD2) | _BV(PD3));
  TCCR1A = 0;
  TCCR1B = 0;
  TCCR1C = 0;
  TCNT1 = 0;
  OCR1B = HALF;
  TIFR1 = _BV(ICF1) | _BV(OCF1B) | _BV(OCF1A) | _BV(TOV1);
  TCCR1B = _BV(ICES1) | _BV(CS10);   /* §16.11.2: ICES1 = 1 rising edge, CS12:0 = 001 clk/1 */
  TIMSK1 = _BV(ICIE1) | _BV(OCIE1B) | _BV(TOIE1);
  EICRA = _BV(ISC01) | _BV(ISC00) | _BV(ISC11);   /* Table 13-2: INT0 rising edge; Table 13-1: INT1 falling edge */
  EIFR = _BV(INTF0) | _BV(INTF1);
  EIMSK = _BV(INT0) | _BV(INT1);
  UCSR0A = _BV(U2X0);   /* double speed first, then the divisor, the same order as the Arduino core */
  UBRR0 = 1;            /* Table 20-6: U2X0 = 1, UBRR0 = 1 gives 1 000 000 baud at 16 MHz, 0.0 % error */
  UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);
  UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);
  twi_unstick();
  PORTC |= _BV(PC4) | _BV(PC5);
  TWSR = 0;
  TWBR = 12;   /* §22.5.2: SCL = 16 MHz / (16 + 2 x 12) = 400 kHz */
  TWCR = _BV(TWEN);
  sei();
  txs("R,ready");
  crlf();
}

/* The main loop never blocks for long: handle input, print a few timestamps, top up random events, update
   the clock correction and poll the meter. */
void loop(void) {
  rx_lines();
  drain(4);
  rand_refill();
  calib_update();
  poll_ina();
}
