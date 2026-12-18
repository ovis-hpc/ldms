/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_LLITE_H
#define __LUSTRE_LLITE_H

#include "ldms.h"
#include "ldmsd.h"
#include "lustre_shared.h"
#include "sampler_base.h"

#define EXTRA215 0x1
#define EXTRATIMES 0x2

typedef struct {
	struct lustre_base base;
	struct rbt llite_tree; /* red-black tree root for llites */
	char *test_path;
	int schema_extras;
	struct base_auth auth;
} *lc_context_t;
#endif /* __LUSTRE_LLITE_H */
