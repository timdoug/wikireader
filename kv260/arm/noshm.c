/*
 * Preloaded into wikireaderd when the window is shown over ssh -X. SDL 2
 * draws a software-rendered window with MIT-SHM whenever the X server has
 * the extension, but over ssh the shared segment is on the board and the
 * server on another machine, so XShmAttach fails with BadRequest and the X
 * error ends the program. With the extension reported as missing, SDL
 * draws with XPutImage.
 *
 *   LD_PRELOAD=/usr/local/lib/wikireader-noshm.so wikireaderd card.img
 */
int XShmQueryExtension(void *display);

int XShmQueryExtension(void *display)
{
	(void)display;
	return 0;
}
