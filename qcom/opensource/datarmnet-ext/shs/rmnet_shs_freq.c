// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2020-2021 The Linux Foundation. All rights reserved.
 * Copyright (c) 2023-2025 Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/module.h>
#include "rmnet_shs.h"
#include "rmnet_shs_freq.h"
#include "rmnet_shs_modules.h"
#include "rmnet_shs_config.h"

#include <linux/cpufreq.h>
#include <linux/cpu.h>
#include <linux/pm_qos.h>
#include <linux/spinlock.h>

#define MAX_FREQ INT_MAX
#define MIN_FREQ 0
#define BOOST_FREQ rmnet_shs_cfg.cpu_freq_boost_val

/* CPU1 is doing important work, dont do freq boost work on it */
#define WORK_CPU 2
struct cpu_freq {
	unsigned int freq_floor;
	unsigned int freq_ceil;
};
/* Shared workqueue between existing boosting and pb marker boosting*/
static DEFINE_SPINLOCK(shs_boost_lock);
static struct workqueue_struct *shs_boost_wq;
static DEFINE_PER_CPU(struct cpufreq_policy *, shs_boost_policy);

struct rmnet_shs_cpu_boosts {
	struct cpu_freq __percpu *cpu_boosts;
};
static struct rmnet_shs_cpu_boosts shs_cpu_boosts;

static struct work_struct boost_cpu;
static DEFINE_PER_CPU(struct freq_qos_request, boost_req);

/* PB Burst Marker has its own work struct and cpe_freqs */
struct rmnet_shs_pb_cpu_boosts {
	struct cpu_freq __percpu *pb_cpu_boosts;
};
static struct rmnet_shs_pb_cpu_boosts shs_pb_cpu_boosts;

static struct work_struct pb_boost_worker;
static DEFINE_PER_CPU(struct freq_qos_request, pb_boost_req);

static void shs_update_cpu_policy(struct work_struct *work)
{
	struct cpu_freq *boost;
	unsigned int i;
	struct freq_qos_request *req;

	cpus_read_lock();
	for_each_online_cpu(i) {
		boost = per_cpu_ptr(shs_cpu_boosts.cpu_boosts, i);
		req = &per_cpu(boost_req, i);

		freq_qos_update_request(req, READ_ONCE(boost->freq_floor));
	}
	cpus_read_unlock();
}

static void shs_update_pb_cpu_policy(struct work_struct *work)
{
	struct cpu_freq *boost;
	unsigned int i;
	struct freq_qos_request *req;

	cpus_read_lock();
	for_each_online_cpu(i) {
		boost = per_cpu_ptr(shs_pb_cpu_boosts.pb_cpu_boosts, i);
		req = &per_cpu(pb_boost_req, i);

		freq_qos_update_request(req, READ_ONCE(boost->freq_floor));
		SHS_TRACE_LOW(RMNET_SHS_PB_BOOST_CPU, RMNET_SHS_PB_BOOST_CPU_UPDATE,
					  boost->freq_floor, boost->freq_ceil, 0xDEF, 0xDEF, NULL,
					  NULL);
	}
	cpus_read_unlock();
}

static void rmnet_shs_reset_freq(void)
{
	struct cpu_freq *boost;
	int i;

	for_each_possible_cpu(i) {
		boost = per_cpu_ptr(shs_cpu_boosts.cpu_boosts, i);
		boost->freq_floor = MIN_FREQ;
		boost->freq_ceil = MAX_FREQ;
	}

	for_each_possible_cpu(i) {
		boost = per_cpu_ptr(shs_pb_cpu_boosts.pb_cpu_boosts, i);
		boost->freq_floor = MIN_FREQ;
		boost->freq_ceil = MAX_FREQ;
	}
}

/* Does not queue it's own work, must be called before boost_cpus, and
 * reset_cpus must be called afterwards to ramp it down.
 */
void rmnet_shs_boost_gold_cpu(int cpu)
{
	struct cpu_freq *boost;
	int i = cpu;

	guard(spinlock_irqsave)(&shs_boost_lock);
	if (!shs_boost_wq)
		return;
	if (cpu < 0 || cpu >= MAX_CPUS)
		return;

	if ((1 << i) & NONPERF_MASK)
		return;
	boost = per_cpu_ptr(shs_cpu_boosts.cpu_boosts, i);
	WRITE_ONCE(boost->freq_floor, BOOST_FREQ);
	boost->freq_ceil = MAX_FREQ;
	trace_rmnet_freq_boost(i, BOOST_FREQ);
}

void rmnet_shs_boost_cpus(void)
{
	struct cpu_freq *boost;
	int i;

	guard(spinlock_irqsave)(&shs_boost_lock);
	if (!shs_boost_wq)
		return;
	for_each_possible_cpu(i) {

		if ((1 << i) & PERF_MASK)
			continue;
		boost = per_cpu_ptr(shs_cpu_boosts.cpu_boosts, i);
		WRITE_ONCE(boost->freq_floor, BOOST_FREQ);
		boost->freq_ceil = MAX_FREQ;
		trace_rmnet_freq_boost(i, BOOST_FREQ);
	}

	if (work_pending(&boost_cpu))
		return;

	queue_work_on(WORK_CPU, shs_boost_wq, &boost_cpu);
}

void rmnet_shs_pb_boost_cpus(void)
{
	struct cpu_freq *boost;
	int i;

	guard(spinlock_irqsave)(&shs_boost_lock);
	if (!shs_boost_wq)
		return;
	for_each_possible_cpu(i) {

		if ((1 << i) & PERF_MASK)
			continue;
		boost = per_cpu_ptr(shs_pb_cpu_boosts.pb_cpu_boosts, i);
		WRITE_ONCE(boost->freq_floor, BOOST_FREQ);
		boost->freq_ceil = MAX_FREQ;
		trace_rmnet_freq_boost(i, BOOST_FREQ);
	}

	if (work_pending(&pb_boost_worker))
		return;

	queue_work_on(WORK_CPU, shs_boost_wq, &pb_boost_worker);
}

void rmnet_shs_reset_cpus(void)
{
	struct cpu_freq *boost;
	int i;

	guard(spinlock_irqsave)(&shs_boost_lock);
	if (!shs_boost_wq)
		return;
	for_each_possible_cpu(i) {
		boost = per_cpu_ptr(shs_cpu_boosts.cpu_boosts, i);
		WRITE_ONCE(boost->freq_floor, MIN_FREQ);
		boost->freq_ceil = MAX_FREQ;
		trace_rmnet_freq_reset(i, MIN_FREQ);
	}

	if (work_pending(&boost_cpu))
		return;

	queue_work_on(WORK_CPU, shs_boost_wq, &boost_cpu);
}

void rmnet_shs_pb_reset_cpus(void)
{
	struct cpu_freq *boost;
	int i;

	guard(spinlock_irqsave)(&shs_boost_lock);
	if (!shs_boost_wq)
		return;
	for_each_possible_cpu(i) {
		boost = per_cpu_ptr(shs_pb_cpu_boosts.pb_cpu_boosts, i);
		WRITE_ONCE(boost->freq_floor, MIN_FREQ);
		boost->freq_ceil = MAX_FREQ;
		trace_rmnet_freq_reset(i, MIN_FREQ);
	}

	if (work_pending(&pb_boost_worker))
		return;

	queue_work_on(WORK_CPU, shs_boost_wq, &pb_boost_worker);
}

static void rmnet_shs_remove_qos_reqs(void)
{
	struct freq_qos_request *req;
	int i;

	for_each_possible_cpu(i) {
		req = &per_cpu(boost_req, i);
		if (freq_qos_request_active(req))
			freq_qos_remove_request(req);

		req = &per_cpu(pb_boost_req, i);
		if (freq_qos_request_active(req))
			freq_qos_remove_request(req);
		if (per_cpu(shs_boost_policy, i)) {
			cpufreq_cpu_put(per_cpu(shs_boost_policy, i));
			per_cpu(shs_boost_policy, i) = NULL;
		}
	}
}

int rmnet_shs_freq_init(void)
{
	struct workqueue_struct *wq;
	struct cpufreq_policy *policy;
	int i, ret;

	shs_cpu_boosts.cpu_boosts = alloc_percpu(struct cpu_freq);
	if (!shs_cpu_boosts.cpu_boosts)
		return -ENOMEM;

	shs_pb_cpu_boosts.pb_cpu_boosts = alloc_percpu(struct cpu_freq);
	if (!shs_pb_cpu_boosts.pb_cpu_boosts) {
		ret = -ENOMEM;
		goto err;
	}

	for_each_possible_cpu(i) {
		policy = cpufreq_cpu_get(i);
		if (!policy) {
			pr_err("%s: cpufreq policy not found for cpu%d\n",
			       __func__, i);
			ret = -ESRCH;
			goto err;
		}
		per_cpu(shs_boost_policy, i) = policy;

		ret = freq_qos_add_request(&policy->constraints, &per_cpu(boost_req, i),
					   FREQ_QOS_MIN, MIN_FREQ);
		if (ret < 0)
			goto err;
		ret = freq_qos_add_request(&policy->constraints, &per_cpu(pb_boost_req, i),
					   FREQ_QOS_MIN, MIN_FREQ);
		if (ret < 0)
			goto err;
	}
	INIT_WORK(&boost_cpu, shs_update_cpu_policy);
	INIT_WORK(&pb_boost_worker, shs_update_pb_cpu_policy);

	rmnet_shs_reset_freq();
	wq = alloc_workqueue("shs_boost_wq", WQ_HIGHPRI, 0);
	if (!wq) {
		ret = -ENOMEM;
		goto err;
	}
	scoped_guard(spinlock_irqsave, &shs_boost_lock)
		shs_boost_wq = wq;
	return 0;
err:
	rmnet_shs_freq_exit();
	return ret;
}

int rmnet_shs_freq_exit(void)
{
	struct workqueue_struct *wq;

	scoped_guard(spinlock_irqsave, &shs_boost_lock) {
		wq = shs_boost_wq;
		shs_boost_wq = NULL;
	}
	if (wq)
		destroy_workqueue(wq);
	rmnet_shs_remove_qos_reqs();

	free_percpu(shs_cpu_boosts.cpu_boosts);
	shs_cpu_boosts.cpu_boosts = NULL;
	free_percpu(shs_pb_cpu_boosts.pb_cpu_boosts);
	shs_pb_cpu_boosts.pb_cpu_boosts = NULL;
	return 0;
}
