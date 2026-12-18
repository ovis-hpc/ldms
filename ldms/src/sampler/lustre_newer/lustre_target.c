/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <dirent.h>
#include "lustre_target.h"

struct lustre_target *lustre_target_alloc(struct lustre_base *base,
					  const char *name,
					  const char *basedir,
					  const char *stats_file)
{
	struct lustre_target *target;
	char path_tmp[PATH_MAX];
	char *state;

	ovis_log(base->log, OVIS_LDEBUG, "target create %s from %s\n",
		 name, basedir);
	target = calloc(1, sizeof(*target));
	if (target == NULL)
		return NULL;
	target->name = strdup(name);
	if (target->name == NULL)
		goto err;
	snprintf(path_tmp, PATH_MAX, "%s/%s", basedir, name);
	target->path = strdup(path_tmp);
	if (target->path == NULL)
		goto err;
	snprintf(path_tmp, PATH_MAX, "%s/%s", target->path, stats_file);
	target->stats_path = strdup(path_tmp);
	if (target->stats_path == NULL)
		goto err;
	/* The filesystem name is the part of the target name before the first '-' */
	target->fs_name = strdup(name);
	if (target->fs_name == NULL)
		goto err;
	if (strtok_r(target->fs_name, "-", &state) == NULL) {
		ovis_log(base->log, OVIS_LWARNING,
			 "unable to parse filesystem name from \"%s\"\n",
			 target->fs_name);
		goto err;
	}
	rbn_init(&target->tree_node, target->name);
	rbt_init(&target->job_stats, lustre_string_comparator);

	return target;
err:
	lustre_target_free(target);
	return NULL;
}

void lustre_target_free(struct lustre_target *target)
{
	free(target->timing_stats_path);
	free(target->osd_path);
	free(target->job_stats_path);
	free(target->fs_name);
	free(target->stats_path);
	free(target->path);
	free(target->name);
	free(target);
}

void lustre_targets_destroy(struct rbt *tree,
			    lustre_target_destroy_fn destroy_fn,
			    void *arg)
{
	struct rbn *rbn;

	while (!rbt_empty(tree)) {
		rbn = rbt_min(tree);
		rbt_del(tree, rbn);
		destroy_fn(lustre_target_from_rbn(rbn), arg);
	}
}

void lustre_targets_refresh(struct lustre_base *base,
			    struct rbt *tree, const char *dirpath,
			    lustre_target_create_fn create_fn,
			    lustre_target_destroy_fn destroy_fn,
			    void *arg)
{
	struct dirent *dirent;
	DIR *dir;
	struct rbt new_tree;

	dir = opendir(dirpath);
	if (dir == NULL) {
		if (!base->dir_open_failure_logged) {
			ovis_log(base->log, OVIS_LDEBUG, "unable to open dir %s: %s\n",
				 dirpath, STRERROR(errno));
			base->dir_open_failure_logged = true;
		}
		return;
	}
	base->dir_open_failure_logged = false;

	/* Make sure we have a target in new_tree for each currently
	   existing directory.  We can find the targets cached in "tree"
	   (in which case we move them from tree to new_tree), or they
	   can be newly created here. */
	rbt_init(&new_tree, lustre_string_comparator);
	while ((dirent = readdir(dir)) != NULL) {
		struct rbn *rbn;
		struct lustre_target *target;

		if (dirent->d_type != DT_DIR ||
		    strcmp(dirent->d_name, ".") == 0 ||
		    strcmp(dirent->d_name, "..") == 0)
			continue;
		rbn = rbt_find(tree, dirent->d_name);
		if (rbn) {
			target = lustre_target_from_rbn(rbn);
			rbt_del(tree, rbn);
		} else {
			target = create_fn(dirent->d_name, dirpath, arg);
			if (target == NULL)
				continue; /* retry on the next refresh */
		}
		rbt_ins(&new_tree, &target->tree_node);
	}
	closedir(dir);

	/* destroy any targets remaining in the old tree since we
	   did not see their associated directories this time around */
	lustre_targets_destroy(tree, destroy_fn, arg);

	/* copy new_tree into place over the old tree */
	memcpy(tree, &new_tree, sizeof(struct rbt));
}
