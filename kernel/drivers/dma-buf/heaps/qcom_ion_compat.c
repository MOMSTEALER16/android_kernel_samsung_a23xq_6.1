// SPDX-License-Identifier: GPL-2.0
/*
 * Lightweight /dev/ion compatibility layer backed by upstream DMA-BUF heaps
 * (qcom_dma_heaps) for stock Android vendor binaries linked against libion.so.
 */

#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <uapi/linux/ion.h>
#include <uapi/linux/msm_ion_ids.h>

#define ION_ABI_VERSION_V2	2U

/* Legacy ABI v1 structures for older 32-bit/64-bit vendor binaries */
struct ion_allocation_data_v1 {
	__u64 len;
	__u64 align;
	__u32 heap_id_mask;
	__u32 flags;
	__s32 handle;
};

#ifdef CONFIG_COMPAT
struct compat_ion_allocation_data_v1 {
	compat_size_t len;
	compat_size_t align;
	__u32 heap_id_mask;
	__u32 flags;
	__s32 handle;
};
#define COMPAT_ION_IOC_ALLOC_V1	_IOWR(ION_IOC_MAGIC, 0, struct compat_ion_allocation_data_v1)
#endif

struct ion_fd_data_v1 {
	__s32 handle;
	__s32 fd;
};

struct ion_handle_data_v1 {
	__s32 handle;
};

#define ION_IOC_ALLOC_V1	_IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data_v1)
#define ION_IOC_FREE_V1		_IOWR(ION_IOC_MAGIC, 1, struct ion_handle_data_v1)
#define ION_IOC_MAP_V1		_IOWR(ION_IOC_MAGIC, 2, struct ion_fd_data_v1)
#define ION_IOC_SHARE_V1	_IOWR(ION_IOC_MAGIC, 4, struct ion_fd_data_v1)

struct ion_compat_client {
	struct mutex lock;
	struct idr handles;
};

struct ion_heap_map_entry {
	u32 ion_bit;
	enum ion_heap_type type;
	const char *dma_heap_name;
	const char *uncached_dma_heap_name;
	const char *fallback_dma_heap_name;
	const char *compat_name;
};

static const struct ion_heap_map_entry ion_heap_map[] = {
	{
		.ion_bit = 7, /* ION_QSEECOM_HEAP_ID (1 << 7) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "qcom,qseecom",
		.fallback_dma_heap_name = "qcom,system",
		.compat_name = "qcom,qseecom",
	},
	{
		.ion_bit = 1, /* ION_QSEECOM_TA_HEAP_ID (1 << 1) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "qcom,qseecom-ta",
		.fallback_dma_heap_name = "qcom,qseecom",
		.compat_name = "qcom,qseecom-ta",
	},
	{
		.ion_bit = 25, /* ION_SYSTEM_HEAP_ID (1 << 25) */
		.type = ION_HEAP_TYPE_SYSTEM,
		.dma_heap_name = "qcom,system",
		.uncached_dma_heap_name = "qcom,system-uncached",
		.compat_name = "qcom,system",
	},
	{
		.ion_bit = 0, /* Generic upstream ION_HEAP_TYPE_SYSTEM (1 << 0) */
		.type = ION_HEAP_TYPE_SYSTEM,
		.dma_heap_name = "qcom,system",
		.uncached_dma_heap_name = "qcom,system-uncached",
		.compat_name = "system",
	},
	{
		.ion_bit = 3, /* ION_DISPLAY_HEAP_ID (1 << 3) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "qcom,display",
		.fallback_dma_heap_name = "qcom,system",
		.compat_name = "qcom,display",
	},
	{
		.ion_bit = 4, /* ION_ADSP_HEAP_ID (1 << 4) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "qcom,adsp",
		.fallback_dma_heap_name = "qcom,system",
		.compat_name = "qcom,adsp",
	},
	{
		.ion_bit = 6, /* ION_USER_CONTIG_HEAP_ID (1 << 6) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "audio",
		.fallback_dma_heap_name = "qcom,display",
		.compat_name = "qcom,user-contig",
	},
	{
		.ion_bit = 8, /* ION_AUDIO_HEAP_ID (1 << 8) */
		.type = ION_HEAP_TYPE_DMA,
		.dma_heap_name = "audio",
		.fallback_dma_heap_name = "qcom,system",
		.compat_name = "audio",
	},
	{
		.ion_bit = 9, /* ION_CP_MM_HEAP_ID (1 << 9) */
		.type = ION_HEAP_TYPE_CUSTOM,
		.dma_heap_name = "qcom,secure-pixel",
		.compat_name = "qcom,secure-pixel",
	},
	{
		.ion_bit = 10, /* ION_SECURE_HEAP_ID (1 << 10) */
		.type = ION_HEAP_TYPE_CUSTOM,
		.dma_heap_name = "qcom,secure-non-pixel",
		.compat_name = "qcom,secure-non-pixel",
	},
	{
		.ion_bit = 15, /* ION_SECURE_CARVEOUT_HEAP_ID (1 << 15) */
		.type = ION_HEAP_TYPE_CUSTOM,
		.dma_heap_name = "qcom,secure-cdsp",
		.compat_name = "qcom,secure-cdsp",
	},
};

static struct dma_heap *ion_find_backing_heap(u32 heap_id_mask, u32 flags)
{
	size_t i;
	struct dma_heap *heap = NULL;
	bool uncached = !(flags & ION_FLAG_CACHED);

	for (i = 0; i < ARRAY_SIZE(ion_heap_map); i++) {
		const struct ion_heap_map_entry *entry = &ion_heap_map[i];

		if (!(heap_id_mask & BIT(entry->ion_bit)))
			continue;

		if (uncached && entry->uncached_dma_heap_name) {
			heap = dma_heap_find(entry->uncached_dma_heap_name);
			if (heap)
				return heap;
		}
		if (entry->dma_heap_name) {
			heap = dma_heap_find(entry->dma_heap_name);
			if (heap)
				return heap;
		}
		if (entry->fallback_dma_heap_name) {
			heap = dma_heap_find(entry->fallback_dma_heap_name);
			if (heap)
				return heap;
		}
	}

	/* Last resort if an unmapped heap mask still wants system memory */
	if (heap_id_mask) {
		if (uncached) {
			heap = dma_heap_find("qcom,system-uncached");
			if (heap)
				return heap;
		}
		heap = dma_heap_find("qcom,system");
	}
	return heap;
}

static struct dma_buf *ion_alloc_dmabuf(u64 len, u32 heap_id_mask, u32 flags)
{
	struct dma_heap *heap;
	struct dma_buf *dmabuf;

	if (!len || !heap_id_mask)
		return ERR_PTR(-EINVAL);

	heap = ion_find_backing_heap(heap_id_mask, flags);
	if (!heap) {
		pr_warn_ratelimited("ion_compat: no dma_heap for mask=0x%x flags=0x%x\n",
				    heap_id_mask, flags);
		return ERR_PTR(-ENODEV);
	}

	dmabuf = dma_heap_buffer_alloc(heap, PAGE_ALIGN(len),
				       O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	return dmabuf;
}

static int ion_compat_open(struct inode *inode, struct file *file)
{
	struct ion_compat_client *client;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;

	mutex_init(&client->lock);
	idr_init(&client->handles);
	file->private_data = client;
	return 0;
}

static int ion_compat_release(struct inode *inode, struct file *file)
{
	struct ion_compat_client *client = file->private_data;
	struct dma_buf *dmabuf;
	int id;

	if (!client)
		return 0;

	mutex_lock(&client->lock);
	idr_for_each_entry(&client->handles, dmabuf, id) {
		if (dmabuf)
			dma_buf_put(dmabuf);
	}
	idr_destroy(&client->handles);
	mutex_unlock(&client->lock);
	kfree(client);
	return 0;
}

static int ion_handle_query(struct ion_heap_query *query)
{
	struct ion_heap_data __user *user_heaps;
	struct ion_heap_data data;
	u32 matched = 0;
	u32 max_cnt;
	size_t i;

	if (query->reserved0 || query->reserved1 || query->reserved2)
		return -EINVAL;

	max_cnt = query->cnt;
	user_heaps = u64_to_user_ptr(query->heaps);

	for (i = 0; i < ARRAY_SIZE(ion_heap_map); i++) {
		const struct ion_heap_map_entry *entry = &ion_heap_map[i];
		struct dma_heap *heap = dma_heap_find(entry->dma_heap_name);

		if (!heap) {
			if (!entry->fallback_dma_heap_name)
				continue;
			heap = dma_heap_find(entry->fallback_dma_heap_name);
			if (!heap)
				continue;
		}
		dma_heap_put(heap);

		if (user_heaps && matched < max_cnt) {
			memset(&data, 0, sizeof(data));
			strscpy(data.name, entry->compat_name,
				sizeof(data.name));
			data.type = entry->type;
			data.heap_id = entry->ion_bit;
			if (copy_to_user(&user_heaps[matched], &data,
					 sizeof(data)))
				return -EFAULT;
		}
		matched++;
	}

	query->cnt = matched;
	return 0;
}

static int ion_ioctl_alloc_v1(struct ion_compat_client *client, u64 len,
			      u32 heap_id_mask, u32 flags, s32 *out_handle)
{
	struct dma_buf *dmabuf;
	int handle;

	dmabuf = ion_alloc_dmabuf(len, heap_id_mask, flags);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	mutex_lock(&client->lock);
	handle = idr_alloc(&client->handles, dmabuf, 1, INT_MAX, GFP_KERNEL);
	mutex_unlock(&client->lock);
	if (handle < 0) {
		dma_buf_put(dmabuf);
		return handle;
	}

	*out_handle = handle;
	return 0;
}

static int ion_ioctl_share_v1(struct ion_compat_client *client, s32 handle)
{
	struct dma_buf *dmabuf;
	int fd;

	mutex_lock(&client->lock);
	dmabuf = idr_find(&client->handles, handle);
	if (dmabuf)
		get_dma_buf(dmabuf);
	mutex_unlock(&client->lock);

	if (!dmabuf)
		return -EINVAL;

	fd = dma_buf_fd(dmabuf, O_CLOEXEC);
	if (fd < 0)
		dma_buf_put(dmabuf);
	return fd;
}

static long ion_compat_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	struct ion_compat_client *client = file->private_data;
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case ION_IOC_ABI_VERSION: {
		u32 version = ION_ABI_VERSION_V2;

		if (put_user(version, (u32 __user *)uarg))
			return -EFAULT;
		return 0;
	}
	case ION_IOC_HEAP_QUERY: {
		struct ion_heap_query query;
		int ret;

		if (copy_from_user(&query, uarg, sizeof(query)))
			return -EFAULT;
		ret = ion_handle_query(&query);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &query, sizeof(query)))
			return -EFAULT;
		return 0;
	}
	case ION_IOC_ALLOC: {
		struct ion_allocation_data data;
		struct dma_buf *dmabuf;
		int fd;

		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		if (data.unused)
			return -EINVAL;

		dmabuf = ion_alloc_dmabuf(data.len, data.heap_id_mask,
					  data.flags);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);

		fd = dma_buf_fd(dmabuf, O_CLOEXEC);
		if (fd < 0) {
			dma_buf_put(dmabuf);
			return fd;
		}
		data.fd = fd;
		if (copy_to_user(uarg, &data, sizeof(data)))
			return -EFAULT;
		return 0;
	}
	case ION_IOC_ALLOC_V1: {
		struct ion_allocation_data_v1 data;
		int ret;

		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		ret = ion_ioctl_alloc_v1(client, data.len, data.heap_id_mask,
					 data.flags, &data.handle);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &data, sizeof(data)))
			return -EFAULT;
		return 0;
	}
#ifdef CONFIG_COMPAT
	case COMPAT_ION_IOC_ALLOC_V1: {
		struct compat_ion_allocation_data_v1 data;
		int ret;

		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		ret = ion_ioctl_alloc_v1(client, data.len, data.heap_id_mask,
					 data.flags, &data.handle);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &data, sizeof(data)))
			return -EFAULT;
		return 0;
	}
#endif
	case ION_IOC_FREE_V1: {
		struct ion_handle_data_v1 data;
		struct dma_buf *dmabuf;

		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		/*
		 * Legacy libion probes /dev/ion using ION_IOC_FREE(handle=0) to detect
		 * ION v1 vs v2 kernels; return -ENOTTY so Android libion selects v2
		 * without logging "ioctl c0044901 failed with code -1: Invalid argument".
		 */
		if (!data.handle)
			return -ENOTTY;
		mutex_lock(&client->lock);
		dmabuf = idr_remove(&client->handles, data.handle);
		mutex_unlock(&client->lock);
		if (!dmabuf)
			return -EINVAL;
		dma_buf_put(dmabuf);
		return 0;
	}
	case ION_IOC_MAP_V1:
	case ION_IOC_SHARE_V1: {
		struct ion_fd_data_v1 data;
		int fd;

		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		fd = ion_ioctl_share_v1(client, data.handle);
		if (fd < 0)
			return fd;
		data.fd = fd;
		if (copy_to_user(uarg, &data, sizeof(data)))
			return -EFAULT;
		return 0;
	}
	default:
		return -ENOTTY;
	}
}

static const struct file_operations ion_compat_fops = {
	.owner		= THIS_MODULE,
	.open		= ion_compat_open,
	.release	= ion_compat_release,
	.unlocked_ioctl	= ion_compat_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
};

static struct miscdevice ion_compat_miscdev = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "ion",
	.fops	= &ion_compat_fops,
	.mode	= 0666,
};

static int __init qcom_ion_compat_init(void)
{
	int ret;

	ret = misc_register(&ion_compat_miscdev);
	if (ret)
		pr_err("ion_compat: failed to register /dev/ion: %d\n", ret);
	else
		pr_info("ion_compat: registered /dev/ion backed by qcom dma_heaps\n");
	return ret;
}
module_init(qcom_ion_compat_init);

static void __exit qcom_ion_compat_exit(void)
{
	misc_deregister(&ion_compat_miscdev);
}
module_exit(qcom_ion_compat_exit);

MODULE_DESCRIPTION("ION /dev/ion compatibility layer over qcom_dma_heaps");
MODULE_LICENSE("GPL v2");
