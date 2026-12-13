/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_JOB_STATS_H
#define __LUSTRE_JOB_STATS_H

#include <coll/rbt.h>
#include "ldms.h"
#include "lustre_shared.h"

/*
 * Description of a lustre "job_stats" schema.  The plugin fills in
 * the first three fields; "schema" is managed by the functions below.
 */
struct lustre_job_stats_schema {
	const char *schema_name;   /* e.g. "lustre_mdt_job_stats" */
	const char *target_type;   /* e.g. "mdt"; name of the target meta metric */
	const char * const *u64_entries; /* NULL-terminated list of metric names */
	ldms_schema_t schema;
};

int lustre_job_stats_schema_init(struct lustre_job_stats_schema *jss,
				 struct lustre_base *base);
void lustre_job_stats_schema_fini(struct lustre_job_stats_schema *jss,
				  struct lustre_base *base);

/*
 * Read the job_stats file at "job_stats_path" and update the per-job
 * metric sets in "job_stats_tree" (an rbt initialized with
 * lustre_string_comparator), creating and destroying sets as jobs
 * appear and disappear.
 */
void lustre_job_stats_sample(struct lustre_job_stats_schema *jss,
			     struct lustre_base *base,
			     const char *fs_name, const char *target_name,
			     const char *job_stats_path,
			     struct rbt *job_stats_tree);

/* Destroy all per-job metric sets in "job_stats_tree" */
void lustre_job_stats_destroy(struct lustre_base *base,
			      struct rbt *job_stats_tree);

#endif /* __LUSTRE_JOB_STATS_H */
