/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_MDT_H
#define __LUSTRE_MDT_H

#include <coll/rbt.h>
#include "ldms.h"
#include "ldmsd.h"
#include "lustre_shared.h"

typedef struct {
	bool general_stats_enabled;
	bool job_stats_enabled;
	struct lustre_base base;
	struct rbt mdt_tree; /* red-black tree root for mdts */
} *lm_context_t;

#endif /* __LUSTRE_MDT_H */
