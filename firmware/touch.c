// ATtiny10 replacement for the TTP223-BA6 on the SJ1 touch module (no 10 s touch timeout).
//   PB0 (pin 1) Q: high while touched     PB1 (pin 3) touch pad
//   PB2 (pin 4) is tied to RESET (pin 6) on the PCB: NEVER make it an output.
//   R2 must NOT be fitted, it would hold RESET low.
// Build: avr-gcc -mmcu=attiny10 -DF_CPU=4000000UL -Os -nodefaultlibs -B<avrtiny> -L<avrtiny> -Wl,--defsym=_exit=0 touch.c -lc -lattiny10
//        (<avrtiny> = <toolchain>/avr/lib/avrtiny).  Logic test on a PC: gcc -DTEST touch.c
#include <stdint.h>

// Calibration: touch = reading drops by base>>TOUCH_SHIFT. Bigger number = more sensitive.
#define TOUCH_SHIFT 3     // 12.5 % drop -> touched
#define DEBOUNCE    2     // consecutive ~21 ms windows
#define MAX_ON      28800 // windows (~10 min): failsafe, then let go and touch again

// Lives on main's stack: no .bss, so no libgcc (PlatformIO's toolchain lacks it for this chip).
struct state {
    uint16_t base;        // untouched reading, 0 = not calibrated yet
    uint16_t low;         // touched reading, only ever moves down during a touch
    uint16_t on;          // windows since the touch began
    uint8_t touched, count;
};

// More capacitance on the pad = lower reading. Returns 1 while touched.
// Every doubtful case must end in "off": this output switches a heater.
static uint8_t step(struct state *s, uint16_t v) {
    if (!s->base) s->base = v;
    if (!s->touched) {
        if (v < s->base - (s->base >> TOUCH_SHIFT)) {
            if (++s->count >= DEBOUNCE) {
                s->touched = 1;
                s->count = 0;
                s->on = 0;
                s->low = v;
            }
            return s->touched;
        }
        s->count = 0;
        // Follow slowly both ways, so a spike cannot move the reference far.
        // Powered up while held: base climbs to the real level after letting go.
        if (v > s->base) s->base += ((v - s->base) >> 4) + 1;
        else if (v < s->base) s->base -= ((s->base - v) >> 6) + 1;
        return 0;
    }
    // Touched: base never moves. Released = halfway back from the touched level, so it
    // does not matter if the untouched level drifted during a long hold.
    if (v < s->low) s->low -= ((s->low - v) >> 3) + 1;
    if (v > s->low + ((s->base - s->low) >> 1)) s->count++;
    else s->count = 0;
    if (s->count >= DEBOUNCE || ++s->on >= MAX_ON) {
        s->touched = 0;
        s->count = 0;
        if (v < s->base) s->base = v;     // never keep a reference above what we see now
    }
    return s->touched;
}

#ifdef TEST
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
static int fails;
static uint8_t run(struct state *s, int v, int n) { while (n--) step(s, (uint16_t)v); return s->touched; }

int main(void) {
    struct state s = {0};
    // basics
    CHECK(!run(&s, 20000, 50));
    CHECK(!run(&s, 10000, 1)); CHECK(!run(&s, 20000, 1));   // one glitch ignored
    CHECK(run(&s, 10000, 2));  CHECK(run(&s, 10000, 1500)); // 30 s hold
    CHECK(!run(&s, 20000, 2)); CHECK(run(&s, 10000, 2));    // release, touch again
    run(&s, 20000, 50);
    // stuck-on bug: spike while touched
    run(&s, 10000, 1000); run(&s, 40000, 1); run(&s, 10000, 100);
    CHECK(!run(&s, 20000, 10)); run(&s, 20000, 50);
    // stuck-on bug: untouched level drifted during the hold
    run(&s, 10000, 1000); CHECK(!run(&s, 17500, 10)); CHECK(run(&s, 9000, 10));
    CHECK(!run(&s, 20000, 200));
    // spike while untouched must not switch on
    run(&s, 40000, 1); CHECK(!run(&s, 20000, 10));
    // slow release
    run(&s, 10000, 100); for (int v = 10000; v <= 20000; v++) step(&s, (uint16_t)v); CHECK(!s.touched);
    // powered up while held: off until released and touched again
    s = (struct state){0}; CHECK(!run(&s, 10000, 3000)); CHECK(!run(&s, 20000, 100)); CHECK(run(&s, 10000, 2));
    // failsafe limit, stays off afterwards while still held
    CHECK(run(&s, 10000, MAX_ON - 100)); CHECK(!run(&s, 10000, 200)); CHECK(!run(&s, 10000, 50000));
    CHECK(!run(&s, 20000, 100)); CHECK(run(&s, 10000, 2));

    // random levels, noise, spikes and drift: always off within 0.5 s of letting go
    srand(1);
    long bad_off = 0, bad_on = 0, drop = 0;
    for (long t = 0; t < 20000; t++) {
        int idle = 6000 + rand() % 30000, held = idle * (10 + rand() % 60) / 100, noise = idle / 50;
        #define N(x) ((x) + rand() % (2 * noise + 1) - noise)
        s = (struct state){0};
        for (int i = 0; i < 100; i++) step(&s, (uint16_t)N(idle));
        if (s.touched) bad_on++;
        for (int i = 0; i < 10; i++) step(&s, (uint16_t)N(held));
        if (!s.touched) drop++;
        int len = rand() % 3000;
        for (int i = 0; i < len; i++) step(&s, (uint16_t)(rand() % 200 ? N(held) : rand() % 40800));
        idle -= (idle - held) * (rand() % 40) / 100;       // up to 40 % of the signal drifted away
        for (int i = 0; i < 24; i++) step(&s, (uint16_t)N(idle));
        if (s.touched) bad_off++;
    }
    printf("20000 random touches: stuck on %ld, false on %ld, missed %ld\n", bad_off, bad_on, drop);
    CHECK(!bad_off); CHECK(!bad_on); CHECK(!drop);
    puts(fails ? "FAILED" : "ok");
    return fails != 0;
}
#else
#include <avr/io.h>
#include <avr/wdt.h>
#include <util/delay.h>

// Charge the ADC sample capacitor to VCC through PB2's pull-up, then share it with
// the discharged pad. 160 samples take about one 50 Hz mains period.
static uint16_t measure(void) {
    uint16_t sum = 0;
    DDRB = 1 << PB0;                      // rewritten every time in case ESD flipped a register
    PUEB = 1 << PUEB2;
    DIDR0 = 1 << ADC1D | 1 << ADC2D;
    ADCSRA = 1 << ADEN | 5;               // 125 kHz ADC clock
    for (uint8_t i = 160; i; i--) {
        DDRB |= 1 << PB1;                 // pad to GND (PORTB1 stays 0)
        ADMUX = 2;                        // sample cap to ADC2 = pulled-up PB2
        _delay_us(15);
        DDRB &= ~(1 << PB1);
        ADMUX = 1;                        // share charge with the pad
        ADCSRA |= 1 << ADSC;
        while (ADCSRA & (1 << ADSC)) ;
        sum += ADCL;
    }
    return sum;
}

int main(void) {
    PORTB = 0;
    DDRB = 1 << PB0;                      // output low = heater off
    CCP = 0xD8;                           // unlock, then 4 MHz: in spec down to 1.8 V
    CLKPSR = 1;
    wdt_enable(WDTO_250MS);               // a hang resets the chip, which turns the heater off
    _delay_ms(50);
    measure();                            // discard: first readings settle
    struct state s = {0};
    for (;;) {
        wdt_reset();
        if (step(&s, measure())) PORTB = 1 << PB0;
        else PORTB = 0;
    }
}
#endif
