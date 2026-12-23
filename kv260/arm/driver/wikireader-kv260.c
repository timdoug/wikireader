// SPDX-License-Identifier: GPL-2.0
/*
 * The KV260 fabrics: the WikiReader (kv260/rtl/kv260_wikireader.sv) and
 * the C33 Linux machine (kv260/rtl/kv260_c33_linux.sv).
 *
 * The fabric reaches the guest's RAM through an HP port. The WikiReader
 * has a contiguous 32 MiB buffer. The C33 Linux machine has ram_mib MiB
 * and can map scattered blocks in front of a contiguous scanout buffer.
 * The device node, /dev/wikireader or /dev/c33-linux, gives the daemon the
 * register block at mmap offset 0, and the fabric's level interrupt in the
 * UIO style: read() blocks until the interrupt fires and returns the count
 * as a u32, the interrupt stays masked until a write() of a nonzero u32,
 * and poll() reports a pending interrupt as readable.
 *
 * At mmap offset 64 KiB is the guest RAM: the DMA buffer itself for the
 * WikiReader, and for the Linux machine the fabric's window onto it (the
 * second register range), whose accesses pass through the machine's
 * caches. The window is mapped as strongly ordered device memory, so each
 * store has completed in the fabric when the next access starts.
 *
 * WIKIREADER_IOC_DMABUF exports a range of guest RAM as a dma-buf
 * (wikireader-kv260.h), which a display controller imports to scan out a
 * framebuffer. The buffer stays allocated while the device is bound.
 *
 * WIKIREADER_IOC_READ_WINDOW uses a ZynqMP DMA channel for long reads
 * through the same window as mmap, including data dirty in the C33 caches.
 */
#include <linux/completion.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iosys-map.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/sizes.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "wikireader-kv260.h"

#define WR_ID		0x0000
#define WR_REG_SIZE	SZ_64K
#define WR_RUN		BIT(0)
#define WR_HOLD		BIT(5)
#define WR_FORWARD	0x0028
#define WR_PENDING	BIT(31)
#define WR_STORE	BIT(30)
#define WR_AXI_ERRORS	0x004c
#define WR_MAP_CONTROL	0x005c
#define WR_MAP_DATA	0x0060
#define WR_MAP_ID	0x4d415000
#define WR_BLOCK_SHIFT	18
#define WR_BLOCK_SIZE	BIT(WR_BLOCK_SHIFT)
#define WR_MAP_ENTRIES	BIT(32 - WR_BLOCK_SHIFT)
#define WR_MAX_MIB	3072

static unsigned int ram_mib = 256;
module_param(ram_mib, uint, 0444);
MODULE_PARM_DESC(ram_mib, "C33 Linux machine guest RAM in MiB, 16-3072 (256)");

struct wikireader_block {
	struct page *page;
	dma_addr_t dma;
};

struct wikireader_variant {
	const char *name;
	u32 id;
	u32 control, ram_low, ram_high;
	/* The register for the RAM size in MiB, or 0 for a fixed size. */
	u32 ram_mib;
	size_t ram_size;
	bool window;
};

static const struct wikireader_variant wikireader_fabric = {
	.name = "wikireader",
	.id = 0x57524b56,
	.control = 0x0004,
	.ram_low = 0x0010,
	.ram_high = 0x0014,
	.ram_size = SZ_32M,
};

static const struct wikireader_variant c33_linux_fabric = {
	.name = "c33-linux",
	.id = 0x4c333343,
	.control = 0x0004,
	.ram_low = 0x0014,
	.ram_high = 0x0018,
	.ram_mib = 0x0050,
	.window = true,
};

struct wikireader_window {
	struct dma_chan *chan;
	struct mutex lock;
	struct completion done;
	dma_addr_t base, marker_dma;
	u32 *marker;
	void *buf;
	bool failed;
};

struct wikireader {
	struct device *dev;
	const struct wikireader_variant *variant;
	void __iomem *regs;
	resource_size_t regs_phys;
	resource_size_t window_phys;
	void *ram;
	dma_addr_t ram_dma;
	size_t ram_size;
	/* In block mode ram and ram_dma describe the contiguous tail. */
	struct wikireader_block *blocks;
	unsigned int nblocks;
	int irq;
	spinlock_t lock;
	bool masked;
	u32 count;
	wait_queue_head_t wait;
	struct miscdevice misc;
	struct wikireader_window window;
};

static irqreturn_t wikireader_irq(int irq, void *data)
{
	struct wikireader *wr = data;

	spin_lock(&wr->lock);
	if (!wr->masked) {
		disable_irq_nosync(irq);
		wr->masked = true;
	}
	wr->count++;
	spin_unlock(&wr->lock);
	wake_up_interruptible(&wr->wait);
	return IRQ_HANDLED;
}

static struct wikireader *file_wikireader(struct file *file)
{
	return container_of(file->private_data, struct wikireader, misc);
}

static ssize_t wikireader_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	struct wikireader *wr = file_wikireader(file);
	u32 seen = READ_ONCE(wr->count);
	int ret;

	if (len != sizeof(u32))
		return -EINVAL;
	if (!(file->f_flags & O_NONBLOCK) || seen == 0) {
		ret = wait_event_interruptible(wr->wait, READ_ONCE(wr->masked));
		if (ret)
			return ret;
	}
	seen = READ_ONCE(wr->count);
	return copy_to_user(buf, &seen, sizeof(seen)) ? -EFAULT : sizeof(seen);
}

static ssize_t wikireader_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	struct wikireader *wr = file_wikireader(file);
	unsigned long flags;
	u32 enable;

	if (len != sizeof(u32))
		return -EINVAL;
	if (copy_from_user(&enable, buf, sizeof(enable)))
		return -EFAULT;
	spin_lock_irqsave(&wr->lock, flags);
	if (enable && wr->masked) {
		wr->masked = false;
		enable_irq(wr->irq);
	}
	spin_unlock_irqrestore(&wr->lock, flags);
	return sizeof(enable);
}

static __poll_t wikireader_poll(struct file *file, poll_table *wait)
{
	struct wikireader *wr = file_wikireader(file);

	poll_wait(file, &wr->wait, wait);
	return READ_ONCE(wr->masked) ? EPOLLIN | EPOLLRDNORM : 0;
}

static int wikireader_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct wikireader *wr = file_wikireader(file);
	unsigned long size = vma->vm_end - vma->vm_start;
	unsigned long offset = vma->vm_pgoff << PAGE_SHIFT;

	if (offset == 0 && size <= WR_REG_SIZE) {
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
		return remap_pfn_range(vma, vma->vm_start, wr->regs_phys >> PAGE_SHIFT,
				       size, vma->vm_page_prot);
	}
	if (offset == WR_REG_SIZE && size <= wr->ram_size && wr->variant->window) {
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
		return remap_pfn_range(vma, vma->vm_start, wr->window_phys >> PAGE_SHIFT,
				       size, vma->vm_page_prot);
	}
	if (offset == WR_REG_SIZE && size <= wr->ram_size) {
		vma->vm_pgoff = 0;
		return dma_mmap_coherent(wr->dev, vma, wr->ram, wr->ram_dma, size);
	}
	return -EINVAL;
}

/* An exported range of guest RAM. */
struct wikireader_export {
	struct wikireader *wr;
	size_t offset, size;
};

static struct sg_table *wikireader_map_dma_buf(struct dma_buf_attachment *attach,
					       enum dma_data_direction dir)
{
	struct wikireader_export *ex = attach->dmabuf->priv;
	struct wikireader *wr = ex->wr;
	struct sg_table *sgt;
	int ret;

	sgt = kzalloc(sizeof(*sgt), GFP_KERNEL);
	if (!sgt)
		return ERR_PTR(-ENOMEM);
	ret = dma_get_sgtable(wr->dev, sgt, wr->ram + ex->offset, wr->ram_dma + ex->offset,
			      ex->size);
	if (ret)
		goto free;
	/*
	 * The range is written by the fabric, never through the CPU caches,
	 * so the mapping skips cache maintenance.
	 */
	ret = dma_map_sgtable(attach->dev, sgt, dir, DMA_ATTR_SKIP_CPU_SYNC);
	if (ret)
		goto table;
	return sgt;
table:
	sg_free_table(sgt);
free:
	kfree(sgt);
	return ERR_PTR(ret);
}

static void wikireader_unmap_dma_buf(struct dma_buf_attachment *attach, struct sg_table *sgt,
				     enum dma_data_direction dir)
{
	dma_unmap_sgtable(attach->dev, sgt, dir, DMA_ATTR_SKIP_CPU_SYNC);
	sg_free_table(sgt);
	kfree(sgt);
}

/*
 * The kernel mapping, which importers built on the DRM DMA helpers, such
 * as the ZynqMP display driver, require: the range inside the coherent
 * allocation.
 */
static int wikireader_vmap_dma_buf(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct wikireader_export *ex = dmabuf->priv;

	iosys_map_set_vaddr(map, ex->wr->ram + ex->offset);
	return 0;
}

static void wikireader_vunmap_dma_buf(struct dma_buf *dmabuf, struct iosys_map *map)
{
}

static void wikireader_release_dma_buf(struct dma_buf *dmabuf)
{
	kfree(dmabuf->priv);
}

static const struct dma_buf_ops wikireader_dma_buf_ops = {
	.map_dma_buf = wikireader_map_dma_buf,
	.unmap_dma_buf = wikireader_unmap_dma_buf,
	.vmap = wikireader_vmap_dma_buf,
	.vunmap = wikireader_vunmap_dma_buf,
	.release = wikireader_release_dma_buf,
};

static long wikireader_export(struct wikireader *wr, struct wikireader_dmabuf __user *uarg)
{
	DEFINE_DMA_BUF_EXPORT_INFO(info);
	struct wikireader_dmabuf arg;
	struct wikireader_export *ex;
	struct dma_buf *dmabuf;
	int fd;

	if (copy_from_user(&arg, uarg, sizeof(arg)))
		return -EFAULT;
	if (arg.flags || !arg.size || !PAGE_ALIGNED(arg.offset) || !PAGE_ALIGNED(arg.size) ||
	    arg.offset > wr->ram_size || arg.size > wr->ram_size - arg.offset)
		return -EINVAL;
	if (arg.offset < wr->nblocks * WR_BLOCK_SIZE)
		return -EOPNOTSUPP;
	ex = kzalloc(sizeof(*ex), GFP_KERNEL);
	if (!ex)
		return -ENOMEM;
	ex->wr = wr;
	ex->offset = arg.offset - wr->nblocks * WR_BLOCK_SIZE;
	ex->size = arg.size;

	info.ops = &wikireader_dma_buf_ops;
	info.size = arg.size;
	info.flags = O_RDWR;
	info.priv = ex;
	dmabuf = dma_buf_export(&info);
	if (IS_ERR(dmabuf)) {
		kfree(ex);
		return PTR_ERR(dmabuf);
	}
	fd = dma_buf_fd(dmabuf, O_CLOEXEC);
	if (fd < 0) {
		dma_buf_put(dmabuf);
		return fd;
	}
	arg.fd = fd;
	if (copy_to_user(uarg, &arg, sizeof(arg)))
		return -EFAULT;
	return 0;
}

/* Only the 128-bit full-power domain engines can use this path. */
static bool wikireader_fpd(struct dma_chan *chan, void *arg)
{
	struct device_node *node = dmaengine_get_dma_device(chan)->of_node;
	u32 width;

	return of_device_is_compatible(node, "xlnx,zynqmp-dma-1.0") &&
	       !of_property_read_u32(node, "xlnx,bus-width", &width) && width == 128;
}

static void wikireader_release_window(void *data)
{
	struct wikireader *wr = data;
	struct wikireader_window *w = &wr->window;
	struct device *dev = dmaengine_get_dma_device(w->chan);

	dmaengine_terminate_sync(w->chan);
	dma_free_coherent(dev, 32, w->marker, w->marker_dma);
	kfree(w->buf);
	dma_unmap_resource(dev, w->base, wr->ram_size, DMA_TO_DEVICE, 0);
	dma_release_channel(w->chan);
	w->chan = NULL;
}

static int wikireader_setup_window(struct wikireader *wr)
{
	struct wikireader_window *w = &wr->window;
	struct device *dev;
	dma_cap_mask_t mask;

	dma_cap_zero(mask);
	dma_cap_set(DMA_MEMCPY, mask);
	w->chan = dma_request_channel(mask, wikireader_fpd, NULL);
	if (!w->chan)
		return -ENODEV;
	dev = dmaengine_get_dma_device(w->chan);
	w->base = dma_map_resource(dev, wr->window_phys, wr->ram_size, DMA_TO_DEVICE, 0);
	if (dma_mapping_error(dev, w->base))
		goto release;
	/* Streaming DMA lets copy_to_user read normal cached memory. */
	w->buf = kzalloc(WIKIREADER_WINDOW_MAX, GFP_KERNEL);
	if (!w->buf)
		goto unmap;
	w->marker = dma_alloc_coherent(dev, 32, &w->marker_dma, GFP_KERNEL);
	if (!w->marker)
		goto free_buf;
	w->marker[0] = 1;
	mutex_init(&w->lock);
	init_completion(&w->done);
	dev_info(wr->dev, "C33 window reads via %s\n", dma_chan_name(w->chan));
	return devm_add_action_or_reset(wr->dev, wikireader_release_window, wr);

free_buf:
	kfree(w->buf);
unmap:
	dma_unmap_resource(dev, w->base, wr->ram_size, DMA_TO_DEVICE, 0);
release:
	dma_release_channel(w->chan);
	w->chan = NULL;
	return -ENOMEM;
}

static void wikireader_complete(void *arg)
{
	complete(arg);
}

static int wikireader_dma_read(struct wikireader *wr, dma_addr_t dst, u32 offset, u32 size)
{
	struct wikireader_window *w = &wr->window;
	struct dma_async_tx_descriptor *tx;
	dma_cookie_t cookie;

	/* The ZynqMP error path can complete the active descriptor on
	 * reset. Require a second descriptor to write a completion marker
	 * after the payload. Both endpoints of the marker are private.
	 */
	reinit_completion(&w->done);
	WRITE_ONCE(w->marker[4], 0);
	dma_wmb();
	tx = dmaengine_prep_dma_memcpy(w->chan, dst, w->base + offset, size, DMA_CTRL_ACK);
	if (!tx)
		goto fail;
	tx->callback = NULL;
	if (dma_submit_error(dmaengine_submit(tx)))
		goto fail;
	tx = dmaengine_prep_dma_memcpy(w->chan, w->marker_dma + 16, w->marker_dma, 16,
				       DMA_CTRL_ACK | DMA_PREP_INTERRUPT);
	if (!tx)
		goto fail;
	tx->callback = wikireader_complete;
	tx->callback_param = &w->done;
	cookie = dmaengine_submit(tx);
	if (dma_submit_error(cookie))
		goto fail;
	dma_async_issue_pending(w->chan);
	if (wait_for_completion_timeout(&w->done, HZ) &&
	    dma_async_is_tx_complete(w->chan, cookie, NULL, NULL) == DMA_COMPLETE &&
	    READ_ONCE(w->marker[4]) == 1 && !readl(wr->regs + WR_AXI_ERRORS))
		return 0;
fail:
	dmaengine_terminate_sync(w->chan);
	w->failed = true;
	dev_err(wr->dev, "C33 window read failed, disabling DMA\n");
	return -EIO;
}

static long wikireader_read_window(struct wikireader *wr, struct wikireader_read_window __user *uarg)
{
	struct wikireader_window *w = &wr->window;
	struct wikireader_read_window arg;
	struct device *dev;
	void __user *user;
	dma_addr_t dst;
	u32 control, forward;
	int ret;

	if (!w->chan)
		return -EOPNOTSUPP;
	if (copy_from_user(&arg, uarg, sizeof(arg)))
		return -EFAULT;
	if (!arg.size || arg.size > WIKIREADER_WINDOW_MAX ||
	    !IS_ALIGNED(arg.offset | arg.size, 16) || arg.offset > wr->ram_size - arg.size)
		return -EINVAL;
	user = u64_to_user_ptr(arg.user);
	if (!access_ok(user, arg.size))
		return -EFAULT;
	if (mutex_lock_interruptible(&w->lock))
		return -ERESTARTSYS;
	if (w->failed) {
		ret = -EOPNOTSUPP;
		goto out;
	}
	/* A forwarded load would block the window waiting for the daemon. */
	control = readl(wr->regs + wr->variant->control);
	forward = readl(wr->regs + WR_FORWARD);
	if ((control & WR_RUN) && ((forward & WR_PENDING) ?
				   !(forward & WR_STORE) : !(control & WR_HOLD))) {
		ret = -EBUSY;
		goto out;
	}
	dev = dmaengine_get_dma_device(w->chan);
	dst = dma_map_single(dev, w->buf, arg.size, DMA_FROM_DEVICE);
	if (dma_mapping_error(dev, dst)) {
		ret = -ENOMEM;
		goto out;
	}
	ret = wikireader_dma_read(wr, dst, arg.offset, arg.size);
	dma_unmap_single(dev, dst, arg.size, DMA_FROM_DEVICE);
	if (!ret && copy_to_user(user, w->buf, arg.size))
		ret = -EFAULT;
out:
	mutex_unlock(&w->lock);
	return ret;
}

static long wikireader_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct wikireader *wr = file_wikireader(file);

	switch (cmd) {
	case WIKIREADER_IOC_READ_WINDOW:
		if (!(file->f_mode & FMODE_READ))
			return -EBADF;
		return wikireader_read_window(wr, (struct wikireader_read_window __user *)arg);
	case WIKIREADER_IOC_DMABUF:
		return wikireader_export(wr, (struct wikireader_dmabuf __user *)arg);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations wikireader_fops = {
	.owner = THIS_MODULE,
	.read = wikireader_read,
	.write = wikireader_write,
	.poll = wikireader_poll,
	.mmap = wikireader_mmap,
	.unlocked_ioctl = wikireader_ioctl,
	.llseek = noop_llseek,
};

static void wikireader_deregister(void *data)
{
	struct wikireader *wr = data;

	writel(0, wr->regs + wr->variant->control);
	misc_deregister(&wr->misc);
}

static void wikireader_free_blocks(void *data)
{
	struct wikireader *wr = data;

	writel(0, wr->regs + WR_MAP_CONTROL);
	readl(wr->regs + WR_MAP_CONTROL);
	while (wr->nblocks) {
		struct wikireader_block *b = &wr->blocks[--wr->nblocks];

		dma_unmap_page(wr->dev, b->dma, WR_BLOCK_SIZE, DMA_BIDIRECTIONAL);
		__free_pages(b->page, get_order(WR_BLOCK_SIZE));
	}
	kvfree(wr->blocks);
}

/* The ARM accesses this part of RAM exclusively through the fabric's
 * window. Zero it before giving the HP port ownership for the lifetime
 * of the device. Failed allocations unwind through the same devres path
 * as unloading the application.
 */
static int wikireader_alloc_blocks(struct wikireader *wr, size_t bytes)
{
	const unsigned int order = get_order(WR_BLOCK_SIZE);
	unsigned int count = bytes >> WR_BLOCK_SHIFT;
	int ret;

	wr->blocks = kvcalloc(count, sizeof(*wr->blocks), GFP_KERNEL);
	if (!wr->blocks)
		return -ENOMEM;
	ret = devm_add_action_or_reset(wr->dev, wikireader_free_blocks, wr);
	if (ret)
		return ret;
	while (wr->nblocks < count) {
		struct wikireader_block *b = &wr->blocks[wr->nblocks];

		/* These are costly allocations. Allow reclaim and compaction
		 * of the host page cache, but give up before invoking the OOM
		 * killer if the ARM can't spare another block.
		 */
		b->page = alloc_pages(GFP_KERNEL | __GFP_ZERO | __GFP_RETRY_MAYFAIL |
				      __GFP_NOWARN, order);
		if (!b->page)
			return -ENOMEM;
		b->dma = dma_map_page(wr->dev, b->page, 0, WR_BLOCK_SIZE, DMA_BIDIRECTIONAL);
		if (dma_mapping_error(wr->dev, b->dma)) {
			__free_pages(b->page, order);
			return -EIO;
		}
		++wr->nblocks;
		if (!IS_ALIGNED(b->dma, WR_BLOCK_SIZE))
			return -EINVAL;
		cond_resched();
	}
	return 0;
}

static int wikireader_program_map(struct wikireader *wr)
{
	unsigned int i, count = wr->ram_size >> WR_BLOCK_SHIFT;

	writel(0, wr->regs + WR_MAP_CONTROL);
	for (i = 0; i < WR_MAP_ENTRIES; i++) {
		dma_addr_t dma;

		/* Keep a speculative fetch beyond the last block inside
		 * the allocation. The fabric checks the guest size too.
		 */
		if (i >= count)
			dma = wr->blocks[0].dma;
		else if (i < wr->nblocks)
			dma = wr->blocks[i].dma;
		else
			dma = wr->ram_dma + (i - wr->nblocks) * WR_BLOCK_SIZE;
		writel(dma >> WR_BLOCK_SHIFT, wr->regs + WR_MAP_DATA);
	}
	if (readl(wr->regs + WR_MAP_DATA) != WR_MAP_ENTRIES)
		return -EIO;
	writel(1, wr->regs + WR_MAP_CONTROL);
	return readl(wr->regs + WR_MAP_CONTROL) == (WR_MAP_ID | 1) ? 0 : -EIO;
}

static int wikireader_alloc_ram(struct wikireader *wr)
{
	struct device *dev = wr->dev;
	bool mapped = wr->variant->window &&
		      (readl(wr->regs + WR_MAP_CONTROL) & ~1U) == WR_MAP_ID;
	size_t tail_mib, tail, pad;
	int ret;

	if (mapped)
		writel(0, wr->regs + WR_MAP_CONTROL);
	if (!mapped && wr->ram_size > SZ_2G)
		return dev_err_probe(dev, -EOPNOTSUPP, "over 2 GiB needs the block map fabric\n");
	mapped = mapped && wr->ram_size > SZ_512M;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(mapped ? 36 : 40));
	if (ret)
		return dev_err_probe(dev, ret, "cannot set guest DMA mask\n");

	if (!mapped) {
		wr->ram = dmam_alloc_coherent(dev, wr->ram_size, &wr->ram_dma, GFP_KERNEL);
		if (!wr->ram)
			return dev_err_probe(dev, -ENOMEM,
					     "%zu MiB contiguous RAM unavailable, check CMA\n",
					     wr->ram_size / SZ_1M);
		writel(lower_32_bits(wr->ram_dma), wr->regs + wr->variant->ram_low);
		writel(upper_32_bits(wr->ram_dma), wr->regs + wr->variant->ram_high);
		return 0;
	}

	/* Leave headroom for the ARM services and other DMA clients. Use
	 * up to 704 MiB of the KV260's 800 MiB CMA area for large guests.
	 * Only the framebuffer at the top of RAM requires a contiguous
	 * allocation. Keep at least one block for the map's guard entries.
	 */
	if (si_mem_available() < (wr->ram_size + SZ_256M) / PAGE_SIZE)
		return dev_err_probe(dev, -ENOMEM, "%u MiB leaves too little ARM memory\n", ram_mib);
	tail_mib = min_t(size_t, wr->ram_size / SZ_1M - 1, 704);
	for (; tail_mib >= 2; tail_mib >>= 1) {
		tail = tail_mib * SZ_1M;
		wr->ram = dmam_alloc_coherent(dev, tail + WR_BLOCK_SIZE - PAGE_SIZE,
					      &wr->ram_dma, GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN);
		if (wr->ram)
			break;
	}
	if (!wr->ram)
		return dev_err_probe(dev, -ENOMEM, "cannot allocate DMA scanout buffer\n");
	pad = ALIGN(wr->ram_dma, WR_BLOCK_SIZE) - wr->ram_dma;
	wr->ram += pad;
	wr->ram_dma += pad;
	ret = wikireader_alloc_blocks(wr, wr->ram_size - tail);
	if (ret)
		return dev_err_probe(dev, ret, "allocated %zu of %u MiB, try less guest RAM\n",
				     (tail + wr->nblocks * WR_BLOCK_SIZE) / SZ_1M, ram_mib);
	ret = wikireader_program_map(wr);
	if (ret)
		return dev_err_probe(dev, ret, "RAM block map failed readback\n");
	return 0;
}

static int wikireader_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct wikireader *wr;
	struct resource *res;
	int ret;

	wr = devm_kzalloc(dev, sizeof(*wr), GFP_KERNEL);
	if (!wr)
		return -ENOMEM;
	wr->dev = dev;
	wr->variant = of_device_get_match_data(dev);
	if (!wr->variant)
		return -ENODEV;
	wr->ram_size = wr->variant->ram_size;
	if (wr->variant->ram_mib) {
		if (ram_mib < 16 || ram_mib > WR_MAX_MIB)
			return dev_err_probe(dev, -EINVAL, "ram_mib %u is outside 16-%u\n",
					     ram_mib, WR_MAX_MIB);
		wr->ram_size = (size_t)ram_mib * SZ_1M;
	}
	spin_lock_init(&wr->lock);
	init_waitqueue_head(&wr->wait);

	wr->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(wr->regs))
		return PTR_ERR(wr->regs);
	if (resource_size(res) < WR_REG_SIZE)
		return dev_err_probe(dev, -EINVAL, "register window under 64 KiB\n");
	wr->regs_phys = res->start;
	if (readl(wr->regs + WR_ID) != wr->variant->id)
		return dev_err_probe(dev, -ENODEV, "ID register reads %08x\n",
				     readl(wr->regs + WR_ID));
	writel(0, wr->regs + wr->variant->control);
	if (wr->variant->window) {
		res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
		if (!res || resource_size(res) < wr->ram_size)
			return dev_err_probe(dev, -EINVAL, "guest RAM window missing or too small\n");
		wr->window_phys = res->start;
	}

	ret = wikireader_alloc_ram(wr);
	if (ret)
		return ret;
	if (wr->variant->ram_mib)
		writel(wr->ram_size / SZ_1M, wr->regs + wr->variant->ram_mib);

	wr->irq = platform_get_irq(pdev, 0);
	if (wr->irq < 0)
		return wr->irq;
	ret = devm_request_irq(dev, wr->irq, wikireader_irq, 0, wr->variant->name, wr);
	if (ret)
		return ret;

	if (wr->variant->window && wikireader_setup_window(wr))
		dev_info(dev, "Using CPU window reads\n");

	wr->misc.minor = MISC_DYNAMIC_MINOR;
	wr->misc.name = wr->variant->name;
	wr->misc.fops = &wikireader_fops;
	wr->misc.parent = dev;
	ret = misc_register(&wr->misc);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, wikireader_deregister, wr);
	if (ret)
		return ret;
	dev_info(dev, "%zu MiB of RAM, %u blocks + %zu MiB at %pad, interrupt %d\n",
		 wr->ram_size / SZ_1M, wr->nblocks,
		 (wr->ram_size - wr->nblocks * WR_BLOCK_SIZE) / SZ_1M, &wr->ram_dma, wr->irq);
	return 0;
}

static const struct of_device_id wikireader_of_match[] = {
	{ .compatible = "wikireader,kv260-fabric", .data = &wikireader_fabric },
	{ .compatible = "wikireader,kv260-c33-linux", .data = &c33_linux_fabric },
	{ }
};
MODULE_DEVICE_TABLE(of, wikireader_of_match);

static struct platform_driver wikireader_driver = {
	.probe = wikireader_probe,
	.driver = {
		.name = "wikireader-kv260",
		.of_match_table = wikireader_of_match,
	},
};
module_platform_driver(wikireader_driver);

MODULE_DESCRIPTION("KV260 WikiReader and C33 Linux fabrics");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS(DMA_BUF);
