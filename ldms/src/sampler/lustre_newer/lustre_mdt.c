/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#include <limits.h>
#include <string.h>
#include <dirent.h>
#include <coll/rbt.h>
#include <sys/queue.h>
#include <unistd.h>
#include <stdbool.h>
#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "config.h"
#include "lustre_mdt.h"
#include "lustre_general.h"
#include "lustre_job_stats.h"
#include "lustre_shared.h"

#define MDT_PATH "/proc/fs/lustre/mdt"

static const char * const possible_osd_base_paths[] = {
	"/sys/fs/lustre", /* at least lustre >= 1.15 (probably >= 1.12) */
	"/proc/fs/lustre", /* older lustre */
	NULL
};

static const char * const mdt_md_stats_uint64_t_entries[] = {
        "open",
        "close",
        "close.sum",
        "mknod",
        "mknod.sum",
        "link",
        "unlink",
        "mkdir",
        "rmdir",
        "rename",
        "getattr",
        "setattr",
        "getxattr",
        "setxattr",
        "statfs",
        "sync",
        "samedir_rename",
        "crossdir_rename",
        NULL
};

static struct lustre_general_schema general_schema = {
	.schema_name = "lustre_mdt",
	.target_type = "mdt",
	.u64_lists = { mdt_md_stats_uint64_t_entries, NULL },
	.osd_stats = true,
};

static const char * const job_stats_uint64_t_entries[] = {
        "snapshot_time",
        "open",
        "close",
        "mknod",
        "link",
        "unlink",
        "mkdir",
        "rmdir",
        "rename",
        "getattr",
        "setattr",
        "getxattr",
        "setxattr",
        "statfs",
        "sync",
        "samedir_rename",
        "crossdir_rename",
        "read_bytes_sum",
        "write_bytes_sum",
        "punch",
        NULL
};

static struct lustre_job_stats_schema job_stats_schema = {
	.schema_name = "lustre_mdt_job_stats",
	.target_type = "mdt",
	.u64_entries = job_stats_uint64_t_entries,
};

struct mdt_data {
        char *fs_name;
        char *name;
        char *path;
        char *md_stats_path; /* md_stats */
        char *job_stats_path;
        char *osd_path;
        ldms_set_t general_metric_set; /* a pointer */
        struct rbn mdt_tree_node;
        struct rbt job_stats; /* key is jobid */
};

static struct mdt_data *mdt_create(lm_context_t ctxt, const char *mdt_name, const char *basedir)
{
        struct mdt_data *mdt;
        char path_tmp[PATH_MAX];
        char *state;

        ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdt_create() %s from %s\n",
               mdt_name, basedir);
        mdt = calloc(1, sizeof(*mdt));
        if (mdt == NULL)
                goto out1;
        mdt->name = strdup(mdt_name);
        if (mdt->name == NULL)
                goto out2;
        snprintf(path_tmp, PATH_MAX, "%s/%s", basedir, mdt_name);
        mdt->path = strdup(path_tmp);
        if (mdt->path == NULL)
                goto out3;
        snprintf(path_tmp, PATH_MAX, "%s/md_stats", mdt->path);
        mdt->md_stats_path = strdup(path_tmp);
        if (mdt->md_stats_path == NULL)
                goto out4;
        snprintf(path_tmp, PATH_MAX, "%s/job_stats", mdt->path);
        mdt->job_stats_path = strdup(path_tmp);
        if (mdt->job_stats_path == NULL)
                goto out5;
        mdt->fs_name = strdup(mdt_name);
        if (mdt->fs_name == NULL)
                goto out6;
        if (strtok_r(mdt->fs_name, "-", &state) == NULL) {
                ovis_log(ctxt->base.log, OVIS_LWARNING, "unable to parse filesystem name from \"%s\"\n",
                       mdt->fs_name);
                goto out7;
        }
	if (ctxt->general_stats_enabled) {
		mdt->general_metric_set = lustre_general_create(&general_schema, &ctxt->base,
								mdt->fs_name, mdt->name);
		if (mdt->general_metric_set == NULL)
			goto out7;
	}
        mdt->osd_path = lustre_osd_dir_find(possible_osd_base_paths,
					    mdt->name,
					    ctxt->base.log);
        rbn_init(&mdt->mdt_tree_node, mdt->name);
        rbt_init(&mdt->job_stats, lustre_string_comparator);

        return mdt;
out7:
        free(mdt->fs_name);
out6:
        free(mdt->job_stats_path);
out5:
        free(mdt->md_stats_path);
out4:
        free(mdt->path);
out3:
        free(mdt->name);
out2:
        free(mdt);
out1:
        return NULL;
}

static void mdt_destroy(lm_context_t ctxt, struct mdt_data *mdt)
{
        ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdt_destroy() %s\n", mdt->name);
	if (ctxt->general_stats_enabled) {
		lustre_general_destroy(&ctxt->base, mdt->general_metric_set);
	}
	if (ctxt->job_stats_enabled) {
		lustre_job_stats_destroy(&ctxt->base, &mdt->job_stats);
	}
        free(mdt->osd_path);
        free(mdt->fs_name);
        free(mdt->job_stats_path);
        free(mdt->md_stats_path);
        free(mdt->path);
        free(mdt->name);
        free(mdt);
}

static void mdts_destroy(lm_context_t ctxt)
{
        struct rbn *rbn;
        struct mdt_data *mdt;

        while (!rbt_empty(&ctxt->mdt_tree)) {
                rbn = rbt_min(&ctxt->mdt_tree);
                mdt = container_of(rbn, struct mdt_data,
                                   mdt_tree_node);
                rbt_del(&ctxt->mdt_tree, rbn);
                mdt_destroy(ctxt, mdt);
        }
}

/* List subdirectories in MDT_PATH to get list of
   MDT names.  Create mdt_data structures for any MDTS that we
   have not seen, and delete any that we no longer see. */
static void mdts_refresh(lm_context_t ctxt)
{
        struct dirent *dirent;
        DIR *dir;
        struct rbt new_mdt_tree;

        rbt_init(&new_mdt_tree, lustre_string_comparator);

        /* Make sure we have mdt_data objects in the new_mdt_tree for
           each currently existing directory.  We can find the objects
           cached in the context mdt_tree (in which case we move them
           from mdt_tree to new_mdt_tree), or they can be newly allocated
           here. */

        dir = opendir(MDT_PATH);
        if (dir == NULL) {
                ovis_log(ctxt->base.log, OVIS_LDEBUG, "unable to open mdt dir %s\n",
                       MDT_PATH);
                return;
        }
        while ((dirent = readdir(dir)) != NULL) {
                struct rbn *rbn;
                struct mdt_data *mdt;

                if (dirent->d_type != DT_DIR ||
                    strcmp(dirent->d_name, ".") == 0 ||
                    strcmp(dirent->d_name, "..") == 0)
                        continue;
                rbn = rbt_find(&ctxt->mdt_tree, dirent->d_name);
                if (rbn) {
                        mdt = container_of(rbn, struct mdt_data,
                                           mdt_tree_node);
                        rbt_del(&ctxt->mdt_tree, &mdt->mdt_tree_node);
                } else {
                        mdt = mdt_create(ctxt, dirent->d_name, MDT_PATH);
                }
                if (mdt == NULL)
                        continue;
                rbt_ins(&new_mdt_tree, &mdt->mdt_tree_node);
        }
        closedir(dir);

        /* destroy any mdts remaining in the context mdt_tree since we
           did not see their associated directories this time around */
        mdts_destroy(ctxt);

        /* copy the new_mdt_tree into place over the global mdt_tree */
        memcpy(&ctxt->mdt_tree, &new_mdt_tree, sizeof(struct rbt));

        return;
}

static void mdts_sample(lm_context_t ctxt)
{
        struct rbn *rbn;

        /* walk tree of known MDTs */
        RBT_FOREACH(rbn, &ctxt->mdt_tree) {
                struct mdt_data *mdt;
                mdt = container_of(rbn, struct mdt_data, mdt_tree_node);
		if (ctxt->general_stats_enabled) {
			lustre_general_sample(&general_schema, &ctxt->base,
					      mdt->name, mdt->md_stats_path, mdt->osd_path,
					      mdt->general_metric_set);
		}
		if (ctxt->job_stats_enabled) {
			lustre_job_stats_sample(&job_stats_schema, &ctxt->base,
						mdt->fs_name, mdt->name,
						mdt->job_stats_path, &mdt->job_stats);
		}
        }
}

static int config(ldmsd_plug_handle_t handle,
                  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	lm_context_t ctxt = ldmsd_plug_ctxt_get(handle);
	int rc;

        ovis_log(ctxt->base.log, OVIS_LDEBUG, "config() called\n");
	rc = lustre_base_config(&ctxt->base, avl);
	if (rc)
		return rc;
	if (av_idx_of(kwl, "general_stats_disable") != -1) {
		ctxt->general_stats_enabled = false;
	}
	if (av_idx_of(kwl, "job_stats_disable") != -1) {
		ctxt->job_stats_enabled = false;
	}

        return 0;
}

static int sample(ldmsd_plug_handle_t handle)
{
	lm_context_t ctxt = ldmsd_plug_ctxt_get(handle);

        ovis_log(ctxt->base.log, OVIS_LDEBUG, "sample() called\n");
        if (ctxt->general_stats_enabled
	    && general_schema.schema == NULL) {
                if (lustre_general_schema_init(&general_schema, &ctxt->base) < 0) {
                        ovis_log(ctxt->base.log, OVIS_LERROR, "general schema create failed\n");
                        return ENOMEM;
                }
        }
        if (ctxt->job_stats_enabled
	    && job_stats_schema.schema == NULL) {
                if (lustre_job_stats_schema_init(&job_stats_schema, &ctxt->base) < 0) {
                        ovis_log(ctxt->base.log, OVIS_LERROR, "job stats schema create failed\n");
                        return ENOMEM;
                }
        }

        mdts_refresh(ctxt);
        mdts_sample(ctxt);

        return 0;
}

static const char *usage(ldmsd_plug_handle_t handle)
{
	ovis_log(ldmsd_plug_log_get(handle), OVIS_LDEBUG, "usage() called\n");
	return  "config name=lustre_mdt\n";
}

static int constructor(ldmsd_plug_handle_t handle)
{
	lm_context_t ctxt;

	ctxt = calloc(1, sizeof(*ctxt));
	if (ctxt == NULL) {
		ovis_log(ldmsd_plug_log_get(handle), OVIS_LERROR,
			 "Failed to allocate context\n");
		return ENOMEM;
	}
	ctxt->general_stats_enabled = true;
	ctxt->job_stats_enabled = true;
	if (lustre_base_init(&ctxt->base, handle)) {
		free(ctxt);
		return ENOMEM;
	}
        rbt_init(&ctxt->mdt_tree, lustre_string_comparator);
	ldmsd_plug_ctxt_set(handle, ctxt);

        return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	lm_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "destructor() called\n");
	mdts_destroy(ctxt);
	lustre_general_schema_fini(&general_schema, &ctxt->base);
	lustre_job_stats_schema_fini(&job_stats_schema, &ctxt->base);

	lustre_base_fini(&ctxt->base);
	free(ctxt);
}

struct ldmsd_sampler ldmsd_plugin_interface = {
	.base = {
		.type = LDMSD_PLUGIN_SAMPLER,
		.config = config,
		.usage = usage,
		.constructor = constructor,
		.destructor = destructor,
	},
	.sample = sample,
};
