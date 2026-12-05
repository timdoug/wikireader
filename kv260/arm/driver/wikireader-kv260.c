// SPDX-License-Identifier: GPL-2.0
/*
 * The KV260 WikiReader fabric (kv260/rtl/kv260_wikireader.sv).
 *
 * The driver allocates the WikiReader's 32 MiB of RAM as one physically
 * contiguous DMA buffer, which the fabric reaches through an HP port, and
 * writes its address into the fabric. /dev/wikireader then gives the
 * daemon the register block (mmap offset 0) and the RAM (mmap offset
 * 64 KiB), and the fabric's level interrupt in the UIO style: read()
 * blocks until the interrupt fires and returns the count as a u32, the
 * interrupt stays masked until a write() of a nonzero u32, and poll()
 * reports a pending interrupt as readable.
 */
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/sizes.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define WR_ID		0x0000
#define WR_CONTROL	0x0004
#define WR_RAM_LOW	0x0010
#define WR_RAM_HIGH	0x0014
#define WR_ID_VALUE	0x57524b56
#define WR_REG_SIZE	SZ_64K
#define WR_RAM_SIZE	SZ_32M

struct wikireader {
	struct device *dev;
	void __iomem *regs;
	resource_size_t regs_phys;
	void *ram;
	dma_addr_t ram_dma;
	int irq;
	spinlock_t lock;
	bool masked;
	u32 count;
	wait_queue_head_t wait;
	struct miscdevice misc;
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
	if (offset == WR_REG_SIZE && size <= WR_RAM_SIZE) {
		vma->vm_pgoff = 0;
		return dma_mmap_coherent(wr->dev, vma, wr->ram, wr->ram_dma, size);
	}
	return -EINVAL;
}

static const struct file_operations wikireader_fops = {
	.owner = THIS_MODULE,
	.read = wikireader_read,
	.write = wikireader_write,
	.poll = wikireader_poll,
	.mmap = wikireader_mmap,
	.llseek = noop_llseek,
};

static void wikireader_deregister(void *data)
{
	struct wikireader *wr = data;

	writel(0, wr->regs + WR_CONTROL);
	misc_deregister(&wr->misc);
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
	spin_lock_init(&wr->lock);
	init_waitqueue_head(&wr->wait);

	wr->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(wr->regs))
		return PTR_ERR(wr->regs);
	if (resource_size(res) < WR_REG_SIZE)
		return dev_err_probe(dev, -EINVAL, "register window under 64 KiB\n");
	wr->regs_phys = res->start;
	if (readl(wr->regs + WR_ID) != WR_ID_VALUE)
		return dev_err_probe(dev, -ENODEV, "ID register reads %08x\n",
				     readl(wr->regs + WR_ID));
	writel(0, wr->regs + WR_CONTROL);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(40));
	if (ret)
		return dev_err_probe(dev, ret, "no 40-bit DMA\n");
	wr->ram = dmam_alloc_coherent(dev, WR_RAM_SIZE, &wr->ram_dma, GFP_KERNEL);
	if (!wr->ram)
		return dev_err_probe(dev, -ENOMEM,
				     "32 MiB contiguous allocation failed; is CMA large enough?\n");
	writel(lower_32_bits(wr->ram_dma), wr->regs + WR_RAM_LOW);
	writel(upper_32_bits(wr->ram_dma), wr->regs + WR_RAM_HIGH);

	wr->irq = platform_get_irq(pdev, 0);
	if (wr->irq < 0)
		return wr->irq;
	ret = devm_request_irq(dev, wr->irq, wikireader_irq, 0, "wikireader", wr);
	if (ret)
		return ret;

	wr->misc.minor = MISC_DYNAMIC_MINOR;
	wr->misc.name = "wikireader";
	wr->misc.fops = &wikireader_fops;
	wr->misc.parent = dev;
	ret = misc_register(&wr->misc);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, wikireader_deregister, wr);
	if (ret)
		return ret;
	dev_info(dev, "RAM at %pad, interrupt %d\n", &wr->ram_dma, wr->irq);
	return 0;
}

static const struct of_device_id wikireader_of_match[] = {
	{ .compatible = "wikireader,kv260-fabric" },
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

MODULE_DESCRIPTION("KV260 WikiReader fabric");
MODULE_LICENSE("GPL");
