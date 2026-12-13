/* -*- c-basic-offset: 8 -*- */
/* Copyright 2025 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_SHARED_H
#define __LUSTRE_SHARED_H

#include <stdbool.h>
#include <coll/rbt.h>
#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "comp_id_helper.h"

#define MAXNAMESIZE 64

/*
 * State common to every lustre sampler plugin instance.  Each plugin
 * embeds this in its own context structure.
 */
struct lustre_base {
	ovis_log_t log; /* owned by ldmsd, we do not free the log */
	char *cfg_name;
	struct comp_id_data cid;
	char producer_name[LDMS_PRODUCER_NAME_MAX];
	bool dir_open_failure_logged; /* see lustre_targets_refresh() */
};

/* Initialize "base" for the plugin instance "handle".  Returns 0 or errno. */
int lustre_base_init(struct lustre_base *base, ldmsd_plug_handle_t handle);
void lustre_base_fini(struct lustre_base *base);
/* Handle the producer= and component_id= config options. Returns 0 or errno. */
int lustre_base_config(struct lustre_base *base, struct attr_value_list *avl);

/* rbt comparator for trees keyed by strings */
int lustre_string_comparator(void *a, const void *b);

/* Deregister, unpublish and delete a metric set */
void lustre_set_destroy(ldms_set_t set, const char *cfg_name);

/*
 * Find the osd directory that should contain simple stats files such
 * as "kbytesfree".
 *
 * Returns strdup'ed string or NULL.  Caller must free.
 */
char *lustre_osd_dir_find(const char * const *paths, const char *component_name, ovis_log_t log);

int lustre_stats_file_sample(const char *stats_path,
			     ldms_set_t metric_set,
			     ovis_log_t log);

uint64_t lustre_file_read_uint64_t(const char *dir, const char *file, ovis_log_t log);

/*
 * Strip surrounding double-quotes from the "name", and convert any
 * other banned characters into underscores. Changes will be made to the
 * "name" string in-place.
 */
void sanitize_job_id_str(char name[]);

#endif
