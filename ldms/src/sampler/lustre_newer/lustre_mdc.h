/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 * Copyright 2022 NTESS.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_MDC_H
#define __LUSTRE_MDC_H

#include <stdbool.h>
#include <coll/rbt.h>
#include "ldms.h"
#include "ldmsd.h"
#include "sampler_base.h"
#include "lustre_shared.h"

typedef struct {
	struct lustre_base base;
	struct rbt mdc_tree; /* red-black tree root for mdcs */
	struct base_auth auth;
	int timing; /* 1 means collect timing stats, 0 means do not, -1 means cannot */
	bool auto_reset; /* reset lustre counters that have overflowed */
	/* warn no more than once about each of these conditions */
	bool ops_negative_seen;
	bool timing_negative_seen;
	bool reset_failure_seen;
} *lmdc_context_t;

#endif /* __LUSTRE_MDC_H */
