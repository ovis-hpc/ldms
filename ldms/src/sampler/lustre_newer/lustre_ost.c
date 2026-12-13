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
#include "lustre_ost.h"
#include "lustre_general.h"
#include "lustre_job_stats.h"
#include "lustre_shared.h"

#define OBDFILTER_PATH "/proc/fs/lustre/obdfilter"

static const char * const possible_osd_base_paths[] = {
	"/sys/fs/lustre", /* at least lustre >= 1.15 (probably >= 1.12) */
	"/proc/fs/lustre", /* older lustre */
	NULL
};

static const char * const obdfilter_stats_uint64_t_entries[] = {
	"read_bytes.sum", /* sum field from read_bytes entry */
	"write_bytes.sum",/* sum field from write_bytes entry */
        "setattr",
        "punch",
        "sync",
        "destroy",
        "create",
        "statfs",
        "get_info",
        "set_info",
        "quotactl",
        "connect",
        "reconnect",
        "disconnect",
        "preprw",
        "commitrw",
        "ping",
        NULL
};

static struct lustre_general_schema general_schema = {
	.schema_name = "lustre_ost",
	.target_type = "ost",
	.u64_lists = { obdfilter_stats_uint64_t_entries, NULL },
	.osd_stats = true,
};

static const char * const job_stats_uint64_t_entries[] = {
        "snapshot_time",
        "read_bytes_sum",
        "write_bytes_sum",
        "getattr",
        "setattr",
        "punch",
        "sync",
        "destroy",
        "create",
        "statfs",
        "get_info",
        "set_info",
        "quotactl",
        NULL
};

static struct lustre_job_stats_schema job_stats_schema = {
	.schema_name = "lustre_ost_job_stats",
	.target_type = "ost",
	.u64_entries = job_stats_uint64_t_entries,
};

struct ost_data {
        char *fs_name;
        char *name;
        char *path;
        char *stats_path;
        char *job_stats_path;
        char *osd_path;
        ldms_set_t general_metric_set; /* a pointer */
        struct rbn ost_tree_node;
        struct rbt job_stats; /* key is jobid */
};

static struct ost_data *ost_create(lo_context_t ctxt, const char *ost_name, const char *basedir)
{
        struct ost_data *ost;
        char path_tmp[PATH_MAX]; /* TODO: move large stack allocation to heap */
        char *state;

        ovis_log(ctxt->base.log, OVIS_LDEBUG, "ost_create() %s from %s\n",
               ost_name, basedir);
        ost = calloc(1, sizeof(*ost));
        if (ost == NULL)
                goto out1;
        ost->name = strdup(ost_name);
        if (ost->name == NULL)
                goto out2;
        snprintf(path_tmp, PATH_MAX, "%s/%s", basedir, ost_name);
        ost->path = strdup(path_tmp);
        if (ost->path == NULL)
                goto out3;
        snprintf(path_tmp, PATH_MAX, "%s/stats", ost->path);
        ost->stats_path = strdup(path_tmp);
        if (ost->stats_path == NULL)
                goto out4;
        snprintf(path_tmp, PATH_MAX, "%s/job_stats", ost->path);
        ost->job_stats_path = strdup(path_tmp);
        if (ost->job_stats_path == NULL)
                goto out5;
        ost->fs_name = strdup(ost_name);
        if (ost->fs_name == NULL)
                goto out6;
        if (strtok_r(ost->fs_name, "-", &state) == NULL) {
                ovis_log(ctxt->base.log, OVIS_LWARNING, "unable to parse filesystem name from \"%s\"\n",
                       ost->fs_name);
                goto out7;
        }
	if (ctxt->general_stats_enabled) {
		ost->general_metric_set = lustre_general_create(&general_schema, &ctxt->base,
								ost->fs_name, ost->name);
		if (ost->general_metric_set == NULL)
			goto out7;
	}
        ost->osd_path = lustre_osd_dir_find(possible_osd_base_paths,
					    ost->name,
					    ctxt->base.log);
        rbn_init(&ost->ost_tree_node, ost->name);
        rbt_init(&ost->job_stats, lustre_string_comparator);

        return ost;
out7:
        free(ost->fs_name);
out6:
        free(ost->job_stats_path);
out5:
        free(ost->stats_path);
out4:
        free(ost->path);
out3:
        free(ost->name);
out2:
        free(ost);
out1:
        return NULL;
}

static void ost_destroy(lo_context_t ctxt, struct ost_data *ost)
{
        ovis_log(ctxt->base.log, OVIS_LDEBUG, "ost_destroy() %s\n", ost->name);
	if (ctxt->general_stats_enabled) {
		lustre_general_destroy(&ctxt->base, ost->general_metric_set);
	}
	if (ctxt->job_stats_enabled) {
		lustre_job_stats_destroy(&ctxt->base, &ost->job_stats);
	}
        free(ost->osd_path);
        free(ost->fs_name);
        free(ost->job_stats_path);
        free(ost->stats_path);
        free(ost->path);
        free(ost->name);
        free(ost);
}

static void osts_destroy(lo_context_t ctxt)
{
        struct rbn *rbn;
        struct ost_data *ost;

        while (!rbt_empty(&ctxt->ost_tree)) {
                rbn = rbt_min(&ctxt->ost_tree);
                ost = container_of(rbn, struct ost_data,
                                   ost_tree_node);
                rbt_del(&ctxt->ost_tree, rbn);
                ost_destroy(ctxt, ost);
        }
}

/* List subdirectories in OBDFILTER_PATH to get list of
   OST names.  Create ost_data structures for any OSTS any that we
   have not seen, and delete any that we no longer see. */
static void osts_refresh(lo_context_t ctxt)
{
        struct dirent *dirent;
        DIR *dir;
        struct rbt new_ost_tree;

        rbt_init(&new_ost_tree, lustre_string_comparator);

        /* Make sure we have ost_data objects in the new_ost_tree for
           each currently existing directory.  We can find the objects
           cached in the context ost_tree (in which case we move them
           from ost_tree to new_ost_tree), or they can be newly allocated
           here. */

        dir = opendir(OBDFILTER_PATH);
        if (dir == NULL) {
                ovis_log(ctxt->base.log, OVIS_LDEBUG, "unable to open obdfilter dir %s\n",
                       OBDFILTER_PATH);
                return;
        }
        while ((dirent = readdir(dir)) != NULL) {
                struct rbn *rbn;
                struct ost_data *ost;

                if (dirent->d_type != DT_DIR ||
                    strcmp(dirent->d_name, ".") == 0 ||
                    strcmp(dirent->d_name, "..") == 0)
                        continue;
                rbn = rbt_find(&ctxt->ost_tree, dirent->d_name);
                if (rbn) {
                        ost = container_of(rbn, struct ost_data,
                                           ost_tree_node);
                        rbt_del(&ctxt->ost_tree, &ost->ost_tree_node);
                } else {
                        ost = ost_create(ctxt, dirent->d_name, OBDFILTER_PATH);
                }
                if (ost == NULL)
                        continue;
                rbt_ins(&new_ost_tree, &ost->ost_tree_node);
        }
        closedir(dir);

        /* destroy any osts remaining in the context ost_tree since we
           did not see their associated directories this time around */
        osts_destroy(ctxt);

        /* copy the new_ost_tree into place over the global ost_tree */
        memcpy(&ctxt->ost_tree, &new_ost_tree, sizeof(struct rbt));

        return;
}

static void osts_sample(lo_context_t ctxt)
{
        struct rbn *rbn;

        /* walk tree of known OSTs */
        RBT_FOREACH(rbn, &ctxt->ost_tree) {
                struct ost_data *ost;
                ost = container_of(rbn, struct ost_data, ost_tree_node);
		if (ctxt->general_stats_enabled) {
			lustre_general_sample(&general_schema, &ctxt->base,
					      ost->name, ost->stats_path, ost->osd_path,
					      ost->general_metric_set);
		}
		if (ctxt->job_stats_enabled) {
			lustre_job_stats_sample(&job_stats_schema, &ctxt->base,
						ost->fs_name, ost->name,
						ost->job_stats_path, &ost->job_stats);
		}
        }
}

static int config(ldmsd_plug_handle_t handle,
                  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	lo_context_t ctxt = ldmsd_plug_ctxt_get(handle);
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
	lo_context_t ctxt = ldmsd_plug_ctxt_get(handle);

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

        osts_refresh(ctxt);
        osts_sample(ctxt);

        return 0;
}

static const char *usage(ldmsd_plug_handle_t handle)
{
        ovis_log(ldmsd_plug_log_get(handle), OVIS_LDEBUG, "usage() called\n");
	return  "config name=lustre_ost\n";
}

static int constructor(ldmsd_plug_handle_t handle)
{
	lo_context_t ctxt;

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
	rbt_init(&ctxt->ost_tree, lustre_string_comparator);
	ldmsd_plug_ctxt_set(handle, ctxt);

        return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	lo_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "term() called\n");
	osts_destroy(ctxt);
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
