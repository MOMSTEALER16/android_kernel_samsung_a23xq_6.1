// SPDX-License-Identifier: GPL-2.0
/*
 * Samsung-compatible cpufreq_limit sysfs interface for GKI 6.1 (SM6375 / Blair).
 * Exposes cpufreq_table, cpufreq_min_limit, cpufreq_max_limit, and over_limit
 * via platform device /sys/devices/platform/sec_cpufreq_limit/ backed by
 * per-policy freq_qos_add_request/freq_qos_update_request constraints.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/cpufreq.h>
#include <linux/pm_qos.h>
#include <linux/platform_device.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/sort.h>

#define CFLM_MAX_FREQS		64
#define CFLM_SILVER_CPU		0
#define CFLM_GOLD_CPU		6
#define CFLM_SILVER_DIVIDER	2
#define CFLM_LIMIT_RELEASE	(-1)
#define CFLM_MAX_RETRIES	100

static DEFINE_MUTEX(cflm_lock);

struct cflm_state {
	bool initialized;
	bool qos_registered;
	bool sysfs_created;
	int retries;
	unsigned int silver_divider;
	unsigned int s_fmin;
	unsigned int s_fmax;
	unsigned int g_fmin;
	unsigned int g_fmax;
	unsigned int ltl_min_freq;
	unsigned int ltl_max_freq;
	unsigned int big_min_freq;
	unsigned int big_max_freq;
	unsigned int freq_count;
	unsigned int unified_tbl[CFLM_MAX_FREQS];
	int userspace_min;
	int userspace_max;
	int over_limit;
	struct freq_qos_request min_req_l;
	struct freq_qos_request max_req_l;
	struct freq_qos_request min_req_b;
	struct freq_qos_request max_req_b;
	struct platform_device *pdev;
	struct delayed_work init_work;
};

static struct cflm_state cflm = {
	.silver_divider = CFLM_SILVER_DIVIDER,
	.userspace_min = CFLM_LIMIT_RELEASE,
	.userspace_max = CFLM_LIMIT_RELEASE,
	.over_limit = 0,
};

static int cmp_desc(const void *a, const void *b)
{
	unsigned int fa = *(const unsigned int *)a;
	unsigned int fb = *(const unsigned int *)b;

	if (fa > fb)
		return -1;
	if (fa < fb)
		return 1;
	return 0;
}

static void cflm_apply_limits_locked(void)
{
	int req_min, req_max;
	s32 s_min = FREQ_QOS_MIN_DEFAULT_VALUE;
	s32 g_min = FREQ_QOS_MIN_DEFAULT_VALUE;
	s32 s_max = FREQ_QOS_MAX_DEFAULT_VALUE;
	s32 g_max = FREQ_QOS_MAX_DEFAULT_VALUE;

	if (!cflm.qos_registered)
		return;

	req_min = cflm.userspace_min;
	req_max = cflm.userspace_max;

	if (cflm.over_limit > 0 && req_min > (int)cflm.ltl_max_freq &&
	    req_max > 0 && req_max < cflm.over_limit)
		req_max = cflm.over_limit;

	if (req_min > 0) {
		unsigned int min_f = clamp((unsigned int)req_min,
					   cflm.ltl_min_freq, cflm.big_max_freq);

		if (min_f > cflm.ltl_max_freq) {
			s_min = clamp(min_f, cflm.s_fmin, cflm.s_fmax);
			g_min = clamp(min_f, cflm.g_fmin, cflm.g_fmax);
		} else {
			s_min = clamp(min_f * cflm.silver_divider,
				      cflm.s_fmin, cflm.s_fmax);
			g_min = FREQ_QOS_MIN_DEFAULT_VALUE;
		}
	}

	if (req_max > 0) {
		unsigned int max_f = clamp((unsigned int)req_max,
					   cflm.ltl_min_freq, cflm.big_max_freq);

		if (max_f < cflm.big_min_freq) {
			s_max = clamp(max_f * cflm.silver_divider,
				      cflm.s_fmin, cflm.s_fmax);
			g_max = cflm.g_fmin;
		} else {
			s_max = FREQ_QOS_MAX_DEFAULT_VALUE;
			g_max = clamp(max_f, cflm.g_fmin, cflm.g_fmax);
		}
	}

	freq_qos_update_request(&cflm.min_req_l, s_min);
	freq_qos_update_request(&cflm.min_req_b, g_min);
	freq_qos_update_request(&cflm.max_req_l, s_max);
	freq_qos_update_request(&cflm.max_req_b, g_max);
}

static ssize_t cpufreq_table_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	ssize_t len = 0;
	unsigned int i;

	mutex_lock(&cflm_lock);
	for (i = 0; i < cflm.freq_count; i++) {
		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 cflm.unified_tbl[i],
				 (i + 1 < cflm.freq_count) ? " " : "\n");
	}
	if (!cflm.freq_count)
		len = scnprintf(buf, PAGE_SIZE, "\n");
	mutex_unlock(&cflm_lock);

	return len;
}

static ssize_t cpufreq_min_limit_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	int val;

	mutex_lock(&cflm_lock);
	val = cflm.userspace_min;
	mutex_unlock(&cflm_lock);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val);
}

static ssize_t cpufreq_min_limit_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 0, &val))
		return -EINVAL;

	if (val <= 0 && val != CFLM_LIMIT_RELEASE)
		return -EINVAL;

	mutex_lock(&cflm_lock);
	cflm.userspace_min = val;
	cflm_apply_limits_locked();
	mutex_unlock(&cflm_lock);

	return count;
}

static ssize_t cpufreq_max_limit_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	int val;

	mutex_lock(&cflm_lock);
	val = cflm.userspace_max;
	mutex_unlock(&cflm_lock);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val);
}

static ssize_t cpufreq_max_limit_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 0, &val))
		return -EINVAL;

	if (val <= 0 && val != CFLM_LIMIT_RELEASE)
		return -EINVAL;

	mutex_lock(&cflm_lock);
	cflm.userspace_max = val;
	cflm_apply_limits_locked();
	mutex_unlock(&cflm_lock);

	return count;
}

static ssize_t over_limit_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	int val;

	mutex_lock(&cflm_lock);
	val = cflm.over_limit;
	mutex_unlock(&cflm_lock);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val);
}

static ssize_t over_limit_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 0, &val))
		return -EINVAL;

	if (val < CFLM_LIMIT_RELEASE)
		return -EINVAL;

	mutex_lock(&cflm_lock);
	cflm.over_limit = (val == CFLM_LIMIT_RELEASE) ? 0 : val;
	cflm_apply_limits_locked();
	mutex_unlock(&cflm_lock);

	return count;
}

static DEVICE_ATTR_RO(cpufreq_table);
static DEVICE_ATTR_RW(cpufreq_min_limit);
static DEVICE_ATTR_RW(cpufreq_max_limit);
static DEVICE_ATTR_RW(over_limit);

static struct attribute *cflm_attrs[] = {
	&dev_attr_cpufreq_table.attr,
	&dev_attr_cpufreq_min_limit.attr,
	&dev_attr_cpufreq_max_limit.attr,
	&dev_attr_over_limit.attr,
	NULL,
};

static const struct attribute_group cflm_attr_group = {
	.attrs = cflm_attrs,
};

static int cflm_collect_policy_freqs(struct cpufreq_policy *pol,
				     unsigned int *out, unsigned int max_n,
				     unsigned int *min_f, unsigned int *max_f)
{
	struct cpufreq_frequency_table *pos;
	unsigned int n = 0;

	*min_f = UINT_MAX;
	*max_f = 0;

	cpufreq_for_each_valid_entry(pos, pol->freq_table) {
		unsigned int f = pos->frequency;

		if (f < *min_f)
			*min_f = f;
		if (f > *max_f)
			*max_f = f;
		if (n < max_n)
			out[n++] = f;
	}

	return n ? (int)n : -ENODATA;
}

static int cflm_setup_locked(void)
{
	struct cpufreq_policy *pol_l, *pol_b;
	unsigned int raw_l[CFLM_MAX_FREQS], raw_b[CFLM_MAX_FREQS];
	int n_l, n_b, i, ret = 0;

	if (cflm.initialized)
		return 0;

	pol_l = cpufreq_cpu_get(CFLM_SILVER_CPU);
	pol_b = cpufreq_cpu_get(CFLM_GOLD_CPU);
	if (!pol_l || !pol_b || !pol_l->freq_table || !pol_b->freq_table) {
		if (pol_l)
			cpufreq_cpu_put(pol_l);
		if (pol_b)
			cpufreq_cpu_put(pol_b);
		return -EPROBE_DEFER;
	}

	n_l = cflm_collect_policy_freqs(pol_l, raw_l, CFLM_MAX_FREQS,
					&cflm.s_fmin, &cflm.s_fmax);
	n_b = cflm_collect_policy_freqs(pol_b, raw_b, CFLM_MAX_FREQS,
					&cflm.g_fmin, &cflm.g_fmax);
	if (n_l < 0 || n_b < 0) {
		ret = -ENODATA;
		goto out_put;
	}

	cflm.ltl_min_freq = cflm.s_fmin / cflm.silver_divider;
	cflm.ltl_max_freq = cflm.s_fmax / cflm.silver_divider;
	cflm.big_max_freq = cflm.g_fmax;
	cflm.big_min_freq = UINT_MAX;

	for (i = 0; i < n_b; i++) {
		if (raw_b[i] > cflm.ltl_max_freq && raw_b[i] < cflm.big_min_freq)
			cflm.big_min_freq = raw_b[i];
	}
	if (cflm.big_min_freq == UINT_MAX)
		cflm.big_min_freq = cflm.g_fmin;

	cflm.freq_count = 0;
	for (i = 0; i < n_b && cflm.freq_count < CFLM_MAX_FREQS; i++) {
		if (raw_b[i] > cflm.ltl_max_freq)
			cflm.unified_tbl[cflm.freq_count++] = raw_b[i];
	}
	for (i = 0; i < n_l && cflm.freq_count < CFLM_MAX_FREQS; i++)
		cflm.unified_tbl[cflm.freq_count++] = raw_l[i] / cflm.silver_divider;

	sort(cflm.unified_tbl, cflm.freq_count, sizeof(unsigned int), cmp_desc, NULL);
	/* Deduplicate adjacent identical entries after division/merge */
	if (cflm.freq_count > 1) {
		unsigned int dst = 1;

		for (i = 1; i < cflm.freq_count; i++) {
			if (cflm.unified_tbl[i] != cflm.unified_tbl[dst - 1])
				cflm.unified_tbl[dst++] = cflm.unified_tbl[i];
		}
		cflm.freq_count = dst;
	}

	ret = freq_qos_add_request(&pol_l->constraints, &cflm.min_req_l,
				   FREQ_QOS_MIN, FREQ_QOS_MIN_DEFAULT_VALUE);
	if (ret < 0)
		goto out_put;
	ret = freq_qos_add_request(&pol_l->constraints, &cflm.max_req_l,
				   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
	if (ret < 0)
		goto err_min_l;
	ret = freq_qos_add_request(&pol_b->constraints, &cflm.min_req_b,
				   FREQ_QOS_MIN, FREQ_QOS_MIN_DEFAULT_VALUE);
	if (ret < 0)
		goto err_max_l;
	ret = freq_qos_add_request(&pol_b->constraints, &cflm.max_req_b,
				   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
	if (ret < 0)
		goto err_min_b;

	cflm.qos_registered = true;
	cflm.initialized = true;
	pr_info("cpufreq_limit: ready (%u entries, ltl=%u-%u, big=%u-%u)\n",
		cflm.freq_count, cflm.ltl_min_freq, cflm.ltl_max_freq,
		cflm.big_min_freq, cflm.big_max_freq);
	cflm_apply_limits_locked();
	goto out_put;

err_min_b:
	freq_qos_remove_request(&cflm.min_req_b);
err_max_l:
	freq_qos_remove_request(&cflm.max_req_l);
err_min_l:
	freq_qos_remove_request(&cflm.min_req_l);
out_put:
	cpufreq_cpu_put(pol_l);
	cpufreq_cpu_put(pol_b);
	return ret;
}

static void cflm_init_worker(struct work_struct *work)
{
	int ret;

	mutex_lock(&cflm_lock);
	ret = cflm_setup_locked();
	if (ret == -EPROBE_DEFER && cflm.retries++ < CFLM_MAX_RETRIES) {
		schedule_delayed_work(&cflm.init_work, msecs_to_jiffies(100));
		mutex_unlock(&cflm_lock);
		return;
	}
	mutex_unlock(&cflm_lock);

	if (ret)
		pr_err("cpufreq_limit: delayed init failed: %d\n", ret);
}

static int __init cflm_init(void)
{
	int ret;

	INIT_DELAYED_WORK(&cflm.init_work, cflm_init_worker);

	cflm.pdev = platform_device_register_simple("sec_cpufreq_limit",
						    -1, NULL, 0);
	if (IS_ERR(cflm.pdev))
		return PTR_ERR(cflm.pdev);

	mutex_lock(&cflm_lock);
	ret = cflm_setup_locked();
	mutex_unlock(&cflm_lock);

	if (ret == -EPROBE_DEFER)
		schedule_delayed_work(&cflm.init_work, msecs_to_jiffies(100));
	else if (ret)
		goto err_pdev;

	ret = sysfs_create_group(&cflm.pdev->dev.kobj, &cflm_attr_group);
	if (ret)
		goto err_qos;

	cflm.sysfs_created = true;
	return 0;

err_qos:
	cancel_delayed_work_sync(&cflm.init_work);
	if (cflm.qos_registered) {
		freq_qos_remove_request(&cflm.max_req_b);
		freq_qos_remove_request(&cflm.min_req_b);
		freq_qos_remove_request(&cflm.max_req_l);
		freq_qos_remove_request(&cflm.min_req_l);
	}
err_pdev:
	platform_device_unregister(cflm.pdev);
	return ret;
}

static void __exit cflm_exit(void)
{
	cancel_delayed_work_sync(&cflm.init_work);
	mutex_lock(&cflm_lock);
	if (cflm.sysfs_created)
		sysfs_remove_group(&cflm.pdev->dev.kobj, &cflm_attr_group);
	if (cflm.qos_registered) {
		freq_qos_remove_request(&cflm.max_req_b);
		freq_qos_remove_request(&cflm.min_req_b);
		freq_qos_remove_request(&cflm.max_req_l);
		freq_qos_remove_request(&cflm.min_req_l);
		cflm.qos_registered = false;
	}
	mutex_unlock(&cflm_lock);
	platform_device_unregister(cflm.pdev);
}

module_init(cflm_init);
module_exit(cflm_exit);

MODULE_DESCRIPTION("Samsung cpufreq_limit unified sysfs wrapper for GKI 6.1");
MODULE_LICENSE("GPL");
