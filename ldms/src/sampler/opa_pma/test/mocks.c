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
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "mocks.h"

#define MOCK_PORTS 256

static int open_error, lid = 2, opens, closes, queries;
static int port_rc[MOCK_PORTS], port_queries[MOCK_PORTS];
/* Bundled queries, indexed by group - 1. */
static int bundle_refused, bundle_queries[2], bundle_max[2];
static int bundle_reads[2][MOCK_PORTS];
static uint32_t refused_vls, last_vl_mask, bundle_vl_mask[2];

/* Any non-NULL value: the plugin only passes the handle back. */
static int mock_handle_storage;

void mock_reset(void)
{
	open_error = 0;
	lid = 2;
	opens = closes = queries = 0;
	memset(port_rc, 0, sizeof(port_rc));
	memset(port_queries, 0, sizeof(port_queries));
	bundle_refused = 0;
	memset(bundle_queries, 0, sizeof(bundle_queries));
	memset(bundle_max, 0, sizeof(bundle_max));
	memset(bundle_reads, 0, sizeof(bundle_reads));
	refused_vls = last_vl_mask = 0;
	memset(bundle_vl_mask, 0, sizeof(bundle_vl_mask));
}

uint64_t mock_vl_value(int port, int vl, int c, int n)
{
	return (uint64_t)port * 1000000 + 500000 + (uint64_t)vl * 10000 +
	       (uint64_t)c * 100 + (uint64_t)n;
}

void mock_set_refused_vls(uint32_t mask)
{
	refused_vls = mask;
}

uint32_t mock_last_vl_mask(void)
{
	return last_vl_mask;
}

uint32_t mock_bundle_vl_mask(enum opma_group group)
{
	return bundle_vl_mask[group - 1];
}

/* Fill vl_out[0..] with port \a port's values of the VLs in \a mask, for
 * the per-VL counters of \a group (0: all), the rest 0xdeadbeef. */
static void fill_vls(uint64_t (*vl_out)[OPMA_NVLCOUNTERS], int port,
		     uint32_t mask, int group, int n)
{
	int vl, j = 0, c;

	for (vl = 0; vl < 32; vl++) {
		if (!(mask & (1u << vl)))
			continue;
		for (c = 0; c < OPMA_NVLCOUNTERS; c++)
			vl_out[j][c] = !group || opma_vl_counter_group(c) == group ?
				       mock_vl_value(port, vl, c, n) : 0xdeadbeef;
		j++;
	}
}

void mock_set_bundle_refused(int groups)
{
	bundle_refused = groups;
}

int mock_bundle_queries(enum opma_group group)
{
	return bundle_queries[group - 1];
}

int mock_bundle_max_ports(enum opma_group group)
{
	return bundle_max[group - 1];
}

uint64_t mock_value(int port, int i, int n)
{
	return (uint64_t)port * 1000000 + (uint64_t)i * 1000 + (uint64_t)n;
}

void mock_set_open_error(int err)
{
	open_error = err;
}

void mock_set_port_rc(int port, int rc)
{
	port_rc[port] = rc;
}

void mock_set_lid(int l)
{
	lid = l;
}

int mock_opens(void)
{
	return opens;
}

int mock_closes(void)
{
	return closes;
}

int mock_queries(void)
{
	return queries;
}

int mock_port_queries(int port)
{
	return port_queries[port];
}

opma_t opma_open(ovis_log_t log, const char *ca, int ca_port, int l,
		 int timeout_ms, int retries)
{
	opens++;
	if (open_error) {
		errno = open_error;
		return NULL;
	}
	return (opma_t)&mock_handle_storage;
}

void opma_close(opma_t h)
{
	if (h)
		closes++;
}

int opma_lid(opma_t h)
{
	return lid;
}

const char *opma_ca(opma_t h)
{
	return "mock0";
}

int opma_ca_port(opma_t h)
{
	return 1;
}

int opma_port_status(opma_t h, int port, uint32_t vl_mask,
		     uint64_t out[OPMA_NCOUNTERS],
		     uint64_t (*vl_out)[OPMA_NVLCOUNTERS])
{
	int i;

	if (port < 1 || port >= MOCK_PORTS ||
	    opma_vl_count(vl_mask) > OPMA_MAX_VLS || (vl_mask && !vl_out))
		abort();
	queries++;
	last_vl_mask = vl_mask;
	if (port_rc[port])
		return port_rc[port];
	if (vl_mask & refused_vls)
		return -EINVAL;
	port_queries[port]++;
	for (i = 0; i < OPMA_NCOUNTERS; i++)
		out[i] = mock_value(port, i, port_queries[port]);
	fill_vls(vl_out, port, vl_mask, 0, port_queries[port]);
	return 0;
}

int opma_port_counters(opma_t h, enum opma_group group, uint32_t vl_mask,
		       const int *ports, int n, uint64_t (*out)[OPMA_NCOUNTERS],
		       uint64_t (*vl_out)[OPMA_NVLCOUNTERS])
{
	int g = group - 1, i, j, nvls = opma_vl_count(vl_mask);

	if ((group != OPMA_GROUP_DATA && group != OPMA_GROUP_ERROR) || n < 1 ||
	    nvls > OPMA_MAX_VLS || (nvls && !vl_out) ||
	    n > opma_group_max_ports(group, nvls))
		abort();
	for (i = 0; i < n; i++)
		if (ports[i] < 1 || ports[i] >= MOCK_PORTS ||
		    (i && ports[i] <= ports[i - 1]))
			abort();	/* must be ascending and distinct */
	bundle_queries[g]++;
	if (n > bundle_max[g])
		bundle_max[g] = n;
	bundle_vl_mask[g] = vl_mask;
	if ((bundle_refused & group) || (vl_mask & refused_vls))
		return -EINVAL;
	for (i = 0; i < n; i++)
		if (port_rc[ports[i]])
			return port_rc[ports[i]];
	for (i = 0; i < n; i++) {
		int reads = ++bundle_reads[g][ports[i]];

		for (j = 0; j < OPMA_NCOUNTERS; j++) {
			if (opma_counter_group(j) == group)
				out[i][j] = mock_value(ports[i], j, reads);
			else
				out[i][j] = 0xdeadbeef;	/* must not be used */
		}
		if (nvls)
			fill_vls(vl_out + i * nvls, ports[i], vl_mask, group,
				 reads);
	}
	return 0;
}
