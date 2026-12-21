/* -*- c-basic-offset: 8 -*-
 * Copyright (c) 2026 National Technology & Engineering Solutions
 * of Sandia, LLC (NTESS). Under the terms of Contract DE-NA0003525 with
 * NTESS, the U.S. Government retains certain rights in this software.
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
 *      Neither the name of Sandia nor the names of any contributors may
 *      be used to endorse or promote products derived from this software
 *      without specific prior written permission.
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
/*
 * Unit tests for the opa_pma sampler, run against the pretend PMA in
 * mocks.c.  Most tests use ports 1, 3 and 25, with a port map naming port
 * 25 "13A" and port 26 "13B".
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ldms.h"
#include "ldmsd.h"
#include "sampler_base.h"
#include "mocks.h"

#define CHECK(cond, ...)						\
	do {								\
		if (!(cond)) {						\
			fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);			\
			fprintf(stderr, "\n");				\
			exit(1);					\
		}							\
	} while (0)

/* Minimal stand-in for the daemon's plugin handle. */
struct ldmsd_plug_api_s {
	void *context;
	ovis_log_t log;
	const char *cfg_name;
};

void ldmsd_plug_ctxt_set(ldmsd_plug_handle_t h, void *c) { h->context = c; }
void *ldmsd_plug_ctxt_get(ldmsd_plug_handle_t h) { return h->context; }
ovis_log_t ldmsd_plug_log_get(ldmsd_plug_handle_t h) { return h->log; }
const char *ldmsd_plug_cfg_name_get(ldmsd_plug_handle_t h) { return h->cfg_name; }

/* ldmsd's set registry, normally in the daemon: just count. */
static int registered;
int ldmsd_set_register(ldms_set_t set, const char *cfg_name)
{
	registered++;
	return 0;
}
void ldmsd_set_deregister(const char *inst_name, const char *cfg_name)
{
	registered--;
}

extern struct ldmsd_sampler ldmsd_plugin_interface;

static char *portmap_file;

static char *write_file(const char *content)
{
	char tmpl[] = "/tmp/opa_pma_test_XXXXXX";
	int fd = mkstemp(tmpl);
	FILE *f;

	CHECK(fd >= 0, "mkstemp failed");
	f = fdopen(fd, "w");
	CHECK(f && fputs(content, f) >= 0 && fclose(f) == 0, "write failed");
	return strdup(tmpl);
}

/* Run constructor + config with "name=value" attributes, NULL-terminated. */
static int run_config(struct ldmsd_plug_api_s *h, const char *instance, ...)
{
	struct attr_value_list *kwl = av_new(16);
	struct attr_value_list *avl = av_new(16);
	va_list ap;
	const char *a;
	int rc;

	CHECK(kwl && avl, "av_new failed");
	CHECK(!av_add(avl, "producer", "test_producer"), "av_add");
	CHECK(!av_add(avl, "instance", instance), "av_add");
	va_start(ap, instance);
	while ((a = va_arg(ap, const char *)) != NULL) {
		const char *eq = strchr(a, '=');
		char name[64];
		CHECK(eq && (size_t)(eq - a) < sizeof(name), "bad attr %s", a);
		snprintf(name, sizeof(name), "%.*s", (int)(eq - a), a);
		CHECK(!av_add(avl, name, eq + 1), "av_add %s", a);
	}
	va_end(ap);

	memset(h, 0, sizeof(*h));
	h->cfg_name = instance;
	CHECK(ldmsd_plugin_interface.base.constructor(h) == 0, "constructor");
	rc = ldmsd_plugin_interface.base.config(h, kwl, avl);
	av_free(kwl);
	av_free(avl);
	return rc;
}

static void sample(struct ldmsd_plug_api_s *h)
{
	CHECK(ldmsd_plugin_interface.sample(h) == 0, "sample");
}

static void destroy(struct ldmsd_plug_api_s *h)
{
	ldmsd_plugin_interface.base.destructor(h);
}

static ldms_set_t get_set(const char *inst)
{
	ldms_set_t set = ldms_set_by_name(inst);
	CHECK(set, "set '%s' not found", inst);
	ldms_set_put(set);
	return set;
}

/* Set up by config but not yet sampled: not consistent, timestamp 0. */
static int unstamped(const char *inst)
{
	ldms_set_t set = get_set(inst);
	struct ldms_timestamp ts = ldms_transaction_timestamp_get(set);

	return !ldms_set_is_consistent(set) && ts.sec == 0 && ts.usec == 0;
}

/* Sampled: consistent, with a timestamp. */
static int stamped(const char *inst)
{
	ldms_set_t set = get_set(inst);
	struct ldms_timestamp ts = ldms_transaction_timestamp_get(set);

	return ldms_set_is_consistent(set) && ts.sec != 0;
}

static int set_exists(const char *inst)
{
	ldms_set_t set = ldms_set_by_name(inst);
	if (set)
		ldms_set_put(set);
	return set != NULL;
}

static int has_metric(const char *inst, const char *metric)
{
	return ldms_metric_by_name(get_set(inst), metric) >= 0;
}

static uint64_t get_u64(const char *inst, const char *metric)
{
	ldms_set_t set = get_set(inst);
	int mid = ldms_metric_by_name(set, metric);

	CHECK(mid >= 0, "set '%s' has no metric '%s'", inst, metric);
	return ldms_metric_get_u64(set, mid);
}

static const char *get_str(const char *inst, const char *metric)
{
	ldms_set_t set = get_set(inst);
	int mid = ldms_metric_by_name(set, metric);

	CHECK(mid >= 0, "set '%s' has no metric '%s'", inst, metric);
	return ldms_metric_array_get_str(set, mid);
}

/* Record \a idx of the "ports" array of set \a inst. */
static ldms_mval_t get_rec(const char *inst, int idx)
{
	ldms_set_t set = get_set(inst);
	int mid = ldms_metric_by_name(set, "ports");
	ldms_mval_t arr;

	CHECK(mid >= 0, "set '%s' has no record array 'ports'", inst);
	arr = ldms_metric_get(set, mid);
	CHECK(idx < ldms_record_array_len(arr), "record %d of %d", idx,
	      ldms_record_array_len(arr));
	return ldms_record_array_get_inst(arr, idx);
}

static uint64_t rec_u64(ldms_mval_t rec, const char *name)
{
	int i = ldms_record_metric_find(rec, name);
	CHECK(i >= 0, "record has no '%s'", name);
	return ldms_record_get_u64(rec, i);
}

static const char *rec_str(ldms_mval_t rec, const char *name)
{
	int i = ldms_record_metric_find(rec, name);
	CHECK(i >= 0, "record has no '%s'", name);
	return ldms_record_array_get_str(rec, i);
}

/* After a destructor: no sets left in libldms, none left registered. */
static void check_clean(const char *test)
{
	CHECK(ldms_set_count() == 0, "%s: %d sets left", test,
	      ldms_set_count());
	CHECK(registered == 0, "%s: %d sets still registered", test,
	      registered);
}

/* A: one set per port; selected metrics; port map names; values. */
static void test_a_per_port(void)
{
	struct ldmsd_plug_api_s h;
	char pm[256];

	mock_reset();
	snprintf(pm, sizeof(pm), "portmap=%s", portmap_file);
	/* Metric names in any case. */
	CHECK(run_config(&h, "sw1", "ports=1,3,25",
			 "metrics=PortXmitData,linkdowned,LinkQualityIndicator",
			 pm, NULL) == 0, "config");
	CHECK(set_exists("sw1/1") && set_exists("sw1/3") &&
	      set_exists("sw1/13A"), "per-port sets missing");
	CHECK(!set_exists("sw1/25") && !set_exists("sw1"), "unexpected set");
	CHECK(has_metric("sw1/1", "PortXmitData") &&
	      has_metric("sw1/1", "LinkDowned") &&
	      has_metric("sw1/1", "LinkQualityIndicator"), "selected metrics");
	CHECK(!has_metric("sw1/1", "PortRcvData"), "unselected metric present");
	CHECK(has_metric("sw1/1", "component_id"), "base metrics missing");
	CHECK(!strcmp(get_str("sw1/13A", "port_name"), "13A"), "port_name");
	CHECK(!strcmp(get_str("sw1/3", "port_name"), "3"), "port_name 3");
	CHECK(get_u64("sw1/13A", "port_number") == 25, "port_number");
	CHECK(unstamped("sw1/1") && unstamped("sw1/13A"),
	      "per-port set stamped before its first sample");

	sample(&h);
	CHECK(stamped("sw1/1") && stamped("sw1/13A"), "not stamped by sample");
	CHECK(get_u64("sw1/13A", "PortXmitData") ==
	      mock_value(25, OPMA_PortXmitData, 1), "PortXmitData of 25");
	CHECK(get_u64("sw1/13A", "LinkDowned") ==
	      mock_value(25, OPMA_LinkDowned, 1), "LinkDowned of 25");
	CHECK(get_u64("sw1/1", "LinkQualityIndicator") ==
	      mock_value(1, OPMA_LinkQualityIndicator, 1), "LQI of 1");
	CHECK(get_u64("sw1/3", "pma_read_ok") == 1, "ok");
	CHECK(get_u64("sw1/3", "pma_read_failures") == 0, "failures");
	CHECK(get_u64("sw1/3", "lid") == 2, "lid");
	CHECK(get_u64("sw1/3", "pma_read_usec") < 1000000, "pma_read_usec");
	CHECK(mock_queries() == 3, "one query per port, got %d", mock_queries());
	CHECK(mock_last_vl_mask() == 0, "VLs asked for without vls=");
	CHECK(!has_metric("sw1/1", "PortVLXmitData_VL0"), "per-VL metric");

	sample(&h);
	CHECK(get_u64("sw1/13A", "PortXmitData") ==
	      mock_value(25, OPMA_PortXmitData, 2), "second sample");
	CHECK(mock_opens() == 1, "the PMA was reopened (%d opens)", mock_opens());
	destroy(&h);
	CHECK(mock_closes() == 1, "destructor didn't close the PMA");
	check_clean("A");
}

/* B: all_ports_set=1: one set, one record per port, in ports= order. */
static void test_b_all_ports_set(void)
{
	struct ldmsd_plug_api_s h;
	char pm[256];
	ldms_mval_t rec;

	mock_reset();
	snprintf(pm, sizeof(pm), "portmap=%s", portmap_file);
	CHECK(run_config(&h, "sw1", "ports=25,1-2", "all_ports_set=1",
			 "metrics=PortRcvPkts,PortXmitWait", pm, NULL) == 0,
	      "config");
	CHECK(set_exists("sw1") && !set_exists("sw1/13A"), "set names");
	CHECK(get_u64("sw1", "port_count") == 3, "port_count");
	rec = get_rec("sw1", 0);
	CHECK(!strcmp(rec_str(rec, "port_name"), "13A"), "record 0 name");
	CHECK(rec_u64(rec, "port_number") == 25, "record 0 number");
	CHECK(!strcmp(rec_str(get_rec("sw1", 2), "port_name"), "2"), "rec 2");
	CHECK(ldms_record_metric_find(rec, "PortRcvData") < 0, "unselected");
	CHECK(unstamped("sw1"), "all-ports set stamped before its first sample");

	sample(&h);
	rec = get_rec("sw1", 0);
	CHECK(rec_u64(rec, "PortRcvPkts") ==
	      mock_value(25, OPMA_PortRcvPkts, 1), "PortRcvPkts of 25");
	CHECK(rec_u64(get_rec("sw1", 1), "PortXmitWait") ==
	      mock_value(1, OPMA_PortXmitWait, 1), "PortXmitWait of 1");
	CHECK(rec_u64(rec, "pma_read_ok") == 1, "record ok");
	CHECK(get_u64("sw1", "pma_read_ok") == 1, "set ok");
	CHECK(get_u64("sw1", "pma_read_failures") == 0, "set failures");
	CHECK(get_u64("sw1", "lid") == 2, "lid");
	CHECK(get_u64("sw1", "pma_read_usec") < 1000000, "pma_read_usec");
	CHECK(ldms_metric_by_name(get_set("sw1"), "pma_read_usec") <
	      ldms_metric_by_name(get_set("sw1"), "ports"),
	      "pma_read_usec after the record array");
	destroy(&h);
	check_clean("B");
}

/* C: no ports=: the port map's ports, in the file's order. */
static void test_c_ports_from_portmap(void)
{
	struct ldmsd_plug_api_s h;
	char pm[256];

	mock_reset();
	snprintf(pm, sizeof(pm), "portmap=%s", portmap_file);
	CHECK(run_config(&h, "sw1", "all_ports_set=1", pm, NULL) == 0, "config");
	CHECK(get_u64("sw1", "port_count") == 2, "port_count");
	CHECK(!strcmp(rec_str(get_rec("sw1", 0), "port_name"), "13A"), "rec 0");
	CHECK(!strcmp(rec_str(get_rec("sw1", 1), "port_name"), "13B"), "rec 1");
	/* No metrics=: all of them. */
	CHECK(ldms_record_metric_find(get_rec("sw1", 0),
				      "ExcessiveBufferOverruns") >= 0, "all");
	sample(&h);
	CHECK(rec_u64(get_rec("sw1", 1), "LinkErrorRecovery") ==
	      mock_value(26, OPMA_LinkErrorRecovery, 1), "LinkErrorRecovery");
	destroy(&h);
	check_clean("C");
}

/* D: a refused port fails alone and keeps its last values. */
static void test_d_refused_port(void)
{
	struct ldmsd_plug_api_s h;

	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1,3,5", "metrics=PortXmitData",
			 NULL) == 0, "config");
	sample(&h);
	mock_set_port_rc(3, -EINVAL);
	sample(&h);
	sample(&h);
	CHECK(get_u64("sw1/3", "pma_read_ok") == 0, "ok of refused port");
	CHECK(get_u64("sw1/3", "pma_read_failures") == 2, "failures");
	CHECK(get_u64("sw1/3", "PortXmitData") ==
	      mock_value(3, OPMA_PortXmitData, 1), "last value kept");
	CHECK(get_u64("sw1/5", "pma_read_ok") == 1, "other port ok");
	CHECK(get_u64("sw1/5", "PortXmitData") ==
	      mock_value(5, OPMA_PortXmitData, 3), "other port sampled");
	CHECK(mock_closes() == 0, "a refused port closed the PMA");
	destroy(&h);
	check_clean("D");

	/* The same in one set. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1,3,5", "all_ports_set=1",
			 "metrics=PortXmitData", NULL) == 0, "config");
	mock_set_port_rc(3, -EPROTO);
	sample(&h);
	CHECK(rec_u64(get_rec("sw1", 1), "pma_read_ok") == 0, "rec 1 ok");
	CHECK(rec_u64(get_rec("sw1", 2), "pma_read_ok") == 1, "rec 2 ok");
	CHECK(get_u64("sw1", "pma_read_ok") == 0, "set ok");
	CHECK(get_u64("sw1", "pma_read_failures") == 1, "set failures");
	destroy(&h);
	check_clean("D2");
}

/* E: timeouts: one is tolerated; two in a row end the sample and reopen. */
static void test_e_timeouts(void)
{
	struct ldmsd_plug_api_s h;

	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-6", "metrics=PortXmitData",
			 NULL) == 0, "config");
	mock_set_port_rc(2, -ETIMEDOUT);
	sample(&h);
	CHECK(mock_queries() == 6 && mock_closes() == 0, "one timeout");
	CHECK(get_u64("sw1/3", "pma_read_ok") == 1, "port after a timeout");

	mock_set_port_rc(3, -ETIMEDOUT);
	sample(&h);		/* 1 ok, 2 and 3 time out, 4-6 skipped */
	CHECK(mock_queries() == 6 + 3, "queries after a stall: %d",
	      mock_queries());
	CHECK(mock_closes() == 1, "stalled PMA not closed");
	CHECK(get_u64("sw1/6", "pma_read_ok") == 0, "skipped port ok");
	CHECK(get_u64("sw1/6", "pma_read_failures") == 1, "skipped failures");
	CHECK(get_u64("sw1/1", "pma_read_ok") == 1, "port before the stall");

	mock_set_port_rc(2, 0);
	mock_set_port_rc(3, 0);
	sample(&h);
	CHECK(mock_opens() == 2, "not reopened (%d opens)", mock_opens());
	CHECK(get_u64("sw1/6", "pma_read_ok") == 1, "recovered");
	CHECK(get_u64("sw1/6", "PortXmitData") ==
	      mock_value(6, OPMA_PortXmitData, 2), "recovered value");

	/* A device error closes at once. */
	mock_set_port_rc(1, -EIO);
	sample(&h);
	CHECK(mock_closes() == 2, "device error didn't close");
	CHECK(get_u64("sw1/2", "pma_read_ok") == 0, "ports after device error");
	destroy(&h);
	check_clean("E");
}

/* F: no PMA at config time: config succeeds, sample retries until up. */
static void test_f_late_pma(void)
{
	struct ldmsd_plug_api_s h;

	mock_reset();
	mock_set_open_error(ETIMEDOUT);
	CHECK(run_config(&h, "sw1", "ports=1,2", "metrics=PortRcvData",
			 NULL) == 0, "config without a PMA");
	CHECK(set_exists("sw1/1"), "sets not created without a PMA");
	sample(&h);
	sample(&h);
	CHECK(mock_queries() == 0, "queried without a PMA");
	CHECK(get_u64("sw1/1", "pma_read_ok") == 0, "ok without a PMA");
	CHECK(get_u64("sw1/1", "pma_read_failures") == 2, "failures");
	CHECK(mock_opens() == 3, "opens: %d", mock_opens());

	mock_set_open_error(0);
	mock_set_lid(7);
	sample(&h);
	CHECK(get_u64("sw1/2", "pma_read_ok") == 1, "after the PMA came up");
	CHECK(get_u64("sw1/2", "PortRcvData") ==
	      mock_value(2, OPMA_PortRcvData, 1), "value");
	CHECK(get_u64("sw1/2", "lid") == 7, "lid");
	destroy(&h);
	check_clean("F");
}

/* G: configuration mistakes are refused, and leave nothing behind. */
static void test_g_bad_config(void)
{
	static const char *bad[][3] = {
		{ "ports=0", NULL },
		{ "ports=255", NULL },
		{ "ports=5-3", NULL },
		{ "ports=1,x", NULL },
		{ "ports=1-3,2", NULL },	/* port 2 twice */
		{ "ports=", NULL },
		{ "metrics=PortXmitData", NULL },	/* no ports at all */
		{ "ports=1", "metrics=Bogus" },
		{ "ports=1", "metrics=," },
		{ "ports=1", "all_ports_set=2" },
		{ "ports=1", "timeout_ms=0" },
		{ "ports=1", "portmap=/nonexistent/opa_pma_portmap" },
		{ "ports=1", "vls=32" },
		{ "ports=1", "vls=-1" },
		{ "ports=1", "vls=3-1" },
		{ "ports=1", "vls=0-16" },	/* 17 VLs */
		{ "ports=1", "vls=1,0-2" },	/* VL 1 twice */
		{ "ports=1", "vls=," },
		{ "ports=1", "vls=x" },
		{ "ports=1", "vl_metrics=PortVLXmitData" },	/* no vls= */
	};
	struct ldmsd_plug_api_s h;
	size_t i;

	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		mock_reset();
		CHECK(run_config(&h, "sw1", bad[i][0], bad[i][1], NULL) != 0,
		      "config accepted %s %s", bad[i][0],
		      bad[i][1] ? bad[i][1] : "");
		CHECK(!set_exists("sw1/1") && !set_exists("sw1"),
		      "sets left after refused %s", bad[i][0]);
		destroy(&h);
		check_clean(bad[i][0]);
	}
}

/* H: bad port map lines are skipped; the good ones are used. */
static void test_h_portmap_lines(void)
{
	struct ldmsd_plug_api_s h;
	char pm[256], *f;

	f = write_file("# comment\n"
		       "\n"
		       "  7 , P7  \n"
		       "8\n"			/* no name */
		       "9,has space\n"
		       "10,a/b\n"
		       "0,zero\n"
		       "7,again\n"		/* port 7 twice */
		       "11,P7\n"		/* name P7 twice */
		       "12,P12,extra\n"
		       "13,P13\n");
	mock_reset();
	snprintf(pm, sizeof(pm), "portmap=%s", f);
	CHECK(run_config(&h, "sw1", pm, "all_ports_set=1", NULL) == 0, "config");
	CHECK(get_u64("sw1", "port_count") == 2, "port_count %" PRIu64,
	      get_u64("sw1", "port_count"));
	CHECK(!strcmp(rec_str(get_rec("sw1", 0), "port_name"), "P7"), "P7");
	CHECK(!strcmp(rec_str(get_rec("sw1", 1), "port_name"), "P13"), "P13");
	destroy(&h);
	check_clean("H");
	unlink(f);
	free(f);
}

/* I: two instances, e.g. one per layout, side by side. */
static void test_i_two_instances(void)
{
	struct ldmsd_plug_api_s h1, h2;

	mock_reset();
	CHECK(run_config(&h1, "swA", "ports=1,2", "metrics=LinkDowned",
			 NULL) == 0, "config A");
	CHECK(run_config(&h2, "swB", "ports=1,2", "all_ports_set=1",
			 "metrics=PortXmitData", NULL) == 0, "config B");
	sample(&h1);
	sample(&h2);
	CHECK(set_exists("swA/1") && set_exists("swA/2") && set_exists("swB"),
	      "sets");
	CHECK(get_u64("swA/2", "LinkDowned") ==
	      mock_value(2, OPMA_LinkDowned, 1), "A value");
	CHECK(rec_u64(get_rec("swB", 1), "PortXmitData") ==
	      mock_value(2, OPMA_PortXmitData, 2), "B value");

	/* The same instance twice is refused. */
	{
		struct ldmsd_plug_api_s h3;
		CHECK(run_config(&h3, "swA", "ports=1", NULL) == EEXIST,
		      "duplicate instance accepted");
		destroy(&h3);
	}
	CHECK(set_exists("swA/1"), "refused instance removed the first's set");
	destroy(&h1);
	destroy(&h2);
	check_clean("I");
}

#define OPMA_NAME(n) #n,
static const char *const counter_names[OPMA_NCOUNTERS] = {
	OPMA_COUNTERS(OPMA_NAME)
};
#undef OPMA_NAME

/* Check every counter of the ports in record order against sample \a n. */
static void check_switch_values(const char *inst, const int *nums, int count,
				int n)
{
	int i, k;

	for (i = 0; i < count; i++) {
		ldms_mval_t rec = get_rec(inst, i);

		CHECK(rec_u64(rec, "port_number") == (uint64_t)nums[i],
		      "record %d is port %" PRIu64 ", not %d", i,
		      rec_u64(rec, "port_number"), nums[i]);
		CHECK(rec_u64(rec, "pma_read_ok") == 1, "port %d not read",
		      nums[i]);
		for (k = 0; k < OPMA_NCOUNTERS; k++)
			CHECK(rec_u64(rec, counter_names[k]) ==
			      mock_value(nums[i], k, n),
			      "port %d %s: %" PRIu64, nums[i], counter_names[k],
			      rec_u64(rec, counter_names[k]));
	}
}

/* J: bundle=: many ports per query, the same values, ports= order kept. */
static void test_j_bundle(void)
{
	struct ldmsd_plug_api_s h;
	int nums[40], i;

	/* Ports 25, 1..24, 26..40: record order differs from query order. */
	nums[0] = 25;
	for (i = 1; i <= 24; i++)
		nums[i] = i;
	for (i = 25; i < 40; i++)
		nums[i] = i + 1;

	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=25,1-24,26-40", "all_ports_set=1",
			 "bundle=13", NULL) == 0, "config");
	sample(&h);
	CHECK(mock_queries() == 0, "PortStatus used (%d)", mock_queries());
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 4 &&
	      mock_bundle_queries(OPMA_GROUP_ERROR) == 4,
	      "bundled queries: %d data, %d error",
	      mock_bundle_queries(OPMA_GROUP_DATA),
	      mock_bundle_queries(OPMA_GROUP_ERROR));
	CHECK(mock_bundle_max_ports(OPMA_GROUP_DATA) == 13, "13 per query");
	check_switch_values("sw1", nums, 40, 1);
	CHECK(get_u64("sw1", "pma_read_ok") == 1, "set ok");
	sample(&h);
	check_switch_values("sw1", nums, 40, 2);
	destroy(&h);
	check_clean("J bundle=13");

	/* bundle=20: DataPortCounters holds at most 14 ports. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-40", "bundle=20", NULL) == 0,
	      "config 20");
	sample(&h);
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 3 &&
	      mock_bundle_max_ports(OPMA_GROUP_DATA) == 14, "data capped at 14");
	CHECK(mock_bundle_queries(OPMA_GROUP_ERROR) == 2 &&
	      mock_bundle_max_ports(OPMA_GROUP_ERROR) == 20, "error 20");
	CHECK(get_u64("sw1/40", "LinkDowned") ==
	      mock_value(40, OPMA_LinkDowned, 1), "per-port value");
	CHECK(get_u64("sw1/40", "LinkQualityIndicator") ==
	      mock_value(40, OPMA_LinkQualityIndicator, 1), "per-port LQI");
	CHECK(get_u64("sw1/40", "pma_read_ok") == 1, "per-port ok");
	destroy(&h);
	check_clean("J bundle=20");

	/* Only the queries the selected metrics need. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-5", "bundle=13",
			 "metrics=PortXmitData,LinkQualityIndicator", NULL) == 0,
	      "config data");
	sample(&h);
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 1 &&
	      mock_bundle_queries(OPMA_GROUP_ERROR) == 0, "data only");
	CHECK(get_u64("sw1/5", "PortXmitData") ==
	      mock_value(5, OPMA_PortXmitData, 1), "data value");
	destroy(&h);
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-5", "bundle=13",
			 "metrics=LinkDowned", NULL) == 0, "config error");
	sample(&h);
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 0 &&
	      mock_bundle_queries(OPMA_GROUP_ERROR) == 1, "error only");
	CHECK(get_u64("sw1/5", "pma_read_ok") == 1, "error-only ok");
	destroy(&h);
	check_clean("J groups");

	/* bundle= limits. */
	CHECK(run_config(&h, "sw1", "ports=1", "bundle=21", NULL) == EINVAL,
	      "bundle=21 accepted");
	destroy(&h);
	CHECK(run_config(&h, "sw1", "ports=1", "bundle=-1", NULL) == EINVAL,
	      "bundle=-1 accepted");
	destroy(&h);
	check_clean("J limits");
}

/* K: a refused bundle falls back to PortStatus; a failed bundle fails only
 * its ports; two timeouts in a row end the sample. */
static void test_k_bundle_failures(void)
{
	struct ldmsd_plug_api_s h;
	int p;

	mock_reset();
	mock_set_bundle_refused(OPMA_GROUP_ERROR);
	CHECK(run_config(&h, "sw1", "ports=1-8", "bundle=4", NULL) == 0,
	      "config");
	sample(&h);
	CHECK(mock_queries() == 8, "no PortStatus fallback (%d)",
	      mock_queries());
	for (p = 1; p <= 8; p++) {
		char inst[16];

		snprintf(inst, sizeof(inst), "sw1/%d", p);
		CHECK(get_u64(inst, "pma_read_ok") == 1, "port %d after fallback",
		      p);
		CHECK(get_u64(inst, "LinkDowned") ==
		      mock_value(p, OPMA_LinkDowned, 1), "fallback value %d", p);
	}
	sample(&h);
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 2 &&
	      mock_bundle_queries(OPMA_GROUP_ERROR) == 1,
	      "bundles retried after a refusal (%d data, %d error)",
	      mock_bundle_queries(OPMA_GROUP_DATA),
	      mock_bundle_queries(OPMA_GROUP_ERROR));
	CHECK(mock_queries() == 16, "second sample not PortStatus");
	destroy(&h);
	check_clean("K refused");

	/* A timeout fails the bundle holding that port, ports 5..8, only. */
	mock_reset();
	mock_set_port_rc(5, -ETIMEDOUT);
	CHECK(run_config(&h, "sw1", "ports=1-8", "bundle=4", NULL) == 0,
	      "config 2");
	sample(&h);
	CHECK(get_u64("sw1/4", "pma_read_ok") == 1, "port 4 failed too");
	CHECK(get_u64("sw1/4", "PortXmitData") ==
	      mock_value(4, OPMA_PortXmitData, 1), "port 4 value");
	for (p = 5; p <= 8; p++) {
		char inst[16];

		snprintf(inst, sizeof(inst), "sw1/%d", p);
		CHECK(get_u64(inst, "pma_read_ok") == 0, "port %d read", p);
		CHECK(get_u64(inst, "pma_read_failures") == 1, "failures %d", p);
	}
	CHECK(mock_closes() == 0, "one timeout at a time closed the PMA");
	CHECK(mock_bundle_queries(OPMA_GROUP_ERROR) == 2, "error bundles");

	/* Ports 1 and 5: two timeouts in a row end the sample. */
	mock_set_port_rc(1, -ETIMEDOUT);
	sample(&h);
	CHECK(mock_closes() == 1, "PMA not closed after two timeouts");
	CHECK(mock_bundle_queries(OPMA_GROUP_ERROR) == 2,
	      "error bundles sent after the stall");
	CHECK(get_u64("sw1/2", "pma_read_ok") == 0, "port 2 read");
	mock_set_port_rc(1, 0);
	mock_set_port_rc(5, 0);
	sample(&h);
	CHECK(mock_opens() == 2, "not reopened");
	CHECK(get_u64("sw1/5", "pma_read_ok") == 1, "port 5 after recovery");
	CHECK(get_u64("sw1/5", "pma_read_failures") == 2, "port 5 failures");
	destroy(&h);
	check_clean("K timeouts");
}

#define OPMA_NAME(n) #n,
static const char *const vl_names[OPMA_NVLCOUNTERS] = {
	OPMA_VL_COUNTERS(OPMA_NAME)
};
#undef OPMA_NAME

/* Per-VL metric name. */
static const char *vlm(int c, int vl)
{
	static char buf[64];

	snprintf(buf, sizeof(buf), "%s_VL%d", vl_names[c], vl);
	return buf;
}

/* L: vls= with PortStatus: per-VL metrics, values, both layouts. */
static void test_l_vls(void)
{
	static const int vls[] = { 0, 1, 2, 3, 15 };
	struct ldmsd_plug_api_s h;
	int c, j, p;

	mock_reset();
	/* Out of order and as ranges: the VLs end up ascending. */
	CHECK(run_config(&h, "sw1", "ports=1,3", "metrics=PortXmitData",
			 "vls=15,0-3", NULL) == 0, "config");
	for (c = 0; c < OPMA_NVLCOUNTERS; c++)
		for (j = 0; j < 5; j++)
			CHECK(has_metric("sw1/3", vlm(c, vls[j])), "no %s",
			      vlm(c, vls[j]));
	CHECK(!has_metric("sw1/3", vlm(0, 4)), "VL 4 not asked for");
	/* Counter-major order: all VLs of one counter, then the next. */
	CHECK(ldms_metric_by_name(get_set("sw1/1"), vlm(0, 15)) <
	      ldms_metric_by_name(get_set("sw1/1"), vlm(1, 0)), "order");
	sample(&h);
	CHECK(mock_last_vl_mask() == 0x800f, "VLSelectMask 0x%x",
	      mock_last_vl_mask());
	CHECK(mock_queries() == 2, "still one query per port");
	for (p = 1; p <= 3; p += 2) {
		char inst[16];

		snprintf(inst, sizeof(inst), "sw1/%d", p);
		CHECK(get_u64(inst, "PortXmitData") ==
		      mock_value(p, OPMA_PortXmitData, 1), "aggregate %d", p);
		for (c = 0; c < OPMA_NVLCOUNTERS; c++)
			for (j = 0; j < 5; j++)
				CHECK(get_u64(inst, vlm(c, vls[j])) ==
				      mock_vl_value(p, vls[j], c, 1),
				      "%s of port %d: %" PRIu64, vlm(c, vls[j]),
				      p, get_u64(inst, vlm(c, vls[j])));
	}
	sample(&h);
	CHECK(get_u64("sw1/3", vlm(OPMA_PortVLXmitWait, 15)) ==
	      mock_vl_value(3, 15, OPMA_PortVLXmitWait, 2), "second sample");
	destroy(&h);
	check_clean("L per-port");

	/* One set; vl_metrics= picks counters, any case, repeats ignored. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=2,1", "all_ports_set=1",
			 "metrics=LinkDowned", "vls=7",
			 "vl_metrics=PortVLXmitWait,portvlxmitdiscards,"
			 "PortVLXmitWait", NULL) == 0, "config 2");
	{
		ldms_mval_t rec = get_rec("sw1", 0);

		CHECK(ldms_record_metric_find(rec,
				vlm(OPMA_PortVLXmitWait, 7)) >= 0, "member");
		CHECK(ldms_record_metric_find(rec,
				vlm(OPMA_PortVLXmitData, 7)) < 0, "unselected");
		sample(&h);
		rec = get_rec("sw1", 0);
		CHECK(rec_u64(rec, "port_number") == 2, "record 0 port");
		CHECK(rec_u64(rec, vlm(OPMA_PortVLXmitWait, 7)) ==
		      mock_vl_value(2, 7, OPMA_PortVLXmitWait, 1), "rec wait");
		CHECK(rec_u64(rec, vlm(OPMA_PortVLXmitDiscards, 7)) ==
		      mock_vl_value(2, 7, OPMA_PortVLXmitDiscards, 1),
		      "rec discards");
		CHECK(rec_u64(get_rec("sw1", 1), "LinkDowned") ==
		      mock_value(1, OPMA_LinkDowned, 1), "rec aggregate");
	}
	CHECK(mock_last_vl_mask() == 0x80, "mask 0x%x", mock_last_vl_mask());
	destroy(&h);
	check_clean("L switch");

	/* An agent without a VL refuses the query: the ports fail, keeping
	 * their last values, and the PMA stays open. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1,2", "vls=0,9",
			 "vl_metrics=PortVLRcvData", NULL) == 0, "config 3");
	sample(&h);
	mock_set_refused_vls(1u << 9);
	sample(&h);
	CHECK(get_u64("sw1/2", "pma_read_ok") == 0, "refused VL: ok");
	CHECK(get_u64("sw1/2", "pma_read_failures") == 1, "failures");
	CHECK(get_u64("sw1/2", vlm(OPMA_PortVLRcvData, 9)) ==
	      mock_vl_value(2, 9, OPMA_PortVLRcvData, 1), "last value kept");
	CHECK(mock_closes() == 0, "refusal closed the PMA");
	destroy(&h);
	check_clean("L refused");
}

/* M: vls= with bundle=: per-VL blocks, fewer ports per query, the
 * VLSelectMask only for the groups whose per-VL counters are selected. */
static void test_m_vls_bundle(void)
{
	struct ldmsd_plug_api_s h;
	int nums[40], i, c, j;
	static const int vls[] = { 0, 1, 2, 3, 4, 5, 6, 7, 15 };

	for (i = 0; i < 40; i++)
		nums[i] = i + 1;
	CHECK(opma_group_max_ports(OPMA_GROUP_DATA, 0) == OPMA_MAX_DATA_PORTS &&
	      opma_group_max_ports(OPMA_GROUP_ERROR, 0) == OPMA_MAX_ERROR_PORTS,
	      "max ports without VLs");
	/* 1984 / (136 + 9 * 104) = 1; 1984 / (96 + 9 * 8) = 11;
	 * 1984 / (136 + 104) = 8; with 16 VLs still 1 data port. */
	CHECK(opma_group_max_ports(OPMA_GROUP_DATA, 9) == 1 &&
	      opma_group_max_ports(OPMA_GROUP_ERROR, 9) == 11 &&
	      opma_group_max_ports(OPMA_GROUP_DATA, 1) == 8 &&
	      opma_group_max_ports(OPMA_GROUP_DATA, OPMA_MAX_VLS) == 1,
	      "max ports with VLs");

	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-40", "all_ports_set=1",
			 "bundle=20", "vls=0-7,15", NULL) == 0, "config");
	sample(&h);
	CHECK(mock_queries() == 0, "PortStatus used");
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 40 &&
	      mock_bundle_max_ports(OPMA_GROUP_DATA) == 1, "data: %d queries",
	      mock_bundle_queries(OPMA_GROUP_DATA));
	CHECK(mock_bundle_queries(OPMA_GROUP_ERROR) == 4 &&
	      mock_bundle_max_ports(OPMA_GROUP_ERROR) == 11,
	      "error: %d queries of up to %d",
	      mock_bundle_queries(OPMA_GROUP_ERROR),
	      mock_bundle_max_ports(OPMA_GROUP_ERROR));
	CHECK(mock_bundle_vl_mask(OPMA_GROUP_DATA) == 0x80ff &&
	      mock_bundle_vl_mask(OPMA_GROUP_ERROR) == 0x80ff, "masks");
	check_switch_values("sw1", nums, 40, 1);
	for (i = 0; i < 40; i++) {
		ldms_mval_t rec = get_rec("sw1", i);

		for (c = 0; c < OPMA_NVLCOUNTERS; c++)
			for (j = 0; j < 9; j++)
				CHECK(rec_u64(rec, vlm(c, vls[j])) ==
				      mock_vl_value(i + 1, vls[j], c, 1),
				      "port %d %s: %" PRIu64, i + 1,
				      vlm(c, vls[j]),
				      rec_u64(rec, vlm(c, vls[j])));
	}
	destroy(&h);
	check_clean("M all");

	/* Only data per-VL counters: ErrorPortCounters asks for no VLs and
	 * keeps 20 ports per query. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-40", "bundle=20", "vls=3",
			 "vl_metrics=PortVLXmitData,PortVLXmitWait", NULL) == 0,
	      "config data VLs");
	sample(&h);
	CHECK(mock_bundle_vl_mask(OPMA_GROUP_DATA) == 0x8 &&
	      mock_bundle_vl_mask(OPMA_GROUP_ERROR) == 0, "masks 2");
	CHECK(mock_bundle_max_ports(OPMA_GROUP_DATA) == 8 &&
	      mock_bundle_queries(OPMA_GROUP_DATA) == 5, "data 8 per query");
	CHECK(mock_bundle_max_ports(OPMA_GROUP_ERROR) == 20, "error 20");
	CHECK(get_u64("sw1/40", vlm(OPMA_PortVLXmitWait, 3)) ==
	      mock_vl_value(40, 3, OPMA_PortVLXmitWait, 1), "value");
	CHECK(get_u64("sw1/40", "pma_read_ok") == 1, "ok");
	destroy(&h);

	/* Only PortVLXmitDiscards, and only error counters: no data query. */
	mock_reset();
	CHECK(run_config(&h, "sw1", "ports=1-5", "bundle=20",
			 "metrics=LinkDowned", "vls=1-2",
			 "vl_metrics=PortVLXmitDiscards", NULL) == 0,
	      "config error VLs");
	sample(&h);
	CHECK(mock_bundle_queries(OPMA_GROUP_DATA) == 0 &&
	      mock_bundle_queries(OPMA_GROUP_ERROR) == 1, "error only");
	CHECK(mock_bundle_vl_mask(OPMA_GROUP_ERROR) == 0x6, "error mask");
	CHECK(get_u64("sw1/4", vlm(OPMA_PortVLXmitDiscards, 2)) ==
	      mock_vl_value(4, 2, OPMA_PortVLXmitDiscards, 1), "discards");
	destroy(&h);

	/* A refused per-VL bundle falls back to PortStatus with the VLs. */
	mock_reset();
	mock_set_bundle_refused(OPMA_GROUP_DATA);
	CHECK(run_config(&h, "sw1", "ports=1-3", "bundle=4", "vls=5", NULL) == 0,
	      "config fallback");
	sample(&h);
	CHECK(mock_queries() == 3 && mock_last_vl_mask() == 0x20,
	      "fallback: %d queries, mask 0x%x", mock_queries(),
	      mock_last_vl_mask());
	CHECK(get_u64("sw1/3", vlm(OPMA_PortVLRcvBubble, 5)) ==
	      mock_vl_value(3, 5, OPMA_PortVLRcvBubble, 1), "fallback value");
	destroy(&h);
	check_clean("M groups");
}

int main(void)
{
	CHECK(ldms_init(64 * 1024 * 1024) == 0, "ldms_init failed");
	portmap_file = write_file("# pma_port,front_panel_name\n"
				  "25,13A\n"
				  "26,13B\n");

	test_a_per_port();
	test_b_all_ports_set();
	test_c_ports_from_portmap();
	test_d_refused_port();
	test_e_timeouts();
	test_f_late_pma();
	test_g_bad_config();
	test_h_portmap_lines();
	test_i_two_instances();
	test_j_bundle();
	test_k_bundle_failures();
	test_l_vls();
	test_m_vls_bundle();

	unlink(portmap_file);
	free(portmap_file);
	fprintf(stderr, "ALL TESTS PASSED\n");
	return 0;
}
