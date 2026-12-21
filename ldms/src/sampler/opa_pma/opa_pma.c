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
/**
 * \file opa_pma.c
 * \brief LDMS sampler that reads Omni-Path switch port counters directly
 * from the switch's Performance Management Agent.
 *
 * Every sample sends one PortStatus MAD per configured port through
 * libibumad (/dev/infiniband/umadN) and stores the selected counters; with
 * bundle=N it instead reads up to N ports per MAD with DataPortCounters and
 * ErrorPortCounters, which hold the same values.  It can run on any host
 * with an Omni-Path port and the management pkey.  On a switch's embedded
 * management controller, whose RDMA device is the switch's management
 * port 0, the defaults query the switch itself; elsewhere, set lid= to
 * the switch's LID.
 *
 *   config name=opa_pma producer=sw1 instance=sw1/opa_pma
 *          ports=1-48 metrics=PortXmitData,PortRcvData,LinkDowned
 *          portmap=/etc/ldms/opa_pma_portmap
 *
 * makes one set per port, named <instance>/<port name>, where the port
 * name is the port's front panel name from the port map (lines
 * "pma_port,front_panel_name", e.g. "25,13A") or else its number.  With
 * all_ports_set=1 there is a single set, <instance>, holding a record array
 * with one record per port.
 *
 * vls=0-7,15 adds the per-VL counters of those VLs, named <counter>_VL<n>,
 * read with the same queries (VLSelectMask).
 *
 * All MAD access goes through opa_pma_access.h so that the unit tests can
 * replace it with a mock.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/queue.h>
#include <time.h>
#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "sampler_base.h"
#include "opa_pma_access.h"

#define SAMP "opa_pma"

#define DEFAULT_TIMEOUT_MS	500
#define DEFAULT_RETRIES		0
#define NAME_LEN		32	/* "port_name" metric size, with the NUL */
#define MAX_PORT		254	/* STL port numbers are 1..254 */
#define MAX_STALL_TIMEOUTS	2	/* consecutive timeouts that end a sample */

#define MAX_VL			31	/* VLSelectMask bits are VLs 0..31 */
#define METRIC_NAME_LEN		64

#define OPMA_NAME(n) #n,
static const char *const counter_names[OPMA_NCOUNTERS] = {
	OPMA_COUNTERS(OPMA_NAME)
};
static const char *const vl_counter_names[OPMA_NVLCOUNTERS] = {
	OPMA_VL_COUNTERS(OPMA_NAME)
};
#undef OPMA_NAME

/* One switch port, and its LDMS set (or its record). */
struct port_s {
	int num;		/* PMA port number */
	char *label;		/* front panel name, or else the number */
	int mapped;		/* label is from the port map */
	ldms_set_t set;		/* per-port layout only */
	uint64_t failures;	/* samples whose query failed */
	int refused_warned;	/* logged that the agent refused it already */
	uint64_t v[OPMA_NCOUNTERS];	/* this sample's values */
	uint64_t (*vl)[OPMA_NVLCOUNTERS];	/* and per VL, ctx->vls order */
	int got;		/* OPMA_GROUP_* bits read this sample */
};

struct portmap_s {
	int num;
	char *name;
	TAILQ_ENTRY(portmap_s) entry;
};

typedef struct opa_pma_ctx_s {
	ovis_log_t log;
	base_data_t base;
	opma_t pma;		/* NULL until opened */
	char *ca;		/* NULL: the first device */
	int ca_port, lid, timeout_ms, retries;
	int all_ports_set;	/* one set with a record per port */
	int open_errno;		/* last opma_open() failure, 0 if none */

	int sel[OPMA_NCOUNTERS];	/* the collected counters, in order */
	int nsel;
	int mid[OPMA_NCOUNTERS];	/* metric (or record member) of sel[i] */
	int groups;		/* OPMA_GROUP_* bits holding the selection */

	/* vls=: per-VL counters of these VLs (none if nvls is 0). */
	uint32_t vl_mask;	/* VLSelectMask of vls[] */
	int vls[OPMA_MAX_VLS];	/* the VL numbers, ascending */
	int nvls;
	int vsel[OPMA_NVLCOUNTERS];	/* the collected per-VL counters */
	int nvsel;
	/* metric (or record member) of vsel[k] for vls[j]: vmid[k][j] */
	int vmid[OPMA_NVLCOUNTERS][OPMA_MAX_VLS];
	uint32_t group_vl_mask[2];	/* bundle: VLSelectMask per group - 1 */
	/* bundle: per-VL values of one query, [port * nvls + vl] */
	uint64_t bvl[OPMA_MAX_ERROR_PORTS * OPMA_MAX_VLS][OPMA_NVLCOUNTERS];

	int bundle;		/* ports per bundled query; 0: PortStatus */
	int bundle_off;		/* the agent refused bundles: use PortStatus */

	struct port_s *ports;
	int nports;
	int *order;		/* bundle: ports[] indices, by port number */
	TAILQ_HEAD(, portmap_s) portmap;

	ldms_schema_t schema;
	/*
	 * Per-port layout: set metrics.  all_ports_set: name_mid, num_mid,
	 * ok_mid and fail_mid are record members, and the others are set
	 * metrics.
	 */
	int name_mid, num_mid, ok_mid, fail_mid, lid_mid, usec_mid;
	int array_mid, set_ok_mid, set_fail_mid, count_mid;
	ldms_set_t set;		/* all_ports_set only */
	uint64_t failures;	/* all_ports_set: samples with any failure */
	int configured;
} *opa_pma_ctx_t;

/* ------------------------------------------------------------------ */
/* Port map and port list                                              */
/* ------------------------------------------------------------------ */

static void free_portmap(opa_pma_ctx_t ctx)
{
	struct portmap_s *pm;
	while ((pm = TAILQ_FIRST(&ctx->portmap))) {
		TAILQ_REMOVE(&ctx->portmap, pm, entry);
		free(pm->name);
		free(pm);
	}
}

static char *trim(char *s)
{
	char *end;
	while (*s == ' ' || *s == '\t')
		s++;
	end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
			   end[-1] == '\r' || end[-1] == '\n'))
		*--end = '\0';
	return s;
}

/* Parse a port number 1..MAX_PORT; returns it, or -1. */
static int parse_port_num(const char *s)
{
	char *end;
	long l;

	errno = 0;
	l = strtol(s, &end, 10);
	if (errno || end == s || *end || l < 1 || l > MAX_PORT)
		return -1;
	return (int)l;
}

/*
 * Read "pma_port,front_panel_name" lines.  Comments (#) and blank lines
 * are ignored; malformed lines and duplicate ports or names are logged and
 * skipped.  Returns 0 or an errno.
 */
static int parse_portmap(opa_pma_ctx_t ctx, const char *path)
{
	FILE *f;
	char lbuf[512];
	int lno = 0;

	f = fopen(path, "r");
	if (!f) {
		int rc = errno;
		ovis_log(ctx->log, OVIS_LERROR,
			 SAMP ": cannot open portmap file '%s': %s\n",
			 path, STRERROR(rc));
		return rc ? rc : ENOENT;
	}
	while (fgets(lbuf, sizeof(lbuf), f)) {
		char *line, *comma, *name;
		struct portmap_s *pm;
		int num, dup = 0;

		lno++;
		line = trim(lbuf);
		if (!line[0] || line[0] == '#')
			continue;
		comma = strchr(line, ',');
		if (!comma || strchr(comma + 1, ',')) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": %s line %d: expected pma_port,name; "
				 "skipping\n", path, lno);
			continue;
		}
		*comma = '\0';
		num = parse_port_num(trim(line));
		name = trim(comma + 1);
		if (num < 0 || !name[0] || strpbrk(name, " \t/") ||
		    strlen(name) >= NAME_LEN) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": %s line %d: the port must be a number "
				 "from 1 to %d, and the name 1 to %d characters "
				 "without spaces or '/'; skipping\n", path, lno,
				 MAX_PORT, NAME_LEN - 1);
			continue;
		}
		TAILQ_FOREACH(pm, &ctx->portmap, entry) {
			if (pm->num == num || !strcmp(pm->name, name)) {
				dup = 1;
				break;
			}
		}
		if (dup) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": %s line %d: port %d or name '%s' is "
				 "already mapped; skipping\n", path, lno, num, name);
			continue;
		}
		pm = calloc(1, sizeof(*pm));
		if (!pm || !(pm->name = strdup(name))) {
			free(pm);
			fclose(f);
			return ENOMEM;
		}
		pm->num = num;
		TAILQ_INSERT_TAIL(&ctx->portmap, pm, entry);
	}
	fclose(f);
	return 0;
}

static const char *portmap_lookup(opa_pma_ctx_t ctx, int num)
{
	struct portmap_s *pm;
	TAILQ_FOREACH(pm, &ctx->portmap, entry) {
		if (pm->num == num)
			return pm->name;
	}
	return NULL;
}

static void free_ports(opa_pma_ctx_t ctx)
{
	int i;
	for (i = 0; i < ctx->nports; i++) {
		free(ctx->ports[i].label);
		free(ctx->ports[i].vl);
	}
	free(ctx->ports);
	ctx->ports = NULL;
	ctx->nports = 0;
	free(ctx->order);
	ctx->order = NULL;
}

/*
 * bundle: list the ports by port number, the order a query takes and
 * returns them.  An insertion sort: there are at most MAX_PORT ports.
 */
static int sort_ports(opa_pma_ctx_t ctx)
{
	int i, j, idx;

	ctx->order = calloc(ctx->nports, sizeof(*ctx->order));
	if (!ctx->order)
		return ENOMEM;
	for (i = 0; i < ctx->nports; i++) {
		idx = i;
		for (j = i; j > 0 && ctx->ports[ctx->order[j - 1]].num >
				     ctx->ports[idx].num; j--)
			ctx->order[j] = ctx->order[j - 1];
		ctx->order[j] = idx;
	}
	return 0;
}

static int add_port(opa_pma_ctx_t ctx, int num)
{
	const char *name = portmap_lookup(ctx, num);
	struct port_s *p;
	char nbuf[16];
	int i;

	for (i = 0; i < ctx->nports; i++) {
		if (ctx->ports[i].num == num) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": port %d is listed twice in ports=\n", num);
			return EINVAL;
		}
	}
	/* Room for every port number, allocated on the first port. */
	if (!ctx->ports) {
		ctx->ports = calloc(MAX_PORT, sizeof(*ctx->ports));
		if (!ctx->ports)
			return ENOMEM;
	}
	if (!name) {
		snprintf(nbuf, sizeof(nbuf), "%d", num);
		name = nbuf;
	}
	p = &ctx->ports[ctx->nports];
	p->label = strdup(name);
	if (!p->label)
		return ENOMEM;
	p->num = num;
	p->mapped = name != nbuf;
	ctx->nports++;
	return 0;
}

/* Parse "1-48,50,60-62" into ctx->ports, in the order given. */
static int parse_ports(opa_pma_ctx_t ctx, const char *s)
{
	char *copy = strdup(s), *tok, *save = NULL;
	int rc = 0;

	if (!copy)
		return ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok && !rc;
	     tok = strtok_r(NULL, ",", &save)) {
		char *dash = strchr(trim(tok), '-');
		int a, b;

		if (dash)
			*dash = '\0';
		a = parse_port_num(trim(tok));
		b = dash ? parse_port_num(trim(dash + 1)) : a;
		if (a < 0 || b < 0 || a > b) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": ports=: '%s%s%s' is not a port number "
				 "from 1 to %d or a range of them\n", tok,
				 dash ? "-" : "", dash ? dash + 1 : "", MAX_PORT);
			rc = EINVAL;
			break;
		}
		for (; a <= b && !rc; a++)
			rc = add_port(ctx, a);
	}
	free(copy);
	return rc;
}

/* Every port in the port map, in the file's order. */
static int ports_from_portmap(opa_pma_ctx_t ctx)
{
	struct portmap_s *pm;
	int rc;

	TAILQ_FOREACH(pm, &ctx->portmap, entry) {
		rc = add_port(ctx, pm->num);
		if (rc)
			return rc;
	}
	return 0;
}

/* Parse "PortXmitData,LinkDowned" (any case) into ctx->sel. */
static int parse_metrics(opa_pma_ctx_t ctx, const char *s)
{
	char *copy, *tok, *save = NULL;
	int i, k, rc = 0;

	ctx->nsel = 0;
	if (!s) {
		for (i = 0; i < OPMA_NCOUNTERS; i++)
			ctx->sel[ctx->nsel++] = i;
		return 0;
	}
	copy = strdup(s);
	if (!copy)
		return ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		tok = trim(tok);
		for (i = 0; i < OPMA_NCOUNTERS; i++)
			if (!strcasecmp(tok, counter_names[i]))
				break;
		if (i == OPMA_NCOUNTERS) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": metrics=: unknown metric '%s'; see the "
				 "usage or man page for the names\n", tok);
			rc = EINVAL;
			break;
		}
		for (k = 0; k < ctx->nsel; k++)
			if (ctx->sel[k] == i)
				break;
		if (k == ctx->nsel)	/* ignore repeats */
			ctx->sel[ctx->nsel++] = i;
	}
	free(copy);
	if (!rc && !ctx->nsel) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": metrics= is empty\n");
		rc = EINVAL;
	}
	return rc;
}

/* Parse a VL number 0..MAX_VL; returns it, or -1. */
static int parse_vl_num(const char *s)
{
	char *end;
	long l;

	errno = 0;
	l = strtol(s, &end, 10);
	if (errno || end == s || *end || l < 0 || l > MAX_VL)
		return -1;
	return (int)l;
}

/* Parse "0-7,15" into ctx->vl_mask and ctx->vls (ascending). */
static int parse_vls(opa_pma_ctx_t ctx, const char *s)
{
	char *copy, *tok, *save = NULL;
	int rc = 0, v;

	ctx->vl_mask = 0;
	ctx->nvls = 0;
	if (!s)
		return 0;
	copy = strdup(s);
	if (!copy)
		return ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok && !rc;
	     tok = strtok_r(NULL, ",", &save)) {
		char *dash = strchr(trim(tok), '-');
		int a, b;

		if (dash)
			*dash = '\0';
		a = parse_vl_num(trim(tok));
		b = dash ? parse_vl_num(trim(dash + 1)) : a;
		if (a < 0 || b < 0 || a > b) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": vls=: '%s%s%s' is not a VL number from "
				 "0 to %d or a range of them\n", tok,
				 dash ? "-" : "", dash ? dash + 1 : "", MAX_VL);
			rc = EINVAL;
			break;
		}
		for (; a <= b; a++) {
			if (ctx->vl_mask & (1u << a)) {
				ovis_log(ctx->log, OVIS_LERROR, SAMP ": VL %d is "
					 "listed twice in vls=\n", a);
				rc = EINVAL;
				break;
			}
			ctx->vl_mask |= 1u << a;
		}
	}
	free(copy);
	if (rc)
		return rc;
	if (!ctx->vl_mask) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": vls= is empty\n");
		return EINVAL;
	}
	if (opma_vl_count(ctx->vl_mask) > OPMA_MAX_VLS) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": vls= lists %d VLs; at "
			 "most %d fit one reply\n", opma_vl_count(ctx->vl_mask),
			 OPMA_MAX_VLS);
		return EINVAL;
	}
	for (v = 0; v <= MAX_VL; v++)
		if (ctx->vl_mask & (1u << v))
			ctx->vls[ctx->nvls++] = v;
	return 0;
}

/* Parse "PortVLXmitData,PortVLXmitWait" (any case) into ctx->vsel. */
static int parse_vl_metrics(opa_pma_ctx_t ctx, const char *s)
{
	char *copy, *tok, *save = NULL;
	int i, k, rc = 0;

	ctx->nvsel = 0;
	if (!ctx->nvls) {
		if (s) {
			ovis_log(ctx->log, OVIS_LERROR, SAMP ": vl_metrics= "
				 "needs vls=\n");
			return EINVAL;
		}
		return 0;
	}
	if (!s) {
		for (i = 0; i < OPMA_NVLCOUNTERS; i++)
			ctx->vsel[ctx->nvsel++] = i;
		return 0;
	}
	copy = strdup(s);
	if (!copy)
		return ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		tok = trim(tok);
		for (i = 0; i < OPMA_NVLCOUNTERS; i++)
			if (!strcasecmp(tok, vl_counter_names[i]))
				break;
		if (i == OPMA_NVLCOUNTERS) {
			ovis_log(ctx->log, OVIS_LERROR,
				 SAMP ": vl_metrics=: unknown per-VL counter "
				 "'%s'; see the usage or man page for the "
				 "names\n", tok);
			rc = EINVAL;
			break;
		}
		for (k = 0; k < ctx->nvsel; k++)
			if (ctx->vsel[k] == i)
				break;
		if (k == ctx->nvsel)	/* ignore repeats */
			ctx->vsel[ctx->nvsel++] = i;
	}
	free(copy);
	if (!rc && !ctx->nvsel) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": vl_metrics= is empty\n");
		rc = EINVAL;
	}
	return rc;
}

/*
 * Which bundled queries the selection needs (PortStatus has them all), and
 * the VLSelectMask of each: only a group with selected per-VL counters asks
 * for VLs.
 */
static void set_groups(opa_pma_ctx_t ctx)
{
	int i, g;

	ctx->groups = 0;
	ctx->group_vl_mask[0] = ctx->group_vl_mask[1] = 0;
	for (i = 0; i < ctx->nsel; i++)
		ctx->groups |= opma_counter_group(ctx->sel[i]);
	for (i = 0; i < ctx->nvsel; i++) {
		g = opma_vl_counter_group(ctx->vsel[i]);
		ctx->groups |= g;
		ctx->group_vl_mask[g - 1] = ctx->vl_mask;
	}
}

/* The ports' per-VL value arrays. */
static int alloc_vl_values(opa_pma_ctx_t ctx)
{
	int i;

	if (!ctx->nvls)
		return 0;
	for (i = 0; i < ctx->nports; i++) {
		ctx->ports[i].vl = calloc(ctx->nvls,
					  sizeof(*ctx->ports[i].vl));
		if (!ctx->ports[i].vl)
			return ENOMEM;
	}
	return 0;
}

/* The metric name of per-VL counter \a c of VL \a vl. */
static const char *vl_metric_name(char *buf, size_t len, int c, int vl)
{
	snprintf(buf, len, "%s_VL%d", vl_counter_names[c], vl);
	return buf;
}

/* ------------------------------------------------------------------ */
/* Schema and sets                                                     */
/* ------------------------------------------------------------------ */

/* \a cfg_name is the plugin instance name the set was registered under. */
static void delete_set(ldms_set_t set, const char *cfg_name)
{
	if (!set)
		return;
	ldmsd_set_deregister(ldms_set_instance_name_get(set), cfg_name);
	ldms_set_unpublish(set);
	ldms_set_delete(set);
}

static void delete_sets(opa_pma_ctx_t ctx)
{
	const char *cfg_name = ctx->base ? ctx->base->cfg_name : NULL;
	int i;

	for (i = 0; i < ctx->nports; i++) {
		delete_set(ctx->ports[i].set, cfg_name);
		ctx->ports[i].set = NULL;
	}
	delete_set(ctx->set, cfg_name);
	ctx->set = NULL;
	if (ctx->schema) {
		ldms_schema_delete(ctx->schema);	/* also frees its record */
		ctx->schema = NULL;
	}
}

/*
 * all_ports_set: add to \a schema a record definition holding one port's
 * name, number, status and counters, an array of one record per port, and
 * the set-level status metrics.  On error the caller deletes the schema.
 */
static int add_record_array(opa_pma_ctx_t ctx, ldms_schema_t schema)
{
	char name[METRIC_NAME_LEN];
	ldms_record_t rec;
	int i, j, k;

	rec = ldms_record_create("opa_port");
	if (!rec)
		return errno ? errno : ENOMEM;
	ctx->name_mid = ldms_record_metric_add(rec, "port_name", NULL,
					       LDMS_V_CHAR_ARRAY, NAME_LEN);
	ctx->num_mid = ldms_record_metric_add(rec, "port_number", NULL,
					      LDMS_V_U64, 0);
	ctx->ok_mid = ldms_record_metric_add(rec, "pma_read_ok", NULL,
					     LDMS_V_U64, 0);
	ctx->fail_mid = ldms_record_metric_add(rec, "pma_read_failures", NULL,
					       LDMS_V_U64, 0);
	if (ctx->name_mid < 0 || ctx->num_mid < 0 || ctx->ok_mid < 0 ||
	    ctx->fail_mid < 0)
		goto err;
	for (i = 0; i < ctx->nsel; i++) {
		ctx->mid[i] = ldms_record_metric_add(rec,
				counter_names[ctx->sel[i]], NULL, LDMS_V_U64, 0);
		if (ctx->mid[i] < 0)
			goto err;
	}
	for (k = 0; k < ctx->nvsel; k++) {
		for (j = 0; j < ctx->nvls; j++) {
			ctx->vmid[k][j] = ldms_record_metric_add(rec,
					vl_metric_name(name, sizeof(name),
						       ctx->vsel[k], ctx->vls[j]),
					NULL, LDMS_V_U64, 0);
			if (ctx->vmid[k][j] < 0)
				goto err;
		}
	}
	if (ldms_schema_record_add(schema, rec) < 0)
		goto err;
	/* From here on the schema owns the record definition. */
	ctx->array_mid = ldms_schema_record_array_add(schema, "ports", rec,
						      ctx->nports);
	ctx->set_ok_mid = ldms_schema_metric_add(schema, "pma_read_ok",
						 LDMS_V_U64);
	ctx->set_fail_mid = ldms_schema_metric_add(schema, "pma_read_failures",
						   LDMS_V_U64);
	ctx->count_mid = ldms_schema_metric_add(schema, "port_count",
						LDMS_V_U64);
	if (ctx->array_mid < 0 || ctx->set_ok_mid < 0 ||
	    ctx->set_fail_mid < 0 || ctx->count_mid < 0)
		return ENOMEM;
	return 0;
err:
	ldms_record_delete(rec);
	return ENOMEM;
}

static int build_schema(opa_pma_ctx_t ctx)
{
	char name[METRIC_NAME_LEN];
	ldms_schema_t schema;
	int i, j, k, rc = ENOMEM;

	schema = base_schema_new(ctx->base);
	ctx->base->schema = NULL;	/* we manage it; see delete_sets() */
	if (!schema)
		return errno ? errno : ENOMEM;
	/* A data metric: the LID can change if the fabric manager reassigns it. */
	ctx->lid_mid = ldms_schema_metric_add(schema, "lid", LDMS_V_U64);
	/* Before the record array, where every set-level metric belongs. */
	ctx->usec_mid = ldms_schema_metric_add(schema, "pma_read_usec",
					       LDMS_V_U64);
	if (ctx->lid_mid < 0 || ctx->usec_mid < 0)
		goto err;
	if (ctx->all_ports_set) {
		rc = add_record_array(ctx, schema);
		if (rc)
			goto err;
		ctx->schema = schema;
		return 0;
	}
	ctx->name_mid = ldms_schema_meta_array_add(schema, "port_name",
						   LDMS_V_CHAR_ARRAY, NAME_LEN);
	ctx->num_mid = ldms_schema_meta_add(schema, "port_number", LDMS_V_U64);
	ctx->ok_mid = ldms_schema_metric_add(schema, "pma_read_ok", LDMS_V_U64);
	ctx->fail_mid = ldms_schema_metric_add(schema, "pma_read_failures",
					       LDMS_V_U64);
	if (ctx->name_mid < 0 || ctx->num_mid < 0 || ctx->ok_mid < 0 ||
	    ctx->fail_mid < 0)
		goto err;
	for (i = 0; i < ctx->nsel; i++) {
		ctx->mid[i] = ldms_schema_metric_add(schema,
				counter_names[ctx->sel[i]], LDMS_V_U64);
		if (ctx->mid[i] < 0)
			goto err;
	}
	for (k = 0; k < ctx->nvsel; k++) {
		for (j = 0; j < ctx->nvls; j++) {
			ctx->vmid[k][j] = ldms_schema_metric_add(schema,
					vl_metric_name(name, sizeof(name),
						       ctx->vsel[k], ctx->vls[j]),
					LDMS_V_U64);
			if (ctx->vmid[k][j] < 0)
				goto err;
		}
	}
	ctx->schema = schema;
	return 0;
err:
	ldms_schema_delete(schema);
	return rc;
}

/* Create and publish one set named <instance>[/<suffix>]. */
static ldms_set_t new_set(opa_pma_ctx_t ctx, const char *suffix)
{
	base_data_t base = ctx->base;
	char *saved_instance = base->instance_name;
	char *inst;
	ldms_set_t set;
	int n;

	if (suffix)
		n = asprintf(&inst, "%s/%s", saved_instance, suffix);
	else
		n = asprintf(&inst, "%s", saved_instance);
	if (n < 0) {
		errno = ENOMEM;
		return NULL;
	}
	/* sampler_base creates one set; point it at this one temporarily. */
	base->instance_name = inst;
	base->schema = ctx->schema;
	set = base_set_new(base);
	base->set = NULL;
	base->schema = NULL;
	base->instance_name = saved_instance;
	free(inst);
	return set;
}

/*
 * The port names and numbers are written once, here, outside a transaction:
 * ending one would stamp the set with the config time and mark it consistent,
 * so an aggregator would store a row of zero counters before the first
 * sample.  The set stays inconsistent, with timestamp 0, until sample() ends
 * its first transaction.
 */
static int create_sets(opa_pma_ctx_t ctx)
{
	const char *suffix = NULL;
	int i, rc;

	if (ctx->all_ports_set) {
		ldms_mval_t arr;

		ctx->set = new_set(ctx, NULL);
		if (!ctx->set)
			goto err;
		arr = ldms_metric_get(ctx->set, ctx->array_mid);
		for (i = 0; i < ctx->nports; i++) {
			ldms_mval_t rec = ldms_record_array_get_inst(arr, i);
			ldms_record_array_set_str(rec, ctx->name_mid,
						  ctx->ports[i].label);
			ldms_record_set_u64(rec, ctx->num_mid, ctx->ports[i].num);
		}
		ldms_metric_set_u64(ctx->set, ctx->count_mid, ctx->nports);
		return 0;
	}
	for (i = 0; i < ctx->nports; i++) {
		struct port_s *p = &ctx->ports[i];

		suffix = p->label;
		p->set = new_set(ctx, suffix);
		if (!p->set)
			goto err;
		ldms_metric_array_set_str(p->set, ctx->name_mid, p->label);
		ldms_metric_set_u64(p->set, ctx->num_mid, p->num);
	}
	return 0;
err:
	rc = errno ? errno : ENOMEM;
	ovis_log(ctx->log, OVIS_LERROR,
		 SAMP ": cannot create set %s%s%s, error %d%s\n",
		 ctx->base->instance_name, suffix ? "/" : "",
		 suffix ? suffix : "", rc,
		 rc == EEXIST ? " (another plugin instance using the same "
		 "instance=?)" : "");
	return rc;
}

/* ------------------------------------------------------------------ */
/* Sampling                                                            */
/* ------------------------------------------------------------------ */

static const char *open_hint(int err)
{
	switch (err) {
	case ENODEV:
		return "no such RDMA device or port (check ca= and ca_port=, "
		       "and that the ib_umad module is loaded)";
	case EACCES:
		return "cannot open the umad device or use its management "
		       "pkey (ldmsd must run as root)";
	case ENETDOWN:
		return "the local port has no LID yet (is the fabric manager "
		       "running?)";
	case ETIMEDOUT:
		return "no reply to ClassPortInfo (wrong lid=?)";
	case EPROTO:
		return "the agent does not take Omni-Path PM MADs";
	default:
		return STRERROR(err);
	}
}

/* Open the PMA if it isn't open; logs a failure once until it changes. */
static int ensure_open(opa_pma_ctx_t ctx)
{
	int err;

	if (ctx->pma)
		return 0;
	ctx->pma = opma_open(ctx->log, ctx->ca, ctx->ca_port, ctx->lid,
			     ctx->timeout_ms, ctx->retries);
	if (!ctx->pma) {
		err = errno ? errno : EIO;
		ovis_log(ctx->log, err == ctx->open_errno ? OVIS_LDEBUG :
			 OVIS_LERROR, SAMP ": cannot reach the PMA: %s; will "
			 "retry every sample\n", open_hint(err));
		ctx->open_errno = err;
		return err;
	}
	if (ctx->open_errno)
		ovis_log(ctx->log, OVIS_LINFO, SAMP ": reached the PMA at LID "
			 "%d\n", opma_lid(ctx->pma));
	ctx->open_errno = 0;
	return 0;
}

static void close_pma(opa_pma_ctx_t ctx)
{
	opma_close(ctx->pma);
	ctx->pma = NULL;
}

/*
 * Account for a query that failed with \a rc, other than a refusal (which
 * the caller handles).  Tracks consecutive timeouts in *timeouts, and
 * closes the PMA after a device error or too many timeouts, so that the
 * rest of the sample is skipped and the next sample reopens it (picking up
 * a changed LID).
 */
static void query_failed(opa_pma_ctx_t ctx, int rc, int *timeouts)
{
	switch (rc) {
	case -ETIMEDOUT:
		if (++*timeouts >= MAX_STALL_TIMEOUTS) {
			ovis_log(ctx->log, OVIS_LWARNING, SAMP ": %d queries in a "
				 "row got no reply; skipping the rest of this "
				 "sample\n", *timeouts);
			close_pma(ctx);
		}
		break;
	case -EPROTO:
		break;		/* logged at debug level by the access layer */
	default:
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": the RDMA device failed "
			 "(%s); reopening it next sample\n", STRERROR(-rc));
		close_pma(ctx);
		break;
	}
}

/* Read every port with one PortStatus query each. */
static void read_port_status(opa_pma_ctx_t ctx, int *timeouts)
{
	int i, rc;

	for (i = 0; i < ctx->nports && ctx->pma; i++) {
		struct port_s *p = &ctx->ports[i];

		rc = opma_port_status(ctx->pma, p->num, ctx->vl_mask, p->v,
				      p->vl);
		if (!rc) {
			*timeouts = 0;
			p->got = ctx->groups;
			continue;
		}
		if (rc != -EINVAL) {
			query_failed(ctx, rc, timeouts);
			continue;
		}
		ovis_log(ctx->log, p->refused_warned ? OVIS_LDEBUG :
			 OVIS_LWARNING, SAMP ": the agent refused PortStatus "
			 "for port %d%s%s%s; is it a port of this switch%s?\n",
			 p->num, p->mapped ? " (" : "",
			 p->mapped ? p->label : "", p->mapped ? ")" : "",
			 ctx->nvls ? ", and does it have every VL in vls=" : "");
		p->refused_warned = 1;
	}
}

/*
 * Read the ports with DataPortCounters and/or ErrorPortCounters, as many
 * ports per query as bundle= and the reply size allow.  Returns -EINVAL if
 * the agent refused a query, otherwise 0.
 */
static int read_bundled(opa_pma_ctx_t ctx, int *timeouts)
{
	static const enum opma_group groups[] = {
		OPMA_GROUP_DATA, OPMA_GROUP_ERROR
	};
	uint64_t out[OPMA_MAX_ERROR_PORTS][OPMA_NCOUNTERS];
	int nums[OPMA_MAX_ERROR_PORTS];
	int g, j, k, v, n, off, max, rc;

	for (g = 0; g < 2; g++) {
		uint32_t vl_mask = ctx->group_vl_mask[groups[g] - 1];
		int nvls = vl_mask ? ctx->nvls : 0;

		if (!(ctx->groups & groups[g]))
			continue;
		max = opma_group_max_ports(groups[g], nvls);
		if (max > ctx->bundle)
			max = ctx->bundle;
		for (off = 0; off < ctx->nports && ctx->pma; off += n) {
			n = ctx->nports - off < max ? ctx->nports - off : max;
			for (k = 0; k < n; k++)
				nums[k] = ctx->ports[ctx->order[off + k]].num;
			rc = opma_port_counters(ctx->pma, groups[g], vl_mask,
						nums, n, out, ctx->bvl);
			if (rc == -EINVAL) {
				ovis_log(ctx->log, OVIS_LWARNING, SAMP ": the agent "
					 "refused %s for ports %d to %d; using "
					 "PortStatus, one port per query, from now "
					 "on\n", groups[g] == OPMA_GROUP_DATA ?
					 "DataPortCounters" : "ErrorPortCounters",
					 nums[0], nums[n - 1]);
				return -EINVAL;
			}
			if (rc) {
				query_failed(ctx, rc, timeouts);
				continue;
			}
			*timeouts = 0;
			for (k = 0; k < n; k++) {
				struct port_s *p = &ctx->ports[ctx->order[off + k]];

				for (j = 0; j < OPMA_NCOUNTERS; j++)
					if (opma_counter_group(j) == groups[g])
						p->v[j] = out[k][j];
				for (v = 0; v < nvls; v++)
					for (j = 0; j < OPMA_NVLCOUNTERS; j++)
						if (opma_vl_counter_group(j) ==
						    groups[g])
							p->vl[v][j] =
							ctx->bvl[k * nvls + v][j];
				p->got |= groups[g];
			}
		}
	}
	return 0;
}

/* Read this sample's values into ports[].v; ports[].got says which. */
static void read_ports(opa_pma_ctx_t ctx)
{
	int i, timeouts = 0;

	for (i = 0; i < ctx->nports; i++)
		ctx->ports[i].got = 0;
	if (ctx->bundle && !ctx->bundle_off) {
		if (read_bundled(ctx, &timeouts) != -EINVAL)
			return;
		ctx->bundle_off = 1;
		for (i = 0; i < ctx->nports; i++)
			ctx->ports[i].got = 0;
	}
	read_port_status(ctx, &timeouts);
}

/* Microseconds from \a t0 to \a t1. */
static uint64_t usec_between(const struct timespec *t0,
			     const struct timespec *t1)
{
	return (uint64_t)(t1->tv_sec - t0->tv_sec) * 1000000 +
	       (t1->tv_nsec - t0->tv_nsec) / 1000;
}

static int sample(ldmsd_plug_handle_t handle)
{
	opa_pma_ctx_t ctx = ldmsd_plug_ctxt_get(handle);
	base_data_t base;
	int i, j, k, ok, all_ok = 1;
	uint64_t lid, usec;
	struct timespec t0, t1;

	if (!ctx->configured)
		return 0;
	base = ctx->base;
	/*
	 * Begin the transactions before reading the PMA, so that their
	 * timestamps are when the sample started and their durations
	 * include the queries.  The sets stay inconsistent until the end.
	 */
	if (ctx->all_ports_set) {
		base->set = ctx->set;
		base_sample_begin(base);
	} else {
		for (i = 0; i < ctx->nports; i++) {
			base->set = ctx->ports[i].set;
			base_sample_begin(base);
		}
	}
	ensure_open(ctx);
	lid = ctx->pma ? (uint64_t)opma_lid(ctx->pma) : 0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	read_ports(ctx);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	usec = usec_between(&t0, &t1);

	if (!ctx->all_ports_set) {
		for (i = 0; i < ctx->nports; i++) {
			struct port_s *p = &ctx->ports[i];

			base->set = p->set;
			ok = p->got == ctx->groups;
			if (ok) {
				for (k = 0; k < ctx->nsel; k++)
					ldms_metric_set_u64(p->set, ctx->mid[k],
							    p->v[ctx->sel[k]]);
				for (k = 0; k < ctx->nvsel; k++)
					for (j = 0; j < ctx->nvls; j++)
						ldms_metric_set_u64(p->set,
							ctx->vmid[k][j],
							p->vl[j][ctx->vsel[k]]);
				ldms_metric_set_u64(p->set, ctx->lid_mid, lid);
			} else {
				p->failures++;	/* keep the last values */
			}
			ldms_metric_set_u64(p->set, ctx->ok_mid, ok);
			ldms_metric_set_u64(p->set, ctx->fail_mid, p->failures);
			ldms_metric_set_u64(p->set, ctx->usec_mid, usec);
			base_sample_end(base);
			base->set = NULL;
		}
		return 0;
	}

	/* The switch set: one record per port, all in one transaction. */
	{
		ldms_mval_t arr = ldms_metric_get(ctx->set, ctx->array_mid);

		for (i = 0; i < ctx->nports; i++) {
			struct port_s *p = &ctx->ports[i];
			ldms_mval_t rec = ldms_record_array_get_inst(arr, i);

			ok = p->got == ctx->groups;
			if (ok) {
				for (k = 0; k < ctx->nsel; k++)
					ldms_record_set_u64(rec, ctx->mid[k],
							    p->v[ctx->sel[k]]);
				for (k = 0; k < ctx->nvsel; k++)
					for (j = 0; j < ctx->nvls; j++)
						ldms_record_set_u64(rec,
							ctx->vmid[k][j],
							p->vl[j][ctx->vsel[k]]);
			} else {
				p->failures++;
			}
			ldms_record_set_u64(rec, ctx->ok_mid, ok);
			ldms_record_set_u64(rec, ctx->fail_mid, p->failures);
			all_ok &= ok;
		}
	}
	if (!all_ok)
		ctx->failures++;
	if (lid)
		ldms_metric_set_u64(ctx->set, ctx->lid_mid, lid);
	ldms_metric_set_u64(ctx->set, ctx->set_ok_mid, all_ok);
	ldms_metric_set_u64(ctx->set, ctx->set_fail_mid, ctx->failures);
	ldms_metric_set_u64(ctx->set, ctx->usec_mid, usec);
	base_sample_end(base);
	base->set = NULL;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Plugin interface                                                    */
/* ------------------------------------------------------------------ */

static const char *usage(ldmsd_plug_handle_t handle)
{
	return "config name=" SAMP " [ports=<list>] [metrics=<list>]\n"
	       "       [portmap=<file>] [all_ports_set=0|1] [ca=<device>]\n"
	       "       [ca_port=<n>] [lid=<lid>] [timeout_ms=<ms>]\n"
	       "       [retries=<n>] [bundle=<n>] [vls=<list>]\n"
	       "       [vl_metrics=<list>]\n"
	       "       " BASE_CONFIG_USAGE
	       "    ports        Switch ports to query, e.g. 1-48 or 1,3,9-16\n"
	       "                 (PMA port numbers).  Default: the ports in\n"
	       "                 the port map.\n"
	       "    metrics      Counters to collect (default: all), any of\n"
	       "                 PortXmitData PortRcvData PortXmitPkts\n"
	       "                 PortRcvPkts PortMulticastXmitPkts\n"
	       "                 PortMulticastRcvPkts PortXmitWait\n"
	       "                 SwPortCongestion PortRcvFECN PortRcvBECN\n"
	       "                 PortXmitTimeCong PortXmitWastedBW\n"
	       "                 PortXmitWaitData PortRcvBubble PortMarkFECN\n"
	       "                 PortRcvConstraintErrors PortRcvSwitchRelayErrors\n"
	       "                 PortXmitDiscards PortXmitConstraintErrors\n"
	       "                 PortRcvRemotePhysicalErrors\n"
	       "                 LocalLinkIntegrityErrors PortRcvErrors\n"
	       "                 ExcessiveBufferOverruns FMConfigErrors\n"
	       "                 LinkErrorRecovery LinkDowned\n"
	       "                 UncorrectableErrors LinkQualityIndicator\n"
	       "    portmap      File of pma_port,front_panel_name lines\n"
	       "                 (e.g. 25,13A); ports are named by their front\n"
	       "                 panel name, else by their number.\n"
	       "    all_ports_set 1 = one set for the switch, with a record\n"
	       "                 per port; 0 (default) = one set per port.\n"
	       "    ca, ca_port  Local RDMA device and port (default: the\n"
	       "                 first active one).\n"
	       "    lid          LID of the switch (default: the local port's\n"
	       "                 own, i.e. the switch when run on its\n"
	       "                 management controller).\n"
	       "    timeout_ms   Reply timeout of each query (default 500).\n"
	       "    retries      Resends of a query with no reply (default 0).\n"
	       "    bundle       Ports per query, 1-20, read with\n"
	       "                 DataPortCounters (at most 14 per query) and\n"
	       "                 ErrorPortCounters; 0 (default) = PortStatus,\n"
	       "                 one port per query.  Same counters either way.\n"
	       "    vls          VLs whose per-VL counters to collect too,\n"
	       "                 e.g. 0-7,15 (at most 16 of VLs 0-31).\n"
	       "                 Default: none.  Metric names are\n"
	       "                 <counter>_VL<n>, e.g. PortVLXmitWait_VL3.\n"
	       "    vl_metrics   Per-VL counters to collect with vls=\n"
	       "                 (default: all), any of PortVLXmitData\n"
	       "                 PortVLRcvData PortVLXmitPkts PortVLRcvPkts\n"
	       "                 PortVLXmitWait SwPortVLCongestion\n"
	       "                 PortVLRcvFECN PortVLRcvBECN PortVLXmitTimeCong\n"
	       "                 PortVLXmitWastedBW PortVLXmitWaitData\n"
	       "                 PortVLRcvBubble PortVLMarkFECN\n"
	       "                 PortVLXmitDiscards\n"
	       "    Set instance names are <instance>/<port name>, or\n"
	       "    <instance> with all_ports_set=1.  The default schema is\n"
	       "    " SAMP ", or " SAMP "_switch with all_ports_set=1.\n";
}

static int parse_int_attr(opa_pma_ctx_t ctx, struct attr_value_list *avl,
			  const char *name, int def, int min, int max, int *out)
{
	const char *v = av_value(avl, name);
	char *end;
	long l;

	*out = def;
	if (!v)
		return 0;
	errno = 0;
	l = strtol(v, &end, 0);
	if (errno || end == v || *end || l < min || l > max) {
		ovis_log(ctx->log, OVIS_LERROR,
			 SAMP ": invalid %s '%s' (must be %d to %d)\n",
			 name, v, min, max);
		return EINVAL;
	}
	*out = (int)l;
	return 0;
}

static int config(ldmsd_plug_handle_t handle,
		  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	opa_pma_ctx_t ctx = ldmsd_plug_ctxt_get(handle);
	const char *ports, *portmap, *ca;
	char vbuf[3 * OPMA_MAX_VLS + 1], vlbuf[sizeof(vbuf) + 48] = "";
	int rc;

	if (ctx->configured) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": already configured.\n");
		return EBUSY;
	}
	rc = parse_int_attr(ctx, avl, "timeout_ms", DEFAULT_TIMEOUT_MS, 1,
			    60000, &ctx->timeout_ms);
	if (!rc)
		rc = parse_int_attr(ctx, avl, "retries", DEFAULT_RETRIES, 0, 10,
				    &ctx->retries);
	if (!rc)
		rc = parse_int_attr(ctx, avl, "all_ports_set", 0, 0, 1,
				    &ctx->all_ports_set);
	if (!rc)
		rc = parse_int_attr(ctx, avl, "ca_port", 0, 0, 255,
				    &ctx->ca_port);
	if (!rc)
		rc = parse_int_attr(ctx, avl, "lid", 0, 0, 0xffffff, &ctx->lid);
	if (!rc)
		rc = parse_int_attr(ctx, avl, "bundle", 0, 0,
				    OPMA_MAX_ERROR_PORTS, &ctx->bundle);
	if (!rc)
		rc = parse_metrics(ctx, av_value(avl, "metrics"));
	if (!rc)
		rc = parse_vls(ctx, av_value(avl, "vls"));
	if (!rc)
		rc = parse_vl_metrics(ctx, av_value(avl, "vl_metrics"));
	if (rc)
		return rc;
	set_groups(ctx);
	ctx->bundle_off = 0;
	ca = av_value(avl, "ca");
	if (ca && !(ctx->ca = strdup(ca)))
		return ENOMEM;

	portmap = av_value(avl, "portmap");
	if (portmap) {
		rc = parse_portmap(ctx, portmap);
		if (rc)
			goto err;
		if (TAILQ_EMPTY(&ctx->portmap))
			ovis_log(ctx->log, OVIS_LWARNING,
				 SAMP ": no valid entries in portmap '%s'\n",
				 portmap);
	}
	ports = av_value(avl, "ports");
	if (ports)
		rc = parse_ports(ctx, ports);
	else
		rc = ports_from_portmap(ctx);
	if (rc)
		goto err;
	if (!ctx->nports) {
		ovis_log(ctx->log, OVIS_LERROR, SAMP ": no ports to query: give "
			 "ports=<list>, or portmap=<file> with entries\n");
		rc = EINVAL;
		goto err;
	}
	if (ctx->bundle) {
		rc = sort_ports(ctx);
		if (rc)
			goto err;
	}
	rc = alloc_vl_values(ctx);
	if (rc)
		goto err;

	ctx->base = base_config(avl, ldmsd_plug_cfg_name_get(handle),
				ctx->all_ports_set ? SAMP "_switch" : SAMP,
				ctx->log);
	if (!ctx->base) {
		rc = errno ? errno : EINVAL;
		goto err;
	}
	rc = build_schema(ctx);
	if (!rc)
		rc = create_sets(ctx);
	if (rc)
		goto err;

	/* An agent that doesn't answer yet is not an error: sample() retries. */
	ensure_open(ctx);
	if (ctx->nvls) {
		int j, n = 0;

		vbuf[0] = '\0';
		for (j = 0; j < ctx->nvls; j++)
			n += snprintf(vbuf + n, sizeof(vbuf) - n, "%s%d",
				      j ? "," : "", ctx->vls[j]);
		snprintf(vlbuf, sizeof(vlbuf), " and %d per-VL counter(s) of "
			 "VL(s) %s", ctx->nvsel, vbuf);
	}
	if (ctx->bundle) {
		char dbuf[64] = "", ebuf[64] = "";
		int dn = opma_group_max_ports(OPMA_GROUP_DATA,
				ctx->group_vl_mask[OPMA_GROUP_DATA - 1] ?
				ctx->nvls : 0);
		int en = opma_group_max_ports(OPMA_GROUP_ERROR,
				ctx->group_vl_mask[OPMA_GROUP_ERROR - 1] ?
				ctx->nvls : 0);

		if (dn > ctx->bundle)
			dn = ctx->bundle;
		if (en > ctx->bundle)
			en = ctx->bundle;
		if (ctx->groups & OPMA_GROUP_DATA)
			snprintf(dbuf, sizeof(dbuf), " DataPortCounters (%d ports "
				 "per query)", dn);
		if (ctx->groups & OPMA_GROUP_ERROR)
			snprintf(ebuf, sizeof(ebuf), "%s ErrorPortCounters (%d "
				 "ports per query)", *dbuf ? " and" : "", en);
		ovis_log(ctx->log, OVIS_LINFO,
			 SAMP ": collecting %d counter(s)%s of %d port(s) %s, "
			 "with%s%s\n", ctx->nsel, vlbuf, ctx->nports,
			 ctx->all_ports_set ? "into one set" :
			 "into one set per port", dbuf, ebuf);
	} else
		ovis_log(ctx->log, OVIS_LINFO,
			 SAMP ": collecting %d counter(s)%s of %d port(s) %s, "
			 "with PortStatus\n", ctx->nsel, vlbuf, ctx->nports,
			 ctx->all_ports_set ? "into one set" :
			 "into one set per port");
	ctx->configured = 1;
	return 0;
err:
	delete_sets(ctx);
	free_ports(ctx);
	free_portmap(ctx);
	if (ctx->base) {
		base_del(ctx->base);
		ctx->base = NULL;
	}
	free(ctx->ca);
	ctx->ca = NULL;
	return rc;
}

static int constructor(ldmsd_plug_handle_t handle)
{
	opa_pma_ctx_t ctx = calloc(1, sizeof(*ctx));
	if (!ctx)
		return ENOMEM;
	ctx->log = ldmsd_plug_log_get(handle);
	TAILQ_INIT(&ctx->portmap);
	ldmsd_plug_ctxt_set(handle, ctx);
	return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	opa_pma_ctx_t ctx = ldmsd_plug_ctxt_get(handle);

	if (!ctx)
		return;
	close_pma(ctx);
	delete_sets(ctx);
	free_ports(ctx);
	free_portmap(ctx);
	if (ctx->base)
		base_del(ctx->base);
	free(ctx->ca);
	free(ctx);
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
