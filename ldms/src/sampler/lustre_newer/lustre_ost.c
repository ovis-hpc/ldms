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
#include "lustre_target.h"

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

static struct lustre_target *ost_create(const char *name, const char *basedir, void *arg)
{
	lo_context_t ctxt = arg;
	struct lustre_target *ost;
	char path_tmp[PATH_MAX];

	ost = lustre_target_alloc(&ctxt->base, name, basedir, "stats");
	if (ost == NULL)
		return NULL;
	snprintf(path_tmp, PATH_MAX, "%s/job_stats", ost->path);
	ost->job_stats_path = strdup(path_tmp);
	if (ost->job_stats_path == NULL)
		goto err;
	if (ctxt->general_stats_enabled) {
		ost->general_metric_set = lustre_general_create(&general_schema, &ctxt->base,
								ost->fs_name, ost->name);
		if (ost->general_metric_set == NULL)
			goto err;
	}
	ost->osd_path = lustre_osd_dir_find(possible_osd_base_paths,
					    ost->name,
					    ctxt->base.log);

	return ost;
err:
	lustre_target_free(ost);
	return NULL;
}

static void ost_destroy(struct lustre_target *ost, void *arg)
{
	lo_context_t ctxt = arg;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "ost_destroy() %s\n", ost->name);
	if (ost->general_metric_set != NULL)
		lustre_general_destroy(&ctxt->base, ost->general_metric_set);
	lustre_job_stats_destroy(&ctxt->base, &ost->job_stats);
	lustre_target_free(ost);
}

/* List subdirectories in OBDFILTER_PATH to get list of
   OST names.  Create targets for any OSTs that we
   have not seen, and delete any that we no longer see. */
static void osts_refresh(lo_context_t ctxt)
{
	if (lustre_targets_refresh(&ctxt->ost_tree, OBDFILTER_PATH,
				   ost_create, ost_destroy, ctxt) < 0) {
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "unable to open ost dir %s\n",
			 OBDFILTER_PATH);
	}
}

static void osts_sample(lo_context_t ctxt)
{
	struct rbn *rbn;

	/* walk tree of known OSTs */
	RBT_FOREACH(rbn, &ctxt->ost_tree) {
		struct lustre_target *ost = lustre_target_from_rbn(rbn);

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
	lustre_targets_destroy(&ctxt->ost_tree, ost_destroy, ctxt);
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
