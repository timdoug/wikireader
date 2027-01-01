/*
 * Firmware for the keyboard controller of the OneChipBook-12, an STC8G2K32S2
 * at 11.0592 MHz. README.md describes the pins, the Fn keys, the pages and the
 * link to the FPGA.
 *
 * Both serial ports work from interrupts. The main loop does one short step a
 * millisecond: a row of keys, a battery sample, the timers, an exchange with
 * the FPGA. It never waits for a port, so keys are scanned at all times.
 */
#include <stdint.h>

#define VERSION "2.0"
#define VERSION_MAJOR 2
#define VERSION_MINOR 0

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
__sbit __at(0x9a) RB8;      __sbit __at(0x99) TI;       __sbit __at(0xa9) ET0;      __sbit __at(0xac) ES;
__sbit __at(0xaf) EA;
#define ADCTIM (*(volatile __xdata uint8_t *)0xfea8)

__sbit __at(0x92) CHARGING;  /* in:  the charge LED line of the charger       */
__sbit __at(0x93) LINK_CLK;  /* out: clock of the link to the FPGA            */
__sbit __at(0x94) LINK_DATA; /* i/o: data of the link                         */
__sbit __at(0xb4) BACKLIGHT; /* out: keyboard backlight                       */
__sbit __at(0xc8) LED_CAPS;  /* out: 0 lights the Caps Lock LED               */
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
 * The link to the FPGA
 *
 * An exchange is a frame out and a frame in, 32 bits each. ../keyboard.sv has
 * the format. A message waits here until the FPGA has accepted it.
 * ====================================================================== */
static volatile __data uint8_t ms;
void tick(void) __interrupt(1) __using(1) { ms++; }

static const __code uint8_t crc_table[256] = {
    0x00, 0x07, 0x0e, 0x09, 0x1c, 0x1b, 0x12, 0x15, 0x38, 0x3f, 0x36, 0x31, 0x24, 0x23, 0x2a, 0x2d,
    0x70, 0x77, 0x7e, 0x79, 0x6c, 0x6b, 0x62, 0x65, 0x48, 0x4f, 0x46, 0x41, 0x54, 0x53, 0x5a, 0x5d,
    0xe0, 0xe7, 0xee, 0xe9, 0xfc, 0xfb, 0xf2, 0xf5, 0xd8, 0xdf, 0xd6, 0xd1, 0xc4, 0xc3, 0xca, 0xcd,
    0x90, 0x97, 0x9e, 0x99, 0x8c, 0x8b, 0x82, 0x85, 0xa8, 0xaf, 0xa6, 0xa1, 0xb4, 0xb3, 0xba, 0xbd,
    0xc7, 0xc0, 0xc9, 0xce, 0xdb, 0xdc, 0xd5, 0xd2, 0xff, 0xf8, 0xf1, 0xf6, 0xe3, 0xe4, 0xed, 0xea,
    0xb7, 0xb0, 0xb9, 0xbe, 0xab, 0xac, 0xa5, 0xa2, 0x8f, 0x88, 0x81, 0x86, 0x93, 0x94, 0x9d, 0x9a,
    0x27, 0x20, 0x29, 0x2e, 0x3b, 0x3c, 0x35, 0x32, 0x1f, 0x18, 0x11, 0x16, 0x03, 0x04, 0x0d, 0x0a,
    0x57, 0x50, 0x59, 0x5e, 0x4b, 0x4c, 0x45, 0x42, 0x6f, 0x68, 0x61, 0x66, 0x73, 0x74, 0x7d, 0x7a,
    0x89, 0x8e, 0x87, 0x80, 0x95, 0x92, 0x9b, 0x9c, 0xb1, 0xb6, 0xbf, 0xb8, 0xad, 0xaa, 0xa3, 0xa4,
    0xf9, 0xfe, 0xf7, 0xf0, 0xe5, 0xe2, 0xeb, 0xec, 0xc1, 0xc6, 0xcf, 0xc8, 0xdd, 0xda, 0xd3, 0xd4,
    0x69, 0x6e, 0x67, 0x60, 0x75, 0x72, 0x7b, 0x7c, 0x51, 0x56, 0x5f, 0x58, 0x4d, 0x4a, 0x43, 0x44,
    0x19, 0x1e, 0x17, 0x10, 0x05, 0x02, 0x0b, 0x0c, 0x21, 0x26, 0x2f, 0x28, 0x3d, 0x3a, 0x33, 0x34,
    0x4e, 0x49, 0x40, 0x47, 0x52, 0x55, 0x5c, 0x5b, 0x76, 0x71, 0x78, 0x7f, 0x6a, 0x6d, 0x64, 0x63,
    0x3e, 0x39, 0x30, 0x37, 0x22, 0x25, 0x2c, 0x2b, 0x06, 0x01, 0x08, 0x0f, 0x1a, 0x1d, 0x14, 0x13,
    0xae, 0xa9, 0xa0, 0xa7, 0xb2, 0xb5, 0xbc, 0xbb, 0x96, 0x91, 0x98, 0x9f, 0x8a, 0x8d, 0x84, 0x83,
    0xde, 0xd9, 0xd0, 0xd7, 0xc2, 0xc5, 0xcc, 0xcb, 0xe6, 0xe1, 0xe8, 0xef, 0xfa, 0xfd, 0xf4, 0xf3,
};

enum { M_NONE, M_KEY, M_VERSION, M_VOLTAGE, M_CHARGE, M_SWITCHES, M_SERIAL1, M_SERIAL2, M_BREAK,
       M_SYNC = 31, M_STATE = 32 };                         /* to the FPGA   */
enum { G_HELLO = 1, G_SET, G_CELL, G_SHOW, G_SERIAL1 = 6, G_SERIAL2 };  /* from the guest */
enum { SET_BACKLIGHT, SET_CAPS, SET_VGA, SET_SERIAL };

/* The state of the WikiReader input: a message that replaces the last one. */
static __data uint8_t buttons, pointer_x, pointer_y;
static __bit pointer_shown, touch, state_waits;

/* Key messages wait in a queue. The others are read at the time of sending:
 * bit n of reports stands for the message M_VERSION + n. */
#define QUEUE 32
static __xdata uint8_t key_usage[QUEUE], key_state[QUEUE];
static __data uint8_t q_head, q_tail, reports;
enum { R_VERSION = 1, R_VOLTAGE = 2, R_CHARGE = 4, R_SWITCHES = 8 };

/* The bytes of the USB serial port. */
#define RING 128
static __xdata uint8_t serial_in[RING], serial_out[RING];
static volatile __data uint8_t si_head, si_tail, so_head, so_tail, breaks, break_age;
static volatile __bit so_idle;
static volatile __bit serial_on, break_waits;    /* serial_on: the bytes go to the guest */

static volatile __data uint8_t l0, l1, l2, l3;   /* the frame on the wires */
static __data uint8_t out_type, out_0, out_1, misses, busy;
static __bit linked, unsure;            /* unsure: the last frame had no answer */
#define ANSWERED (linked && misses < 50)
static __bit out_seq, in_seq;           /* of the last messages accepted */

static bool_t queue_full(void) { return ((q_head + 1) & (QUEUE - 1)) == q_tail; }
static void put_key(uint8_t usage, uint8_t state)
{
    if (queue_full()) return;
    key_usage[q_head] = usage; key_state[q_head] = state;
    q_head = (q_head + 1) & (QUEUE - 1);
}

/* 32 bits out and 32 bits in, about 45 us. The FPGA reads the data line 0.2 us
 * after a falling clock edge and changes it 0.3 us after one. */
static void wires(void) __naked
{
    __asm
        .macro  byte_out value
        mov     a, value
        .rept   8
        rlc     a
        mov     _LINK_DATA, c
        clr     _LINK_CLK
        nop
        nop
        setb    _LINK_CLK
        .endm
        .endm
        .macro  byte_in value
        .rept   8
        clr     _LINK_CLK
        nop
        nop
        nop
        nop
        mov     c, _LINK_DATA
        setb    _LINK_CLK
        rlc     a
        nop
        .endm
        mov     value, a
        .endm
        byte_out _l0
        byte_out _l1
        byte_out _l2
        byte_out _l3
        nop
        setb    _LINK_DATA
        byte_in _l0
        byte_in _l1
        byte_in _l2
        byte_in _l3
        ret
    __endasm;
}

static void choose_message(void);
static void delivered(void);
static void not_taken(void);
static void link_up(void);
static bool_t receive(uint8_t type, uint8_t a, uint8_t b);

static void exchange(void)
{
    uint8_t type;
    if (!linked) {
        /* A build of the FPGA with a PS/2 receiver drops this frame: the bits at
         * the places of the start bits are 1. */
        out_type = M_SYNC; out_0 = out_1 = 0xff; out_seq = 1;
    } else if (!unsure) choose_message();
    l0 = out_type;
    if (out_type == M_NONE || out_type == M_SYNC ? out_seq : !out_seq) l0 |= 0x80;
    if (in_seq) l0 |= 0x40;
    l1 = out_0; l2 = out_1;
    l3 = crc_table[(uint8_t)(crc_table[(uint8_t)(crc_table[(uint8_t)(0xff ^ l0)] ^ l1)] ^ l2)];
    wires();
    if (crc_table[(uint8_t)(crc_table[(uint8_t)(crc_table[(uint8_t)(0xff ^ l0)] ^ l1)] ^ l2)] != l3) {
        unsure = 1; busy = 0;
        if (misses < 50) misses++;
        return;
    }
    unsure = 0; misses = 0;
    type = l0 & 0x3f;
    if (type == M_SYNC) { linked = 0; return; }             /* the FPGA was reset */
    if (!linked) { linked = 1; link_up(); }
    else if (out_type != M_NONE) {
        if (((l0 & 0x40) != 0) != out_seq) { out_seq = !out_seq; delivered(); busy = 6; }
        else not_taken();
    }
    if (type != M_NONE && ((l0 & 0x80) != 0) != in_seq && receive(type, l1, l2)) { in_seq = !in_seq; busy = 6; }
}

/* ======================================================================
 * Keys
 * ====================================================================== */
/* Key number = line * 8 + row: P2 drives a row low, P0 and P4 read 16 lines.
 * The codes are USB HID usages. */
enum { NONE = 0, HERE = 1,              /* HERE: pressed for the pointer or a button */
       U_ENTER = 0x28, U_CAPS = 0x39, U_F6 = 0x3f, U_F7 = 0x40, U_F8 = 0x41, U_F12 = 0x45, U_PAUSE = 0x48,
       U_INS = 0x49, U_HOME = 0x4a, U_PGUP = 0x4b, U_END = 0x4d, U_PGDN = 0x4e,
       U_LCTRL = 0xe0, U_LALT = 0xe2 };
enum { K_FN = 0x00, K_F1 = 0x01, K_F5 = 0x08,
       K_1 = 0x10, K_ESC = 0x16, K_INS = 0x1d, K_F2 = 0x31, K_3 = 0x38,
       K_F3 = 0x3d, K_F4 = 0x3e, K_F12 = 0x44, K_KANA = 0x4d, K_RCTRL = 0x4f,
       K_R = 0x5a, K_ENTER = 0x6c, K_BKSP = 0x6d, K_UP = 0x7b,
       K_LEFT = 0x7c, K_DOWN = 0x7e, K_RIGHT = 0x7f, NO_KEY = 0xff };
static const __code uint8_t key_code[128] = {
    NONE, 0x3a, NONE, NONE, NONE, 0xe1, NONE, NONE,           /* Fn F1 Shift          */
    0x3e, 0xe0, 0x48, NONE, NONE, NONE, NONE, NONE,           /* F5 Ctrl Pause        */
    0x1e, 0x35, 0x14, 0x04, 0x1d, 0x2b, 0x29, NONE,           /* 1 ` Q A Z Tab Esc    */
    0x43, NONE, NONE, NONE, NONE, 0x49, NONE, NONE,           /* F10 Ins              */
    0x46, NONE, NONE, 0x19, NONE, NONE, 0x44, NONE,           /* PrtSc V F11          */
    0x1f, NONE, 0x1a, 0x16, 0x1b, 0x39, 0x47, NONE,           /* 2 W S X Caps ScrLk   */
    NONE, 0x3b, NONE, NONE, NONE, NONE, NONE, 0x4d,           /* F2 End               */
    0x20, NONE, 0x08, 0x07, 0x06, 0x3c, 0x3d, NONE,           /* 3 E D C F3 F4        */
    NONE, 0x4c, NONE, NONE, 0x45, NONE, 0x2c, NONE,           /* Del F12 Space        */
    0x26, 0x41, 0x12, 0x0f, 0x37, 0x40, NONE, 0xe4,           /* 9 F8 O L . F7 Ctrl   */
    0x24, 0x23, 0x18, 0x0d, 0x10, 0x1c, 0x0b, 0x11,           /* 7 6 U J M Y H N      */
    0x21, 0x22, 0x15, 0x09, 0x19, 0x17, 0x0a, 0x05,           /* 4 5 R F V T G B      */
    0x25, 0x2e, 0x0c, 0x0e, 0x36, 0x30, 0x3f, NONE,           /* 8 = I K , ] F6       */
    NONE, 0x42, NONE, NONE, 0x28, 0x2a, NONE, NONE,           /* F9 Enter Backspace   */
    0x27, 0x2d, 0x13, 0x33, 0x31, 0x2f, 0x34, 0x38,           /* 0 - P ; \ [ ' /      */
    NONE, NONE, NONE, 0x52, 0x50, NONE, 0x51, 0x4f            /* arrows               */
};

static __xdata uint8_t sent[128];       /* the code of each key pressed for the guest, or HERE */
static __xdata uint8_t opens[128];      /* scans since a pressed key was last closed */
static __xdata uint16_t raw[8], pressed[8];
static __data uint8_t row;
static __bit fn;

static __data uint8_t repeat_key;
static __xdata uint16_t repeat_left;
#define REPEAT_DELAY 460                /* ms */
#define REPEAT_PERIOD 58

/* The three keys with a choice of codes. The numbers match the data flash of
 * the vendor firmware, which has the choices 1 to 5. */
#define CHOICES 6
static const __code uint8_t choice_code[CHOICES + 1] = { NONE, U_INS, U_F7, U_HOME, U_F6, U_F8, U_LALT };
static const __code char choice_name[CHOICES + 1][7] = { "", "INS", "F7", "HOME", "F6", "F8", "Alt" };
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

static void repeat_from(uint8_t k) { repeat_key = k; repeat_left = REPEAT_DELAY; }

/* One of these keys moves the pointer, touches or hides the pointer. */
static bool_t pointer_key(uint8_t k)
{
    return k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT || k == K_ENTER || k == K_ESC;
}
static void move(uint8_t k, uint8_t step)
{
    if (k == K_UP)    pointer_y = pointer_y < step ? 0 : pointer_y - step;
    if (k == K_DOWN)  pointer_y = pointer_y > 207 - step ? 207 : pointer_y + step;
    if (k == K_LEFT)  pointer_x = pointer_x < step ? 0 : pointer_x - step;
    if (k == K_RIGHT) pointer_x = pointer_x > 239 - step ? 239 : pointer_x + step;
    state_waits = 1;
}
/* The buttons and the keys of the pointer. Returns 0 for a key of the guest. */
static bool_t press_here(uint8_t k)
{
    if (k == K_F1)      buttons |= 2;                       /* search */
    else if (k == K_F2) buttons |= 4;                       /* history */
    else if (k == K_F3) buttons |= 1;                       /* random */
    else if (k == K_F4) { pointer_shown = !pointer_shown; touch = 0; }
    else if (!pointer_shown || !pointer_key(k)) return 0;
    else if (k == K_ENTER) touch = 1;
    else if (k == K_ESC)   { pointer_shown = 0; touch = 0; }
    else { move(k, 4); repeat_from(k); }
    sent[k] = HERE;
    state_waits = 1;
    return 1;
}
static void press(uint8_t k, uint8_t c)
{
    if (c == NONE || queue_full()) return;
    put_key(c, 1);
    sent[k] = c;
    if (c < U_LCTRL && c != U_CAPS && c != U_PAUSE) repeat_from(k);
}
static void release(uint8_t k)
{
    uint8_t c = sent[k];
    sent[k] = NONE;
    if (k == repeat_key) repeat_key = NO_KEY;
    if (c == NONE) return;
    if (c != HERE) { put_key(c, 0); return; }
    if (k == K_F1) buttons &= ~2;
    else if (k == K_F2) buttons &= ~4;
    else if (k == K_F3) buttons &= ~1;
    else if (k == K_ENTER) touch = 0;
    else return;
    state_waits = 1;
}
static void repeat_step(void)
{
    uint8_t c;
    if (repeat_key == NO_KEY || --repeat_left) return;
    repeat_left = REPEAT_PERIOD;
    c = sent[repeat_key];
    if (c != HERE) { if (q_head == q_tail) put_key(c, 2); }
    else if (pointer_shown && !state_waits) move(repeat_key, 8);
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

/* The guest gets the battery state every 10 s, and about 2 s after a change. */
static __data uint8_t report_age, reported_percent;   /* in 0.25 s */
static __bit reported_charging;
static void report_timer(void)           /* every 250 ms */
{
    if (report_age < 255) report_age++;
    if (!battery_mv || report_age < 8) return;
    if (report_age < 40 && percent == reported_percent && charging == reported_charging) return;
    reported_percent = percent; reported_charging = charging; report_age = 0;
    reports |= R_VOLTAGE | R_CHARGE;
}

/* ======================================================================
 * Pages and the Fn keys
 * ====================================================================== */
enum { CLOSED, MONITOR, STATUS, MAPPING };
static __data uint8_t menu;
static __xdata uint16_t menu_idle, redraw, reset_left, warn_left;
static __xdata uint8_t guest_text[256];  /* shown while no page is open */
static __xdata uint16_t guest_left;      /* ms */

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
        text(AT(4, 0), "FPGA     :");  text(AT(4, 10), ANSWERED ? "Linked" : "No answer");
        text(AT(5, 0), "Reset    :");  text(AT(5, 23), "(Fn+R)");
        text(AT(7, 0), "Esc closes");  text(AT(7, 17), "Keyboard v" VERSION);
    } else if (menu == MAPPING) {
        text(AT(0, 0), "Key mapping");
        text(AT(2, 0), "R-Ctrl   :");  text(AT(2, 10), choice[0] == 1 ? "Ctrl" : choice_name[choice[0]]); text(AT(2, 18), "(Fn+R-Ctrl)");
        text(AT(3, 0), "INS      :");  text(AT(3, 10), choice_name[choice[1]]);       text(AT(3, 18), "(Fn+INS)");
        text(AT(4, 0), "KANA     :");  text(AT(4, 10), choice_name[choice[2]]);       text(AT(4, 18), "(Fn+KANA)");
        text(AT(7, 0), "Esc closes");
    } else if (!warn_left || warn_left >= 5000) {
        for (i = 0, p = frame + 1; ; ) { *p++ = guest_text[i]; if (!++i) break; }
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
    case K_1: VGA_OUT = !VGA_OUT; reports |= R_SWITCHES; break;
    case K_3: BACKLIGHT = !BACKLIGHT; reports |= R_SWITCHES; break;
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
        if (k == K_LEFT)  press(k, U_HOME);
        if (k == K_RIGHT) press(k, U_END);
        if (k == K_UP)    press(k, U_PGUP);
        if (k == K_DOWN)  press(k, U_PGDN);
        if (k == K_F12)   press(k, U_F12);
        return;
    }
    redraw = 0;
}

static void key_down(uint8_t k)
{
    menu_idle = 0;
    if (k == K_FN) { fn = 1; return; }
    if (fn) { fn_key(k); return; }
    if (menu == CLOSED) { if (!press_here(k)) press(k, code_of(k)); return; }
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

/* A change waits while the last state is unsent or the queue is full, so none is
 * lost. Fn and the pages don't depend on the FPGA. */
static bool_t ready(uint8_t k, bool_t down)
{
    if (down) {
        if (fn || menu != CLOSED || k == K_FN) return 1;
        if (k == K_F1 || k == K_F2 || k == K_F3 || k == K_F4 || (pointer_shown && pointer_key(k))) return !state_waits;
    } else {
        if (sent[k] == NONE) return 1;
        if (sent[k] == HERE) return !state_waits;
    }
    return !queue_full();
}

/* One row a millisecond. A press counts at the first closed sample; a release
 * counts at the second open one in a row, 8 ms apart. */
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
            if ((now & bit) || !ready(k, 1) || phantom(bit)) continue;
            now |= bit;
            key_down(k);
        } else if (now & bit) {
            if (opens[k] < 1) { opens[k]++; continue; }
            if (!ready(k, 0)) continue;
            now &= ~bit;
            key_up(k);
        }
    }
    pressed[row] = now;
    row = (row + 1) & 7;
    P2 = ~(1 << row);                    /* the lines settle until the next call */
}

/* ======================================================================
 * USB-C: UART1 through the CH340, 115200 baud
 * ====================================================================== */
void usb_interrupt(void) __interrupt(4)
{
    uint8_t v;
    if (RI) {
        v = SBUF;
        if (!RB8) {                      /* the line was low too long */
            if (!v) { if (!breaks && serial_on) break_waits = 1; breaks++; break_age = 0; }
        }
        else {
            breaks = 0;
            if (((si_head + 1) & (RING - 1)) != si_tail) { serial_in[si_head] = v; si_head = (si_head + 1) & (RING - 1); }
        }
        RI = 0;
    }
    if (TI) {
        TI = 0;
        if (so_tail == so_head) so_idle = 1;
        else { SBUF = serial_out[so_tail]; so_tail = (so_tail + 1) & (RING - 1); }
    }
}
static uint8_t serial_room(void) { return (so_tail - so_head - 1) & (RING - 1); }
static void serial_put(uint8_t v)
{
    serial_out[so_head] = v;
    so_head = (so_head + 1) & (RING - 1);
    if (so_idle) { so_idle = 0; TI = 1; }
}
static void serial_text(const __code char *s) { while (*s) serial_put(*s++); }
static void serial_number(uint16_t v)
{
    uint16_t d = 10000;
    while (d > v && d > 1) d /= 10;
    for (; d; d /= 10) serial_put('0' + v / d % 10);
}
/* While the guest doesn't use the port, a '?' is answered here. */
static void serial_step(void)
{
    uint8_t v;
    /* stcgal sends 7F at 2400 baud every 30 ms while it waits for the boot ROM.
     * Each one has two low times of 0.4 ms, which arrive here as breaks. */
    if (breaks >= 20) { EA = 0; IAP_CONTR = 0x60; for (;;) ; }   /* reset into the boot ROM */
    if (breaks && ++break_age == 100) breaks = 0;
    if (serial_on || si_tail == si_head) return;
    v = serial_in[si_tail];
    si_tail = (si_tail + 1) & (RING - 1);
    if (v != '?' || serial_room() < 64) return;
    serial_text("keyboard " VERSION ": battery "); serial_number(battery_mv);
    serial_text(" mV, ");                          serial_number(percent);
    serial_text(charging ? "%, charging, " : "%, ");
    serial_text(ANSWERED ? "FPGA linked\r\n" : "no FPGA\r\n");
}

/* ======================================================================
 * The messages
 * ====================================================================== */
static void choose_message(void)
{
    if (state_waits) {
        state_waits = 0;
        out_type = M_STATE | buttons;
        if (pointer_shown) out_type |= 0x10;
        if (touch) out_type |= 0x08;
        out_0 = pointer_x; out_1 = pointer_y;
    } else if (q_head != q_tail) {
        out_type = M_KEY; out_0 = key_usage[q_tail]; out_1 = key_state[q_tail];
    } else if (reports & R_VERSION) {
        out_type = M_VERSION; out_0 = VERSION_MAJOR; out_1 = VERSION_MINOR;
    } else if (reports & R_VOLTAGE) {
        out_type = M_VOLTAGE; out_0 = battery_mv; out_1 = battery_mv >> 8;
    } else if (reports & R_CHARGE) {
        out_type = M_CHARGE; out_0 = percent; out_1 = charging ? 1 : 0;
    } else if (reports & R_SWITCHES) {
        out_type = M_SWITCHES; out_0 = 0; out_1 = 0;
        if (BACKLIGHT) out_0 |= 1;
        if (!LED_CAPS) out_0 |= 2;
        if (VGA_OUT)   out_0 |= 4;
    } else if (break_waits) {
        out_type = M_BREAK; out_0 = out_1 = 0;
    } else if (serial_on && si_tail != si_head) {
        out_type = M_SERIAL1; out_0 = serial_in[si_tail]; out_1 = 0;
        if (((si_tail + 1) & (RING - 1)) != si_head) { out_type = M_SERIAL2; out_1 = serial_in[(si_tail + 1) & (RING - 1)]; }
    } else {
        out_type = M_NONE; out_0 = out_1 = 0;
    }
}
static void not_taken(void) { if (out_type & M_STATE) state_waits = 1; }
static void delivered(void)
{
    if (out_type & M_STATE) return;
    switch (out_type) {
    case M_KEY:     q_tail = (q_tail + 1) & (QUEUE - 1); break;
    case M_BREAK:   break_waits = 0; break;
    case M_SERIAL1: si_tail = (si_tail + 1) & (RING - 1); break;
    case M_SERIAL2: si_tail = (si_tail + 2) & (RING - 1); break;
    default:        reports &= ~(1 << (out_type - M_VERSION));
    }
}

/* A new guest: it gets the state of everything, and keys from now on. */
static void new_guest(void)
{
    uint8_t i;
    q_tail = q_head;
    for (i = 0; i < 128; i++) if (sent[i] != HERE) sent[i] = NONE;
    if (repeat_key != NO_KEY && sent[repeat_key] != HERE) repeat_key = NO_KEY;
    serial_on = 0; break_waits = 0; LED_CAPS = 1;
    if (guest_left) guest_left = 1;
    reports = R_VERSION | R_SWITCHES;
    reported_percent = 255; report_age = 8;     /* the battery state with the next measurement */
}
static void link_up(void)
{
    uint8_t i;
    for (i = 0; i < 128; i++) sent[i] = NONE;
    repeat_key = NO_KEY;
    buttons = 0; touch = 0; pointer_shown = 0; pointer_x = 120; pointer_y = 104;
    state_waits = 0;                     /* the FPGA has the same state after a reset */
    new_guest();
    state_waits = 1;
}

/* A message of the guest. Returns 0 to get it again later. */
static bool_t receive(uint8_t type, uint8_t a, uint8_t b)
{
    uint8_t i;
    switch (type) {
    case G_HELLO: new_guest(); break;
    case G_SET:
        if (a == SET_BACKLIGHT) BACKLIGHT = b != 0;
        if (a == SET_CAPS)      LED_CAPS = b == 0;
        if (a == SET_VGA)       VGA_OUT = b != 0;
        if (a == SET_SERIAL)    { serial_on = b != 0; if (serial_on) si_tail = si_head; }
        else reports |= R_SWITCHES;
        redraw = 0;
        break;
    case G_CELL: guest_text[a] = b - 0x20; redraw = 0; break;
    case G_SHOW:                         /* a: seconds; 0 clears the text */
        if (a) { guest_left = (uint16_t)(a > 60 ? 60 : a) * 1000; redraw = 0; break; }
        for (i = 0; ; ) { guest_text[i] = 0x5f; if (!++i) break; }
        if (guest_left) guest_left = 1;
        break;
    case G_SERIAL1: case G_SERIAL2:
        if (!serial_on) break;
        if (serial_room() < 2) return 0;
        serial_put(a);
        if (type == G_SERIAL2) serial_put(b);
    }
    return 1;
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
    if (!--quarter) { quarter = 250; report_timer(); }

    repeat_step();
    serial_step();
    if (reset_left && !--reset_left) FPGA_RST = 1;

    /* The CPU stops for 5 ms to erase a sector. */
    if (save) {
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

    if (guest_left && !--guest_left && menu == CLOSED && !(warn_left && warn_left < 5000)) push_button(B_EXIT);

    if (redraw) redraw--;
    if (!osd_busy) {
        if (button_n) {
            frame[0] = 0xf0; frame[1] = 0xa0 | button[0]; frame[2] = 0x90 | button[0];
            button_n--;
            for (i = 0; i < button_n; i++) button[i] = button[i + 1];
            osd_start(3);
        } else if (!redraw && (menu == STATUS || menu == MAPPING ||
                               (menu == CLOSED && (guest_left || (warn_left && warn_left < 5000))))) {
            redraw = 800;
            draw_page();
        }
    }

    if (unsure)                          /* the FPGA waits for 95 us without a clock */
        for (i = 200; i; i--) __asm__("nop");
    exchange();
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
    for (i = 0; ; ) { guest_text[i] = 0x5f; if (!++i) break; }
    q_head = q_tail = si_head = si_tail = so_head = so_tail = breaks = 0;
    so_idle = 1; guest_left = 0;
    linked = 0; unsure = 0; in_seq = 0; misses = busy = reports = 0;
    repeat_key = NO_KEY; repeat_left = 1;
    battery_mv = 0; menu_idle = redraw = reset_left = warn_left = 0;
    report_age = 0; reported_percent = 255; osd_pos = osd_len = 0;
    P2 = 0xfe;

    P_SW2 |= 0x80; ADCTIM = 0x3f; P_SW2 &= 0x7f;
    ADCCFG = 0x2f;                       /* result right-aligned, slowest clock */

    TMOD = 0;                            /* timers 0 and 1: 16 bits with reload */
    AUXR = 0xd4;                         /* timers 0, 1 and 2 at the full clock, timer 2 on */
    TL0 = (65536 - 11059) & 0xff; TH0 = (65536 - 11059) >> 8;   /* 1 ms */
    TL1 = (65536 - 24) & 0xff; TH1 = (65536 - 24) >> 8;         /* 115200 baud */
    T2L = (65536 - 288) & 0xff; T2H = (65536 - 288) >> 8;       /* 9600 baud */
    SCON = 0x50; S2CON = 0x10;
    TR0 = 1; TR1 = 1;
    IE2 = 1; ES = 1; ET0 = 1; EA = 1;
    WDT_CONTR = 0x35;                    /* 2.3 s */

    for (;;) {
        WDT_CONTR = 0x35;
        if (ms) { EA = 0; ms--; EA = 1; millisecond(); }
        else if (busy) { busy--; exchange(); }   /* more right after a message */
    }
}
