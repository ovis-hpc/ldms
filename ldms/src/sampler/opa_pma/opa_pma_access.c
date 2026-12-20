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
 * \file opa_pma_access.c
 * \brief libibumad implementation of opa_pma_access.h.
 *
 * This is the only file in the opa_pma sampler that includes
 * <infiniband/umad.h>.  It sends Omni-Path performance management MADs
 * (class 0x04, class version 0x80) through /dev/infiniband/umadN.  It only
 * reads: it never sends ClearPortStatus.
 *
 * The message formats are from the Omni-Path FastFabric (opa-ff) source:
 *   IbAccess/Common/Inc/stl_pm.h         STL_PORT_STATUS_REQ/RSP,
 *                                        STL_DATA_PORT_COUNTERS_REQ/RSP,
 *                                        STL_ERROR_PORT_COUNTERS_REQ/RSP
 *   IbAccess/Common/Inc/stl_mad_types.h  STL_CLASS_PORT_INFO
 *   IbaTools/opasmaquery/pma.c           how opapmaquery builds requests
 *   opamgt/src/opamgt.c                  umad registration, padding, pkeys
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <infiniband/umad.h>
#include "opa_pma_access.h"

#define SAMP "opa_pma"

/* From opa-ff: ib_mad.h, stl_mad_types.h, stl_pm.h, ib_types.h */
#define MCLASS_PERF			0x04
#define STL_BASE_VERSION		0x80
#define STL_PM_CLASS_VERSION		0x80
#define MMTHD_GET			0x01
#define MMTHD_GET_RESP			0x81
#define STL_PM_ATTRIB_ID_CLASS_PORTINFO	0x0001
#define STL_PM_ATTRIB_ID_PORT_STATUS	0x0040
#define QP1_WELL_KNOWN_Q_KEY		0x80010000U
#define STL_MAD_BLOCK_SIZE		2048
#define MAD_HDR_SIZE			24	/* STL_GS_HDRSIZE */
#define MGMT_PKEY_FULL			0xffff
#define MGMT_PKEY_LIMITED		0x7fff
#define MAD_STATUS_BAD_VERSION		0x0004	/* unsupported class/version */

/* PortStatus request: PortNumber, 3 reserved bytes, VLSelectMask */
#define PORT_STATUS_REQ_SIZE		8
/* PortStatus reply without per-VL counters (VLSelectMask 0) */
#define PORT_STATUS_RSP_SIZE		216
/* In the reply: PortNumber, 3 reserved bytes, the VLSelectMask echoed at 4,
 * 24 u64 counters at 8 + 8*i, then LinkErrorRecovery (u32) at 200,
 * LinkDowned (u32) at 204, UncorrectableErrors (u8) at 208, LinkQuality-
 * Indicator in the low 3 bits of the byte at 209, and 6 reserved bytes.
 * Then one 112-byte block per selected VL, in ascending VL order: the 14
 * per-VL u64 counters, in OPMA_VL_COUNTERS order. */
#define PORT_STATUS_NU64		24
#define PORT_STATUS_VL_SIZE		(OPMA_NVLCOUNTERS * 8)
_Static_assert(PORT_STATUS_RSP_SIZE + OPMA_MAX_VLS * PORT_STATUS_VL_SIZE <=
	       STL_MAD_BLOCK_SIZE - MAD_HDR_SIZE,
	       "OPMA_MAX_VLS VLs must fit a PortStatus reply");
_Static_assert(OPMA_LinkErrorRecovery == PORT_STATUS_NU64,
	       "OPMA_COUNTERS must list the 24 u64 counters first, in order");

/*
 * DataPortCounters and ErrorPortCounters requests: PortSelectMask[4] (a
 * 256-bit mask, port 0 in the lowest bit of the last word), VLSelectMask,
 * and 4 more bytes (resolution fields, or reserved), all 0 but the mask.
 * The attribute modifier holds the number of ports in bits 31-24.  The
 * reply echoes these 40 bytes, followed by one block per selected port in
 * ascending port order, each followed by one block per VL selected by
 * VLSelectMask, in ascending VL order:
 *
 * DataPortCounters, 136 bytes: PortNumber, 3 reserved bytes, then a u32
 * with LinkQualityIndicator in its low 3 bits; then PortXmitData ..
 * PortMarkFECN (15 u64, in OPMA_COUNTERS order) and PortErrorCounterSummary.
 * Per VL, 104 bytes: PortVLXmitData .. PortVLMarkFECN (13 u64, in
 * OPMA_VL_COUNTERS order).
 *
 * ErrorPortCounters, 96 bytes: PortNumber, 7 reserved bytes; then
 * PortRcvConstraintErrors .. FMConfigErrors (9 u64, in OPMA_COUNTERS order),
 * LinkErrorRecovery (u32) at 80, LinkDowned (u32) at 84,
 * UncorrectableErrors (u8) at 88 and 7 reserved bytes.  Per VL, 8 bytes:
 * PortVLXmitDiscards.
 */
#define STL_PM_ATTRIB_ID_DATA_PORT_COUNTERS	0x0042
#define STL_PM_ATTRIB_ID_ERROR_PORT_COUNTERS	0x0043
#define PORTS_REQ_SIZE			40
#define DATA_PORT_SIZE			OPMA_DATA_PORT_SIZE
#define ERROR_PORT_SIZE			OPMA_ERROR_PORT_SIZE
#define PORTS_PER_MAD(size) \
	((STL_MAD_BLOCK_SIZE - MAD_HDR_SIZE - PORTS_REQ_SIZE) / (size))
_Static_assert(OPMA_PORTS_SPACE ==
	       STL_MAD_BLOCK_SIZE - MAD_HDR_SIZE - PORTS_REQ_SIZE,
	       "OPMA_PORTS_SPACE must match the MAD size");
_Static_assert(PORTS_PER_MAD(DATA_PORT_SIZE + OPMA_MAX_VLS *
			     OPMA_DATA_VL_SIZE) >= 1,
	       "one port with OPMA_MAX_VLS VLs must fit a DataPortCounters reply");
#define DATA_VL_FIRST	OPMA_PortVLXmitData
#define DATA_VL_LAST	OPMA_PortVLMarkFECN
_Static_assert(OPMA_DATA_VL_SIZE == (DATA_VL_LAST - DATA_VL_FIRST + 1) * 8 &&
	       OPMA_PortVLXmitDiscards == DATA_VL_LAST + 1 &&
	       OPMA_NVLCOUNTERS == DATA_VL_LAST + 2,
	       "OPMA_VL_COUNTERS must keep the data VL counters first, in order");
_Static_assert(PORTS_PER_MAD(DATA_PORT_SIZE) == OPMA_MAX_DATA_PORTS,
	       "OPMA_MAX_DATA_PORTS must match the reply size");
_Static_assert(PORTS_PER_MAD(ERROR_PORT_SIZE) == OPMA_MAX_ERROR_PORTS,
	       "OPMA_MAX_ERROR_PORTS must match the reply size");
#define DATA_FIRST	OPMA_PortXmitData
#define DATA_LAST	OPMA_PortMarkFECN
#define ERROR_FIRST	OPMA_PortRcvConstraintErrors
#define ERROR_LAST	OPMA_FMConfigErrors
_Static_assert(DATA_LAST + 1 == ERROR_FIRST &&
	       ERROR_LAST + 1 == OPMA_LinkErrorRecovery,
	       "OPMA_COUNTERS must keep the data and error counters in order");

struct opma_s {
	ovis_log_t log;
	int fd, agent;
	char ca[UMAD_CA_NAME_LEN];
	int ca_port;
	int lid, sl, pkey_index;
	int timeout_ms, retries;
	uint32_t tid;
	void *sbuf, *rbuf;	/* umad buffers: umad_size() + 2048 bytes */
	int vl_mask_warned;	/* logged a reply without the VLs asked for */
};

static uint16_t get_be16(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t get_be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
	       (uint32_t)p[2] << 8 | p[3];
}

static uint64_t get_be64(const uint8_t *p)
{
	return (uint64_t)get_be32(p) << 32 | get_be32(p + 4);
}

static void put_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v)
{
	put_be32(p, (uint32_t)(v >> 32));
	put_be32(p + 4, (uint32_t)v);
}

/* 64-bit: a 32-bit long of milliseconds overflows after 24 days uptime. */
static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/*
 * Send one Get and wait for its reply.  On success returns 0, with *rmad
 * pointing at the reply MAD (in h->rbuf) and *rlen its length.  Returns
 * -ETIMEDOUT (no reply), -EINVAL (the agent answered with an error
 * status, stored in *mad_status), or -EIO (the device failed).
 */
static int pma_get(opma_t h, uint16_t attr, uint32_t attrmod,
		   const uint8_t *req, size_t req_len, uint8_t **rmad,
		   int *rlen, uint16_t *mad_status)
{
	uint8_t *mad = umad_get_mad(h->sbuf), *r;
	size_t send_len = MAD_HDR_SIZE + req_len;
	uint32_t tid = ++h->tid;
	int64_t deadline;
	int len, status;

	/* umad requires outgoing MADs of more than 36 bytes (as libopamgt). */
	send_len = ((send_len < 36 ? 36 : send_len) + 7) & ~(size_t)7;

	memset(h->sbuf, 0, umad_size() + STL_MAD_BLOCK_SIZE);
	mad[0] = STL_BASE_VERSION;
	mad[1] = MCLASS_PERF;
	mad[2] = STL_PM_CLASS_VERSION;
	mad[3] = MMTHD_GET;
	/* status (4-5) and reserved (6-7) are 0 */
	put_be64(mad + 8, tid);		/* the kernel sets the upper 32 bits */
	put_be16(mad + 16, attr);
	put_be32(mad + 20, attrmod);
	if (req_len)
		memcpy(mad + MAD_HDR_SIZE, req, req_len);
	umad_set_pkey(h->sbuf, h->pkey_index);
	umad_set_addr(h->sbuf, h->lid, 1, h->sl, (int)QP1_WELL_KNOWN_Q_KEY);

	if (umad_send(h->fd, h->agent, h->sbuf, (int)send_len, h->timeout_ms,
		      h->retries) < 0) {
		ovis_log(h->log, OVIS_LDEBUG, SAMP ": umad_send failed: %s\n",
			 strerror(errno));
		return -EIO;
	}
	/*
	 * The kernel retries and times out the send itself, and then returns
	 * the request with a status; the extra second only guards against a
	 * kernel that never does.
	 */
	deadline = now_ms() + (int64_t)h->timeout_ms * (h->retries + 1) + 1000;
	for (;;) {
		int64_t left = deadline - now_ms();

		if (left <= 0)
			return -ETIMEDOUT;
		len = STL_MAD_BLOCK_SIZE;
		if (umad_recv(h->fd, h->rbuf, &len, (int)left) < 0) {
			if (errno == ETIMEDOUT || errno == EAGAIN)
				return -ETIMEDOUT;
			ovis_log(h->log, OVIS_LDEBUG,
				 SAMP ": umad_recv failed: %s\n", strerror(errno));
			return -EIO;
		}
		r = umad_get_mad(h->rbuf);
		status = umad_status(h->rbuf);
		if (status) {
			/* A send that got no reply; is it this one? */
			if (get_be32(r + 12) == tid)
				return -ETIMEDOUT;
			continue;	/* a late failure of an earlier query */
		}
		if (get_be32(r + 12) != tid || r[3] != MMTHD_GET_RESP ||
		    get_be16(r + 16) != attr)
			continue;	/* a late reply to an earlier query */
		break;
	}
	*mad_status = get_be16(r + 4);
	if (*mad_status)
		return -EINVAL;
	*rmad = r;
	*rlen = len;
	return 0;
}

/* Pick the full management pkey, else the limited one (as libopamgt). */
static int find_mgmt_pkey(const umad_port_t *up)
{
	int i, limited = -1;

	for (i = 0; i < (int)up->pkeys_size; i++) {
		if (up->pkeys[i] == MGMT_PKEY_FULL)
			return i;
		if (up->pkeys[i] == MGMT_PKEY_LIMITED && limited < 0)
			limited = i;
	}
	return limited;
}

void opma_close(opma_t h)
{
	if (!h)
		return;
	if (h->fd >= 0) {
		if (h->agent >= 0)
			umad_unregister(h->fd, h->agent);
		umad_close_port(h->fd);
	}
	free(h->sbuf);
	free(h->rbuf);
	free(h);
}

opma_t opma_open(ovis_log_t log, const char *ca, int ca_port, int lid,
		 int timeout_ms, int retries)
{
	struct umad_reg_attr reg;
	umad_port_t up;
	opma_t h;
	uint8_t *rmad;
	uint16_t mst;
	uint32_t aid;
	int rc, len, err = ENODEV;

	if (umad_init() < 0) {
		ovis_log(log, OVIS_LDEBUG, SAMP ": umad_init failed: is the "
			 "ib_umad module loaded?\n");
		errno = ENODEV;
		return NULL;
	}
	if (umad_get_port(ca, ca_port, &up) < 0) {
		ovis_log(log, OVIS_LDEBUG, SAMP ": no local RDMA port %s:%d\n",
			 ca ? ca : "(first)", ca_port);
		errno = ENODEV;
		return NULL;
	}
	h = calloc(1, sizeof(*h));
	if (!h) {
		umad_release_port(&up);
		errno = ENOMEM;
		return NULL;
	}
	h->log = log;
	h->fd = h->agent = -1;
	snprintf(h->ca, sizeof(h->ca), "%s", up.ca_name);
	h->ca_port = up.portnum;
	h->lid = lid > 0 ? lid : (int)up.base_lid;
	h->sl = (int)up.sm_sl;
	h->pkey_index = find_mgmt_pkey(&up);
	h->timeout_ms = timeout_ms;
	h->retries = retries;
	if (h->pkey_index >= 0 && up.pkeys[h->pkey_index] == MGMT_PKEY_LIMITED &&
	    h->lid != (int)up.base_lid)
		ovis_log(log, OVIS_LWARNING, SAMP ": %s port %d has only the "
			 "limited management pkey, which normally works only for "
			 "queries of its own LID (%u), not LID %d\n", h->ca,
			 h->ca_port, up.base_lid, h->lid);
	umad_release_port(&up);

	if (h->lid <= 0) {
		ovis_log(log, OVIS_LDEBUG, SAMP ": %s port %d has no LID yet\n",
			 h->ca, h->ca_port);
		err = ENETDOWN;
		goto err;
	}
	if (h->pkey_index < 0) {
		ovis_log(log, OVIS_LERROR, SAMP ": %s port %d has neither "
			 "management pkey (0x%04x or 0x%04x)\n", h->ca,
			 h->ca_port, MGMT_PKEY_FULL, MGMT_PKEY_LIMITED);
		err = EACCES;
		goto err;
	}
	h->fd = umad_open_port(h->ca, h->ca_port);
	if (h->fd < 0) {
		ovis_log(log, OVIS_LDEBUG, SAMP ": cannot open %s port %d: %s\n",
			 h->ca, h->ca_port, strerror(-h->fd));
		h->fd = -1;
		err = EACCES;
		goto err;
	}
	/* Register for the Omni-Path PM class version, as libopamgt does. */
	memset(&reg, 0, sizeof(reg));
	reg.mgmt_class = MCLASS_PERF;
	reg.mgmt_class_version = STL_PM_CLASS_VERSION;
	reg.rmpp_version = 0;
	rc = umad_register2(h->fd, &reg, &aid);
	if (rc) {
		ovis_log(log, OVIS_LERROR, SAMP ": cannot register for MAD class "
			 "0x%02x version 0x%02x on %s: %s\n", MCLASS_PERF,
			 STL_PM_CLASS_VERSION, h->ca, strerror(rc));
		err = EPROTO;
		goto err;
	}
	h->agent = (int)aid;
	h->sbuf = calloc(1, umad_size() + STL_MAD_BLOCK_SIZE);
	h->rbuf = calloc(1, umad_size() + STL_MAD_BLOCK_SIZE);
	if (!h->sbuf || !h->rbuf) {
		err = ENOMEM;
		goto err;
	}

	/* Does the agent answer Omni-Path performance MADs? */
	rc = pma_get(h, STL_PM_ATTRIB_ID_CLASS_PORTINFO, 0, NULL, 0, &rmad,
		     &len, &mst);
	if (rc == -EINVAL) {
		ovis_log(log, OVIS_LERROR, SAMP ": the agent at LID %d returned "
			 "MAD status 0x%04x to ClassPortInfo%s\n", h->lid, mst,
			 mst == MAD_STATUS_BAD_VERSION ? " (it does not take "
			 "Omni-Path PM MADs)" : "");
		err = EPROTO;
		goto err;
	}
	if (rc) {
		ovis_log(log, OVIS_LDEBUG, SAMP ": no ClassPortInfo reply from "
			 "LID %d\n", h->lid);
		err = rc == -ETIMEDOUT ? ETIMEDOUT : EIO;
		goto err;
	}
	if (len >= MAD_HDR_SIZE + 8) {
		const uint8_t *d = rmad + MAD_HDR_SIZE;
		ovis_log(log, OVIS_LINFO, SAMP ": PMA at LID %d (via %s port %d): "
			 "base version 0x%02x, class version 0x%02x, CapMask "
			 "0x%04x\n", h->lid, h->ca, h->ca_port, d[0], d[1],
			 get_be16(d + 2));
	}
	return h;
err:
	opma_close(h);
	errno = err;
	return NULL;
}

int opma_lid(opma_t h)
{
	return h->lid;
}

const char *opma_ca(opma_t h)
{
	return h->ca;
}

int opma_ca_port(opma_t h)
{
	return h->ca_port;
}

/*
 * Check that a reply echoes the VLSelectMask asked for (an agent that left
 * some VLs out would shift the blocks).  Logs the first mismatch as a
 * warning, later ones at debug level.  Returns 0 or -EPROTO.
 */
static int check_vl_mask(opma_t h, const char *what, uint32_t asked,
			 uint32_t got)
{
	if (got == asked)
		return 0;
	ovis_log(h->log, h->vl_mask_warned ? OVIS_LDEBUG : OVIS_LWARNING,
		 SAMP ": %s reply has VLSelectMask 0x%08x, not the 0x%08x "
		 "asked for (does the agent have those VLs?); counting the "
		 "query as failed\n", what, got, asked);
	h->vl_mask_warned = 1;
	return -EPROTO;
}

int opma_port_status(opma_t h, int port, uint32_t vl_mask,
		     uint64_t out[OPMA_NCOUNTERS],
		     uint64_t (*vl_out)[OPMA_NVLCOUNTERS])
{
	uint8_t req[PORT_STATUS_REQ_SIZE] = { 0 }, *rmad;
	const uint8_t *d, *v;
	uint16_t mst;
	int i, j, rc, len, nvls = opma_vl_count(vl_mask);

	if (nvls > OPMA_MAX_VLS || (nvls && !vl_out))
		return -EDOM;
	req[0] = (uint8_t)port;		/* PortNumber */
	put_be32(req + 4, vl_mask);	/* VLSelectMask: 0 = no per-VL counters */
	rc = pma_get(h, STL_PM_ATTRIB_ID_PORT_STATUS, 0x01000000, req,
		     sizeof(req), &rmad, &len, &mst);
	if (rc == -EINVAL)
		ovis_log(h->log, OVIS_LDEBUG, SAMP ": PortStatus of port %d "
			 "(VLSelectMask 0x%08x): MAD status 0x%04x\n", port,
			 vl_mask, mst);
	if (rc)
		return rc;
	d = rmad + MAD_HDR_SIZE;
	if (len < MAD_HDR_SIZE + PORT_STATUS_RSP_SIZE || d[0] != port) {
		ovis_log(h->log, OVIS_LDEBUG, SAMP ": PortStatus of port %d: "
			 "unexpected reply (%d bytes, port %u)\n", port, len, d[0]);
		return -EPROTO;
	}
	if (nvls) {
		rc = check_vl_mask(h, "PortStatus", vl_mask, get_be32(d + 4));
		if (rc)
			return rc;
		if (len < MAD_HDR_SIZE + PORT_STATUS_RSP_SIZE +
			  nvls * PORT_STATUS_VL_SIZE) {
			ovis_log(h->log, OVIS_LDEBUG, SAMP ": PortStatus of port "
				 "%d: reply of %d bytes is too short for %d VLs\n",
				 port, len, nvls);
			return -EPROTO;
		}
	}
	for (i = 0; i < PORT_STATUS_NU64; i++)
		out[i] = get_be64(d + 8 + 8 * i);
	out[OPMA_LinkErrorRecovery] = get_be32(d + 200);
	out[OPMA_LinkDowned] = get_be32(d + 204);
	out[OPMA_UncorrectableErrors] = d[208];
	out[OPMA_LinkQualityIndicator] = d[209] & 0x7;
	for (j = 0; j < nvls; j++) {
		v = d + PORT_STATUS_RSP_SIZE + j * PORT_STATUS_VL_SIZE;
		for (i = 0; i < OPMA_NVLCOUNTERS; i++)
			vl_out[j][i] = get_be64(v + 8 * i);
	}
	return 0;
}

int opma_port_counters(opma_t h, enum opma_group group, uint32_t vl_mask,
		       const int *ports, int n, uint64_t (*out)[OPMA_NCOUNTERS],
		       uint64_t (*vl_out)[OPMA_NVLCOUNTERS])
{
	int is_data = group == OPMA_GROUP_DATA;
	const char *what = is_data ? "DataPortCounters" : "ErrorPortCounters";
	uint16_t attr = is_data ? STL_PM_ATTRIB_ID_DATA_PORT_COUNTERS :
				  STL_PM_ATTRIB_ID_ERROR_PORT_COUNTERS;
	int nvls = opma_vl_count(vl_mask);
	size_t base = is_data ? DATA_PORT_SIZE : ERROR_PORT_SIZE;
	size_t vlsize = is_data ? OPMA_DATA_VL_SIZE : OPMA_ERROR_VL_SIZE;
	size_t psize = base + nvls * vlsize;
	uint8_t req[PORTS_REQ_SIZE] = { 0 }, *rmad;
	const uint8_t *b, *v;
	uint16_t mst;
	int i, j, k, rc, len;

	if ((group != OPMA_GROUP_DATA && group != OPMA_GROUP_ERROR) ||
	    nvls > OPMA_MAX_VLS || (nvls && !vl_out) || n < 1 ||
	    n > opma_group_max_ports(group, nvls))
		return -EDOM;
	for (i = 0; i < n; i++) {
		if (ports[i] < 1 || ports[i] > 254 ||
		    (i && ports[i] <= ports[i - 1]))
			return -EDOM;
		req[31 - ports[i] / 8] |= (uint8_t)(1u << (ports[i] % 8));
	}
	put_be32(req + 32, vl_mask);	/* VLSelectMask */
	rc = pma_get(h, attr, (uint32_t)n << 24, req, sizeof(req), &rmad, &len,
		     &mst);
	if (rc == -EINVAL)
		ovis_log(h->log, OVIS_LDEBUG, SAMP ": %s of ports %d-%d "
			 "(VLSelectMask 0x%08x): MAD status 0x%04x\n", what,
			 ports[0], ports[n - 1], vl_mask, mst);
	if (rc)
		return rc;
	if ((size_t)len < MAD_HDR_SIZE + PORTS_REQ_SIZE + n * psize) {
		ovis_log(h->log, OVIS_LDEBUG, SAMP ": %s of %d ports: reply of "
			 "%d bytes is too short\n", what, n, len);
		return -EPROTO;
	}
	if (nvls) {
		rc = check_vl_mask(h, what, vl_mask,
				   get_be32(rmad + MAD_HDR_SIZE + 32));
		if (rc)
			return rc;
	}
	b = rmad + MAD_HDR_SIZE + PORTS_REQ_SIZE;
	for (i = 0; i < n; i++, b += psize) {
		if (b[0] != ports[i]) {
			ovis_log(h->log, OVIS_LDEBUG, SAMP ": %s: block %d is for "
				 "port %u, expected port %d\n", what, i, b[0],
				 ports[i]);
			return -EPROTO;
		}
		if (is_data) {
			for (j = DATA_FIRST; j <= DATA_LAST; j++)
				out[i][j] = get_be64(b + 8 + 8 * (j - DATA_FIRST));
			out[i][OPMA_LinkQualityIndicator] = b[7] & 0x7;
		} else {
			for (j = ERROR_FIRST; j <= ERROR_LAST; j++)
				out[i][j] = get_be64(b + 8 + 8 * (j - ERROR_FIRST));
			out[i][OPMA_LinkErrorRecovery] = get_be32(b + 80);
			out[i][OPMA_LinkDowned] = get_be32(b + 84);
			out[i][OPMA_UncorrectableErrors] = b[88];
		}
		for (k = 0; k < nvls; k++) {
			uint64_t *vo = vl_out[i * nvls + k];

			v = b + base + k * vlsize;
			if (is_data) {
				for (j = DATA_VL_FIRST; j <= DATA_VL_LAST; j++)
					vo[j] = get_be64(v + 8 * (j - DATA_VL_FIRST));
			} else {
				vo[OPMA_PortVLXmitDiscards] = get_be64(v);
			}
		}
	}
	return 0;
}
