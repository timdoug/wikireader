"""Copy jtag_gpio.c, routing only the BL702 GPIO register accesses into the
TAP model: stores to the output-value register, reads of it, and reads of
the input-value register. The mcycle read becomes a counter. Every other
line stays verbatim."""
import sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
subs = {
    '#define PIN_SET(p)      (GPIO_OUT = (gpio_out_shadow |= (p)))':
        '#define PIN_SET(p)      sim_gpio_out_write(gpio_out_shadow |= (p))',
    '#define PIN_CLR(p)      (GPIO_OUT = (gpio_out_shadow &= ~(p)))':
        '#define PIN_CLR(p)      sim_gpio_out_write(gpio_out_shadow &= ~(p))',
    '#define PIN_READ(p)     ((GPIO_IN & (p)) != 0)':
        '#define PIN_READ(p)     sim_pin_read(p)',
    '    gpio_out_shadow = GPIO_OUT;':
        '    gpio_out_shadow = sim_gpio_out_read();',
    '#define GPIO_WRITE(v)   (GPIO_OUT = (v))':
        '#define GPIO_WRITE(v)   sim_gpio_out_write(v)',
    # a counter that advances on every read, so the TCK waits end
    '    __asm__ volatile("csrr %0, mcycle" : "=r"(c));':
        '    static uint32_t sim_mcycle;\n    c = sim_mcycle += 3;',
}
for a, b in subs.items():
    assert s.count(a) == 1, a
    s = s.replace(a, b)
import re
for line in s.split('\n'):
    code = line.split('/*')[0]
    if re.search(r'\bGPIO_OUT\b', code) and not code.startswith('#define GPIO_OUT '):
        raise SystemExit('unrouted GPIO_OUT access: ' + line)
s = '#include "sim.h"\n#define ATTR_TCM_SECTION\n' + s
open(dst, 'w').write(s)
