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
#include "lustre_target.h"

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

static struct lustre_target *mdt_create(const char *name, const char *basedir, void *arg)
{
	lm_context_t ctxt = arg;
	struct lustre_target *mdt;
	char path_tmp[PATH_MAX];

	mdt = lustre_target_alloc(&ctxt->base, name, basedir, "md_stats");
	if (mdt == NULL)
		return NULL;
	snprintf(path_tmp, PATH_MAX, "%s/job_stats", mdt->path);
	mdt->job_stats_path = strdup(path_tmp);
	if (mdt->job_stats_path == NULL)
		goto err;
	if (ctxt->general_stats_enabled) {
		mdt->general_metric_set = lustre_general_create(&general_schema, &ctxt->base,
								mdt->fs_name, mdt->name);
		if (mdt->general_metric_set == NULL)
			goto err;
	}
	mdt->osd_path = lustre_osd_dir_find(possible_osd_base_paths,
					    mdt->name,
					    ctxt->base.log);

	return mdt;
err:
	lustre_target_free(mdt);
	return NULL;
}

static void mdt_destroy(struct lustre_target *mdt, void *arg)
{
	lm_context_t ctxt = arg;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdt_destroy() %s\n", mdt->name);
	if (mdt->general_metric_set != NULL)
		lustre_general_destroy(&ctxt->base, mdt->general_metric_set);
	lustre_job_stats_destroy(&ctxt->base, &mdt->job_stats);
	lustre_target_free(mdt);
}

/* List subdirectories in MDT_PATH to get list of
   MDT names.  Create targets for any MDTs that we
   have not seen, and delete any that we no longer see. */
static void mdts_refresh(lm_context_t ctxt)
{
	if (lustre_targets_refresh(&ctxt->mdt_tree, MDT_PATH,
				   mdt_create, mdt_destroy, ctxt) < 0) {
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "unable to open mdt dir %s\n",
			 MDT_PATH);
	}
}

static void mdts_sample(lm_context_t ctxt)
{
	struct rbn *rbn;

	/* walk tree of known MDTs */
	RBT_FOREACH(rbn, &ctxt->mdt_tree) {
		struct lustre_target *mdt = lustre_target_from_rbn(rbn);

		if (ctxt->general_stats_enabled) {
			lustre_general_sample(&general_schema, &ctxt->base,
					      mdt->name, mdt->stats_path, mdt->osd_path,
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
	lustre_targets_destroy(&ctxt->mdt_tree, mdt_destroy, ctxt);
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
