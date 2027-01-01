/*
 * Firmware for the keyboard controller of the OneChipBook-12, an STC8G2K32S2
 * at 11.0592 MHz. README.md describes the pins, the Fn keys, the pages and the
 * battery report.
 *
 * A 40 us timer interrupt clocks the PS/2 port and counts milliseconds. Both
 * serial ports send from interrupts. The main loop does one short step a
 * millisecond: a row of keys, a battery sample, the timers. It never waits for
 * a port, so keys are scanned at all times.
 */
#include <stdint.h>

#define VERSION "1.0"

__sfr __at(0x80) P0;        __sfr __at(0x90) P1;        __sfr __at(0xa0) P2;
__sfr __at(0xb0) P3;        __sfr __at(0xc0) P4;        __sfr __at(0xc8) P5;
__sfr __at(0x93) P0M1;      __sfr __at(0x94) P0M0;      __sfr __at(0x91) P1M1;
__sfr __at(0x92) P1M0;      __sfr __at(0x95) P2M1;      __sfr __at(0x96) P2M0;
__sfr __at(0xb1) P3M1;      __sfr __at(0xb2) P3M0;      __sfr __at(0xb3) P4M1;
__sfr __at(0xb4) P4M0;      __sfr __at(0xc9) P5M1;      __sfr __at(0xca) P5M0;
__sfr __at(0x89) TMOD;      __sfr __at(0x8a) TL0;       __sfr __at(0x8b) TL1;
__sfr __at(0x8c) TH0;       __sfr __at(0x8d) TH1;       __sfr __at(0x8e) AUXR;
__sfr __at(0xd6) T2H;       __sfr __at(0xd7) T2L;       __sfr __at(0x98) SCON;
__sfr __at(0x99) SBUF;      __sfr __at(0x9a) S2CON;     __sfr __at(0x9b) S2BUF;
__sfr __at(0xaf) IE2;       __sfr __at(0xb8) IP;        __sfr __at(0xba) P_SW2;
__sfr __at(0xbc) ADC_CONTR; __sfr __at(0xbd) ADC_RES;   __sfr __at(0xbe) ADC_RESL;
__sfr __at(0xde) ADCCFG;    __sfr __at(0xc1) WDT_CONTR; __sfr __at(0xc2) IAP_DATA;
__sfr __at(0xc3) IAP_ADDRH; __sfr __at(0xc4) IAP_ADDRL; __sfr __at(0xc5) IAP_CMD;
__sfr __at(0xc6) IAP_TRIG;  __sfr __at(0xc7) IAP_CONTR; __sfr __at(0xf5) IAP_TPS;
__sbit __at(0x8c) TR0;      __sbit __at(0x8e) TR1;      __sbit __at(0x98) RI;
__sbit __at(0x99) TI;       __sbit __at(0xa9) ET0;      __sbit __at(0xac) ES;
__sbit __at(0xaf) EA;
#define ADCTIM (*(volatile __xdata uint8_t *)0xfea8)

__sbit __at(0x92) CHARGING;  /* in:  the charge LED line of the charger       */
__sbit __at(0x93) KBCLK;     /* i/o: PS/2 clock, to the FPGA and the socket   */
__sbit __at(0x94) KBDAT;     /* i/o: PS/2 data                                */
__sbit __at(0xb4) BACKLIGHT; /* out: keyboard backlight                       */
__sbit __at(0xc8) LED_EXT;   /* out: 0 lights the external keyboard LED       */
__sbit __at(0xc9) LED_MENU;  /* out: 0 lights the menu LED                    */
__sbit __at(0xca) VGA_OUT;   /* out: picture on the LCD (0) or the socket (1) */
__sbit __at(0xcc) FPGA_RST;  /* out: reset line of the FPGA                   */

typedef __bit bool_t;

/* The boot ROM leaves the factory value of the reference voltage here, in mV,
 * high byte first. The startup code of sdcc would clear it, along with the rest
 * of the internal RAM. Defining the symbol of that module replaces it. */
volatile __idata __at(0xef) uint8_t reference[2];
static void clear_ram(void) __naked
{
    __asm
        .area GSINIT4 (CODE)
        .globl __mcs51_genRAMCLEAR
    __mcs51_genRAMCLEAR:
        mov     r0, #0xee
        clr     a
    00001$:
        mov     @r0, a
        djnz    r0, 00001$
        .area CSEG (CODE)
        ret
    __endasm;
}

/* ======================================================================
 * The timer interrupt: the PS/2 device and the millisecond count
 * ====================================================================== */
#define TICK_CYCLES 442                 /* 40 us, half a PS/2 clock */
enum { IDLE, TX_HIGH, TX_LOW, RX_LOW, RX_HIGH, RX_ACK, RX_END };
static volatile __data uint8_t ps2_state, ms;
static __data uint8_t ms_div, shift, bitno, gap, quiet;
static volatile __bit parity, from_reply;
volatile __bit rx_ready, rx_bad, external;  /* external: both lines are released */
volatile __data uint8_t rx_byte;

/* Key codes wait in queue[]; answers to the host go first. */
#define QUEUE 32
static __idata uint8_t queue[QUEUE], reply[3];
static volatile __data uint8_t q_head, q_tail, reply_n, reply_i;

void tick(void) __interrupt(1) __using(1)
{
    if (!--ms_div) { ms_div = 25; ms++; }
    if (external) return;
    switch (ps2_state) {
    case IDLE:
        if (!KBCLK) { quiet = 0; return; }       /* the host holds the clock */
        if (!KBDAT) {                            /* the host has a command */
            bitno = 0; parity = 1; rx_bad = 0;
            KBCLK = 0; ps2_state = RX_LOW;
            return;
        }
        if (gap) { gap--; return; }
        if (quiet < 2) { quiet++; return; }
        if (rx_ready) return;                    /* answer before more key codes */
        if (reply_i != reply_n) { shift = reply[reply_i]; from_reply = 1; }
        else if (q_tail != q_head) { shift = queue[q_tail]; from_reply = 0; }
        else return;
        /* The FPGA and the guest get 1 ms for each byte and 5 ms for each code. */
        gap = (shift == 0xe0 || shift == 0xf0 || shift == 0xe1 || from_reply) ? 25 : 125;
        bitno = 0; parity = 1;
        KBDAT = 0; ps2_state = TX_HIGH;
        return;
    case TX_HIGH:
        if (!KBCLK) { KBDAT = 1; quiet = 0; ps2_state = IDLE; return; }  /* stopped: send it again */
        KBCLK = 0; ps2_state = TX_LOW;
        return;
    case TX_LOW:
        KBCLK = 1;
        if (bitno == 10) {                       /* that was the stop bit */
            if (from_reply) reply_i++; else q_tail = (q_tail + 1) & (QUEUE - 1);
            ps2_state = IDLE;
            return;
        }
        if (bitno < 8) {
            if (shift & 1) { KBDAT = 1; parity = !parity; } else KBDAT = 0;
            shift >>= 1;
        } else if (bitno == 8) KBDAT = parity;
        else KBDAT = 1;
        bitno++; ps2_state = TX_HIGH;
        return;
    case RX_LOW:
        KBCLK = 1; ps2_state = RX_HIGH;
        return;
    case RX_HIGH:
        if (bitno < 8) {
            shift >>= 1;
            if (KBDAT) { shift |= 0x80; parity = !parity; }
        } else if (bitno == 8) {
            if (KBDAT != parity) rx_bad = 1;
        } else {
            if (!KBDAT) rx_bad = 1;
            KBDAT = 0; ps2_state = RX_ACK;
            return;
        }
        bitno++; KBCLK = 0; ps2_state = RX_LOW;
        return;
    case RX_ACK:
        KBCLK = 0; ps2_state = RX_END;
        return;
    default:
        KBCLK = 1; KBDAT = 1;
        rx_byte = shift; rx_ready = 1;
        gap = 25; ps2_state = IDLE;
    }
}

static uint8_t queued(void) { return (q_head - q_tail) & (QUEUE - 1); }
static void put(uint8_t v)
{
    uint8_t h = q_head;
    queue[h] = v;
    q_head = (h + 1) & (QUEUE - 1);
}

/* ======================================================================
 * Keys
 * ====================================================================== */
/* Key number = line * 8 + row: P2 drives a row low, P0 and P4 read 16 lines.
 * A code is a PS/2 set 2 code; bit 7 stands for the E0 prefix, and 02 for the
 * code 83 (F7). Keys with the codes PAUSE and PRTSC send a sequence. */
#define E0 0x80
enum { NONE = 0, F7 = 0x02, PAUSE = 0x77, PRTSC = E0 | 0x7c };
enum { K_FN = 0x00, K_F1 = 0x01, K_LSHIFT = 0x05, K_F5 = 0x08, K_LCTRL = 0x09,
       K_1 = 0x10, K_ESC = 0x16, K_INS = 0x1d, K_CAPS = 0x2d, K_3 = 0x38,
       K_F3 = 0x3d, K_F4 = 0x3e, K_F12 = 0x44, K_KANA = 0x4d, K_RCTRL = 0x4f,
       K_4 = 0x58, K_R = 0x5a, K_ENTER = 0x6c, K_BKSP = 0x6d, K_UP = 0x7b,
       K_LEFT = 0x7c, K_DOWN = 0x7e, K_RIGHT = 0x7f, NO_KEY = 0xff };
static const __code uint8_t key_code[128] = {
    NONE, 0x05, NONE, NONE, NONE, 0x12, NONE, NONE,           /* Fn F1 Shift          */
    0x03, 0x14, PAUSE, NONE, NONE, NONE, NONE, NONE,          /* F5 Ctrl Pause        */
    0x16, 0x0e, 0x15, 0x1c, 0x1a, 0x0d, 0x76, NONE,           /* 1 ` Q A Z Tab Esc    */
    0x09, NONE, NONE, NONE, NONE, E0|0x70, NONE, NONE,        /* F10 Ins              */
    PRTSC, NONE, NONE, 0x2a, NONE, NONE, 0x78, NONE,          /* PrtSc V F11          */
    0x1e, NONE, 0x1d, 0x1b, 0x22, 0x58, 0x7e, NONE,           /* 2 W S X Caps ScrLk   */
    NONE, 0x06, NONE, NONE, NONE, NONE, NONE, E0|0x69,        /* F2 End               */
    0x26, NONE, 0x24, 0x23, 0x21, 0x04, 0x0c, NONE,           /* 3 E D C F3 F4        */
    NONE, E0|0x71, NONE, NONE, 0x07, NONE, 0x29, NONE,        /* Del F12 Space        */
    0x46, 0x0a, 0x44, 0x4b, 0x49, F7, NONE, 0x14,             /* 9 F8 O L . F7 Ctrl   */
    0x3d, 0x36, 0x3c, 0x3b, 0x3a, 0x35, 0x33, 0x31,           /* 7 6 U J M Y H N      */
    0x25, 0x2e, 0x2d, 0x2b, 0x2a, 0x2c, 0x34, 0x32,           /* 4 5 R F V T G B      */
    0x3e, 0x55, 0x43, 0x42, 0x41, 0x5b, 0x0b, NONE,           /* 8 = I K , ] F6       */
    NONE, 0x01, NONE, NONE, 0x5a, 0x66, NONE, NONE,           /* F9 Enter Backspace   */
    0x45, 0x4e, 0x4d, 0x4c, 0x5d, 0x54, 0x52, 0x4a,           /* 0 - P ; \ [ ' /      */
    NONE, NONE, NONE, E0|0x75, E0|0x6b, NONE, E0|0x72, E0|0x74 /* arrows              */
};

static __xdata uint8_t sent[128];       /* the code of each key pressed for the host */
static __xdata uint8_t opens[128];      /* scans since a pressed key was last closed */
static __xdata uint16_t raw[8], pressed[8];
static __data uint8_t row;
static __bit fn, enabled, going_external;

static __data uint8_t repeat_key;
static __xdata uint16_t repeat_left, repeat_delay, repeat_period;

/* The three keys with a choice of codes. The numbers match the data flash of
 * the vendor firmware, which has the choices 1 to 5. */
#define CHOICES 6
static const __code uint8_t choice_code[CHOICES + 1] = { NONE, E0|0x70, F7, E0|0x6c, 0x0b, 0x0a, 0x11 };
static const __code char choice_name[CHOICES + 1][7] = { "", "INS", "KANA", "HOME", "GRAPH", "SELECT", "Alt" };
static const __code uint8_t map_key[3]  = { K_RCTRL, K_INS, K_KANA };
static const __code uint8_t map_page[3] = { 1, 3, 4 };       /* address / 256 */
static __xdata uint8_t choice[3];
static __data uint8_t save;             /* bit n: choice[n] has changed */

static uint8_t code_of(uint8_t k)
{
    uint8_t i;
    for (i = 0; i < 3; i++)
        if (k == map_key[i] && !(i == 0 && choice[0] == 1)) return choice_code[choice[i]];
    return key_code[k];
}

static void put_code(uint8_t c, bool_t release)
{
    if (c & E0) put(0xe0);
    if (release) put(0xf0);
    c &= 0x7f;
    put(c == F7 ? 0x83 : c);
}
/* At most eight bytes for each of these. */
static void make(uint8_t c)
{
    if (c == PAUSE) {
        put(0xe1); put(0x14); put(0x77); put(0xe1); put(0xf0); put(0x14); put(0xf0); put(0x77);
        return;
    }
    if (c == PRTSC) { put(0xe0); put(0x12); }
    put_code(c, 0);
}
static void release(uint8_t k)
{
    uint8_t c = sent[k];
    sent[k] = NONE;
    if (k == repeat_key) repeat_key = NO_KEY;
    if (c == NONE || c == PAUSE) return;
    put_code(c, 1);
    if (c == PRTSC) { put(0xe0); put(0xf0); put(0x12); }
}
static void press(uint8_t k, uint8_t c)
{
    if (c == NONE || !enabled || external || going_external) return;
    make(c);
    sent[k] = c;
    if (c == PAUSE || c == 0x12 || c == 0x14 || c == 0x11 || c == 0x58) return;
    repeat_key = k; repeat_left = repeat_delay;
}

/* ======================================================================
 * The display link: UART2, 9600 baud, to the RTD2270
 * ====================================================================== */
#define FRAME 258
static __xdata uint8_t frame[FRAME];     /* F1, 8 rows of 32 cells, sum */
static volatile __xdata uint16_t osd_pos, osd_len;
volatile __bit osd_busy;
enum { B_MENU, B_DOWN, B_UP, B_EXIT, B_BACK };      /* buttons of the display */
static __idata uint8_t button[4];
static __data uint8_t button_n;

void osd_interrupt(void) __interrupt(8)
{
    if (!(S2CON & 2)) { S2CON &= ~1; return; }
    S2CON &= ~2;
    if (osd_pos == osd_len) { osd_busy = 0; return; }
    S2BUF = frame[osd_pos];
    osd_pos++;
}
static void osd_start(uint16_t n)
{
    osd_len = n; osd_pos = 1; osd_busy = 1;
    S2BUF = frame[0];
}
static void push_button(uint8_t b) { if (button_n < 4) button[button_n++] = b; }

/* ======================================================================
 * Battery
 * ====================================================================== */
static __data uint8_t adc_step;
static __xdata uint16_t adc_reference, adc_battery;
static __xdata uint16_t battery_mv;      /* 0 until the first measurement */
static __data uint8_t percent, low_count;
static __bit charging, battery_low;
/* Lithium cell under a light load: mV at 0, 5, 10, 20 ... 100 percent. */
static const __code uint16_t curve_mv[12] = { 3200, 3450, 3600, 3680, 3730, 3770, 3800, 3850, 3900, 3970, 4050, 4150 };
static const __code uint8_t curve_percent[12] = { 0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };

static uint8_t percent_of(uint16_t mv)
{
    uint8_t i;
    if (mv <= curve_mv[0]) return 0;
    for (i = 1; i < 12; i++)
        if (mv < curve_mv[i])
            return curve_percent[i - 1] + (uint8_t)((mv - curve_mv[i - 1]) *
                   (uint8_t)(curve_percent[i] - curve_percent[i - 1]) / (curve_mv[i] - curve_mv[i - 1]));
    return 100;
}

/* One conversion a millisecond: ten of the reference (channel 15), then ten of
 * the battery through 10k/30k (channel 7). The first two of each are dropped.
 * The supply voltage cancels out of the quotient. */
static void battery_sample(void)
{
    uint16_t v, full;
    if (adc_step >= 21) { if (++adc_step == 250) adc_step = 0; return; }
    if (adc_step) {
        v = (uint16_t)(ADC_RES << 8) | ADC_RESL;
        if (adc_step >= 3 && adc_step <= 10) adc_reference += v;
        if (adc_step >= 13) adc_battery += v;
    } else { adc_reference = 0; adc_battery = 0; }
    if (adc_step == 20) {
        full = (uint16_t)(reference[0] << 8) | reference[1];
        if (full < 1000 || full > 1400) full = 1190;
        if (adc_reference) {
            v = (uint32_t)adc_battery * 4 * full / (3UL * adc_reference);
            if (battery_mv) battery_mv += ((int16_t)(v - battery_mv)) / 4; else battery_mv = v;
            /* /4 of a small difference is 0 */
            if (v > battery_mv) battery_mv++; else if (v < battery_mv) battery_mv--;
        }
        percent = percent_of(battery_mv);
        charging = CHARGING;
        if (charging || battery_mv > 3400) { low_count = 0; battery_low = 0; }
        else if (battery_mv < 3300 && !battery_low && ++low_count == 20) battery_low = 1;
    } else {
        ADC_CONTR = adc_step < 10 ? 0x8f : 0x87;
        ADC_CONTR |= 0x40;
    }
    adc_step++;
}

/* The report to the host: README.md, "Battery report". */
static __xdata uint8_t report[3];
static __data uint8_t report_pos;        /* 0 start, 1 to 24 bits, 25 idle */
static __data uint8_t report_age, reported_percent;   /* in 0.25 s */
static __bit reported_charging;

static void report_step(void)
{
    uint8_t i;
    if (report_pos == 25 || external || going_external || queued()) return;
    put(0xe0);
    if (report_pos == 0) put(0x12);
    else {
        i = report_pos - 1;
        if (!(report[i >> 3] & (uint8_t)(0x80 >> (i & 7)))) put(0xf0);
        put(0x59);
    }
    report_pos++;
}
static void report_timer(void)           /* every 250 ms */
{
    if (report_age < 255) report_age++;
    if (!battery_mv || report_pos != 25) return;
    if (report_age < 8) return;
    if (report_age < 40 && percent == reported_percent && charging == reported_charging) return;
    reported_percent = percent; reported_charging = charging; report_age = 0;
    report[0] = percent << 1;
    if (charging) report[0] |= 1;
    report[1] = battery_mv < 2500 ? 0 : battery_mv > 5050 ? 255 : (battery_mv - 2500) / 10;
    report[2] = report[0] ^ report[1] ^ 0xa5;
    report_pos = 0;
}

/* ======================================================================
 * Pages and the Fn keys
 * ====================================================================== */
enum { CLOSED, MONITOR, STATUS, MAPPING };
static __data uint8_t menu;
static __xdata uint16_t menu_idle, redraw, reset_left, warn_left;

static void text(uint8_t pos, const __code char *s)
{
    __xdata uint8_t *p = frame + 1 + pos;
    while (*s) *p++ = *s++ - 0x20;
}
static void number(uint8_t end, uint16_t v)   /* right-aligned, ends before end */
{
    __xdata uint8_t *p = frame + 1 + end;
    do { *--p = 0x10 + v % 10; v /= 10; } while (v);
}
#define AT(r, c) ((uint8_t)((r) * 32u + (c)))

static void draw_page(void)
{
    uint8_t i, sum;
    __xdata uint8_t *p = frame;
    *p++ = 0xf1;
    i = 0; do *p++ = 0x5f; while (++i);
    if (menu == STATUS) {
        text(AT(0, 0), "Battery  :    %      mV");
        number(AT(0, 14), percent); number(AT(0, 20), battery_mv);
        text(AT(1, 10), charging ? "Charging" : "Not charging");
        text(AT(2, 0), "VGA OUT  :");  text(AT(2, 10), VGA_OUT ? "VGA" : "LCD");      text(AT(2, 23), "(Fn+1)");
        text(AT(3, 0), "KB light :");  text(AT(3, 10), BACKLIGHT ? "ON" : "OFF");     text(AT(3, 23), "(Fn+3)");
        text(AT(4, 0), "Keyboard :");  text(AT(4, 10), external ? "External" : "Internal"); text(AT(4, 23), "(Fn+4)");
        text(AT(5, 0), "Reset    :");  text(AT(5, 23), "(Fn+R)");
        text(AT(7, 0), "Esc closes");  text(AT(7, 17), "Keyboard v" VERSION);
    } else if (menu == MAPPING) {
        text(AT(0, 0), "Key mapping");
        text(AT(2, 0), "R-Ctrl   :");  text(AT(2, 10), choice[0] == 1 ? "Ctrl" : choice_name[choice[0]]); text(AT(2, 18), "(Fn+R-Ctrl)");
        text(AT(3, 0), "INS      :");  text(AT(3, 10), choice_name[choice[1]]);       text(AT(3, 18), "(Fn+INS)");
        text(AT(4, 0), "KANA     :");  text(AT(4, 10), choice_name[choice[2]]);       text(AT(4, 18), "(Fn+KANA)");
        text(AT(7, 0), "Esc closes");
    } else {
        text(AT(2, 10), "Low battery");
        text(AT(3, 4), "Plug in the charger or");
        text(AT(4, 4), "shut down soon");
        text(AT(3, 27), "   "); number(AT(5, 17), percent); text(AT(5, 17), "%");
    }
    sum = 0; p = frame; i = 0;
    sum = *p++;
    do sum += *p++; while (++i);
    *p = sum;
    osd_start(FRAME);
}

static void close_menu(void)
{
    if (menu == CLOSED) return;
    menu = CLOSED; LED_MENU = 1;
    push_button(B_EXIT);
}
static void open_menu(uint8_t m)
{
    uint8_t old = menu;
    if (warn_left) { warn_left = 0; push_button(B_EXIT); }
    close_menu();
    if (old == m) return;                /* the same keys again close it */
    menu = m; LED_MENU = 0; menu_idle = 0; redraw = 0;
    if (m == MONITOR) push_button(B_MENU);
}

static void fn_key(uint8_t k)
{
    uint8_t i;
    switch (k) {
    case K_1: VGA_OUT = !VGA_OUT; break;
    case K_3: BACKLIGHT = !BACKLIGHT; break;
    case K_4:
        if (external || going_external) { external = 0; going_external = 0; LED_EXT = 1; P1M1 = 0x84; }
        else going_external = 1;         /* takes effect after the releases are sent */
        break;
    case K_R: FPGA_RST = 0; reset_left = 1000; break;
    case K_F3: open_menu(MAPPING); return;
    case K_F4: open_menu(MONITOR); return;
    case K_F5: open_menu(STATUS); return;
    default:
        if (menu == MAPPING)
            for (i = 0; i < 3; i++)
                if (k == map_key[i]) {
                    if (++choice[i] > CHOICES) choice[i] = 1;
                    save |= 1 << i;
                }
        if (menu != CLOSED) break;
        if (k == K_LEFT)  press(k, E0|0x6c);
        if (k == K_RIGHT) press(k, E0|0x69);
        if (k == K_UP)    press(k, E0|0x7d);
        if (k == K_DOWN)  press(k, E0|0x7a);
        if (k == K_F12)   press(k, 0x07);
        return;
    }
    redraw = 0;
}

static void key_down(uint8_t k)
{
    menu_idle = 0;
    if (k == K_FN) { fn = 1; return; }
    if (fn) { fn_key(k); return; }
    if (menu == CLOSED) { press(k, code_of(k)); return; }
    if (k == K_ESC) { close_menu(); return; }
    if (menu != MONITOR) return;
    if (k == K_UP || k == K_RIGHT)  push_button(B_UP);
    if (k == K_DOWN || k == K_LEFT) push_button(B_DOWN);
    if (k == K_ENTER) push_button(B_MENU);
    if (k == K_BKSP)  push_button(B_BACK);
}
static void key_up(uint8_t k)
{
    if (k == K_FN) fn = 0;
    release(k);
}

/* The matrix has no diodes: three keys on the corners of a rectangle also close
 * the fourth. A press that could be such a phantom waits until it is clear. */
static uint8_t phantom(uint16_t bit)
{
    uint8_t j;
    uint16_t m;
    for (j = 0; j < 8; j++) {
        if (j == row) continue;
        m = raw[row] & raw[j];
        if ((m & bit) && (m & (m - 1))) return 1;
    }
    return 0;
}

/* One row a millisecond. A press counts at the first closed sample; a release
 * counts at the second open one in a row, 8 ms apart. A change waits while the
 * queue is short of room for it, so none is lost. */
static void scan_row(void)
{
    uint8_t k = row, i;
    uint16_t v, now, bit = 1;
    v = ~((uint16_t)(P4 << 8) | P0);
    raw[row] = v;
    now = pressed[row];
    if (v | now) for (i = 0; i < 16; i++, bit <<= 1, k += 8) {
        if (v & bit) {
            opens[k] = 0;
            if ((now & bit) || QUEUE - 1 - queued() < 8 || phantom(bit)) continue;
            now |= bit;
            key_down(k);
        } else if (now & bit) {
            if (opens[k] < 1) { opens[k]++; continue; }
            if (QUEUE - 1 - queued() < 8) continue;
            now &= ~bit;
            key_up(k);
        }
    }
    pressed[row] = now;
    row = (row + 1) & 7;
    P2 = ~(1 << row);                    /* the lines settle until the next call */
}

/* ======================================================================
 * Commands of the host
 * ====================================================================== */
static __data uint8_t command, last_reply;
static void answer(uint8_t v)
{
    reply[reply_n] = v;
    reply_n++;
}
static void set_repeat(uint8_t v)
{
    uint8_t n = 8 + (v & 7), b = (v >> 3) & 3;
    repeat_delay = (uint16_t)(((v >> 5) & 3) + 1) * 250;
    repeat_period = ((uint16_t)n << b) * 25 / 6;       /* 4.17 ms units */
}
static void set_defaults(void) { enabled = 1; repeat_delay = 460; repeat_period = 58; }
static void host_command(void)
{
    uint8_t v = rx_byte, c = command;
    reply_n = 0; reply_i = 0;            /* the interrupt is idle while rx_ready is set */
    if (rx_bad) answer(0xfe);
    else if (v == 0xfe) answer(last_reply);
    else if (c && v < 0xed) {            /* the argument */
        command = 0;
        answer(0xfa);
        if (c == 0xf3) set_repeat(v);
        if (c == 0xf0 && v == 0) answer(2);
    } else {
        command = 0;
        if (v == 0xee) answer(0xee);
        else if (v < 0xed || v == 0xef || v == 0xf1) answer(0xfe);
        else {
            answer(0xfa);
            if (v == 0xed || v == 0xf0 || v == 0xf3) command = v;
            if (v == 0xf2) { answer(0xab); answer(0x83); }
            if (v == 0xf4) enabled = 1;
            if (v == 0xf5) { set_defaults(); enabled = 0; repeat_key = NO_KEY; }
            if (v == 0xf6) set_defaults();
            if (v == 0xff) { q_tail = q_head; report_pos = 25; set_defaults(); repeat_key = NO_KEY; answer(0xaa); }
        }
    }
    if (reply[reply_n - 1] != 0xfe) last_reply = reply[reply_n - 1];
    rx_ready = 0;
}

/* ======================================================================
 * USB-C: UART1 through the CH340, 2400 baud
 * ====================================================================== */
static __xdata uint8_t line[48];
static volatile __data uint8_t line_pos, line_len, syncs;
static volatile __bit ask;
void usb_interrupt(void) __interrupt(4)
{
    uint8_t v;
    if (RI) {
        RI = 0;
        v = SBUF;
        /* stcgal sends 7F every 30 ms while it waits for the boot ROM. */
        if (v == 0x7f) syncs++; else syncs = 0;
        if (v == '?') ask = 1;
    }
    if (TI) {
        TI = 0;
        if (line_pos != line_len) { SBUF = line[line_pos]; line_pos++; }
    }
}
static uint8_t line_text(uint8_t n, const __code char *s)
{
    while (*s) line[n++] = *s++;
    return n;
}
static uint8_t line_number(uint8_t n, uint16_t v)
{
    uint16_t d = 10000;
    while (d > v && d > 1) d /= 10;
    for (; d; d /= 10) line[n++] = '0' + v / d % 10;
    return n;
}
static void status_line(void)
{
    uint8_t n;
    n = line_text(0, "keyboard " VERSION ": battery ");
    n = line_number(n, battery_mv);
    n = line_text(n, " mV, ");
    n = line_number(n, percent);
    n = line_text(n, charging ? "%, charging\r\n" : "%\r\n");
    line_len = n; line_pos = 1;
    SBUF = line[0];
}

/* ======================================================================
 * Data flash
 * ====================================================================== */
static uint8_t flash(uint8_t cmd, uint8_t page, uint8_t v)
{
    IAP_CONTR = 0x80; IAP_TPS = 12; IAP_CMD = cmd;
    IAP_ADDRH = page; IAP_ADDRL = 0; IAP_DATA = v;
    EA = 0;
    IAP_TRIG = 0x5a; IAP_TRIG = 0xa5;
    __asm__("nop");
    __asm__("nop");
    EA = 1;
    v = IAP_DATA;
    IAP_CONTR = 0; IAP_CMD = 0; IAP_TRIG = 0; IAP_ADDRH = 0x80;
    return v;
}

/* ====================================================================== */
static void millisecond(void)
{
    static __data uint8_t quarter;
    uint8_t i;

    scan_row();
    battery_sample();
    report_step();
    if (!--quarter) { quarter = 250; report_timer(); }

    if (repeat_key != NO_KEY && !--repeat_left) {
        /* Print Screen repeats without the shift in front of it. */
        if (!queued()) put_code(sent[repeat_key], 0);
        repeat_left = repeat_period;
    }
    if (reset_left && !--reset_left) FPGA_RST = 1;

    /* The change to an external keyboard: release every key, then the lines. */
    if (going_external) {
        for (i = 0; i < 128; i++) if (sent[i] != NONE) break;
        if (i < 128) { if (queued() < QUEUE - 9) release(i); }
        else if (!queued() && ps2_state == IDLE) {
            external = 1; going_external = 0; LED_EXT = 0; report_pos = 25;
            P1M1 = 0x9c; redraw = 0;
        }
    }

    /* The CPU stops for 5 ms to erase a sector: only between two codes. */
    if (save && !queued() && ps2_state == IDLE && KBCLK && KBDAT) {
        for (i = 0; !(save & (1 << i)); i++) ;
        save &= ~(1 << i);
        flash(3, map_page[i], 0);
        flash(2, map_page[i], choice[i]);
    }

    /* The menu of the display closes after 30 s without a key. */
    if (menu == MONITOR && ++menu_idle == 30000) close_menu();

    /* The low battery message: 5 s in every minute, while no page is open. */
    if (battery_low && menu == CLOSED) {
        if (++warn_left == 1) redraw = 0;
        if (warn_left == 5000) push_button(B_EXIT);
        if (warn_left == 60000) warn_left = 0;
    } else if (warn_left) {
        if (warn_left < 5000 && menu == CLOSED) push_button(B_EXIT);
        warn_left = 0;
    }

    if (redraw) redraw--;
    if (!osd_busy) {
        if (button_n) {
            frame[0] = 0xf0; frame[1] = 0xa0 | button[0]; frame[2] = 0x90 | button[0];
            button_n--;
            for (i = 0; i < button_n; i++) button[i] = button[i + 1];
            osd_start(3);
        } else if (!redraw && (menu == STATUS || menu == MAPPING ||
                               (menu == CLOSED && warn_left && warn_left < 5000))) {
            redraw = 800;
            draw_page();
        }
    }
    if (ask && line_pos == line_len) { ask = 0; status_line(); }
    if (syncs >= 10) { EA = 0; IAP_CONTR = 0x60; for (;;) ; }   /* reset into the boot ROM */
}

void main(void)
{
    uint8_t i;
    P0M0 = P0M1 = P1M0 = P2M0 = P2M1 = P3M0 = P3M1 = P4M0 = P4M1 = P5M0 = P5M1 = 0;
    P1M1 = 0x84;                         /* P1.2 and P1.7 are inputs without a pull-up */
    P0 = P1 = P2 = P3 = P4 = 0xff;
    P5 = 0xfb; BACKLIGHT = 0;            /* LCD, both LEDs off, no reset */

    for (i = 0; i < 128; i++) { sent[i] = NONE; opens[i] = 0; }
    for (i = 0; i < 8; i++) { raw[i] = 0; pressed[i] = 0; }
    for (i = 0; i < 3; i++) {
        choice[i] = flash(1, map_page[i], 0);
        if (choice[i] < 1 || choice[i] > CHOICES) choice[i] = i == 2 ? 2 : 1;
    }
    set_defaults();
    repeat_key = NO_KEY; repeat_left = 1; last_reply = 0xaa;
    battery_mv = 0; menu_idle = redraw = reset_left = warn_left = 0;
    report_pos = 25; report_age = 0; reported_percent = 255; osd_pos = osd_len = 0;
    ms_div = 25;
    P2 = 0xfe;

    P_SW2 |= 0x80; ADCTIM = 0x3f; P_SW2 &= 0x7f;
    ADCCFG = 0x2f;                       /* result right-aligned, slowest clock */

    TMOD = 0;                            /* timers 0 and 1: 16 bits with reload */
    AUXR = 0xd4;                         /* timers 0, 1 and 2 at the full clock, timer 2 on */
    TL0 = (65536 - TICK_CYCLES) & 0xff; TH0 = (65536 - TICK_CYCLES) >> 8;
    TL1 = (65536 - 1152) & 0xff; TH1 = (65536 - 1152) >> 8;     /* 2400 baud */
    T2L = (65536 - 288) & 0xff; T2H = (65536 - 288) >> 8;       /* 9600 baud */
    SCON = 0x50; S2CON = 0x10;
    TR0 = 1; TR1 = 1;
    IP = 0x02;                           /* the timer interrupts the serial ports */
    IE2 = 1; ES = 1; ET0 = 1; EA = 1;
    WDT_CONTR = 0x35;                    /* 2.3 s */

    for (;;) {
        WDT_CONTR = 0x35;
        if (rx_ready && !external) host_command();
        if (ms) { EA = 0; ms--; EA = 1; millisecond(); }
    }
}
