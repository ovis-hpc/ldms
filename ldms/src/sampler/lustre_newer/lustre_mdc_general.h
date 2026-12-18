/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 * Copyright 2022 NTESS.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_MDC_GENERAL_H
#define __LUSTRE_MDC_GENERAL_H

#include "ldms.h"
#include "lustre_mdc.h"

int mdc_general_schema_is_initialized(void);
int mdc_general_schema_init(lmdc_context_t ctxt);
void mdc_general_schema_fini(lmdc_context_t ctxt);
/* Returns a new published set, or NULL on failure */
ldms_set_t mdc_general_create(lmdc_context_t ctxt, const char *fs_name,
			      const char *mdc_name);
void mdc_general_sample(lmdc_context_t ctxt, const char *mdc_name,
			const char *md_stats_path, const char *timing_stats_path,
			ldms_set_t set);

#endif /* __LUSTRE_MDC_GENERAL_H */
