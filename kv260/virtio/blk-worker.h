/* File worker shared by the C33 board daemon and emulator. */
#ifndef VIRTIO_BLK_WORKER_H
#define VIRTIO_BLK_WORKER_H

#include <pthread.h>
#include "virtio.h"

enum virtio_blk_mode { BLK_INLINE, BLK_FLUSH_ONLY, BLK_WORKER, BLK_INVALID };
enum virtio_blk_mode virtio_blk_parse_mode(const char *name);

struct virtio_blk_worker {
	struct virtio_blk *blk;
	pthread_t thread;
	pthread_mutex_t mutex;
	pthread_cond_t wake;
	struct virtio_blk_io *request;
	int ready[2];
	bool stop, ok, flush_only;
};

/* Returns the file descriptor to poll for completions, or -1 on error. */
int virtio_blk_worker_start(struct virtio_blk_worker *disk, struct virtio_blk *blk,
			    enum virtio_blk_mode mode);
/* Called for POLLIN with exclusive access to the fabric's memory window. */
bool virtio_blk_worker_complete(struct virtio_blk_worker *disk);
/* Finish any file access before closing the image or reusing the worker. */
void virtio_blk_worker_stop(struct virtio_blk_worker *disk);

#endif
