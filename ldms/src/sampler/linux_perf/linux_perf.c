/* -*- c-basic-offset: 8 -*-
 * Copyright (c) 2026 Open Grid Computing, Inc. All rights reserved.
 *
 * This software is available to you under a choice of one of two
 * licenses.  You may choose to be licensed under the terms of the GNU
 * General Public License (GPL) Version 2, available from the file
 * COPYING in the main directory of this source tree, or the BSD-type
 * license below:
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *      Redistributions of source code must retain the above copyright
 *      notice, this list of conditions and the following disclaimer.
 *
 *      Redistributions in binary form must reproduce the above
 *      copyright notice, this list of conditions and the following
 *      disclaimer in the documentation and/or other materials provided
 *      with the distribution.
 *
 *      Neither the name of Open Grid Computing nor the names of any
 *      contributors may be used to endorse or promote products derived
 *      from this software without specific prior written permission.
 *
 *      Modified source versions must be plainly marked as such, and
 *      must not be misrepresented as being the original software.
 *
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/**
 * \file linux_perf.c
 * \brief Source-instance-first Linux perf event sampler.
 *
 * One plugin instance samples one exact PMU from /sys/bus/event_source/devices.
 * It publishes one "instances" entry per binding CPU of that PMU and one
 * "events" entry per configured event; slot i of every event array belongs to
 * instances[i]. Values are raw counts plus time_enabled/time_running.
 *
 * Objects, and how they relate (all owned by struct pe_sampler):
 *
 *   pe_pmu        1    the PMU: type, format fields, cpu mask
 *   pe_instance   N    one per binding CPU          (instances list)
 *   pe_event      M    one per configured event     (events list)
 *   pe_binding    NxM  one perf fd per event and instance; sample() reads these
 *
 * Reading guide. The file runs bottom-up (callees before callers), in the
 * order config() uses them. To follow the program, start at config() and
 * sample() near the end, then jump to the stage you want. Search for
 * "---- [n]" to find a stage.
 *
 *   [1]  small utilities      file reads, sysfs path reads, name checks
 *   [2]  text parsing         numbers, CPU lists, format bit ranges
 *   [3]  JSON config          key checks, file read and parse
 *   [4]  teardown             close fds, free everything config() built
 *   [5]  PMU discovery        online CPUs, format fields, cpumask/cpus, type
 *   [6]  event encoding       turn sysfs or raw terms into perf_event_attr
 *   [7]  instances            binding CPUs, name and labels per CPU
 *   [8]  events               build and validate the event list
 *   [9]  bindings             one fd per event and instance: open, start
 *   [10] LDMS set             schema, records, lists, initial values
 *   [11] plugin entry points  config() pipeline, sample(), constructor, table
 *
 * config() pipeline: read_config_json -> base_config -> config_parse_and_plan
 * ([5] pmu_load, [7] instances_build, [8] events_build, bindings_build) ->
 * bindings_open -> make_set -> bindings_start. Any failure frees everything
 * through pe_free_config(), so partial state never outlives config().
 *
 * Failure policy: a string that does not fit its LDMS field fails config (the
 * l3_cpus label is the one exception); an event that opens on only some
 * instances degrades those slots (time_running = 0) instead of failing.
 */

#define _GNU_SOURCE

#include "config.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/limits.h>
#include <linux/perf_event.h>
#include <math.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "ovis_json/ovis_json.h"

#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "../sampler_base.h"

#define SAMP "linux_perf"

#define PE_SYSFS_PMU_ROOT "/sys/bus/event_source/devices"
#define PE_SYSFS_CPU_ROOT "/sys/devices/system/cpu"

/*
 * Sizes of the char-array fields in the LDMS set. LDMS lengths include the
 * terminating NUL, and a value that does not fit is rejected at config time
 * instead of being truncated. Typical values are well below these (Perlmutter:
 * event names <= 22 characters, unit "Joules", labels <= 48), so the sizes are
 * headroom. They are not free: the arrays travel in every update, so a
 * 256-instance set carries PE_LDMS_LABEL_LEN bytes of label per instance.
 */
#define PE_LDMS_NAME_LEN   64
#define PE_LDMS_UNIT_LEN   32
#define PE_LDMS_LABEL_LEN  128

/*
 * Buffer for small sysfs text files (format, cpumask, online, shared_cpu_list).
 * A sysfs attribute is at most one page, and these files are tens of bytes;
 * read_all() fails with ENOBUFS rather than truncating.
 */
#define PE_SYSFS_TEXT_LEN 4096
#define PE_FORMAT_FIELD_BITS (sizeof(uint64_t) * CHAR_BIT)
/*
 * Highest N accepted in a format file's "configN:" (perf_event_attr has
 * config, config1, config2 and config3).
 */
#define PE_PERF_CONFIG_WORD_MAX 3

#define _LOG(p, lvl, fmt, ...) ovis_log((p)->log, lvl, fmt, ## __VA_ARGS__)
#define _ERROR(p, fmt, ...) _LOG(p, OVIS_LERROR, fmt, ## __VA_ARGS__)
#define _WARN(p, fmt, ...) _LOG(p, OVIS_LWARN, fmt, ## __VA_ARGS__)
#define _DEBUG(p, fmt, ...) _LOG(p, OVIS_LDEBUG, fmt, ## __VA_ARGS__)

enum pe_inst_metric {
	PE_INST_NAME,
	PE_INST_BINDING_CPU,
	PE_INST_LABELS,
	PE_INST_N
};

enum pe_event_metric {
	PE_EVENT_NAME,
	PE_EVENT_UNIT,
	PE_EVENT_SCALE,
	PE_EVENT_COUNTS,
	PE_EVENT_TIME_ENABLED,
	PE_EVENT_TIME_RUNNING,
	PE_EVENT_N
};

/* One field of a PMU's sysfs "format" directory: a name and its bits in attr.configN. */
struct pe_format {
	char *name;
	int config;		/* N of attr.configN */
	uint64_t mask;
};

/* The one PMU this plugin instance samples, and the CPUs that own its instances. */
struct pe_pmu {
	char *name;
	uint32_t type;
	struct pe_format *formats;
	size_t format_count;
	cpu_set_t *cpu_mask;	/* online CPUs owning instances; sized like online_cpu */
	int percpu;		/* no cpumask file: a core PMU, one instance per CPU */
};

/* One unit of the PMU that counters are opened on (a CPU, an L3, a socket, ...). */
struct pe_instance {
	char *name;
	int instance_id;	/* index in the instances list and in counts[] */
	/*
	 * CPU passed to perf_event_open(). For a core PMU it is the CPU being
	 * counted. For an uncore PMU it is the reader CPU from the PMU's
	 * cpumask, and the counts cover the whole unit (socket, L3), not this CPU.
	 */
	int binding_cpu;
	char *labels;
};

/* One configured counter: its perf attributes and its record in the set. */
struct pe_event {
	char *name;
	char *unit;
	double scale;
	struct perf_event_attr attr;
	ldms_mval_t rec_mval;
	/* Instances on which perf_event_open() worked, and the first errno. */
	size_t open_count;
	int open_errno;
};

/* Layout of one read() on a counter fd; must match attr.read_format. */
struct pe_read_value {
	uint64_t value;
	uint64_t time_enabled;
	uint64_t time_running;
};

/* One open counter: an event on an instance. fd < 0 marks a degraded slot. */
struct pe_binding {
	struct pe_event *event;
	struct pe_instance *instance;
	int fd;
	int failed;		/* read() is failing; logs only on transitions */
	struct pe_read_value rv; /* last read, filled before the transaction */
	int read_ok;
};

/* All state of one plugin instance; freed by pe_free_config(). */
struct pe_sampler {
	ldmsd_plug_handle_t plug;
	ovis_log_t log;
	base_data_t base;
	ldms_set_t set;
	json_doc_t config;

	/* CPU sets cover CPUs 0..cpu_bits-1 (highest online CPU + 1). */
	cpu_set_t *online_cpu;
	size_t cpu_bits;
	size_t cpuset_size;

	struct pe_pmu pmu;
	struct pe_instance *instances;
	size_t instance_count;
	struct pe_event *events;
	size_t event_count;
	struct pe_binding *bindings;
	size_t binding_count;

	/* Schema metric ids of the two record types and of the two lists. */
	int inst_recdef_mid;
	int event_recdef_mid;
	int instances_mid;
	int events_mid;
	/* Ids of the fields inside each record, filled from its template. */
	int inst_metric_ids[PE_INST_N];
	int event_metric_ids[PE_EVENT_N];
};

/* ---- [1] small utilities ----------------------------------------------- */

static int perf_event_open(struct perf_event_attr *attr, pid_t pid, int cpu,
			   int group_fd, unsigned long flags)
{
	return syscall(SYS_perf_event_open, attr, pid, cpu, group_fd, flags);
}

static void rstrip(char *s)
{
	size_t len;

	if (!s)
		return;
	len = strlen(s);
	while (len && isspace((unsigned char)s[len - 1]))
		s[--len] = '\0';
}

static int component_valid(const char *s)
{
	if (!s || !s[0])
		return 0;
	if (strlen(s) > NAME_MAX)
		return 0;
	return !strchr(s, '/');
}

/*
 * Read a whole file into buf (cap bytes, NUL-terminated). Fails with ENOBUFS
 * if the file does not fit.
 */
static int read_all(struct pe_sampler *p, const char *path, char *buf,
		    size_t cap, size_t *len_out, int quiet_enoent)
{
	size_t off = 0;
	ssize_t n;
	char extra;
	int rc = 0;
	int fd;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		rc = errno;
		if (!(quiet_enoent && rc == ENOENT))
			_ERROR(p, "open('%s') failed: %d\n", path, rc);
		return rc;
	}
	while (1) {
		if (off < cap - 1) {
			n = read(fd, buf + off, cap - 1 - off);
		} else {
			/* Buffer full: any further byte means the file is too big. */
			n = read(fd, &extra, 1);
			if (n > 0) {
				rc = ENOBUFS;
				_ERROR(p, "'%s' is too large\n", path);
				break;
			}
		}
		if (n < 0) {
			rc = errno;
			_ERROR(p, "read('%s') failed: %d\n", path, rc);
			break;
		}
		if (n == 0)
			break;
		off += (size_t)n;
	}
	close(fd);
	if (!rc) {
		buf[off] = '\0';
		if (len_out)
			*len_out = off;
	}
	return rc;
}

/* Read a small sysfs text file named by a printf-style path; trims the tail. */
static int __attribute__((format(printf, 5, 6)))
read_sysfs_fmt(struct pe_sampler *p, char *buf, size_t bufsz, int quiet_enoent,
	       const char *fmt, ...)
{
	char path[PATH_MAX];
	va_list ap;
	int n, rc;

	va_start(ap, fmt);
	n = vsnprintf(path, sizeof(path), fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sizeof(path))
		return ENAMETOOLONG;
	rc = read_all(p, path, buf, bufsz, NULL, quiet_enoent);
	if (!rc)
		rstrip(buf);
	return rc;
}

/* ---- [2] text parsing -------------------------------------------------- */

/*
 * Numbers are decimal or 0x-prefixed hex. A leading zero is rejected because
 * strtoull() base 0 would read "010" as octal 8, while perf reads
 * event=010 as decimal 10; an error beats silently disagreeing with perf.
 */
static int num_text_valid(const char *s)
{
	if (!isdigit((unsigned char)*s))
		return 0;
	if (s[0] == '0' && isdigit((unsigned char)s[1]))
		return 0;
	return 1;
}

static int parse_u64_text(const char *s, uint64_t *out)
{
	char *end;
	uint64_t v;

	while (isspace((unsigned char)*s))
		s++;
	if (!num_text_valid(s))
		return EINVAL;
	errno = 0;
	v = strtoull(s, &end, 0);
	if (errno)
		return errno;
	while (isspace((unsigned char)*end))
		end++;
	if (*end)
		return EINVAL;
	*out = v;
	return 0;
}

static int parse_double_text(const char *s, double *out)
{
	char *end;
	double v;

	while (isspace((unsigned char)*s))
		s++;
	if (!*s)
		return EINVAL;
	errno = 0;
	v = strtod(s, &end);
	if (end == s)
		return EINVAL;
	if (errno)
		return errno;
	while (isspace((unsigned char)*end))
		end++;
	if (*end)
		return EINVAL;
	if (!isfinite(v))
		return ERANGE;
	*out = v;
	return 0;
}

static void skip_separators(const char **sp)
{
	const char *s = *sp;

	while (*s && (isspace((unsigned char)*s) || *s == ','))
		s++;
	*sp = s;
}

static int parse_range_num(const char **sp, uint64_t *out)
{
	const char *s = *sp;
	char *end;

	if (!isdigit((unsigned char)*s))
		return EINVAL;
	errno = 0;
	*out = strtoull(s, &end, 10);
	if (errno)
		return errno;
	*sp = end;
	return 0;
}

/*
 * Walk a CPU/bit list such as "0-3,8 10": call cb(first, last, ctx) for each
 * range. Returns EINVAL (after logging) for a syntax error, an empty list, or
 * a callback that returns EINVAL; any other callback error is returned as is
 * and the callback is expected to have logged it.
 */
typedef int (*range_cb)(uint64_t first, uint64_t last, void *ctx);

static int range_list_foreach(struct pe_sampler *p, const char *str,
			      const char *what, range_cb cb, void *ctx)
{
	const char *s = str;
	uint64_t a, b;
	int rc;
	int saw = 0;

	while (1) {
		skip_separators(&s);
		if (!*s)
			break;
		rc = parse_range_num(&s, &a);
		if (rc)
			goto bad;
		if (*s == '-') {
			s++;
			rc = parse_range_num(&s, &b);
			if (rc)
				goto bad;
		} else {
			b = a;
		}
		if (b < a)
			goto bad;
		rc = cb(a, b, ctx);
		if (rc == EINVAL)
			goto bad;
		if (rc)
			return rc;
		saw = 1;
		if (*s && !(isspace((unsigned char)*s) || *s == ','))
			goto bad;
	}
	if (!saw)
		goto bad;
	return 0;
bad:
	_ERROR(p, "bad %s range list: %s\n", what, str);
	return EINVAL;
}

static int max_range_cb(uint64_t first, uint64_t last, void *arg)
{
	uint64_t *max = arg;

	(void)first;
	if (last > *max)
		*max = last;
	return 0;
}

/* State for range_list_foreach() while filling a cpu_set_t from a CPU list. */
struct cpuset_ctx {
	struct pe_sampler *p;
	const char *what;	/* names the list in error messages */
	cpu_set_t *set;
	/*
	 * Ranges past cpu_bits are an error when strict, and clipped otherwise
	 * (a PMU may list CPUs that are not online).
	 */
	int strict;
};

static int cpuset_range_cb(uint64_t first, uint64_t last, void *arg)
{
	struct cpuset_ctx *c = arg;
	size_t bits = c->p->cpu_bits;
	uint64_t v;

	if (last >= bits) {
		if (c->strict) {
			_ERROR(c->p, "%s CPU %" PRIu64 " is outside valid range 0-%zu\n",
			       c->what, last, bits - 1);
			return ERANGE;
		}
		last = bits - 1;
	}
	for (v = first; v <= last; v++)
		CPU_SET_S(v, c->p->cpuset_size, c->set);
	return 0;
}

static cpu_set_t *cpuset_new(struct pe_sampler *p)
{
	cpu_set_t *set = CPU_ALLOC(p->cpu_bits);

	if (set)
		CPU_ZERO_S(p->cpuset_size, set);
	return set;
}

static int parse_cpu_list(struct pe_sampler *p, const char *str, cpu_set_t *set,
			  const char *what, int strict)
{
	struct cpuset_ctx c = { p, what, set, strict };

	CPU_ZERO_S(p->cpuset_size, set);
	return range_list_foreach(p, str, what, cpuset_range_cb, &c);
}

static int bit_range_cb(uint64_t first, uint64_t last, void *arg)
{
	uint64_t *mask = arg;
	uint64_t v;

	if (last >= PE_FORMAT_FIELD_BITS)
		return EINVAL;
	for (v = first; v <= last; v++)
		*mask |= UINT64_C(1) << v;
	return 0;
}

static int parse_bit_range_list(struct pe_sampler *p, const char *str,
				uint64_t *mask)
{
	*mask = 0;
	return range_list_foreach(p, str, "format bit", bit_range_cb, mask);
}

/* ---- [3] JSON config --------------------------------------------------- */

static int json_check_keys(struct pe_sampler *p, json_entity_t e,
			   const char *path, const char * const *keys,
			   size_t key_count)
{
	json_entity_t attr;
	const char *name;
	size_t i;
	int found;

	for (attr = json_attr_first(e); attr; attr = json_attr_next(attr)) {
		name = json_attr_name(attr);
		found = 0;
		for (i = 0; i < key_count; i++) {
			if (0 == strcmp(name, keys[i])) {
				found = 1;
				break;
			}
		}
		if (!found) {
			_ERROR(p, "unsupported JSON field '%s' in %s\n", name, path);
			return EINVAL;
		}
	}
	return 0;
}

static int read_config_json(struct pe_sampler *p, const char *path)
{
	struct stat st;
	char *buf;
	size_t len = 0;
	int rc;

	if (stat(path, &st)) {
		rc = errno;
		_ERROR(p, "stat('%s') failed: %d\n", path, rc);
		return rc;
	}
	buf = malloc((size_t)st.st_size + 2);
	if (!buf)
		return ENOMEM;
	rc = read_all(p, path, buf, (size_t)st.st_size + 2, &len, 0);
	if (rc)
		goto out;
	rc = json_parse_buffer(buf, len, &p->config);
	if (rc) {
		_ERROR(p, "JSON parse error in '%s': %s\n", path,
		       p->config ? json_doc_errstr(p->config) : "unknown error");
		if (p->config) {
			json_doc_free(p->config);
			p->config = NULL;
		}
		rc = EINVAL;
	}
out:
	free(buf);
	return rc;
}

/* ---- [4] teardown ------------------------------------------------------ */

static void pe_close_bindings(struct pe_sampler *p)
{
	size_t i;

	for (i = 0; i < p->binding_count; i++) {
		if (p->bindings[i].fd >= 0) {
			close(p->bindings[i].fd);
			p->bindings[i].fd = -1;
		}
		p->bindings[i].failed = 0;
	}
}

static void pe_pmu_free(struct pe_pmu *pmu)
{
	size_t i;

	free(pmu->name);
	for (i = 0; i < pmu->format_count; i++)
		free(pmu->formats[i].name);
	free(pmu->formats);
	CPU_FREE(pmu->cpu_mask);
	memset(pmu, 0, sizeof(*pmu));
}

static void pe_free_config(struct pe_sampler *p)
{
	size_t i;

	/*
	 * Order matters: close the descriptors, delete the set, then free the
	 * base data the set belongs to.
	 */
	pe_close_bindings(p);
	if (p->base)
		base_set_delete(p->base);
	p->set = NULL;
	if (p->base) {
		base_del(p->base);
		p->base = NULL;
	}
	if (p->config) {
		json_doc_free(p->config);
		p->config = NULL;
	}
	CPU_FREE(p->online_cpu);
	p->online_cpu = NULL;
	pe_pmu_free(&p->pmu);
	for (i = 0; i < p->instance_count; i++) {
		free(p->instances[i].name);
		free(p->instances[i].labels);
	}
	free(p->instances);
	p->instances = NULL;
	p->instance_count = 0;
	for (i = 0; i < p->event_count; i++) {
		free(p->events[i].name);
		free(p->events[i].unit);
	}
	free(p->events);
	p->events = NULL;
	p->event_count = 0;
	free(p->bindings);
	p->bindings = NULL;
	p->binding_count = 0;
}

/* ---- [5] PMU discovery ------------------------------------------------- */

static int online_cpu_load(struct pe_sampler *p)
{
	char buf[PE_SYSFS_TEXT_LEN];
	uint64_t max = 0;
	uint64_t kernel_max;
	int rc;

	/* kernel_max is the kernel's highest possible CPU number (NR_CPUS - 1). */
	rc = read_sysfs_fmt(p, buf, sizeof(buf), 0, "%s/kernel_max", PE_SYSFS_CPU_ROOT);
	if (rc)
		return rc;
	rc = parse_u64_text(buf, &kernel_max);
	if (rc)
		return rc;
	rc = read_sysfs_fmt(p, buf, sizeof(buf), 0, "%s/online", PE_SYSFS_CPU_ROOT);
	if (rc)
		return rc;
	rc = range_list_foreach(p, buf, "online CPU", max_range_cb, &max);
	if (rc)
		return rc;
	if (max > kernel_max) {
		_ERROR(p, "online CPU %" PRIu64 " exceeds kernel_max %" PRIu64 "\n",
		       max, kernel_max);
		return ERANGE;
	}
	p->cpu_bits = (size_t)max + 1;
	p->cpuset_size = CPU_ALLOC_SIZE(p->cpu_bits);
	p->online_cpu = cpuset_new(p);
	if (!p->online_cpu)
		return ENOMEM;
	return parse_cpu_list(p, buf, p->online_cpu, "online CPU", 1);
}

static int pmu_format_parse(struct pe_sampler *p, struct pe_format *format,
			    const char *text)
{
	const char *s = text;
	uint64_t config = 0;
	int rc;

	/* Example sysfs text: "event=config:0-7,32-35,59-60". */
	if (strncmp(s, "config", 6))
		goto bad;
	s += 6;
	if (isdigit((unsigned char)*s)) {
		rc = parse_range_num(&s, &config);
		if (rc)
			goto bad;
	}
	if (config > PE_PERF_CONFIG_WORD_MAX || *s != ':')
		goto bad;
	s++;
	rc = parse_bit_range_list(p, s, &format->mask);
	if (rc)
		return rc;
	format->config = (int)config;
	return 0;
bad:
	_ERROR(p, "bad PMU format '%s'\n", text);
	return EINVAL;
}

static int pmu_format_append(struct pe_sampler *p, const char *name,
			     const char *text)
{
	struct pe_format *tmp;
	struct pe_format *fmt;

	tmp = realloc(p->pmu.formats,
		      (p->pmu.format_count + 1) * sizeof(*p->pmu.formats));
	if (!tmp)
		return ENOMEM;
	p->pmu.formats = tmp;
	/* Counted before it is filled: pe_pmu_free() releases a partial entry. */
	fmt = &p->pmu.formats[p->pmu.format_count++];
	memset(fmt, 0, sizeof(*fmt));
	fmt->name = strdup(name);
	if (!fmt->name)
		return ENOMEM;
	return pmu_format_parse(p, fmt, text);
}

static int pmu_load_formats(struct pe_sampler *p)
{
	char path[PATH_MAX];
	char text[PE_SYSFS_TEXT_LEN];
	DIR *dir = NULL;
	struct dirent *dent;
	int rc;

	rc = snprintf(path, sizeof(path), "%s/%s/format", PE_SYSFS_PMU_ROOT,
		      p->pmu.name);
	if (rc < 0 || (size_t)rc >= sizeof(path))
		return ENAMETOOLONG;
	dir = opendir(path);
	if (!dir) {
		rc = errno;
		_ERROR(p, "opendir('%s') failed: %d\n", path, rc);
		return rc;
	}
	while ((dent = readdir(dir))) {
		if (dent->d_name[0] == '.')
			continue;
		if (!component_valid(dent->d_name)) {
			rc = EINVAL;
			_ERROR(p, "bad PMU format component '%s'\n", dent->d_name);
			goto out;
		}
		rc = read_sysfs_fmt(p, text, sizeof(text), 0, "%s/%s", path,
				    dent->d_name);
		if (rc)
			goto out;
		rc = pmu_format_append(p, dent->d_name, text);
		if (rc)
			goto out;
	}
	if (!p->pmu.format_count) {
		_ERROR(p, "PMU '%s' has no format fields\n", p->pmu.name);
		rc = ENOENT;
	}
out:
	closedir(dir);
	return rc;
}

/*
 * Set pmu.cpu_mask to the online CPUs named in list; the list may name
 * offline CPUs, even beyond the last online one. An empty list yields an
 * empty mask; callers decide whether that is an error.
 */
static int pmu_mask_from_list(struct pe_sampler *p, const char *list,
			      const char *what)
{
	int rc;

	CPU_ZERO_S(p->cpuset_size, p->pmu.cpu_mask);
	while (isspace((unsigned char)*list))
		list++;
	if (!*list)
		return 0;
	rc = parse_cpu_list(p, list, p->pmu.cpu_mask, what, 0);
	if (!rc)
		CPU_AND_S(p->cpuset_size, p->pmu.cpu_mask, p->pmu.cpu_mask,
			  p->online_cpu);
	return rc;
}

static int pmu_load_cpumask(struct pe_sampler *p)
{
	char buf[PE_SYSFS_TEXT_LEN];
	int rc;

	p->pmu.cpu_mask = cpuset_new(p);
	if (!p->pmu.cpu_mask)
		return ENOMEM;

	/*
	 * Uncore and other system-wide PMUs publish "cpumask": the CPUs that
	 * own the PMU instances. Core PMUs (x86 "cpu", hybrid cpu_core/cpu_atom,
	 * arm armv8_pmuv3_*) have no cpumask; arm and hybrid PMUs publish "cpus"
	 * and x86 "cpu" publishes neither, meaning all online CPUs. Only the
	 * x86 "cpu" case has been exercised here.
	 */
	rc = read_sysfs_fmt(p, buf, sizeof(buf), 1, "%s/%s/cpumask",
			    PE_SYSFS_PMU_ROOT, p->pmu.name);
	if (!rc) {
		/* Offline or out-of-range CPUs are ignored, as for "cpus". */
		rc = pmu_mask_from_list(p, buf, "PMU cpumask");
		if (rc)
			return rc;
		if (!CPU_COUNT_S(p->cpuset_size, p->pmu.cpu_mask)) {
			_ERROR(p, "PMU '%s' cpumask has no online CPU\n",
			       p->pmu.name);
			return ENODEV;
		}
		return 0;
	}
	if (rc != ENOENT)
		return rc;

	p->pmu.percpu = 1;
	rc = read_sysfs_fmt(p, buf, sizeof(buf), 1, "%s/%s/cpus",
			    PE_SYSFS_PMU_ROOT, p->pmu.name);
	if (rc == ENOENT) {
		memcpy(p->pmu.cpu_mask, p->online_cpu, p->cpuset_size);
		return 0;
	}
	if (rc)
		return rc;
	rc = pmu_mask_from_list(p, buf, "PMU cpus");
	if (!rc && !CPU_COUNT_S(p->cpuset_size, p->pmu.cpu_mask)) {
		_ERROR(p, "PMU '%s' cpus has no online CPU\n", p->pmu.name);
		return ENODEV;
	}
	return rc;
}

static int pmu_load(struct pe_sampler *p, const char *pmu_name)
{
	char text[PE_SYSFS_TEXT_LEN];
	uint64_t type;
	int rc;

	if (!component_valid(pmu_name)) {
		_ERROR(p, "bad PMU name '%s'\n", pmu_name ? pmu_name : "(null)");
		return EINVAL;
	}
	p->pmu.name = strdup(pmu_name);
	if (!p->pmu.name)
		return ENOMEM;
	rc = read_sysfs_fmt(p, text, sizeof(text), 0, "%s/%s/type",
			    PE_SYSFS_PMU_ROOT, p->pmu.name);
	if (rc)
		return rc;
	rc = parse_u64_text(text, &type);
	if (rc || type > UINT32_MAX) {
		_ERROR(p, "bad PMU type '%s' for '%s'\n", text, p->pmu.name);
		return rc ? rc : ERANGE;
	}
	p->pmu.type = (uint32_t)type;
	rc = pmu_load_formats(p);
	if (rc)
		return rc;
	return pmu_load_cpumask(p);
}

/* ---- [6] event encoding ------------------------------------------------ */

static struct pe_format *pmu_format_find(struct pe_sampler *p, const char *name)
{
	size_t i;

	for (i = 0; i < p->pmu.format_count; i++) {
		if (0 == strcmp(p->pmu.formats[i].name, name))
			return &p->pmu.formats[i];
	}
	return NULL;
}

static void attr_format_value_set(uint64_t mask, __u64 *field, uint64_t value)
{
	uint64_t f;
	uint64_t v;

	/*
	 * PMU format masks may be discontiguous. Pack consecutive value bits
	 * into the mask-selected perf_event_attr bits in increasing order.
	 */
	for (f = 1, v = 1; f; f <<= 1) {
		if (!(mask & f))
			continue;
		if (value & v)
			*field |= f;
		else
			*field &= ~f;
		v <<= 1;
	}
}

static int event_encode_term(struct pe_sampler *p, struct pe_event *event,
			     const char *term, uint64_t value)
{
	struct pe_format *fmt;
	__u64 *field;
	int bits;

	fmt = pmu_format_find(p, term);
	if (!fmt) {
		_ERROR(p, "raw/sysfs field '%s' is not defined by PMU '%s'\n",
		       term, p->pmu.name);
		return ENOENT;
	}
	bits = __builtin_popcountll(fmt->mask);
	if (bits < PE_FORMAT_FIELD_BITS && (value >> bits)) {
		_ERROR(p, "value 0x%" PRIx64 " is too wide for field '%s'\n",
		       value, term);
		return ERANGE;
	}
	switch (fmt->config) {
	case 0:
		field = &event->attr.config;
		break;
	case 1:
		field = &event->attr.config1;
		break;
#ifdef PERF_ATTR_SIZE_VER1
	case 2:
		field = &event->attr.config2;
		break;
#endif
#ifdef PERF_ATTR_SIZE_VER8
	case 3:
		field = &event->attr.config3;
		break;
#endif
	default:
		_ERROR(p, "unsupported perf_event_attr config%d for field '%s'\n",
		       fmt->config, term);
		return ENOTSUP;
	}
	attr_format_value_set(fmt->mask, field, value);
	return 0;
}

static void event_init_attr(struct pe_sampler *p, struct pe_event *event)
{
	memset(&event->attr, 0, sizeof(event->attr));
	event->attr.type = p->pmu.type;
	event->attr.size = sizeof(event->attr);
	/*
	 * Opened stopped; bindings_start() enables every counter together once
	 * the set exists.
	 */
	event->attr.disabled = 1;
	/*
	 * A read() returns value, time_enabled, time_running in this order,
	 * which is struct pe_read_value.
	 */
	event->attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED |
				  PERF_FORMAT_TOTAL_TIME_RUNNING;
}

static int event_encode_terms_text(struct pe_sampler *p, struct pe_event *event,
				   const char *text)
{
	const char *s = text;
	char term[NAME_MAX + 1];
	size_t len;
	uint64_t value;
	char *end;
	int rc;
	int count = 0;

	while (1) {
		skip_separators(&s);
		if (!*s)
			break;
		len = strcspn(s, "=");
		if (!len || len > NAME_MAX || s[len] != '=')
			goto bad;
		memcpy(term, s, len);
		term[len] = '\0';
		if (!component_valid(term))
			goto bad;
		s += len + 1;
		if (!num_text_valid(s))
			goto bad;
		errno = 0;
		value = strtoull(s, &end, 0);
		if (errno)
			return errno;
		s = end;
		rc = event_encode_term(p, event, term, value);
		if (rc)
			return rc;
		count++;
		if (*s && !(isspace((unsigned char)*s) || *s == ','))
			goto bad;
	}
	if (!count)
		goto bad;
	return 0;
bad:
	_ERROR(p, "bad event term list for '%s': %s\n", event->name, text);
	return EINVAL;
}

static int event_parse_raw_value(struct pe_sampler *p, json_entity_t value,
				 const char *field, uint64_t *out)
{
	enum json_value_e type;
	int64_t i;
	int rc;

	type = json_entity_type(value);
	switch (type) {
	case JSON_INT_VALUE:
		i = json_value_int(value);
		if (i < 0) {
			_ERROR(p, "raw field '%s' must be non-negative\n", field);
			return EINVAL;
		}
		*out = (uint64_t)i;
		return 0;
	case JSON_STRING_VALUE:
		rc = parse_u64_text(json_value_cstr(value), out);
		if (rc)
			_ERROR(p, "raw field '%s' has bad value '%s'\n",
			       field, json_value_cstr(value));
		return rc;
	default:
		_ERROR(p, "raw field '%s' must be a string or integer, got %s\n",
		       field, json_type_name(type));
		return EINVAL;
	}
}

static int event_encode_raw(struct pe_sampler *p, struct pe_event *event,
			    json_entity_t raw)
{
	json_entity_t attr;
	const char *field;
	uint64_t value;
	int count = 0;
	int rc;

	/* Raw JSON keys are PMU format field names */
	if (!json_is_DICT(raw)) {
		_ERROR(p, "event '%s' raw must be an object\n", event->name);
		return EINVAL;
	}
	for (attr = json_attr_first(raw); attr; attr = json_attr_next(attr)) {
		field = json_attr_name(attr);
		if (!component_valid(field)) {
			_ERROR(p, "bad raw field name '%s'\n", field);
			return EINVAL;
		}
		rc = event_parse_raw_value(p, json_attr_value(attr), field, &value);
		if (rc)
			return rc;
		rc = event_encode_term(p, event, field, value);
		if (rc)
			return rc;
		count++;
	}
	if (!count) {
		_ERROR(p, "event '%s' raw object is empty\n", event->name);
		return EINVAL;
	}
	return 0;
}

static int event_read_metadata(struct pe_sampler *p, struct pe_event *event)
{
	char text[PE_SYSFS_TEXT_LEN];
	int rc;

	event->scale = 1.0;
	event->unit = strdup("");
	if (!event->unit)
		return ENOMEM;

	rc = read_sysfs_fmt(p, text, sizeof(text), 1, "%s/%s/events/%s.scale",
			    PE_SYSFS_PMU_ROOT, p->pmu.name, event->name);
	if (!rc) {
		rc = parse_double_text(text, &event->scale);
		if (rc) {
			_ERROR(p, "bad scale '%s' for event '%s'\n", text,
			       event->name);
			return rc;
		}
	} else if (rc != ENOENT) {
		return rc;
	}

	rc = read_sysfs_fmt(p, text, sizeof(text), 1, "%s/%s/events/%s.unit",
			    PE_SYSFS_PMU_ROOT, p->pmu.name, event->name);
	if (!rc) {
		free(event->unit);
		event->unit = strdup(text);
		if (!event->unit)
			return ENOMEM;
	} else if (rc != ENOENT) {
		return rc;
	}
	return 0;
}

static int event_resolve_sysfs(struct pe_sampler *p, struct pe_event *event)
{
	char text[PE_SYSFS_TEXT_LEN];
	int rc;

	rc = read_sysfs_fmt(p, text, sizeof(text), 0, "%s/%s/events/%s",
			    PE_SYSFS_PMU_ROOT, p->pmu.name, event->name);
	if (rc) {
		_ERROR(p, "event '%s' does not resolve on PMU '%s'\n",
		       event->name, p->pmu.name);
		return rc;
	}
	return event_encode_terms_text(p, event, text);
}

/* ---- [7] instances ----------------------------------------------------- */

/* A CPU's NUMA node is the "nodeM" entry in its sysfs directory; -1 if none. */
static int read_cpu_numa_node(int cpu)
{
	char path[PATH_MAX];
	DIR *dir;
	struct dirent *dent;
	int node = -1;
	int n;

	n = snprintf(path, sizeof(path), "%s/cpu%d", PE_SYSFS_CPU_ROOT, cpu);
	if (n < 0 || (size_t)n >= sizeof(path))
		return -1;
	dir = opendir(path);
	if (!dir)
		return -1;
	while ((dent = readdir(dir))) {
		if (sscanf(dent->d_name, "node%d", &node) == 1)
			break;
	}
	closedir(dir);
	return node;
}

static int label_append(char *buf, size_t bufsz, size_t *off,
			const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf + *off, bufsz - *off, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= bufsz - *off)
		return ENAMETOOLONG;
	*off += (size_t)n;
	return 0;
}

static int labels_for_cpu(struct pe_sampler *p, int cpu, char **out)
{
	char pkg[64] = "";
	char l3[PE_SYSFS_TEXT_LEN] = "";
	char label[PE_LDMS_LABEL_LEN];
	size_t off = 0;
	int node;
	int rc;

	label[0] = '\0';
	if (0 == read_sysfs_fmt(p, pkg, sizeof(pkg), 1,
				"%s/cpu%d/topology/physical_package_id",
				PE_SYSFS_CPU_ROOT, cpu)) {
		rc = label_append(label, sizeof(label), &off,
				  "package_id=%s", pkg);
		if (rc)
			goto too_long;
	}
	node = read_cpu_numa_node(cpu);
	if (node >= 0) {
		rc = label_append(label, sizeof(label), &off,
				  "%snuma_node_id=%d", off ? "," : "", node);
		if (rc)
			goto too_long;
	}
	if (0 == read_sysfs_fmt(p, l3, sizeof(l3), 1,
				"%s/cpu%d/cache/index3/shared_cpu_list",
				PE_SYSFS_CPU_ROOT, cpu)) {
		rc = label_append(label, sizeof(label), &off,
				  "%sl3_cpus=%s", off ? "," : "", l3);
		if (rc) {
			/*
			 * l3_cpus is informational and can be long (for
			 * example interleaved CPU numbering), so omit it
			 * instead of failing config. label_append() may have
			 * written a truncated tail past off.
			 */
			label[off] = '\0';
			_WARN(p, "omitting l3_cpus label for CPU %d: does not "
			      "fit in %d characters\n", cpu,
			      PE_LDMS_LABEL_LEN - 1);
		}
	}
	*out = strdup(label);
	return *out ? 0 : ENOMEM;
too_long:
	_ERROR(p, "labels for CPU %d exceed LDMS limit %d\n", cpu,
	       PE_LDMS_LABEL_LEN - 1);
	return rc;
}

static int instance_append(struct pe_sampler *p, int cpu)
{
	struct pe_instance *tmp;
	struct pe_instance *inst;
	int rc;

	tmp = realloc(p->instances,
		      (p->instance_count + 1) * sizeof(*p->instances));
	if (!tmp)
		return ENOMEM;
	p->instances = tmp;
	/* Counted before it is filled: pe_free_config() releases a partial entry. */
	inst = &p->instances[p->instance_count++];
	memset(inst, 0, sizeof(*inst));
	inst->instance_id = (int)(p->instance_count - 1);
	inst->binding_cpu = cpu;
	/*
	 * Core PMU instances are plain CPUs (cpu:N); others are named after the
	 * PMU and the CPU that owns them (for example amd_l3:cpu8).
	 */
	if (p->pmu.percpu)
		rc = asprintf(&inst->name, "cpu:%d", cpu);
	else
		rc = asprintf(&inst->name, "%s:cpu%d", p->pmu.name, cpu);
	if (rc < 0) {
		inst->name = NULL;	/* undefined after a failed asprintf */
		return ENOMEM;
	}
	return labels_for_cpu(p, cpu, &inst->labels);
}

static int instances_build(struct pe_sampler *p, json_entity_t source)
{
	json_entity_t cpus;
	cpu_set_t *filter = NULL;
	size_t i;
	int rc;

	cpus = json_value_find(source, "cpus");
	if (cpus) {
		if (!json_is_STR(cpus)) {
			_ERROR(p, "source.cpus must be a string\n");
			return EINVAL;
		}
		filter = cpuset_new(p);
		if (!filter)
			return ENOMEM;
		rc = parse_cpu_list(p, json_value_cstr(cpus), filter,
				    "source.cpus", 1);
		if (rc)
			goto out;
		for (i = 0; i < p->cpu_bits; i++) {
			if (CPU_ISSET_S(i, p->cpuset_size, filter) &&
			    !CPU_ISSET_S(i, p->cpuset_size, p->online_cpu)) {
				_ERROR(p, "source.cpus CPU %zu is not online\n", i);
				rc = EINVAL;
				goto out;
			}
		}
	}

	for (i = 0; i < p->cpu_bits; i++) {
		if (!CPU_ISSET_S(i, p->cpuset_size, p->pmu.cpu_mask))
			continue;
		if (filter && !CPU_ISSET_S(i, p->cpuset_size, filter))
			continue;
		rc = instance_append(p, (int)i);
		if (rc)
			goto out;
	}
	if (!p->instance_count) {
		_ERROR(p, "PMU '%s' has no valid binding CPU after filters\n",
		       p->pmu.name);
		rc = ENOENT;
		goto out;
	}
	rc = 0;
out:
	CPU_FREE(filter);
	return rc;
}

/* ---- [8] events -------------------------------------------------------- */

static int event_name_duplicate(struct pe_sampler *p, const char *name)
{
	size_t i;

	for (i = 0; i < p->event_count; i++) {
		if (0 == strcmp(p->events[i].name, name))
			return 1;
	}
	return 0;
}

static int ldms_string_check(struct pe_sampler *p, const char *kind,
			     const char *id, const char *field,
			     const char *value, size_t metric_len)
{
	size_t len;

	if (!value)
		value = "";
	len = strlen(value);
	if (len < metric_len)
		return 0;
	_ERROR(p, "%s '%s' field '%s' length %zu exceeds LDMS limit %zu\n",
	       kind, id ? id : "(unknown)", field, len,
	       metric_len ? metric_len - 1 : 0);
	return ENAMETOOLONG;
}

static int ldms_strings_validate(struct pe_sampler *p)
{
	size_t i;
	int rc;

	for (i = 0; i < p->instance_count; i++) {
		rc = ldms_string_check(p, "instance", p->instances[i].name,
				       "name", p->instances[i].name,
				       PE_LDMS_NAME_LEN);
		if (rc)
			return rc;
		rc = ldms_string_check(p, "instance", p->instances[i].name,
				       "labels", p->instances[i].labels,
				       PE_LDMS_LABEL_LEN);
		if (rc)
			return rc;
	}
	for (i = 0; i < p->event_count; i++) {
		rc = ldms_string_check(p, "event", p->events[i].name,
				       "name", p->events[i].name,
				       PE_LDMS_NAME_LEN);
		if (rc)
			return rc;
		rc = ldms_string_check(p, "event", p->events[i].name,
				       "unit", p->events[i].unit,
				       PE_LDMS_UNIT_LEN);
		if (rc)
			return rc;
	}
	return 0;
}

static int event_append_from_json(struct pe_sampler *p, json_entity_t e)
{
	static const char * const event_keys[] = { "name", "raw" };
	json_entity_t name_e;
	json_entity_t raw_e;
	struct pe_event *tmp;
	struct pe_event *event;
	const char *name;
	int rc;

	if (!json_is_DICT(e)) {
		_ERROR(p, "each events[] entry must be an object\n");
		return EINVAL;
	}
	rc = json_check_keys(p, e, "events[]", event_keys,
			     sizeof(event_keys) / sizeof(event_keys[0]));
	if (rc)
		return rc;
	name_e = json_value_find(e, "name");
	if (!json_is_STR(name_e)) {
		_ERROR(p, "events[] entry requires string field 'name'\n");
		return EINVAL;
	}
	name = json_value_cstr(name_e);
	if (!component_valid(name)) {
		_ERROR(p, "bad event name '%s'\n", name ? name : "(null)");
		return EINVAL;
	}
	if (event_name_duplicate(p, name)) {
		_ERROR(p, "duplicate event name '%s'\n", name);
		return EINVAL;
	}

	tmp = realloc(p->events, (p->event_count + 1) * sizeof(*p->events));
	if (!tmp)
		return ENOMEM;
	p->events = tmp;
	/* Counted before it is filled: pe_free_config() releases a partial entry. */
	event = &p->events[p->event_count++];
	memset(event, 0, sizeof(*event));
	event->name = strdup(name);
	if (!event->name)
		return ENOMEM;
	event_init_attr(p, event);

	raw_e = json_value_find(e, "raw");
	if (raw_e)
		rc = event_encode_raw(p, event, raw_e);
	else
		rc = event_resolve_sysfs(p, event);
	if (rc)
		return rc;
	return event_read_metadata(p, event);
}

static int events_build(struct pe_sampler *p, json_entity_t root)
{
	json_entity_t events;
	json_entity_t e;
	int rc;

	events = json_value_find(root, "events");
	if (!json_is_LIST(events)) {
		_ERROR(p, "top-level 'events' must be a non-empty list\n");
		return EINVAL;
	}
	for (e = json_item_first(events); e; e = json_item_next(e)) {
		rc = event_append_from_json(p, e);
		if (rc)
			return rc;
	}
	if (!p->event_count) {
		_ERROR(p, "top-level 'events' must be a non-empty list\n");
		return EINVAL;
	}
	return 0;
}

/* ---- [9] bindings ------------------------------------------------------ */

static int bindings_build(struct pe_sampler *p)
{
	size_t i, j, k = 0;

	p->binding_count = p->event_count * p->instance_count;
	p->bindings = calloc(p->binding_count, sizeof(*p->bindings));
	if (!p->bindings)
		return ENOMEM;
	for (i = 0; i < p->event_count; i++) {
		for (j = 0; j < p->instance_count; j++) {
			p->bindings[k].event = &p->events[i];
			p->bindings[k].instance = &p->instances[j];
			p->bindings[k].fd = -1;
			k++;
		}
	}
	return 0;
}

/*
 * Fail if the fd limit cannot hold every binding, plus a margin of 64 for
 * ldmsd's own sockets, logs and files.
 */
static int bindings_check_fd_limit(struct pe_sampler *p)
{
	struct rlimit rl;

	if (getrlimit(RLIMIT_NOFILE, &rl) || rl.rlim_cur == RLIM_INFINITY ||
	    rl.rlim_cur >= (rlim_t)p->binding_count + 64)
		return 0;
	_ERROR(p, "need %zu file descriptors (events x instances) but "
	       "RLIMIT_NOFILE soft limit is %llu; reduce events or cpus, or "
	       "raise the limit\n", p->binding_count,
	       (unsigned long long)rl.rlim_cur);
	return EMFILE;
}

static int bindings_open(struct pe_sampler *p)
{
	size_t i;
	struct pe_binding *b;
	struct perf_event_attr attr;
	int rc;

	rc = bindings_check_fd_limit(p);
	if (rc)
		return rc;
	for (i = 0; i < p->binding_count; i++) {
		b = &p->bindings[i];
		attr = b->event->attr;
		/* The PMU cpumask-selected binding CPU is the perf_event_open CPU. */
		b->fd = perf_event_open(&attr, -1, b->instance->binding_cpu,
					-1, PERF_FLAG_FD_CLOEXEC);
		if (b->fd >= 0) {
			b->event->open_count++;
			continue;
		}
		rc = errno;
		if (!b->event->open_errno)
			b->event->open_errno = rc;
		_ERROR(p, "perf_event_open failed: pmu=%s event=%s "
		       "instance=%s binding_cpu=%d errno=%d\n",
		       p->pmu.name, b->event->name,
		       b->instance->name, b->instance->binding_cpu, rc);
		/*
		 * Out of descriptors or memory: every later open would fail the
		 * same way, so stop. Any other errno (one CPU that cannot host
		 * the event, say) degrades only that slot.
		 */
		if (rc == EMFILE || rc == ENFILE || rc == ENOMEM) {
			pe_close_bindings(p);
			return rc;
		}
		/* Slot is degraded (fd < 0): sample() reports time_running=0. */
	}
	/*
	 * Partial failure degrades a slot; an event that opened nowhere is a
	 * configuration error.
	 */
	for (i = 0; i < p->event_count; i++) {
		if (p->events[i].open_count)
			continue;
		rc = p->events[i].open_errno ? p->events[i].open_errno : EINVAL;
		_ERROR(p, "event %s failed to open on every instance "
		       "(errno=%d)\n", p->events[i].name, rc);
		pe_close_bindings(p);
		return rc;
	}
	return 0;
}

static int bindings_start(struct pe_sampler *p)
{
	size_t i;
	int rc;

	for (i = 0; i < p->binding_count; i++) {
		if (p->bindings[i].fd < 0)
			continue;
		rc = ioctl(p->bindings[i].fd, PERF_EVENT_IOC_RESET, 0);
		if (rc) {
			rc = errno;
			_ERROR(p, "PERF_EVENT_IOC_RESET failed for event=%s "
			       "instance=%s errno=%d\n",
			       p->bindings[i].event->name,
			       p->bindings[i].instance->name, rc);
			return rc;
		}
		rc = ioctl(p->bindings[i].fd, PERF_EVENT_IOC_ENABLE, 0);
		if (rc) {
			rc = errno;
			_ERROR(p, "PERF_EVENT_IOC_ENABLE failed for event=%s "
			       "instance=%s errno=%d\n",
			       p->bindings[i].event->name,
			       p->bindings[i].instance->name, rc);
			return rc;
		}
	}
	return 0;
}

/* ---- [10] LDMS set ----------------------------------------------------- */

/* On success the schema owns *recdef; on failure it is deleted here. */
static int schema_add_record(ldms_schema_t schema, const char *name,
			     struct ldms_metric_template_s *tmpl, int *ids,
			     ldms_record_t *recdef, int *mid)
{
	int rc;

	*recdef = ldms_record_from_template(name, tmpl, ids);
	if (!*recdef)
		return errno;
	rc = ldms_schema_record_add(schema, *recdef);
	if (rc < 0) {
		ldms_record_delete(*recdef);
		*recdef = NULL;
		return -rc;
	}
	*mid = rc;
	return 0;
}

/* A list with room for count records of the given (already added) type. */
static int schema_add_list(ldms_schema_t schema, const char *name,
			   size_t count, ldms_record_t recdef, int *mid)
{
	int rc;

	rc = ldms_schema_metric_list_add(schema, name, NULL,
				count * ldms_record_heap_size_get(recdef));
	if (rc < 0)
		return -rc;
	*mid = rc;
	return 0;
}

static int make_set(struct pe_sampler *p)
{
	struct ldms_metric_template_s inst_tmp[] = {
		{ .name = "name", .type = LDMS_V_CHAR_ARRAY, .len = PE_LDMS_NAME_LEN },
		{ .name = "binding_cpu", .type = LDMS_V_S32, .len = 1 },
		{ .name = "labels", .type = LDMS_V_CHAR_ARRAY, .len = PE_LDMS_LABEL_LEN },
		{ 0 }
	};
	struct ldms_metric_template_s event_tmp[] = {
		{ .name = "name", .type = LDMS_V_CHAR_ARRAY, .len = PE_LDMS_NAME_LEN },
		{ .name = "unit", .type = LDMS_V_CHAR_ARRAY, .len = PE_LDMS_UNIT_LEN },
		{ .name = "scale", .type = LDMS_V_D64, .len = 1 },
		{ .name = "counts", .type = LDMS_V_U64_ARRAY, .len = p->instance_count },
		{ .name = "time_enabled", .type = LDMS_V_U64_ARRAY, .len = p->instance_count },
		{ .name = "time_running", .type = LDMS_V_U64_ARRAY, .len = p->instance_count },
		{ 0 }
	};
	ldms_schema_t schema;
	ldms_record_t inst_recdef;
	ldms_record_t event_recdef;
	ldms_mval_t rec;
	ldms_mval_t list;
	size_t i, j;
	int rc;
	int in_txn = 0;

	rc = ldms_strings_validate(p);
	if (rc)
		return rc;

	schema = base_schema_new(p->base);
	if (!schema)
		return errno;

	rc = schema_add_record(schema, "linux_perf_instance", inst_tmp,
			       p->inst_metric_ids, &inst_recdef,
			       &p->inst_recdef_mid);
	if (rc)
		return rc;
	rc = schema_add_record(schema, "linux_perf_event", event_tmp,
			       p->event_metric_ids, &event_recdef,
			       &p->event_recdef_mid);
	if (rc)
		return rc;
	rc = schema_add_list(schema, "instances", p->instance_count,
			     inst_recdef, &p->instances_mid);
	if (rc)
		return rc;
	rc = schema_add_list(schema, "events", p->event_count, event_recdef,
			     &p->events_mid);
	if (rc)
		return rc;

	p->set = base_set_new(p->base);
	if (!p->set) {
		rc = errno;
		goto err;
	}

	ldms_transaction_begin(p->set);
	in_txn = 1;

	list = ldms_metric_get(p->set, p->instances_mid);
	for (i = 0; i < p->instance_count; i++) {
		rec = ldms_record_alloc(p->set, p->inst_recdef_mid);
		if (!rec) {
			rc = errno;
			goto err;
		}
		rc = ldms_list_append_record(p->set, list, rec);
		if (rc)
			goto err;
		ldms_record_array_set_str(rec, p->inst_metric_ids[PE_INST_NAME],
					  p->instances[i].name);
		ldms_record_set_s32(rec, p->inst_metric_ids[PE_INST_BINDING_CPU],
				    p->instances[i].binding_cpu);
		ldms_record_array_set_str(rec, p->inst_metric_ids[PE_INST_LABELS],
					  p->instances[i].labels);
	}

	list = ldms_metric_get(p->set, p->events_mid);
	for (i = 0; i < p->event_count; i++) {
		rec = ldms_record_alloc(p->set, p->event_recdef_mid);
		if (!rec) {
			rc = errno;
			goto err;
		}
		rc = ldms_list_append_record(p->set, list, rec);
		if (rc)
			goto err;
		p->events[i].rec_mval = rec;
		ldms_record_array_set_str(rec, p->event_metric_ids[PE_EVENT_NAME],
					  p->events[i].name);
		ldms_record_array_set_str(rec, p->event_metric_ids[PE_EVENT_UNIT],
					  p->events[i].unit);
		ldms_record_set_double(rec, p->event_metric_ids[PE_EVENT_SCALE],
				       p->events[i].scale);
		/* Event arrays use the same index order as the instances list. */
		for (j = 0; j < p->instance_count; j++) {
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_COUNTS], j, 0);
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_ENABLED], j, 0);
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_RUNNING], j, 0);
		}
	}

	ldms_transaction_end(p->set);
	return 0;
err:
	if (in_txn)
		ldms_transaction_end(p->set);
	/* The caller's pe_free_config() deletes the set. */
	return rc;
}

/* ---- [11] plugin entry points ------------------------------------------ */

static int config_parse_and_plan(struct pe_sampler *p)
{
	static const char * const root_keys[] = { "source", "events" };
	static const char * const source_keys[] = { "pmu", "cpus" };
	json_entity_t root;
	json_entity_t source;
	json_entity_t pmu;
	const char *pmu_name;
	int rc;

	root = json_doc_root(p->config);
	if (!json_is_DICT(root)) {
		_ERROR(p, "JSON root must be an object\n");
		return EINVAL;
	}
	rc = json_check_keys(p, root, "root", root_keys,
			     sizeof(root_keys) / sizeof(root_keys[0]));
	if (rc)
		return rc;
	source = json_value_find(root, "source");
	if (!json_is_DICT(source)) {
		_ERROR(p, "top-level 'source' must be an object\n");
		return EINVAL;
	}
	rc = json_check_keys(p, source, "source", source_keys,
			     sizeof(source_keys) / sizeof(source_keys[0]));
	if (rc)
		return rc;
	pmu = json_value_find(source, "pmu");
	if (!json_is_STR(pmu)) {
		_ERROR(p, "source.pmu must be a string\n");
		return EINVAL;
	}
	pmu_name = json_value_cstr(pmu);
	if (!component_valid(pmu_name)) {
		_ERROR(p, "bad source.pmu '%s'\n", pmu_name ? pmu_name : "(null)");
		return EINVAL;
	}
	rc = online_cpu_load(p);
	if (rc)
		return rc;
	rc = pmu_load(p, pmu_name);
	if (rc)
		return rc;
	rc = instances_build(p, source);
	if (rc)
		return rc;
	rc = events_build(p, root);
	if (rc)
		return rc;
	return bindings_build(p);
}

static const char *usage(ldmsd_plug_handle_t handle)
{
	(void)handle;
	return "config name=<plugin_instance> " BASE_CONFIG_USAGE
	       " conf=<json_file>\n"
	       "    conf       JSON configuration file with source.pmu and events.\n"
	       "    schema     Defaults to linux_perf_<source.pmu>.\n";
}

/*
 * Sets from different PMUs differ in instance count and event list, so they
 * must not share a schema name by default. Use linux_perf_<pmu> unless the
 * user supplied schema=. A config error is reported later by the full parse.
 */
static void default_schema_name(struct pe_sampler *p, char *buf, size_t bufsz)
{
	json_entity_t root = json_doc_root(p->config);
	json_entity_t source, pmu;
	const char *name;

	snprintf(buf, bufsz, "%s", SAMP);
	if (!json_is_DICT(root))
		return;
	source = json_value_find(root, "source");
	if (!json_is_DICT(source))
		return;
	pmu = json_value_find(source, "pmu");
	if (!json_is_STR(pmu))
		return;
	name = json_value_cstr(pmu);
	if (component_valid(name))
		snprintf(buf, bufsz, "%s_%s", SAMP, name);
}

static int config(ldmsd_plug_handle_t handle, struct attr_value_list *kwl,
		  struct attr_value_list *avl)
{
	struct pe_sampler *p = ldmsd_plug_ctxt_get(handle);
	const char *conf;
	char schema[NAME_MAX + 1];
	int rc;

	(void)kwl;
	if (!p)
		return ENOENT;
	if (p->base) {
		_ERROR(p, "sampler is already configured\n");
		return EBUSY;
	}
	conf = av_value(avl, "conf");
	if (!conf || !conf[0]) {
		_ERROR(p, "'conf' parameter is required\n");
		return EINVAL;
	}

	rc = read_config_json(p, conf);
	if (rc)
		return rc;
	default_schema_name(p, schema, sizeof(schema));
	p->base = base_config(avl, ldmsd_plug_cfg_name_get(handle), schema,
			      p->log);
	if (!p->base) {
		rc = errno ? errno : ENOMEM;
		goto err;
	}
	p->base->mylog = p->log;

	rc = config_parse_and_plan(p);
	if (rc)
		goto err;
	/* Planning copied every string it needs; the document is not used again. */
	json_doc_free(p->config);
	p->config = NULL;
	rc = bindings_open(p);
	if (rc)
		goto err;
	rc = make_set(p);
	if (rc)
		goto err;
	rc = bindings_start(p);
	if (rc)
		goto err;
	return 0;
err:
	pe_free_config(p);
	return rc;
}

static int sample(ldmsd_plug_handle_t handle)
{
	struct pe_sampler *p = ldmsd_plug_ctxt_get(handle);
	struct pe_binding *b;
	ssize_t n;
	size_t i;
	int inst_id;
	ldms_mval_t rec;

	if (!p || !p->set)
		return ENOENT;

	/*
	 * Read every counter before the LDMS transaction opens. The reads take
	 * milliseconds (one syscall per event and instance), and a set whose
	 * transaction is open is inconsistent: a remote update that lands in
	 * that window sees empty lists. Only copy values inside the transaction.
	 *
	 * Batching is an alternative: PERF_FORMAT_GROUP returns a whole group in
	 * one read() per (group, CPU), with counts from the same scheduling
	 * window. It costs leader/sibling bookkeeping, and a group is scheduled
	 * all-or-nothing (more events than hardware counters never run, and one
	 * failing event fails the group), which would turn the per-slot
	 * degradation here into per-group. The one-read-per-counter cost is
	 * about 0.55% of a CPU at a 1 s interval, so it is not worth that yet.
	 */
	for (i = 0; i < p->binding_count; i++) {
		b = &p->bindings[i];
		n = b->fd < 0 ? 0 : read(b->fd, &b->rv, sizeof(b->rv));
		b->read_ok = (n == sizeof(b->rv));
		if (!b->read_ok) {
			/* Log only when the binding transitions to failed. */
			if (b->fd >= 0 && !b->failed) {
				if (n < 0)
					_ERROR(p, "read failed: event=%s instance=%s errno=%d\n",
					       b->event->name, b->instance->name, errno);
				else
					_ERROR(p, "short read: event=%s instance=%s bytes=%zd\n",
					       b->event->name, b->instance->name, n);
				b->failed = 1;
			}
		} else if (b->failed) {
			_WARN(p, "read recovered: event=%s instance=%s\n",
			      b->event->name, b->instance->name);
			b->failed = 0;
		}
	}

	/*
	 * The set timestamp is taken here, after the reads. time_enabled and
	 * time_running are cumulative ns since bindings_start() enabled the
	 * counters; for a rate, divide the change in counts by the change in
	 * time_enabled between two samples.
	 */
	base_sample_begin(p->base);
	for (i = 0; i < p->binding_count; i++) {
		b = &p->bindings[i];
		rec = b->event->rec_mval;
		inst_id = b->instance->instance_id;
		/* counts/time arrays are indexed by instances[inst_id]. */
		if (b->read_ok) {
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_COUNTS], inst_id,
				b->rv.value);
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_ENABLED],
				inst_id, b->rv.time_enabled);
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_RUNNING],
				inst_id, b->rv.time_running);
		} else {
			/*
			 * Failed read: keep the last count so deltas stay sane;
			 * times of zero mark the slot invalid.
			 */
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_ENABLED],
				inst_id, 0);
			ldms_record_array_set_u64(rec,
				p->event_metric_ids[PE_EVENT_TIME_RUNNING],
				inst_id, 0);
		}
	}
	base_sample_end(p->base);
	return 0;
}

static int constructor(ldmsd_plug_handle_t handle)
{
	struct pe_sampler *p;

	p = calloc(1, sizeof(*p));
	if (!p)
		return ENOMEM;
	p->plug = handle;
	p->log = ldmsd_plug_log_get(handle);
	p->inst_recdef_mid = -1;
	p->event_recdef_mid = -1;
	p->instances_mid = -1;
	p->events_mid = -1;
	ldmsd_plug_ctxt_set(handle, p);
	return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	struct pe_sampler *p = ldmsd_plug_ctxt_get(handle);

	if (!p)
		return;
	pe_free_config(p);
	free(p);
	ldmsd_plug_ctxt_set(handle, NULL);
}

struct ldmsd_sampler ldmsd_plugin_interface = {
	.base.type = LDMSD_PLUGIN_SAMPLER,
	.base.flags = LDMSD_PLUGIN_MULTI_INSTANCE,
	.base.config = config,
	.base.usage = usage,
	.base.constructor = constructor,
	.base.destructor = destructor,
	.sample = sample,
};
