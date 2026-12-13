/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_GENERAL_H
#define __LUSTRE_GENERAL_H

#include <stdbool.h>
#include "ldms.h"
#include "lustre_shared.h"

#define LUSTRE_GENERAL_MAX_LISTS 4

/*
 * Description of a lustre "general" stats schema, with one metric set
 * per lustre target (mdt, ost, llite).  The schema contains, in order:
 *
 *   component_id (if configured)
 *   anything added by schema_hook
 *   fs_name, <target_type>      (meta)
 *   each entry of each list in u64_lists
 *   the osd fields (filesfree, kbytesfree, etc.) if osd_stats is true
 *
 * The plugin fills in everything but "schema".
 */
struct lustre_general_schema {
	char schema_name[LDMS_SCHEMA_NAME_MAX];
	const char *target_type;   /* e.g. "mdt"; name of the target meta metric */
	/* NULL-terminated array of NULL-terminated lists of metric names */
	const char * const *u64_lists[LUSTRE_GENERAL_MAX_LISTS + 1];
	bool osd_stats;
	/* Optional hooks */
	int (*schema_hook)(ldms_schema_t sch); /* returns 0 or negative errno */
	void (*set_hook)(ldms_set_t set, struct lustre_base *base); /* before publish */
	void (*sample_hook)(ldms_set_t set); /* inside the sample transaction */
	ldms_schema_t schema;
};

int lustre_general_schema_init(struct lustre_general_schema *gs,
			       struct lustre_base *base);
void lustre_general_schema_fini(struct lustre_general_schema *gs,
				struct lustre_base *base);

/* Returns a new published set, or NULL with errno set */
ldms_set_t lustre_general_create(struct lustre_general_schema *gs,
				 struct lustre_base *base,
				 const char *fs_name, const char *target_name);
void lustre_general_destroy(struct lustre_base *base, ldms_set_t set);

/* osd_path is only used if gs->osd_stats is true */
void lustre_general_sample(struct lustre_general_schema *gs,
			   struct lustre_base *base,
			   const char *target_name, const char *stats_path,
			   const char *osd_path, ldms_set_t set);

#endif /* __LUSTRE_GENERAL_H */
