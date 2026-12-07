// SPDX-License-Identifier: GPL-2.0
/*
 * COPYRIGHT(C) 2014-2021 Samsung Electronics Co., Ltd. All Right Reserved.
 */

#define pr_fmt(fmt)     KBUILD_MODNAME ":%s() " fmt, __func__

#include <linux/device.h>
#include <linux/err.h>
#include <linux/module.h>

/* CAUTION : Do not be declared as external sec_class  */
static struct class *sec_class;
static atomic_t sec_dev;

static int sec_class_match_device_by_name(struct device *dev, const void *data)
{
	const char *name = data;

	return sysfs_streq(name, dev_name(dev));
}

struct device *sec_dev_get_by_name(const char *name)
{
	return class_find_device(sec_class, NULL, name,
			sec_class_match_device_by_name);
}
EXPORT_SYMBOL(sec_dev_get_by_name);

struct device *sec_device_create(void *drvdata, const char *fmt)
{
	struct device *dev;

	if (unlikely(!sec_class)) {
		pr_err("Not yet created class(sec)!\n");
		BUG();
	}

	if (IS_ERR(sec_class)) {
		pr_err("Failed to create class(sec) %ld\n", PTR_ERR(sec_class));
		BUG();
	}

	dev = device_create(sec_class, NULL, atomic_inc_return(&sec_dev),
			drvdata, "%s", fmt);
	if (IS_ERR(dev))
		pr_err("Failed to create device %s %ld\n", fmt, PTR_ERR(dev));
	else
		pr_debug("%s : %d\n", fmt, dev->devt);

	return dev;
}
EXPORT_SYMBOL(sec_device_create);

void sec_device_destroy(dev_t devt)
{
	if (unlikely(!devt)) {
		pr_err("Not allowed to destroy dev\n");
	} else {
		pr_info("%d\n", devt);
		device_destroy(sec_class, devt);
	}
}
EXPORT_SYMBOL(sec_device_destroy);

static int __init sec_class_create(void)
{
	sec_class = class_create(THIS_MODULE, "sec");
	if (IS_ERR(sec_class)) {
		pr_err("Failed to create class(sec) %ld\n", PTR_ERR(sec_class));
		return PTR_ERR(sec_class);
	}

	return 0;
}
core_initcall(sec_class_create);

#if IS_BUILTIN(CONFIG_SEC_CLASS) && defined(CONFIG_OF_RESERVED_MEM)
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>

struct sec_unused_rmem {
	const char *path;
	const char *label;
};

static const struct sec_unused_rmem sec_unused_rmems[] __initconst = {
	{ "/reserved-memory/sec_qcom_rdx_bootdev_region@E0000000", "sec_qcom_rdx_bootdev" },
	{ "/reserved-memory/sec_pmsg_region@B8900000", "sec_pmsg" },
	{ "/reserved-memory/sec_log_buf_region@B8200000", "sec_log_buf" },
};

/*
 * Reclaim a mapped reserved-memory region whose Samsung debug consumer is not
 * built into this kernel, returning its pages to the buddy allocator.
 */
static void __init sec_reclaim_one_rmem(const struct sec_unused_rmem *entry)
{
	struct device_node *np;
	struct reserved_mem *rmem;
	phys_addr_t start, end, size;
	unsigned long pfn, start_pfn, end_pfn;
	int err;

	np = of_find_node_by_path(entry->path);
	if (!np) {
		pr_info("%s: DT node not present, skipping\n", entry->path);
		return;
	}

	if (of_property_read_bool(np, "no-map")) {
		pr_warn("%s: has no-map, cannot safely reclaim\n", entry->path);
		goto out_put;
	}

	rmem = of_reserved_mem_lookup(np);
	if (!rmem || !rmem->size) {
		pr_warn("%s: reserved_mem lookup failed\n", entry->path);
		goto out_put;
	}

	start = PAGE_ALIGN(rmem->base);
	end = round_down(rmem->base + rmem->size, PAGE_SIZE);
	if (end <= start) {
		pr_warn("%s: misaligned or empty range (%pa + %pa)\n",
			entry->path, &rmem->base, &rmem->size);
		goto out_put;
	}
	size = end - start;

	start_pfn = PHYS_PFN(start);
	end_pfn = PHYS_PFN(end);
	for (pfn = start_pfn; pfn < end_pfn; pfn++) {
		if (!pfn_valid(pfn) ||
		    !memblock_is_map_memory(PFN_PHYS(pfn)) ||
		    !PageReserved(pfn_to_page(pfn))) {
			pr_warn("%s: pfn %#lx not valid/mapped/reserved, skipping\n",
				entry->path, pfn);
			goto out_put;
		}
	}

	err = memblock_phys_free(start, size);
	if (err) {
		pr_warn("%s: memblock_phys_free(%pa, %pa) failed (%d)\n",
			entry->path, &start, &size, err);
		goto out_put;
	}

	free_reserved_area(phys_to_virt(start), phys_to_virt(end), -1,
			   entry->label);

out_put:
	of_node_put(np);
}

static int __init sec_reclaim_unused_debug_regions(void)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(sec_unused_rmems); i++)
		sec_reclaim_one_rmem(&sec_unused_rmems[i]);

	return 0;
}
late_initcall(sec_reclaim_unused_debug_regions);
#endif

MODULE_AUTHOR("Samsung Electronics");
MODULE_DESCRIPTION("sec-class");
MODULE_LICENSE("GPL v2");
