/* -*- c-basic-offset: 8 -*- */
/* Copyright 2021 Lawrence Livermore National Security, LLC
 * See the top-level COPYING file for details.
 *
 * SPDX-License-Identifier: (GPL-2.0 OR BSD-3-Clause)
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#include "ldms.h"
#include "ldmsd.h"
#include "lustre_general.h"

static const char * const osd_uint64_t_fields[] = {
        "filesfree",
        "filestotal",
        "kbytesavail",
        "kbytesfree",
        "kbytestotal",
        NULL
};

static int schema_add_u64_list(ldms_schema_t sch, const char * const *list,
                               const char **field)
{
        int rc;
        int i;

        for (i = 0; list[i] != NULL; i++) {
                *field = list[i];
                rc = ldms_schema_metric_add(sch, list[i], LDMS_V_U64);
                if (rc < 0)
                        return rc;
        }
        return 0;
}

int lustre_general_schema_init(struct lustre_general_schema *gs,
                               struct lustre_base *base)
{
        ldms_schema_t sch;
        const char *field;
        int rc;
        int i;

        ovis_log(base->log, OVIS_LDEBUG, "%s schema init\n", gs->schema_name);
        sch = ldms_schema_new(gs->schema_name);
        if (sch == NULL) {
                ovis_log(base->log, OVIS_LERROR, "%s schema new failed (%s)\n",
                         gs->schema_name, STRERROR(errno));
                return -1;
        }
        field = "component_id";
        rc = comp_id_helper_schema_add(sch, &base->cid);
        if (rc) {
                rc = -rc;
                goto err;
        }
        if (gs->schema_hook) {
                field = "plugin specific metrics";
                rc = gs->schema_hook(sch);
                if (rc < 0)
                        goto err;
        }
        field = "fs_name";
        rc = ldms_schema_meta_array_add(sch, field, LDMS_V_CHAR_ARRAY, 64);
        if (rc < 0)
                goto err;
        field = gs->target_type;
        rc = ldms_schema_meta_array_add(sch, field, LDMS_V_CHAR_ARRAY, 64);
        if (rc < 0)
                goto err;
        for (i = 0; gs->u64_lists[i] != NULL; i++) {
                rc = schema_add_u64_list(sch, gs->u64_lists[i], &field);
                if (rc < 0)
                        goto err;
        }
        if (gs->osd_stats) {
                rc = schema_add_u64_list(sch, osd_uint64_t_fields, &field);
                if (rc < 0)
                        goto err;
        }

        gs->schema = sch;

        return 0;
err:
        ovis_log(base->log, OVIS_LERROR, "%s schema creation failed to add %s. (%s)\n",
                 gs->schema_name, field, STRERROR(-rc));
        ldms_schema_delete(sch);
        return -1;
}

void lustre_general_schema_fini(struct lustre_general_schema *gs,
                                struct lustre_base *base)
{
        ovis_log(base->log, OVIS_LDEBUG, "%s schema fini\n", gs->schema_name);
        if (gs->schema != NULL) {
                ldms_schema_delete(gs->schema);
                gs->schema = NULL;
        }
}

ldms_set_t lustre_general_create(struct lustre_general_schema *gs,
                                 struct lustre_base *base,
                                 const char *fs_name, const char *target_name)
{
        ldms_set_t set;
        int index;
        int err;
        char instance_name[LDMS_PRODUCER_NAME_MAX+64];

        ovis_log(base->log, OVIS_LDEBUG, "lustre_general_create() %s\n", target_name);
        snprintf(instance_name, sizeof(instance_name), "%s/%s",
                 base->producer_name, target_name);
        set = ldms_set_new(instance_name, gs->schema);
        if (set == NULL) {
                err = errno;
                ovis_log(base->log, OVIS_LERROR, "failed to create set %s: %s\n",
                         instance_name, STRERROR(err));
                errno = err;
                return NULL;
        }
        ldms_set_producer_name_set(set, base->producer_name);
        index = ldms_metric_by_name(set, "fs_name");
        ldms_metric_array_set_str(set, index, fs_name);
        index = ldms_metric_by_name(set, gs->target_type);
        ldms_metric_array_set_str(set, index, target_name);
        comp_id_helper_metric_update(set, &base->cid);
        if (gs->set_hook)
                gs->set_hook(set, base);
        ldms_set_publish(set);
        ldmsd_set_register(set, base->cfg_name);
        return set;
}

void lustre_general_destroy(struct lustre_base *base, ldms_set_t set)
{
        lustre_set_destroy(set, base->cfg_name);
}

static void osd_sample(const char *osd_path, ldms_set_t set, ovis_log_t log)
{
        const char *field;
        uint64_t val;
        int index;
        int i;

        for (i = 0; (field = osd_uint64_t_fields[i]) != NULL; i++) {
                val = lustre_file_read_uint64_t(osd_path, field, log);
                index = ldms_metric_by_name(set, field);
                ldms_metric_set_u64(set, index, val);
        }
}

void lustre_general_sample(struct lustre_general_schema *gs,
                           struct lustre_base *base,
                           const char *target_name, const char *stats_path,
                           const char *osd_path, ldms_set_t set)
{
        ovis_log(base->log, OVIS_LDEBUG, "lustre_general_sample() %s\n",
                 target_name);
        ldms_transaction_begin(set);
        if (gs->sample_hook)
                gs->sample_hook(set);
        lustre_stats_file_sample(stats_path, set, base->log);
        if (gs->osd_stats)
                osd_sample(osd_path, set, base->log);
        ldms_transaction_end(set);
}
