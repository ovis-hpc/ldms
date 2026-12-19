/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 * Copyright 2022 NTESS.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>

#include "ldms.h"
#include "ldmsd.h"
#include "lustre_mdc.h"
#include "lustre_mdc_general.h"
#include "jobid_helper.h"

static ldms_schema_t mdc_general_schema;

static const char * const mdc_md_stats_int64_t_entries[] = {
	"close",
	"create",
	"enqueue",
	"getattr",
	"intent_lock",
	"link",
	"rename",
	"setattr",
	"fsync",
	"read_page",
	"unlink",
	"setxattr",
	"getxattr",
	"intent_getattr_async",
	"revalidate_lock",
	NULL
};

static const char * const md_timing_fields[] = { /* count, min_usec, max_usec, tot_usec, tot(usec^2) */
	"req_waittime",
	"mds_getattr",
	"mds_getattr_lock",
	"mds_close",
	"mds_readpage",
	"mds_connect",
	"mds_get_root",
	"mds_statfs",
	"ldlm_cancel",
	"obd_ping",
	"seq_query",
	"fld_query",
	NULL
};

/* Suffixes of the five metrics added for each md_timing_fields entry.
 * The order here is assumed in mdc_timing_sample(). */
static const char * const md_timing_suffixes[] = {
	"__count", "__min", "__max", "__sum", "__sumsqs", NULL
};

int mdc_general_schema_is_initialized(void)
{
	if (mdc_general_schema)
		return 0;
	else
		return -1;
}

int mdc_general_schema_init(lmdc_context_t ctxt)
{
	ldms_schema_t sch;
	int rc;
	int i, j;
	char str1[2*MAXNAMESIZE+1];
	const char *field;
	const char *sn;

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_general_schema_init()\n");
	if (ctxt->timing > 0)
		sn = "lustre_mdc_ops_timing";
	else
		sn = "lustre_mdc_ops";
	sch = ldms_schema_new(sn);
	if (sch == NULL) {
		ovis_log(ctxt->base.log, OVIS_LERROR, "%s schema new failed (%s)\n",
			 sn, STRERROR(errno));
		return -1;
	}
	field = "component_id";
	rc = comp_id_helper_schema_add(sch, &ctxt->base.cid);
	if (rc) {
		rc = -rc;
		goto err;
	}
	field = "job data";
	rc = jobid_helper_schema_add(sch);
	if (rc < 0)
		goto err;
	field = "fs_name";
	rc = ldms_schema_meta_array_add(sch, field, LDMS_V_CHAR_ARRAY, MAXNAMESIZE);
	if (rc < 0)
		goto err;
	field = "mdc";
	rc = ldms_schema_meta_array_add(sch, field, LDMS_V_CHAR_ARRAY, MAXNAMESIZE);
	if (rc < 0)
		goto err;
	field = "last_reset";
	rc = ldms_schema_meta_add(sch, field, LDMS_V_U32);
	if (rc < 0)
		goto err;
	/* add mdc md_stats entries */
	for (i = 0; mdc_md_stats_int64_t_entries[i] != NULL; i++) {
		field = mdc_md_stats_int64_t_entries[i];
		rc = ldms_schema_metric_add(sch, field, LDMS_V_S64);
		if (rc < 0)
			goto err;
	}
	/* add mdc stats timing entries */
	if (ctxt->timing > 0) {
		for (i = 0; md_timing_fields[i] != NULL; i++) {
			for (j = 0; md_timing_suffixes[j] != NULL; j++) {
				snprintf(str1, sizeof(str1), "%s%s",
					 md_timing_fields[i], md_timing_suffixes[j]);
				field = str1;
				rc = ldms_schema_metric_add(sch, field, LDMS_V_S64);
				if (rc < 0)
					goto err;
			}
		}
	}

	mdc_general_schema = sch;
	return 0;
err:
	ovis_log(ctxt->base.log, OVIS_LERROR, "%s schema creation failed to add %s. (%s)\n",
		 sn, field, STRERROR(-rc));
	ldms_schema_delete(sch);
	return -1;
}

void mdc_general_schema_fini(lmdc_context_t ctxt)
{
	ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_general_schema_fini()\n");
	if (mdc_general_schema != NULL) {
		ldms_schema_delete(mdc_general_schema);
		mdc_general_schema = NULL;
	}
}

/*
 * Get the mdt name from an mdc name by removing the -mdc-xxxxxxxxxxxxxxxx
 * suffix, e.g. "fsA-MDT0000-mdc-ffff8801" becomes "fsA-MDT0000".
 * Copies the full mdc name if it does not have the expected form.
 */
static void get_mdt_name(const char *mdc_name, char *buf, size_t buf_len)
{
	const char *d1;
	const char *d2;
	size_t len;

	snprintf(buf, buf_len, "%s", mdc_name);
	d1 = strchr(mdc_name, '-');
	if (d1 == NULL)
		return;
	d2 = strchr(d1 + 1, '-');
	if (d2 == NULL)
		return;
	len = d2 - mdc_name;
	if (len < buf_len)
		buf[len] = '\0';
}

ldms_set_t mdc_general_create(lmdc_context_t ctxt,
			      const char *fs_name,
			      const char *mdc_name)
{
	ldms_set_t set;
	int index;
	char instance_name[LDMS_PRODUCER_NAME_MAX + MAXNAMESIZE];
	char mdt_name[MAXNAMESIZE];

	ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_general_create() %s\n", mdc_name);
	snprintf(instance_name, sizeof(instance_name), "%s/%s",
		 ctxt->base.producer_name, mdc_name);
	set = ldms_set_new(instance_name, mdc_general_schema);
	if (!set) {
		ovis_log(ctxt->base.log, OVIS_LERROR, "failed to create set %s: %s\n",
			 instance_name, STRERROR(errno));
		return NULL;
	}
	ldms_set_producer_name_set(set, ctxt->base.producer_name);
	base_auth_set(&ctxt->auth, set);
	index = ldms_metric_by_name(set, "fs_name");
	ldms_metric_array_set_str(set, index, fs_name);
	index = ldms_metric_by_name(set, "mdc");
	get_mdt_name(mdc_name, mdt_name, sizeof(mdt_name));
	ldms_metric_array_set_str(set, index, mdt_name);
	comp_id_helper_metric_update(set, &ctxt->base.cid);
	ldms_set_publish(set);
	ldmsd_set_register(set, ctxt->base.cfg_name);
	return set;
}

/*
 * Reset the lustre counters in "path" by writing to it, and record
 * the time of the reset in the set.  Returns 0 on success, or errno.
 */
static int stats_reset(lmdc_context_t ctxt, const char *path, ldms_set_t set)
{
	FILE *sf;
	struct timeval now;
	int index;
	int rc = 0;

	sf = fopen(path, "w");
	if (sf == NULL) {
		rc = errno;
	} else {
		if (fwrite("\0", 1, 1, sf) != 1)
			rc = errno ? errno : EIO;
		if (fclose(sf) != 0 && rc == 0)
			rc = errno;
	}
	if (rc) {
		if (!ctxt->reset_failure_seen) {
			ctxt->reset_failure_seen = true;
			ovis_log(ctxt->base.log, OVIS_LWARNING,
				 "unable to reset counters in %s: %s. "
				 "Use auto_reset=0 or run ldmsd with more privileges.\n",
				 path, STRERROR(rc));
		}
		return rc;
	}
	gettimeofday(&now, NULL);
	index = ldms_metric_by_name(set, "last_reset");
	ldms_metric_set_u32(set, index, now.tv_sec);
	return 0;
}

/* Open a lustre stats file and skip past the "snapshot_time" line.
 * Returns NULL and sets *ec on failure. */
static FILE *stats_open(const char *path, int *ec)
{
	FILE *sf;
	char buf[512];

	sf = fopen(path, "r");
	if (sf == NULL) {
		*ec = ENOENT;
		return NULL;
	}
	/* The first line should always be "snapshot_time"
	   we will ignore it because it always contains the time that we read
	   from the file, not any information about when the stats last
	   changed */
	if (fgets(buf, sizeof(buf), sf) == NULL ||
	    strncmp("snapshot_time", buf, sizeof("snapshot_time")-1) != 0) {
		fclose(sf);
		*ec = ENOMSG;
		return NULL;
	}
	return sf;
}

/* This collects scalars only, and so reset condition is
 * if any metric overflows to negative.
 * If a metric overflows and accumulates all the way to positive again
 * (drop from last positive value but not negative), resetting
 * doesn't help; reset or no in this case we still have a bogus
 * interval with a lost chunk of event count or time count.
 *
 * The file is re-read at most once after a reset, so that a reset
 * that does not clear the condition cannot cause an endless loop.
 */
static int mdc_ops_sample(lmdc_context_t ctxt, const char *path,
			  ldms_set_t set)
{
	FILE *sf;
	char buf[512];
	char str1[MAXNAMESIZE+1];
	bool reset_done = false;
	int ec = 0;

start:
	sf = stats_open(path, &ec);
	if (sf == NULL)
		return ec;

	while (fgets(buf, sizeof(buf), sf)) {
		int64_t val1 = 0;
		int rc;
		int index;

		rc = sscanf(buf, "%64s %" SCNd64 " samples [%*[^]]]",
			    str1, &val1);
		if (rc != 2)
			continue;
		index = ldms_metric_by_name(set, str1);
		if (index <= 1)
			continue;
		if (val1 < 0) {
			if (ctxt->auto_reset && !reset_done) {
				fclose(sf);
				reset_done = true;
				if (stats_reset(ctxt, path, set) == 0)
					goto start;
				/* reset failed; record the data as is */
				sf = stats_open(path, &ec);
				if (sf == NULL)
					return ec;
				continue;
			}
			if (!ctxt->ops_negative_seen) {
				ctxt->ops_negative_seen = true;
				ovis_log(ctxt->base.log, OVIS_LWARNING,
					 "negative value %" PRId64 " in %s.\n", val1, path);
				ovis_log(ctxt->base.log, OVIS_LWARNING,
					 "Enable auto_reset or manage lustre better.\n");
			}
		}
		ldms_metric_set_s64(set, index, val1);
	}
	fclose(sf);
	return 0;
}

/* This collects count, sum and sum-squared so that mean and
 * standard deviation can be calculated. Also max and min values.
 * The reset condition is if any of these overflows to negative.
 * Additionally, the sum-squared value may have rolled over to be
 * < the sum before the sampler starts, which requires a reset
 * so that avg and stddev will be correct going forward.
 *
 * As in mdc_ops_sample(), the file is re-read at most once after
 * a reset.
 */
static int mdc_timing_sample(lmdc_context_t ctxt, const char *path,
			     ldms_set_t set)
{
	FILE *sf;
	char buf[512];
	char str1[MAXNAMESIZE+1];
	char str2[2*MAXNAMESIZE+1];
	bool reset_done = false;
	int ec = 0;

start:
	sf = stats_open(path, &ec);
	if (sf == NULL)
		return ec;

	while (fgets(buf, sizeof(buf), sf)) {
		int64_t valmin = 0, valmax = 0, valsum = 0, valsumsqs = 0,
			valcount = 0;
		int rc;
		int index;
		/* e.g.: metric 20144288856 samples [usec] 2 502967 245254126325 275563452014813 */
		rc = sscanf(buf, "%64s %" SCNd64 " samples [%*[^]]]"
			    " %" SCNd64 " %" SCNd64 " %" SCNd64 " %" SCNd64,
			    str1, &valcount, &valmin, &valmax, &valsum,
			    &valsumsqs);
		if (rc != 6)
			continue;
		snprintf(str2, sizeof(str2), "%s__count", str1);
		index = ldms_metric_by_name(set, str2);
		if (index < 1)
			continue;
		if (valcount < 0 || valsum < 0 || valsumsqs < 0 || valsumsqs < valsum) {
			if (ctxt->auto_reset && !reset_done) {
				fclose(sf);
				reset_done = true;
				if (stats_reset(ctxt, path, set) == 0)
					goto start;
				/* reset failed; record the data as is */
				sf = stats_open(path, &ec);
				if (sf == NULL)
					return ec;
				continue;
			}
			if (!ctxt->timing_negative_seen) {
				ctxt->timing_negative_seen = true;
				ovis_log(ctxt->base.log, OVIS_LWARNING,
					 "Overflowed value in %s.\n", path);
				ovis_log(ctxt->base.log, OVIS_LWARNING,
					 "Enable auto_reset or manage lustre better.\n");
				ovis_log(ctxt->base.log, OVIS_LWARNING,
					 "count %" PRId64 " valsum %" PRId64 " valsumsqs %" PRId64 "\n",
					 valcount, valsum, valsumsqs);
			}
		}
		ldms_metric_set_s64(set, index, valcount);
		ldms_metric_set_s64(set, index+1, valmin);
		ldms_metric_set_s64(set, index+2, valmax);
		ldms_metric_set_s64(set, index+3, valsum);
		ldms_metric_set_s64(set, index+4, valsumsqs);
	}
	fclose(sf);
	return 0;
}

/*
 * per lustre/obdclass/lprocfs_counters.c and reset code in
 * lprocfs_stats_seq_write, the counters are __S64 (signed 64 bit)
 */
void mdc_general_sample(lmdc_context_t ctxt, const char *mdc_name,
			const char *md_stats_path, const char *timing_stats_path,
			ldms_set_t set)
{
	int ec1, ec2 = 0;

	ldms_transaction_begin(set);
	jobid_helper_metric_update(set);
	ec1 = mdc_ops_sample(ctxt, md_stats_path, set);
	if (!ec1) {
		if (ctxt->timing > 0)
			ec2 = mdc_timing_sample(ctxt, timing_stats_path, set);
	} else {
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_md_stats_sample %s fail (%s)\n",
			 md_stats_path, STRERROR(ec1));
	}
	if (ec2)
		ovis_log(ctxt->base.log, OVIS_LDEBUG, "mdc_timing_sample %s fail (%s)\n",
			 timing_stats_path, STRERROR(ec2));
	ldms_transaction_end(set);
}
