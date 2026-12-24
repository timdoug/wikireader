/* The worker owns only the current file operation. The main thread
 * retains the device, the interrupt lines and all guest memory access. */
#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "blk-worker.h"

enum virtio_blk_mode virtio_blk_parse_mode(const char *name)
{
	if (!strcmp(name, "inline"))
		return BLK_INLINE;
	if (!strcmp(name, "flush"))
		return BLK_FLUSH_ONLY;
	if (!strcmp(name, "worker"))
		return BLK_WORKER;
	return BLK_INVALID;
}

static void *run(void *arg)
{
	struct virtio_blk_worker *disk = arg;

	pthread_mutex_lock(&disk->mutex);
	for (;;) {
		while (!disk->request && !disk->stop)
			pthread_cond_wait(&disk->wake, &disk->mutex);
		if (!disk->request)
			break;
		struct virtio_blk_io *io = disk->request;
		pthread_mutex_unlock(&disk->mutex);
		bool ok = virtio_blk_execute(io);
		pthread_mutex_lock(&disk->mutex);
		disk->ok = ok;
		disk->request = NULL;
		/* At most one byte can be outstanding. The daemon consumes
		 * the notification before submitting the next chunk. */
		ssize_t n;
		do {
			n = write(disk->ready[1], "!", 1);
		} while (n < 0 && errno == EINTR);
		if (n != 1)
			break;
	}
	pthread_mutex_unlock(&disk->mutex);
	close(disk->ready[1]);
	return NULL;
}

static bool submit(void *ctx, struct virtio_blk_io *io)
{
	struct virtio_blk_worker *disk = ctx;

	if (disk->flush_only && io->op != BLK_FLUSH)
		return false;
	pthread_mutex_lock(&disk->mutex);
	disk->request = io;
	pthread_cond_signal(&disk->wake);
	pthread_mutex_unlock(&disk->mutex);
	return true;
}

int virtio_blk_worker_start(struct virtio_blk_worker *disk, struct virtio_blk *blk,
			    enum virtio_blk_mode mode)
{
	int rc;

	if (mode != BLK_WORKER && mode != BLK_FLUSH_ONLY) {
		errno = EINVAL;
		return -1;
	}
	if (pipe(disk->ready))
		return -1;
	disk->flush_only = mode == BLK_FLUSH_ONLY;
	disk->stop = false;
	disk->request = NULL;
	disk->blk = blk;
	if ((rc = pthread_mutex_init(&disk->mutex, NULL)))
		goto close_pipe;
	if ((rc = pthread_cond_init(&disk->wake, NULL)))
		goto destroy_mutex;
	if ((rc = pthread_create(&disk->thread, NULL, run, disk)))
		goto destroy_cond;
	blk->submit = submit;
	blk->submit_ctx = disk;
	return disk->ready[0];

destroy_cond:
	pthread_cond_destroy(&disk->wake);
destroy_mutex:
	pthread_mutex_destroy(&disk->mutex);
close_pipe:
	close(disk->ready[0]);
	close(disk->ready[1]);
	errno = rc;
	return -1;
}

bool virtio_blk_worker_complete(struct virtio_blk_worker *disk)
{
	char byte;
	ssize_t n;

	do {
		n = read(disk->ready[0], &byte, 1);
	} while (n < 0 && errno == EINTR);
	if (n != 1)
		return false;
	pthread_mutex_lock(&disk->mutex);
	bool ok = disk->ok;
	pthread_mutex_unlock(&disk->mutex);
	virtio_blk_complete(disk->blk, ok);
	return true;
}

void virtio_blk_worker_stop(struct virtio_blk_worker *disk)
{
	pthread_mutex_lock(&disk->mutex);
	disk->stop = true;
	pthread_cond_signal(&disk->wake);
	pthread_mutex_unlock(&disk->mutex);
	pthread_join(disk->thread, NULL);
	close(disk->ready[0]);
	pthread_cond_destroy(&disk->wake);
	pthread_mutex_destroy(&disk->mutex);
	disk->blk->submit = NULL;
	disk->blk->submit_ctx = NULL;
}
