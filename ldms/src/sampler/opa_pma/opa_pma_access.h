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
 * \file opa_pma_access.h
 * \brief Omni-Path PMA queries for the opa_pma sampler.
 *
 * Reads switch port counters with Omni-Path (STL) PortStatus MADs sent
 * through libibumad.  Everything that touches libibumad lives behind this
 * interface, so that the unit tests can replace it with a mock.
 */
#ifndef __OPA_PMA_ACCESS_H__
#define __OPA_PMA_ACCESS_H__

#include <stdint.h>
#include <ovis_log/ovis_log.h>

/*
 * The values of one PortStatus reply (STL_PORT_STATUS_RSP in opa-ff's
 * stl_pm.h), in reply order.  The names are the sampler's metric names.
 */
#define OPMA_COUNTERS(X)			\
	X(PortXmitData)		/* flits */	\
	X(PortRcvData)		/* flits */	\
	X(PortXmitPkts)				\
	X(PortRcvPkts)				\
	X(PortMulticastXmitPkts)		\
	X(PortMulticastRcvPkts)			\
	X(PortXmitWait)				\
	X(SwPortCongestion)			\
	X(PortRcvFECN)				\
	X(PortRcvBECN)				\
	X(PortXmitTimeCong)			\
	X(PortXmitWastedBW)			\
	X(PortXmitWaitData)			\
	X(PortRcvBubble)			\
	X(PortMarkFECN)				\
	X(PortRcvConstraintErrors)		\
	X(PortRcvSwitchRelayErrors)		\
	X(PortXmitDiscards)			\
	X(PortXmitConstraintErrors)		\
	X(PortRcvRemotePhysicalErrors)		\
	X(LocalLinkIntegrityErrors)		\
	X(PortRcvErrors)			\
	X(ExcessiveBufferOverruns)		\
	X(FMConfigErrors)			\
	X(LinkErrorRecovery)			\
	X(LinkDowned)				\
	X(UncorrectableErrors)			\
	X(LinkQualityIndicator)	/* 0-5, a level, not a counter */

#define OPMA_ENUM(n) OPMA_##n,
enum opma_counter {
	OPMA_COUNTERS(OPMA_ENUM)
	OPMA_NCOUNTERS
};
#undef OPMA_ENUM

/*
 * The per-VL counters of a PortStatus reply (its VLs[] blocks, struct
 * _vls_pctrs in opa-ff's stl_pm.h), in reply order.  The first 13 are also
 * in each DataPortCounters per-VL block, in the same order, and the last
 * is the one ErrorPortCounters per-VL block.  The sampler's metric names
 * are these with "_VL<n>" appended.
 */
#define OPMA_VL_COUNTERS(X)			\
	X(PortVLXmitData)	/* flits */	\
	X(PortVLRcvData)	/* flits */	\
	X(PortVLXmitPkts)			\
	X(PortVLRcvPkts)			\
	X(PortVLXmitWait)			\
	X(SwPortVLCongestion)			\
	X(PortVLRcvFECN)			\
	X(PortVLRcvBECN)			\
	X(PortVLXmitTimeCong)			\
	X(PortVLXmitWastedBW)			\
	X(PortVLXmitWaitData)			\
	X(PortVLRcvBubble)			\
	X(PortVLMarkFECN)			\
	X(PortVLXmitDiscards)

#define OPMA_ENUM(n) OPMA_##n,
enum opma_vl_counter {
	OPMA_VL_COUNTERS(OPMA_ENUM)
	OPMA_NVLCOUNTERS
};
#undef OPMA_ENUM

/*
 * VLSelectMask: bit v selects VL v (0-31).  A reply carries one block of
 * per-VL counters for each selected VL, in ascending VL order; a PortStatus
 * reply has room for at most 16.
 */
#define OPMA_MAX_VLS	16

/** The number of VLs \a vl_mask selects. */
static inline int opma_vl_count(uint32_t vl_mask)
{
	int n = 0;

	for (; vl_mask; vl_mask &= vl_mask - 1)
		n++;
	return n;
}

typedef struct opma_s *opma_t;

/**
 * Open local port \a ca_port of RDMA device \a ca (NULL and 0: the first
 * active one), register for Omni-Path PM MADs, and check with ClassPortInfo
 * that the agent at \a lid answers (\a lid 0: the local port's own LID,
 * which on a switch's management controller is the switch).
 *
 * Returns NULL with errno set on failure: ENODEV (no device or port),
 * EACCES (not root), ENETDOWN (the port has no LID yet), ETIMEDOUT (no
 * reply), EPROTO (the agent rejects Omni-Path PM MADs).
 */
opma_t opma_open(ovis_log_t log, const char *ca, int ca_port, int lid,
		 int timeout_ms, int retries);

void opma_close(opma_t h);

/** The LID being queried, and the local device and port used. */
int opma_lid(opma_t h);
const char *opma_ca(opma_t h);
int opma_ca_port(opma_t h);

/**
 * Read PortStatus of switch port \a port into \a out, and, if \a vl_mask
 * is not 0, the per-VL counters of the VLs it selects into
 * vl_out[0..opma_vl_count(vl_mask)-1], in ascending VL order.
 *
 * Returns 0, or a negative errno: -ETIMEDOUT (no reply), -EINVAL (the
 * agent refused the query, e.g. no such port or VL), -EPROTO (a malformed
 * reply, or one without the VLs asked for), -EIO/-ENODEV (the device
 * failed; close and reopen it), or -EDOM (\a vl_mask selects more than
 * OPMA_MAX_VLS VLs).
 */
int opma_port_status(opma_t h, int port, uint32_t vl_mask,
		     uint64_t out[OPMA_NCOUNTERS],
		     uint64_t (*vl_out)[OPMA_NVLCOUNTERS]);

/*
 * Bundled queries: DataPortCounters and ErrorPortCounters read many ports
 * in one MAD.  Between them they hold the same values as PortStatus; each
 * counter is in exactly one group.
 */
enum opma_group {
	OPMA_GROUP_DATA = 1,	/* the data, packet and congestion counters,
				   and LinkQualityIndicator */
	OPMA_GROUP_ERROR = 2,	/* the error counters */
};
#define OPMA_MAX_DATA_PORTS	14	/* ports per DataPortCounters reply */
#define OPMA_MAX_ERROR_PORTS	20	/* ports per ErrorPortCounters reply */

/** The group (OPMA_GROUP_DATA or OPMA_GROUP_ERROR) holding \a counter. */
static inline enum opma_group opma_counter_group(enum opma_counter counter)
{
	if (counter <= OPMA_PortMarkFECN ||
	    counter == OPMA_LinkQualityIndicator)
		return OPMA_GROUP_DATA;
	return OPMA_GROUP_ERROR;
}

/** The group (OPMA_GROUP_DATA or OPMA_GROUP_ERROR) holding \a vl_counter. */
static inline enum opma_group opma_vl_counter_group(enum opma_vl_counter c)
{
	return c == OPMA_PortVLXmitDiscards ? OPMA_GROUP_ERROR :
	       OPMA_GROUP_DATA;
}

/*
 * The sizes of one port's block in a bundled reply, without and with each
 * VL's counters, and the bytes the blocks share in a MAD (2048 less the
 * 24-byte header and the 40-byte request echo).
 */
#define OPMA_DATA_PORT_SIZE	136
#define OPMA_DATA_VL_SIZE	(13 * 8)
#define OPMA_ERROR_PORT_SIZE	96
#define OPMA_ERROR_VL_SIZE	8
#define OPMA_PORTS_SPACE	(2048 - 24 - 40)

/**
 * The most ports one query of \a group can read, with the per-VL counters
 * of \a nvls VLs per port (0: none).
 */
static inline int opma_group_max_ports(enum opma_group group, int nvls)
{
	/* At least 1 for nvls <= OPMA_MAX_VLS (checked in opa_pma_access.c). */
	return group == OPMA_GROUP_DATA ?
	       OPMA_PORTS_SPACE / (OPMA_DATA_PORT_SIZE + nvls * OPMA_DATA_VL_SIZE) :
	       OPMA_PORTS_SPACE / (OPMA_ERROR_PORT_SIZE + nvls * OPMA_ERROR_VL_SIZE);
}

/**
 * Read the counters of \a group for switch ports ports[0..n-1] with one
 * query.  The ports must be ascending and distinct, and n at most
 * opma_group_max_ports(group, opma_vl_count(vl_mask)).  Only the group's
 * counters are written, to out[i] for ports[i].  If \a vl_mask is not 0,
 * the group's per-VL counters of the VLs it selects are written too, to
 * vl_out[i * nvls + j] for ports[i] and the j-th selected VL (ascending),
 * where nvls = opma_vl_count(vl_mask).
 *
 * Returns 0, or a negative errno as opma_port_status() does: -ETIMEDOUT,
 * -EINVAL (the agent refused the query: an attribute it doesn't support,
 * or a port or VL it doesn't have), -EPROTO, -EIO/-ENODEV; or -EDOM if the
 * arguments are invalid.
 */
int opma_port_counters(opma_t h, enum opma_group group, uint32_t vl_mask,
		       const int *ports, int n, uint64_t (*out)[OPMA_NCOUNTERS],
		       uint64_t (*vl_out)[OPMA_NVLCOUNTERS]);

#endif /* __OPA_PMA_ACCESS_H__ */
