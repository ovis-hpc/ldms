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
 * \file mocks.h
 * \brief A pretend switch PMA for the opa_pma sampler tests.
 *
 * Implements opa_pma_access.h without libibumad.  Port \a p reports
 * counter \a i as mock_value(p, i, n), where n is the number of
 * PortStatus queries of that port so far (or, for a bundled query, the
 * number of bundled reads of that port's group), unless a failure is set.
 * Per-VL counter \a c of VL \a vl is mock_vl_value(p, vl, c, n).
 * A bundled query that includes a failing port fails as a whole, and one
 * that breaks the rules of opma_port_counters() aborts the test.
 */
#ifndef __OPA_PMA_MOCKS_H__
#define __OPA_PMA_MOCKS_H__

#include "opa_pma_access.h"

/** Forget failures, counts and the open error. */
void mock_reset(void);

/** The value port \a port reports for counter \a i on its \a n th query. */
uint64_t mock_value(int port, int i, int n);

/** The value port \a port reports for per-VL counter \a c of VL \a vl. */
uint64_t mock_vl_value(int port, int vl, int c, int n);

/** Make queries asking for any VL in \a mask be refused (-EINVAL). */
void mock_set_refused_vls(uint32_t mask);

/** The VLSelectMask of the last PortStatus query, and of the last bundled
 * query of \a group. */
uint32_t mock_last_vl_mask(void);
uint32_t mock_bundle_vl_mask(enum opma_group group);

/** Make opma_open() fail with \a err (an errno); 0 makes it succeed. */
void mock_set_open_error(int err);

/** Make queries of \a port return \a rc (e.g. -ETIMEDOUT); 0 clears it. */
void mock_set_port_rc(int port, int rc);

/** The LID opma_lid() reports (default 2). */
void mock_set_lid(int lid);

/** Calls of opma_open() and opma_close(), and PortStatus queries. */
int mock_opens(void);
int mock_closes(void);
int mock_queries(void);

/** Queries of one port. */
int mock_port_queries(int port);

/** Make bundled queries of the OPMA_GROUP_* bits \a groups be refused. */
void mock_set_bundle_refused(int groups);

/** Bundled queries of \a group, and the most ports one of them asked for. */
int mock_bundle_queries(enum opma_group group);
int mock_bundle_max_ports(enum opma_group group);

#endif /* __OPA_PMA_MOCKS_H__ */
