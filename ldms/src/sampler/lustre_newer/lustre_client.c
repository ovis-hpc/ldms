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
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ldms.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "config.h"
#include "lustre_client.h"
#include "lustre_general.h"
#include "lustre_target.h"
#include "jobid_helper.h"

/* locations where llite stats might be found */
static const char * const llite_paths[] = {
        "/sys/kernel/debug/lustre/llite",  /* lustre 2.12 and later */
        "/proc/fs/lustre/llite",          /* lustre pre-2.12 */
};
static const int llite_paths_len = sizeof(llite_paths) / sizeof(llite_paths[0]);

static const char * const llite_stats_uint64_t_entries[] = {
        "dirty_pages_hits",
        "dirty_pages_misses",
        "read_bytes.sum",
        "write_bytes.sum",
        "brw_read.sum",
        "brw_write.sum",
        "ioctl",
        "open",
        "close",
        "mmap",
        "page_fault",
        "page_mkwrite",
        "seek",
        "fsync",
        "readdir",
        "setattr",
        "truncate",
        "flock",
        "getattr",
        "create",
        "link",
        "unlink",
        "symlink",
        "mkdir",
        "rmdir",
        "mknod",
        "rename",
        "statfs",
        "alloc_inode",
        "setxattr",
        "getxattr",
        "getxattr_hits",
        "listxattr",
        "removexattr",
        "inode_permission",
        NULL
};

/* the following get added to the schema if extra215 config option is present. */
static const char * const extra215_llite_stats_uint64_t_entries[] = {
        "read",
        "write",
        "opencount",
        "openclosetime",
	"fallocate",
	"pcc_attach",
	"pcc_detach",
	"pcc_auto_attach",
	"pcc_hit_bytes",
	"pcc_attach_bytes",
	"hybrid_noswitch",
	"hybrid_writesize_switch",
	"hybrid_readsize_switch",
	"hybrid_read_bytes.sum",
	"hybrid_write_bytes.sum",
	NULL
};

/* the following exist at least as far back as 2.15 lustre clients */
static const char * const extratimes_llite_stats_uint64_t_entries[] = {
	"start_time", /* this truncates the data to seconds; it's ok. */
	"elapsed_time", /* this truncates the data to seconds; it's ok. */
        NULL
};

static int llite_schema_hook(ldms_schema_t sch)
{
	return jobid_helper_schema_add(sch);
}

static void llite_set_hook(ldms_set_t set, struct lustre_base *base)
{
	lc_context_t ctxt = container_of(base, typeof(*ctxt), base);

	base_auth_set(&ctxt->auth, set);
}

static struct lustre_general_schema general_schema = {
	/* schema_name and u64_lists are filled in by general_schema_setup() */
	.target_type = "llite",
	.osd_stats = false,
	.schema_hook = llite_schema_hook,
	.set_hook = llite_set_hook,
	.sample_hook = jobid_helper_metric_update,
};

/*
 * Fixed names for the schema variants are defined as lustre_client_%d,
 * with the value of schema_extras, unless schema_extras==0.
 */
static void general_schema_setup(lc_context_t ctxt)
{
	int i = 0;

	if (ctxt->schema_extras)
		snprintf(general_schema.schema_name, sizeof(general_schema.schema_name),
			 "lustre_client_%d", ctxt->schema_extras);
	else
		snprintf(general_schema.schema_name, sizeof(general_schema.schema_name),
			 "lustre_client");
	general_schema.u64_lists[i++] = llite_stats_uint64_t_entries;
	if (ctxt->schema_extras & EXTRA215)
		general_schema.u64_lists[i++] = extra215_llite_stats_uint64_t_entries;
	if (ctxt->schema_extras & EXTRATIMES)
		general_schema.u64_lists[i++] = extratimes_llite_stats_uint64_t_entries;
	general_schema.u64_lists[i] = NULL;
}

static struct lustre_target *llite_create(const char *name, const char *basedir, void *arg)
{
	lc_context_t ctxt = arg;
	struct lustre_target *llite;

	llite = lustre_target_alloc(&ctxt->base, name, basedir, "stats");
	if (llite == NULL)
		return NULL;
	llite->general_metric_set = lustre_general_create(&general_schema,
							  &ctxt->base,
							  llite->fs_name,
							  llite->name);
	if (llite->general_metric_set == NULL) {
		int err = errno;
		lustre_target_free(llite);
		errno = err;
		return NULL;
	}

	return llite;
}

static void llite_destroy(struct lustre_target *llite, void *arg)
{
	lc_context_t ctxt = arg;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "llite_destroy() %s\n", llite->name);
	lustre_general_destroy(&ctxt->base, llite->general_metric_set);
	lustre_target_free(llite);
}

/* Different versions of Lustre put the llite client stats in different place.
   Returns a pointer to a path, or NULL if no llite directory found anywhere.
 */
static const char *const find_llite_path(lc_context_t ctxt)
{
        static const char *previously_found_path = NULL;
        struct stat sb;
        int i;
	if (ctxt->test_path) {
		if  (stat(ctxt->test_path, &sb) == -1 || !S_ISDIR(sb.st_mode)) {
                        ovis_log(ctxt->base.log, OVIS_LERROR,
				 " find_llite_path() test_path given "
				 "is not a directory: %s\n", ctxt->test_path);
			return NULL;
		}
		return ctxt->test_path;
	}

        for (i = 0; i < llite_paths_len; i++) {
                if (stat(llite_paths[i], &sb) == -1 || !S_ISDIR(sb.st_mode))
                        continue;
                if (previously_found_path != llite_paths[i]) {
                        /* just for logging purposes */
                        previously_found_path = llite_paths[i];
                        ovis_log(ctxt->base.log, OVIS_LDEBUG, "find_llite_path() found %s\n",
                               llite_paths[i]);
                }
                return llite_paths[i];
        }

        ovis_log(ctxt->base.log, OVIS_LWARNING, "no llite directories found\n");
        return NULL;
}

static int dir_once_log;
/* List subdirectories in llite_path to get list of
   LLITE names.  Create targets for any LLITEs that we
   have not seen, and delete any that we no longer see. */
static int llites_refresh(lc_context_t ctxt)
{
	const char *llite_path;
	int err;

	llite_path = find_llite_path(ctxt);
	if (llite_path == NULL) {
		return 0;
	}

	err = lustre_targets_refresh(&ctxt->llite_tree, llite_path,
				     llite_create, llite_destroy, ctxt);
	if (err < 0) {
		if (!dir_once_log) {
			ovis_log(ctxt->base.log, OVIS_LDEBUG, "unable to open llite dir %s\n",
				 llite_path);
			dir_once_log = 1;
		}
		return 0;
	}
	dir_once_log = 0;

	return err;
}

static void llites_sample(lc_context_t ctxt)
{
	struct rbn *rbn;

	/* walk tree of known LLITEs */
	RBT_FOREACH(rbn, &ctxt->llite_tree) {
		struct lustre_target *llite = lustre_target_from_rbn(rbn);

		lustre_general_sample(&general_schema, &ctxt->base,
				      llite->name, llite->stats_path, NULL,
				      llite->general_metric_set);
	}
}

static int config(ldmsd_plug_handle_t handle,
                  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	lc_context_t ctxt = ldmsd_plug_ctxt_get(handle);

        ovis_log(ctxt->base.log, OVIS_LDEBUG, "config() called\n");
	ctxt->test_path = av_value(avl, "test_path");
	if (ctxt->test_path) {
		ctxt->test_path = strdup(ctxt->test_path);
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "test_path=%s\n",ctxt->test_path);
	}

	ctxt->schema_extras = 0;
	char *extra215 = av_value(avl, "extra215");
	if (extra215) {
		ctxt->schema_extras |= EXTRA215;
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "schema with extra 2.15 enabled\n");
	}
	char *extratime = av_value(avl, "extratimes");
	if (extratime) {
		ctxt->schema_extras |= EXTRATIMES;
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "schema with start_time enabled\n");
	}

	int rc = lustre_base_config(&ctxt->base, avl);
	if (rc)
		return rc;
	(void)base_auth_parse(avl, &ctxt->auth, ctxt->base.log);
	int jc = jobid_helper_config(avl);
        if (jc) {
		ovis_log(ctxt->base.log, OVIS_LERROR, "set name for job_set="
			" is too long.\n");
		return jc;
	}
        return 0;
}

static int sample(ldmsd_plug_handle_t handle)
{
	lc_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "sample() called\n");
        if (general_schema.schema == NULL) {
                general_schema_setup(ctxt);
                if (lustre_general_schema_init(&general_schema, &ctxt->base) < 0) {
                        ovis_log(ctxt->base.log, OVIS_LERROR, "general schema create failed\n");
                        return ENOMEM;
                }
        }

        int err = llites_refresh(ctxt);  /* running out of set memory is an error */
        llites_sample(ctxt);

        return err;
}

static const char *usage(ldmsd_plug_handle_t handle)
{
        ovis_log(ldmsd_plug_log_get(handle), OVIS_LDEBUG, "usage() called\n");
	return  "usage not implemented\n";
}

static int constructor(ldmsd_plug_handle_t handle)
{
	lc_context_t ctxt;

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
	rbt_init(&ctxt->llite_tree, lustre_string_comparator);
	ctxt->test_path = NULL;
	ctxt->schema_extras = 0;
	ldmsd_plug_ctxt_set(handle, ctxt);

        return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	lc_context_t ctxt = ldmsd_plug_ctxt_get(handle);

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "term() called\n");
	lustre_targets_destroy(&ctxt->llite_tree, llite_destroy, ctxt);
	lustre_general_schema_fini(&general_schema, &ctxt->base);
	free(ctxt->test_path);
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
