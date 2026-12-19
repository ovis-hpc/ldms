/* -*- c-basic-offset: 8 -*-
 * Copyright (c) 2022 National Technology & Engineering Solutions
 * of Sandia, LLC (NTESS). Under the terms of Contract DE-NA0003525 with
 * NTESS, the U.S. Government retains certain rights in this software.
 * Copyright (c) 2022 Open Grid Computing, Inc. All rights reserved.
 *
 * This software is available to you under a choice of one of two
 * licenses.  You may choose to be licensed under the terms of the GNU
 * General Public License (GPL) Version 2, available from the file
 * COPYING in the main directory of this source tree, or the BSD-type
 * license below:
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *      Redistributions of source code must retain the above copyright
 *      notice, this list of conditions and the following disclaimer.
 *
 *      Redistributions in binary form must reproduce the above
 *      copyright notice, this list of conditions and the following
 *      disclaimer in the documentation and/or other materials provided
 *      with the distribution.
 *
 *      Neither the name of Sandia nor the names of any contributors may
 *      be used to endorse or promote products derived from this software
 *      without specific prior written permission.
 *
 *      Neither the name of Open Grid Computing nor the names of any
 *      contributors may be used to endorse or promote products derived
 *      from this software without specific prior written permission.
 *
 *      Modified source versions must be plainly marked as such, and
 *      must not be misrepresented as being the original software.
 *
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#define _GNU_SOURCE

#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <errno.h>

#include <openssl/sha.h>

#include <jansson.h>
#include "coll/rbt.h"

#include "ldmsd.h"
#include "ldmsd_request.h"

static ovis_log_t as_is_log;
/* Macro to put error message in both ldmsd log and `reqc` */
#define AS_IS_ERR(reqc, rc, fmt, ...) do { \
	ovis_log(as_is_log, OVIS_LERROR, fmt, ##__VA_ARGS__); \
	if (reqc) { \
		(reqc)->errcode = rc; \
		Snprintf(&(reqc)->line_buf, &(reqc)->line_len, fmt, ##__VA_ARGS__); \
	} \
} while (0)

/* Macro to log a message to the ldmsd log only, for use on the decompose
 * (sampling/store) path where there is no `reqc` to report back to. */
#define AS_IS_LOG(level, fmt, ...) \
	ovis_log(as_is_log, level, fmt, ##__VA_ARGS__)


static ldmsd_decomp_t as_is_config(ldmsd_strgp_t strgp,
			json_t *cfg, ldmsd_req_ctxt_t reqc);
static int as_is_decompose(ldmsd_strgp_t strgp, ldms_set_t set,
				     ldmsd_row_list_t row_list, int *row_count,
				     void **decomp_ctxt);
static void as_is_release_rows(ldmsd_strgp_t strgp,
					 ldmsd_row_list_t row_list);
static void as_is_release_decomp(ldmsd_strgp_t strgp);

static struct ldmsd_decomp_s decomp_as_is = {
	.config = as_is_config,
	.decompose = as_is_decompose,
	.release_rows = as_is_release_rows,
	.release_decomp = as_is_release_decomp,
};

ldmsd_decomp_t get()
{
	as_is_log = ovis_log_register("store.decomp.as_is", "Messages for the as_is decomposition");
	if (!as_is_log) {
		ovis_log(NULL, OVIS_LWARN,
			"Failed to create the as_is "
			"decomposition plugin's log subsystem. "
			"Error %d.\n", errno);
	}
	return &decomp_as_is;
}

/* common index config descriptor */
typedef struct as_is_index_s {
	char *name;
	int col_count;
	char **col_names; /* names of cols for the index */
	int *col_idx; /* dst columns composing the index */
} *as_is_index_t;

/* ==== as-is decomposition === */

/* describing a column */
typedef struct as_is_col_cfg_s {
	enum ldms_value_type col_type; /* value type of the column */
	char *name; /* column name */
	int set_mid; /* metric ID */
	enum ldms_value_type set_mtype; /* type of set[mid], not to confuse with col_type */
	int set_mlen; /* array length of set[mid] */
	int rec_mid; /* record member ID (if metric is a record) */
	int array_len; /* length of the array, if col_type is array */
} *as_is_col_cfg_t;

typedef struct as_is_row_cfg_s {
	struct rbn rbn; /* rbn (inserted to cfg->row_cfg_rbt) */
	char *schema_name; /* row schema name */
	int col_count;
	int idx_count;
	as_is_col_cfg_t cols; /* array of struct */
	as_is_index_t idxs; /* array of struct */
	size_t row_sz;
	/* Non-zero if this entry is a cached record of a *permanent*,
	 * schema-deterministic build failure (unsupported metric type,
	 * missing index column) rather than a usable row config. Caching
	 * the failure avoids rebuilding -- and re-logging -- the same
	 * failure on every sample for a schema that can never succeed. */
	int build_errno;
} *as_is_row_cfg_t;

static int row_cfg_cmp(void *tree_key, const void *key)
{
	return strcmp(tree_key, key);
}

typedef struct as_is_cfg_s {
	struct ldmsd_decomp_s decomp;
	int idx_count;
	struct rbt row_cfg_rbt;
	struct as_is_index_s idxs[OVIS_FLEX];
} *as_is_cfg_t;

/* str - int pair */
struct str_int_s {
	const char *str;
	int i;
};

struct str_int_tbl_s {
	int len;
	struct str_int_s ent[OVIS_FLEX];
};

int str_int_cmp(const void *a, const void *b)
{
	const struct str_int_s *sa = a, *sb = b;
	return strcmp(sa->str, sb->str);
}

static void as_is_cfg_free(as_is_cfg_t dcfg)
{
	int i, j;
	as_is_index_t didx;
	for (i = 0; i < dcfg->idx_count; i++) {
		didx = &dcfg->idxs[i];
		/* names in idx */
		for (j = 0; j < didx->col_count; j++) {
			free(didx->col_names[j]);
		}
		free(didx->col_names);
		free(didx->col_idx);
		free(didx->name);
	}
	free(dcfg);
}

static void
as_is_release_decomp(ldmsd_strgp_t strgp)
{
	if (strgp->decomp) {
		as_is_cfg_free((void*)strgp->decomp);
		strgp->decomp = NULL;
	}
}

static ldmsd_decomp_t as_is_config(ldmsd_strgp_t strgp, json_t *jcfg,
					ldmsd_req_ctxt_t reqc)
{
	as_is_cfg_t dcfg = NULL;
	as_is_index_t didx;
	int j, k, n_idx;
	json_t *jname, *jidxs, *jidx_cols, *jidx_col, *jidx;

	/* indices */
	jidxs = json_object_get(jcfg, "indices");
	if (!jidxs) {
		n_idx = 0;
	} else {
		if (!json_is_array(jidxs)) {
			AS_IS_ERR(reqc, EINVAL,
				"The 'indices' key must refer to an array.\n");
			errno = 0;
			return NULL;
		}
		n_idx = json_array_size(jidxs);
	}
	dcfg = calloc(1, sizeof(*dcfg) + n_idx * sizeof(dcfg->idxs[0]));
	if (!dcfg)
		goto err_enomem;
	rbt_init(&dcfg->row_cfg_rbt, row_cfg_cmp);
	dcfg->decomp = decomp_as_is;
	dcfg->idx_count = n_idx;
	if (!n_idx)
		goto out;

	/* foreach index */
	json_array_foreach(jidxs, j, jidx) {
		didx = &dcfg->idxs[j];
		if (!json_is_object(jidx)) {
			AS_IS_ERR(reqc, EINVAL,
				"strgp '%s': index '%d': "
				"an index entry must be a dictionary.\n",
				strgp->obj.name, j);
			goto err_0;
		}
		jname = json_object_get(jidx, "name");
		if (!jname) {
			AS_IS_ERR(reqc, EINVAL,
				"strgp '%s': index '%d': "
				"index['name'] is required.\n",
				strgp->obj.name, j);
			goto err_0;
		}
		if (!json_is_string(jname)) {
			AS_IS_ERR(reqc, EINVAL,
				"strgp '%s': index '%d': "
				"index['name'] must be a string.\n",
				strgp->obj.name, j);
			goto err_0;
		}
		didx->name = strdup(json_string_value(jname));
		if (!didx->name)
			goto err_enomem;
		jidx_cols = json_object_get(jidx, "cols");
		if (!jidx_cols || !json_is_array(jidx_cols)) {
			AS_IS_ERR(reqc, EINVAL,
				"strgp '%s': index '%d': "
				"index['cols'] is required.\n",
				strgp->obj.name, j);
			goto err_0;
		}
		didx->col_count = json_array_size(jidx_cols);
		didx->col_names = calloc(1, didx->col_count * sizeof(didx->col_names[0]));
		if (!didx->col_names)
			goto err_enomem;
		json_array_foreach(jidx_cols, k, jidx_col) {
			if (!json_is_string(jidx_col)) {
				AS_IS_ERR(reqc, EINVAL,
					"strgp '%s': index '%d': "
					"index['cols'][%d] must be a string.\n",
					strgp->obj.name, j, k);
				goto err_0;
			}
			didx->col_names[k] = strdup(json_string_value(jidx_col));
			if (!didx->col_names[k])
				goto err_enomem;
		}
}
 out:
	return &dcfg->decomp;
 err_enomem:
	AS_IS_ERR(reqc, errno, "Not enough memory\n");
 err_0:
	if (dcfg)
		as_is_cfg_free(dcfg);
	return NULL;
}

/* protected by strgp->lock */
static as_is_row_cfg_t
get_row_cfg(as_is_cfg_t dcfg, ldms_set_t set)
{
	char *name = NULL;
	int i, j, k, rec_card, set_card, name_len, col_count;
	as_is_row_cfg_t drow = NULL;
	as_is_col_cfg_t dcol = NULL;
	enum ldms_value_type mtype;
	ldms_mval_t lh, le, rec_array, rec;
	size_t marray_len, col_array_len;
	const char *mname;
	const char *ss_name = ldms_set_schema_name_get(set);
	ldms_digest_t ldms_digest = ldms_set_digest_get(set);

	assert(ss_name != NULL);
	assert(ldms_digest != NULL);
	name_len = asprintf(&name, "%s_%02hhx%02hhx%02hhx%hhx",
			ldms_set_schema_name_get(set),
			ldms_digest->digest[0],
			ldms_digest->digest[1],
			ldms_digest->digest[2],
			(unsigned char)(ldms_digest->digest[3] >> 4));
	if (name_len < 0) {
		AS_IS_LOG(OVIS_LCRIT,
			"set '%s': memory allocation failure while "
			"building the row config key.\n", ss_name);
		return NULL;
	}
	drow = (void*)rbt_find(&dcfg->row_cfg_rbt, name);
	if (drow) {
		if (drow->build_errno) {
			/* Cached permanent failure: same error as the first
			 * time, without rebuilding the row config or
			 * re-logging the same message every sample. */
			errno = drow->build_errno;
			free(name);
			return NULL;
		}
		goto out;
	}

	/* first time seeing this set schema; create decomp row config */

	/* determine number of columns from set schema */
	set_card = ldms_set_card_get(set);
	col_count = 1; /* the first col is `timestamp` (meta metric) */
	for (i = 0; i < set_card; i++) {
		mtype = ldms_metric_type_get(set, i);
		switch (mtype) {
		case LDMS_V_CHAR:
		case LDMS_V_S8:
		case LDMS_V_U8:
		case LDMS_V_S16:
		case LDMS_V_U16:
		case LDMS_V_S32:
		case LDMS_V_U32:
		case LDMS_V_S64:
		case LDMS_V_U64:
		case LDMS_V_F32:
		case LDMS_V_D64:
		case LDMS_V_CHAR_ARRAY:
		case LDMS_V_S8_ARRAY:
		case LDMS_V_U8_ARRAY:
		case LDMS_V_S16_ARRAY:
		case LDMS_V_U16_ARRAY:
		case LDMS_V_S32_ARRAY:
		case LDMS_V_U32_ARRAY:
		case LDMS_V_S64_ARRAY:
		case LDMS_V_U64_ARRAY:
		case LDMS_V_F32_ARRAY:
		case LDMS_V_D64_ARRAY:
			/* primitives and arrays are counted as 1 column */
			col_count += 1;
			break;
		case LDMS_V_RECORD_TYPE:
			/* skip */
			break;
		case LDMS_V_LIST:
			lh = ldms_metric_get(set, i);
			le = ldms_list_first(set, lh, &mtype, &marray_len);
			if (!le) {
				/* List empty .. set is not ready */
				AS_IS_LOG(OVIS_LWARN,
					"set '%s': metric '%s' (list) is "
					"empty; the set may not be fully "
					"populated yet.\n",
					ldms_set_schema_name_get(set),
					ldms_metric_name_get(set, i));
				errno = EINVAL;
				goto out;
			}
			if (mtype == LDMS_V_RECORD_INST) {
				rec_card = ldms_record_card(le);
				col_count += rec_card;
			} else {
				col_count += 1;
			}
			break;
		case LDMS_V_RECORD_ARRAY:
			/* treat record_array like list head */
			rec_array = ldms_metric_get(set, i);
			rec = ldms_record_array_get_inst(rec_array, 0);
			rec_card = ldms_record_card(rec);
			col_count += rec_card;
			break;
		default:
			/* unsupported type */
			AS_IS_LOG(OVIS_LERROR,
				"set '%s': metric '%s' has an unsupported "
				"value type (%d); the as_is decomposition "
				"cannot build a row config for this set. "
				"This condition is permanent for this "
				"schema and will not be re-logged.\n",
				ss_name, ldms_metric_name_get(set, i), mtype);
			errno = ENOTSUP;
			goto err_cache;
		}
	}

	drow = calloc(1, sizeof(*drow));
	if (!drow) {
		AS_IS_LOG(OVIS_LCRIT,
			"set '%s': memory allocation failure while "
			"allocating row configuration.\n", ss_name);
		goto out;
	}
	drow->schema_name = name; /* give `name` to decomp row config */
	drow->idx_count = dcfg->idx_count;
	drow->col_count = col_count;
	rbn_init(&drow->rbn, drow->schema_name);
	name = NULL;
	drow->cols = calloc(col_count, sizeof(drow->cols[0]));
	if (!drow->cols)
		goto err;
	drow->idxs = calloc(dcfg->idx_count, sizeof(drow->idxs[0]));
	if (!drow->idxs)
		goto err;

	ldmsd_row_t row = NULL;

	drow->row_sz =  sizeof(*row) +
			sizeof(row->cols[0])*drow->col_count +
			sizeof(row->indices[0])*drow->idx_count +
			sizeof(union ldms_value);

	/* create timestamp column */
	dcol = &drow->cols[0];
	dcol->set_mid = LDMSD_META_METRIC_ID_TIMESTAMP;
	dcol->array_len = 1;
	dcol->rec_mid = -1;
	dcol->col_type = LDMS_V_TIMESTAMP;
	name_len = asprintf(&dcol->name, "timestamp");
	if (!name_len)
		goto err;

	col_count = 1;

	/* create other columns */
	for (i = 0; i < set_card; i++) {
		mtype = ldms_metric_type_get(set, i);
		switch (mtype) {
		case LDMS_V_CHAR:
		case LDMS_V_S8:
		case LDMS_V_U8:
		case LDMS_V_S16:
		case LDMS_V_U16:
		case LDMS_V_S32:
		case LDMS_V_U32:
		case LDMS_V_S64:
		case LDMS_V_U64:
		case LDMS_V_F32:
		case LDMS_V_D64:
		case LDMS_V_CHAR_ARRAY:
		case LDMS_V_S8_ARRAY:
		case LDMS_V_U8_ARRAY:
		case LDMS_V_S16_ARRAY:
		case LDMS_V_U16_ARRAY:
		case LDMS_V_S32_ARRAY:
		case LDMS_V_U32_ARRAY:
		case LDMS_V_S64_ARRAY:
		case LDMS_V_U64_ARRAY:
		case LDMS_V_F32_ARRAY:
		case LDMS_V_D64_ARRAY:
			dcol = &drow->cols[col_count++];
			dcol->set_mid = i;
			dcol->array_len = ldms_metric_array_get_len(set, i);
			dcol->col_type = mtype;
			dcol->set_mtype = mtype;
			dcol->set_mlen = 1;
			name_len = asprintf(&dcol->name, "%s", ldms_metric_name_get(set, i));
			if (name_len < 0)
				goto err;
			dcol->rec_mid = -1; /* not a record */
			break;
		case LDMS_V_RECORD_TYPE:
			/* skip */
			break;
		case LDMS_V_LIST:
			lh = ldms_metric_get(set, i);
			le = ldms_list_first(set, lh, &mtype, &marray_len);
			assert(le);
			if (mtype == LDMS_V_RECORD_INST) {
				mname = ldms_metric_name_get(set, i);
				rec_card = ldms_record_card(le);
				for (j = 0; j < rec_card; j++) {
					dcol = &drow->cols[col_count++];
					dcol->col_type = ldms_record_metric_type_get(le, j, &marray_len);
					dcol->set_mid = i;
					dcol->set_mtype = LDMS_V_LIST;
					dcol->set_mlen = 1;
					dcol->rec_mid = j;
					dcol->array_len = marray_len;
					name_len = asprintf(&dcol->name,
							"%s.%s", mname,
							ldms_record_metric_name_get(le, j));
					if (name_len < 0)
						goto err;
				}
			} else {
				dcol = &drow->cols[col_count++];
				dcol->col_type = mtype;
				dcol->set_mid = i;
				dcol->set_mtype = LDMS_V_LIST;
				dcol->set_mlen = 1;
				dcol->rec_mid = -1;
				dcol->array_len = marray_len;
				name_len = asprintf(&dcol->name, "%s", ldms_metric_name_get(set, i));
				if (name_len < 0)
					goto err;
			}
			break;
		case LDMS_V_RECORD_ARRAY:
			rec_array = ldms_metric_get(set, i);
			marray_len = ldms_record_array_len(rec_array);
			rec = ldms_record_array_get_inst(rec_array, 0);
			mname = ldms_metric_name_get(set, i);
			rec_card = ldms_record_card(rec);
			for (j = 0; j < rec_card; j++) {
				dcol = &drow->cols[col_count++];
				dcol->col_type = ldms_record_metric_type_get(rec, j, &col_array_len);
				dcol->set_mid = i;
				dcol->set_mtype = LDMS_V_RECORD_ARRAY;
				dcol->set_mlen = marray_len;
				dcol->rec_mid = j;
				dcol->array_len = col_array_len;
				name_len = asprintf(&dcol->name,
						"%s.%s", mname,
						ldms_record_metric_name_get(rec, j));
				if (name_len < 0)
					goto err;
			}
			break;
		default:
			/* unsupported type */
			AS_IS_LOG(OVIS_LERROR,
				"set '%s': metric '%s' has an unsupported "
				"value type (%d) while building row '%s'. "
				"This condition is permanent for this "
				"schema and will not be re-logged.\n",
				ss_name, ldms_metric_name_get(set, i), mtype,
				drow->schema_name);
			errno = ENOTSUP;
			goto err_cache;
		}
	}

	/* index */
	for (i = 0; i < dcfg->idx_count; i++) {
		as_is_index_t didx = &dcfg->idxs[i];
		as_is_index_t ridx = &drow->idxs[i];
		*ridx = *didx;
		ridx->col_idx = calloc(ridx->col_count, sizeof(ridx->col_idx[0]));
		if (!ridx->col_idx)
			goto err;
		drow->row_sz += sizeof(*row->indices[0]) +
				ridx->col_count * sizeof(row->indices[0]->cols[0]);
		/* resolve col id */
		for (j = 0; j < ridx->col_count; j++) {
			for (k = 0; k < drow->col_count; k++) {
				dcol = &drow->cols[k];
				if (0 == strcmp(dcol->name, ridx->col_names[j]))
					break;
			}
			if (k == drow->col_count) {
				/* column not found */
				AS_IS_LOG(OVIS_LERROR,
					"set '%s': index '%s' references "
					"column '%s' which does not exist "
					"in row '%s'. This condition is "
					"permanent for this schema and will "
					"not be re-logged.\n",
					ss_name, ridx->name,
					ridx->col_names[j], drow->schema_name);
				errno = ENOENT;
				goto err_cache;
			}
			ridx->col_idx[j] = k;
		}
	}

	/* insert into the tree */
	rbt_ins(&dcfg->row_cfg_rbt, &drow->rbn);

 out:
	if (name)
		free(name);
	return drow;

 err:
	/* All remaining `goto err` sites are allocation failures; the
	 * errno check is kept as a defensive fallback in case a future
	 * change adds a non-ENOMEM path here. */
	if (errno == ENOMEM) {
		AS_IS_LOG(OVIS_LCRIT,
			"set '%s': memory allocation failure while "
			"building row '%s' configuration.\n",
			ss_name, drow->schema_name);
	} else {
		AS_IS_LOG(OVIS_LERROR,
			"set '%s': failed to build row '%s' "
			"configuration: %s.\n",
			ss_name, drow->schema_name, strerror(errno));
	}
	if (name)
		free(name);
	if (drow->cols) {
		for (i = 0; i < drow->col_count; i++) {
			free(drow->cols[i].name);
		}
		free(drow->cols);
	}
	if (drow->idxs) {
		for (i = 0; i < drow->idx_count; i++) {
			if (!drow->idxs[i].col_idx)
				continue;
			free(drow->idxs[i].col_idx);
		}
		free(drow->idxs);
	}
	free(drow->schema_name);
	free(drow);
	return NULL;

 err_cache:
	/* Only two call sites jump here, both schema-deterministic
	 * (permanent) failures -- same outcome on every future sample of
	 * this schema+digest, so there is no point rebuilding or
	 * re-detecting them:
	 *   1. unsupported metric type (either pass over the schema)
	 *   2. a strgp index names a column that doesn't exist
	 * Both already logged the error at the point of detection, above;
	 * this label's only job is to record that failure in the cache
	 * (dcfg->row_cfg_rbt) under the same key a successful row config
	 * would use, so the next call finds it via the `drow->build_errno`
	 * check at the top of this function and returns immediately
	 * instead of repeating the failed build. */
	if (!drow) {
		/* Scenario: unsupported type found on the FIRST pass over
		 * the schema (sizing columns), before any row config
		 * struct existed yet. `name` is the schema+digest key that
		 * would have been used for a real row config -- reuse it
		 * for this cached failure entry instead. */
		drow = calloc(1, sizeof(*drow));
		if (!drow) {
			/* Can't even allocate the marker; give up caching
			 * and fall back to retrying (and re-logging) on the
			 * next call. */
			free(name);
			return NULL;
		}
		drow->schema_name = name;
		name = NULL;
		rbn_init(&drow->rbn, drow->schema_name);
		drow->build_errno = errno;
	} else {
		/* Scenario: unsupported type found on the SECOND pass
		 * (building columns), or a missing index column found
		 * while resolving indices -- either way, a row config was
		 * already allocated and partially filled in. Strip it down
		 * to a bare marker under its existing key rather than
		 * throwing it away and allocating a fresh one.
		 * Note: only `col_idx` is owned by drow->idxs[] -- the
		 * `name`/`col_names` fields are borrowed from dcfg->idxs
		 * and must not be freed here, matching the cleanup in
		 * `err:` above. */
		if (drow->cols) {
			for (i = 0; i < drow->col_count; i++)
				free(drow->cols[i].name);
			free(drow->cols);
			drow->cols = NULL;
		}
		if (drow->idxs) {
			for (i = 0; i < drow->idx_count; i++) {
				if (drow->idxs[i].col_idx)
					free(drow->idxs[i].col_idx);
			}
			free(drow->idxs);
			drow->idxs = NULL;
		}
		drow->build_errno = errno;
	}
	/* Both scenarios converge here: `drow` is now a cached failure entry
	 * (build_errno != 0, no cols/idxs) inserted under the schema's
	 * lookup key, so the next get_row_cfg() call for this schema hits
	 * the cache and returns this same errno without rebuilding. */
	rbt_ins(&dcfg->row_cfg_rbt, &drow->rbn);
	if (name)
		free(name);
	errno = drow->build_errno;
	return NULL;
}

static union ldms_value fill = {0};

static int as_is_decompose(ldmsd_strgp_t strgp, ldms_set_t set,
				ldmsd_row_list_t row_list, int *row_count,
				void **decomp_ctxt)
{
	as_is_cfg_t dcfg = (void*)strgp->decomp;
	as_is_row_cfg_t drow;
	as_is_col_cfg_t dcol;
	ldmsd_row_t row;
	ldmsd_col_t col;
	ldmsd_row_index_t idx;
	ldms_mval_t mval, lh, le;
	enum ldms_value_type mtype;
	size_t mlen;
	int j, k, c, mid, rc, rec_mid;
	int col_count;
	struct _col_mval_s {
		as_is_col_cfg_t dcol;
		union {
			ldms_mval_t set_mval;
			ldms_mval_t lh;
			ldms_mval_t rec_array;
		};
		union {
			ldms_mval_t le;
			ldms_mval_t rec;
		};
		ldms_mval_t col_mval;
		size_t col_mlen;
		int use_fill;
		int rec_array_idx;
	} *col_mvals = NULL, *mcol;
	ldms_digest_t ldms_digest;
	TAILQ_HEAD(, _list_entry) list_cols;
	int row_more_le;
	struct ldms_timestamp ts;
	ldms_mval_t meta;

	if (!TAILQ_EMPTY(row_list)) {
		AS_IS_LOG(OVIS_LERROR,
			"set '%s': decompose() called with a non-empty "
			"row_list; this is a caller error.\n",
			ldms_set_schema_name_get(set));
		return EINVAL;
	}

	ts = ldms_transaction_timestamp_get(set);

	TAILQ_INIT(&list_cols);
	ldms_digest = ldms_set_digest_get(set);

	drow = get_row_cfg(dcfg, set);
	if (!drow)
		return errno;

	col_count = drow->col_count;

	*row_count = 0;

	/* col_mvals is a temporary scratch paper to create rows from
	 * a set with records. col_mvals is freed at the end of
	 * `make_row`. */
	col_mvals = calloc(col_count, sizeof(col_mvals[0]));
	if (!col_mvals) {
		rc = ENOMEM;
		goto err_0;
	}
	for (j = 0; j < col_count; j++) {
		dcol = &drow->cols[j];
		mcol = &col_mvals[j];
		mcol->dcol = dcol;
		mid = dcol->set_mid;
		assert(mid >= 0);
		mcol->le = NULL;

		if (mid == LDMSD_META_METRIC_ID_TIMESTAMP) {
			/* mcol->mval will be assigned in `make_row` */
			continue;
		}

		assert(mid < LDMSD_META_METRIC_ID_FIRST);

		mcol->set_mval = ldms_metric_get(set, mid);
		mtype = ldms_metric_type_get(set, mid);

		assert( mcol->dcol->set_mtype == mtype );

		if (mtype == LDMS_V_LIST)
			goto col_mvals_list;
		if (mtype == LDMS_V_RECORD_ARRAY)
			goto col_mvals_rec_array;
		assert(mtype <= LDMS_V_D64_ARRAY);
		/* primitives & array of primitives */
		mcol->col_mval = mcol->set_mval;
		mcol->col_mlen = ldms_metric_array_get_len(set, dcol->set_mid);
		continue;

	col_mvals_list:
		/* list */
		lh = mcol->set_mval;
		le = mcol->le = ldms_list_first(set, lh, &mtype, &mlen);
		if (!le) /* list end .. use 'fill' */
			goto col_mvals_fill;
		if (mtype == LDMS_V_RECORD_INST)
			goto col_mvals_rec;
		if (mtype != dcol->col_type) /* type mismatched */
			goto col_mvals_fill;
		/* list of primitives */
		mcol->col_mval = le;
		mcol->col_mlen = mlen;
		continue;

	col_mvals_rec:
		/* handling record in list */
		rec_mid = dcol->rec_mid;
		assert(rec_mid >= 0);
		mval = ldms_record_metric_get(le, rec_mid);
		if (!mval) {
			/* no record member */
			goto col_mvals_fill;
		}
		mcol->col_mval = mval;
		mtype = ldms_record_metric_type_get(le, rec_mid, &mcol->col_mlen);
		if (mtype != dcol->col_type) /* type mismatched */
			goto col_mvals_fill;
		continue;

	col_mvals_rec_array:
		/* handling record in array */
		rec_mid = dcol->rec_mid;
		assert(rec_mid >= 0);
		mcol->rec_array_idx = 0;
		mcol->rec = ldms_record_array_get_inst(mcol->rec_array, 0);
		mval = ldms_record_metric_get(mcol->rec, rec_mid);
		if (!mval) {
			/* no record member */
			goto col_mvals_fill;
		}
		mcol->col_mval = mval;
		mtype = ldms_record_metric_type_get(mcol->rec, rec_mid, &mcol->col_mlen);
		if (mtype != dcol->col_type) /* type mismatched */
			goto col_mvals_fill;
		continue;

	col_mvals_fill:
		mcol->use_fill = 1;
		mcol->le = NULL;
		mcol->col_mval = &fill; /* this is { 0 } */
		mcol->col_mlen = 1;
	}

 make_row: /* make/expand rows according to col_mvals */
	row = calloc( 1, drow->row_sz );
	if (!row) {
		rc = errno;
		goto err_0;
	}
	row->schema_name = drow->schema_name;
	row->schema_digest = ldms_digest;
	row->idx_count = drow->idx_count;
	row->col_count = drow->col_count;

	/*
	 * row memory format:
	 * - ldmsd_row_s
	 * - cols[] (array of col structure)
	 * - idx[idx_count] (array of pointers)
	 * - idx[0] structure
	 * - idx[1] structure
	 * - ...
	 * - idx[idx_count-1] structure
	 * - meta[0] (for meta metrics such as timestamp)
	 */

	/* indices */
	row->indices = (void*)&row->cols[row->col_count];
	idx = (void*)&row->indices[row->idx_count];
	for (j = 0; j < row->idx_count; j++) {
		row->indices[j] = idx;
		idx->col_count = drow->idxs[j].col_count;
		idx->name = drow->idxs[j].name;
		for (k = 0; k < idx->col_count; k++) {
			c = drow->idxs[j].col_idx[k];
			idx->cols[k] = &row->cols[c];
		}
		idx = (void*)&idx->cols[idx->col_count];
	}

	/* meta mvals are next to the idx data */
	meta = (void*)idx;

	row_more_le = 0;
	/* cols */
	for (j = 0; j < row->col_count; j++) {
		col = &row->cols[j];
		dcol = &drow->cols[j];
		mcol = &col_mvals[j];

		col->metric_id = dcol->set_mid;
		col->rec_metric_id = dcol->rec_mid;

		col->name = dcol->name;
		col->type = dcol->col_type;
		col->array_len = mcol->col_mlen;
		if (dcol->set_mid == LDMSD_META_METRIC_ID_TIMESTAMP) {
			meta->v_ts = ts;
			col->mval = meta;
		} else {
			col->mval = mcol->col_mval;
		}

		if (!mcol->le) /* no more elements */
			continue;

		if (mcol->dcol->set_mtype == LDMS_V_RECORD_ARRAY) {
			/* next record in the record_array */
			mcol->rec_array_idx++;
			mcol->rec = ldms_record_array_get_inst(mcol->rec_array, mcol->rec_array_idx);
			if (!mcol->rec) {
				/* no more entries */
				goto col_fill;
			}
			mcol->col_mval = ldms_record_metric_get(mcol->rec, mcol->dcol->rec_mid);
			mtype = ldms_record_metric_type_get(mcol->le, mcol->dcol->rec_mid, &mcol->col_mlen);
			row_more_le = 1;	/* another record: another row */
			continue;
		}

		/* step to next element in the list */
		mcol->le = ldms_list_next(set, mcol->le, &mtype, &mcol->col_mlen);
		if (!mcol->le)
			goto col_fill;
		row_more_le = 1;
		if (mcol->dcol->rec_mid >= 0) {
			/* expect record */
			rec_mid = mcol->dcol->rec_mid;
			/* extract the record metric */
			mcol->col_mval = ldms_record_metric_get(mcol->le, rec_mid);
			mtype = ldms_record_metric_type_get(mcol->le, rec_mid, &mcol->col_mlen);
		} else {
			/* expect list of primitives */
			if (dcol->col_type > LDMS_V_D64_ARRAY)
				goto col_fill;
			mcol->col_mval = mcol->le;
		}
		continue;
	col_fill:
		mcol->le = NULL;
		mcol->use_fill = 1;
		mcol->col_mval = &fill;
		mcol->col_mlen = 1;
	}
	TAILQ_INSERT_TAIL(row_list, row, entry);
	(*row_count)++;
	row = NULL;
	if (row_more_le)
		goto make_row;
	free(col_mvals);
	col_mvals = NULL;
	return 0;
 err_0:
	/* clean up stuff here */
	AS_IS_LOG(OVIS_LCRIT,
		"set '%s': memory allocation failure while decomposing "
		"a sample into rows.\n", ldms_set_schema_name_get(set));
	if (col_mvals)
		free(col_mvals);
	as_is_release_rows(strgp, row_list);
	return rc;
}

static void as_is_release_rows(ldmsd_strgp_t strgp,
					 ldmsd_row_list_t row_list)
{
	ldmsd_row_t row;
	while ((row = TAILQ_FIRST(row_list))) {
		TAILQ_REMOVE(row_list, row, entry);
		free(row);
	}
}