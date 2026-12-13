/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#ifndef __LUSTRE_TARGET_H
#define __LUSTRE_TARGET_H

#include <coll/rbt.h>
#include "ldms.h"
#include "lustre_shared.h"

/*
 * A lustre target (mdt, ost, or llite) found as a subdirectory of a
 * lustre proc/sys/debugfs directory, e.g. /proc/fs/lustre/mdt/fsA-MDT0000.
 */
struct lustre_target {
	char *name;           /* directory name, e.g. "fsA-MDT0000" */
	char *fs_name;        /* filesystem name, e.g. "fsA" */
	char *path;           /* full path of the target directory */
	char *stats_path;     /* path of the target's stats file */
	char *job_stats_path; /* only used by server targets */
	char *osd_path;       /* only used by server targets */
	char *timing_stats_path; /* only used by lustre_mdc */
	ldms_set_t general_metric_set;
	struct rbt job_stats; /* key is jobid; only used by server targets */
	struct rbn tree_node; /* key is name */
};

/*
 * Allocate a target, filling in name, fs_name, path and stats_path
 * (basedir/name/stats_file).  The job_stats tree is initialized empty.
 * Returns NULL on failure.
 */
struct lustre_target *lustre_target_alloc(struct lustre_base *base,
					  const char *name,
					  const char *basedir,
					  const char *stats_file);
/* Free a target allocated with lustre_target_alloc(), and its strings */
void lustre_target_free(struct lustre_target *target);

typedef struct lustre_target *(*lustre_target_create_fn)(const char *name,
							 const char *basedir,
							 void *arg);
typedef void (*lustre_target_destroy_fn)(struct lustre_target *target,
					 void *arg);

/*
 * List the subdirectories of "dirpath", and update "tree" so that it
 * contains exactly one lustre_target for each of them: targets that
 * we already have are kept, new ones are created with create_fn(), and
 * targets whose directory no longer exists are destroyed with
 * destroy_fn().
 *
 * A target that create_fn() fails to create is skipped, and creation
 * will be retried on the next refresh.
 *
 * If "dirpath" cannot be opened the tree is left unchanged.  That is
 * logged once, and not again until the directory has been opened
 * successfully.
 */
void lustre_targets_refresh(struct lustre_base *base,
			    struct rbt *tree, const char *dirpath,
			   lustre_target_create_fn create_fn,
			   lustre_target_destroy_fn destroy_fn,
			   void *arg);

/* Destroy every target in "tree" with destroy_fn() */
void lustre_targets_destroy(struct rbt *tree,
			    lustre_target_destroy_fn destroy_fn,
			    void *arg);

static inline struct lustre_target *lustre_target_from_rbn(struct rbn *rbn)
{
	return container_of(rbn, struct lustre_target, tree_node);
}

#endif /* __LUSTRE_TARGET_H */
