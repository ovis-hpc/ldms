/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 * Copyright 2022 NTESS.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#include <limits.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <coll/rbt.h>
#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "config.h"
#include "lustre_mdc.h"
#include "lustre_mdc_general.h"
#include "lustre_target.h"
#include "jobid_helper.h"

#define MDC_PATH "/proc/fs/lustre/mdc"
#define TIMING_SEARCH_PATH "/sys/kernel/debug/lustre/mdc"
#define PERM_CHECK_PATH "/sys/kernel/debug"

/*
 * Each mdc target uses two stats files:
 *   operations: /proc/fs/lustre/mdc/<mdc>/md_stats       (target->stats_path)
 *   timings:    /sys/kernel/debug/lustre/mdc/<mdc>/stats (target->timing_stats_path)
 */
static struct lustre_target *mdc_create(const char *name, const char *basedir, void *arg)
{
	lmdc_context_t ctxt = arg;
	struct lustre_target *mdc;
	char path_tmp[PATH_MAX];

	mdc = lustre_target_alloc(&ctxt->base, name, basedir, "md_stats");
	if (mdc == NULL)
		return NULL;
	snprintf(path_tmp, PATH_MAX, "%s/%s/stats", TIMING_SEARCH_PATH, name);
	mdc->timing_stats_path = strdup(path_tmp);
	if (mdc->timing_stats_path == NULL)
		goto err;
	mdc->general_metric_set = mdc_general_create(ctxt, mdc->fs_name, mdc->name);
	if (mdc->general_metric_set == NULL)
		goto err;

	return mdc;
err:
	lustre_target_free(mdc);
	return NULL;
}

static void mdc_destroy(struct lustre_target *mdc, void *arg)
{
	lmdc_context_t ctxt = arg;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_destroy() %s\n", mdc->name);
	lustre_set_destroy(mdc->general_metric_set, ctxt->base.cfg_name);
	lustre_target_free(mdc);
}

static void mdcs_sample(lmdc_context_t ctxt)
{
	struct rbn *rbn;

	/* walk tree of known MDCs */
	RBT_FOREACH(rbn, &ctxt->mdc_tree) {
		struct lustre_target *mdc = lustre_target_from_rbn(rbn);

		mdc_general_sample(ctxt, mdc->name, mdc->stats_path,
				   mdc->timing_stats_path,
				   mdc->general_metric_set);
	}
}

static int config(ldmsd_plug_handle_t handle,
		  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	lmdc_context_t ctxt = ldmsd_plug_ctxt_get(handle);
	char *ival;
	int rc;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "config() called\n");
	rc = lustre_base_config(&ctxt->base, avl);
	if (rc)
		return rc;
	ival = av_value(avl, "auto_reset");
	ctxt->auto_reset = true;
	if (ival && ival[0] == '0')
		ctxt->auto_reset = false;
	ival = av_value(avl, "mdc_timing");
	if (ival && ival[0] == '0')
		ctxt->timing = 0;
	(void)base_auth_parse(avl, &ctxt->auth, ctxt->base.log);
	rc = jobid_helper_config(avl);
	if (rc) {
		ovis_log(ctxt->base.log, OVIS_LERROR, "job_set name too long\n");
		return ENAMETOOLONG;
	}
	if (ctxt->timing) {
		DIR *dchk = opendir(PERM_CHECK_PATH);
		if (!dchk) {
			ovis_log(ctxt->base.log, OVIS_LERROR, "cannot open %s (%s)\n",
				 PERM_CHECK_PATH, STRERROR(errno));
			ovis_log(ctxt->base.log, OVIS_LERROR, "use mdc_timing=0 or "
				 "run ldmsd with more privileges\n");
			ctxt->timing = -1;
			return EPERM;
		} else {
			closedir(dchk);
		}
	}
	return 0;
}

static int sample(ldmsd_plug_handle_t handle)
{
	lmdc_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "sample() called\n");
	if (ctxt->timing < 0)
		return EPERM;
	if (mdc_general_schema_is_initialized() < 0) {
		if (mdc_general_schema_init(ctxt) < 0) {
			ovis_log(ctxt->base.log, OVIS_LERROR, "general schema create failed\n");
			return ENOMEM;
		}
	}

	/* List subdirectories in MDC_PATH to get list of MDC names.
	   Create targets for any MDCs that we have not seen, and
	   delete any that we no longer see. */
	lustre_targets_refresh(&ctxt->base, &ctxt->mdc_tree, MDC_PATH,
			       mdc_create, mdc_destroy, ctxt);
	mdcs_sample(ctxt);

	return 0;
}

static const char *usage(ldmsd_plug_handle_t handle)
{
	ovis_log(ldmsd_plug_log_get(handle), OVIS_LDEBUG, "usage() called\n");
	return  "config name=lustre_mdc\n";
}

static int constructor(ldmsd_plug_handle_t handle)
{
	lmdc_context_t ctxt;

	ctxt = calloc(1, sizeof(*ctxt));
	if (ctxt == NULL) {
		ovis_log(ldmsd_plug_log_get(handle), OVIS_LERROR,
			 "Failed to allocate context\n");
		return ENOMEM;
	}
	if (lustre_base_init(&ctxt->base, handle)) {
		free(ctxt);
		return ENOMEM;
	}
	ctxt->timing = 1;
	ctxt->auto_reset = true;
	rbt_init(&ctxt->mdc_tree, lustre_string_comparator);
	ldmsd_plug_ctxt_set(handle, ctxt);

	return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	lmdc_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "destructor() called\n");
	lustre_targets_destroy(&ctxt->mdc_tree, mdc_destroy, ctxt);
	mdc_general_schema_fini(ctxt);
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
