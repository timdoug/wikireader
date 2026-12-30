/* abitest as a Linux program (build-linux.sh): the serial port and the panel
 * are both standard output. */
#include <stdio.h>

int grifo_main(int argc, const char *const *argv);

int debug_print_char(int c) { return putchar(c); }
int lcd_print_char(char c) { return putchar(c); }
void lcd_clear(int colour) { (void)colour; }

int main(int argc, char **argv)
{
	return grifo_main(argc, (const char *const *)argv);
}
