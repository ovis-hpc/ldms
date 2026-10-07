/* -*- c-basic-offset: 8 -*-
 * Copyright (c) 2010-2016,2018,2022-2023 National Technology & Engineering
 * Solutions of Sandia, LLC (NTESS). Under the terms of Contract DE-NA0003525
 * with NTESS, the U.S. Government retains certain rights in this software.
 * Copyright (c) 2010-2016,2018,2022-2023 Open Grid Computing, Inc. All rights
 * reserved.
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
/**
 * \file slingshot_switch.c
 * \brief slingshot switch data provider
 *
 * This sampler uses the dump_counters command to get data.
 * It uses \c LDMS_V_LIST and \c LDMS_V_RECORD in the same way as
 * \c procnetdev2.
 *
 * CONFIG file format:
 * p = comma separated list (no range yet) OR n = number
 * list of variables one per line or a group that it will parse
 *
 * interspersed comment lines (including first line) indicated by '#'
 * as the first char in a line; blank lines are ignored
 *
 * GOAL is to construct the command line for dump counters
 */
#include <ctype.h>
#include <fcntl.h>
#include <inttypes.h>
#include <unistd.h>
#include <sys/errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <sys/time.h>
#include "ldms.h"
#include "ldmsd.h"
#include "../sampler_base.h"

#ifndef ARRAY_LEN
#define ARRAY_LEN(a) (sizeof(a) / sizeof(*a))
#endif

#define DUMPCOUNTERSLINE_MAX 2048
#define SS_VARNAME_MAX 128
#define SS_LINE_MAX 1024
//NOTE: avoid MAX in future versions
#define SS_PORT_MAX 70

#define SAMP "slingshot_switch"

typedef struct slingshot_sw_s {
	ovis_log_t log;
	ldms_set_t set;
	base_data_t base;
	char commandlinevars[DUMPCOUNTERSLINE_MAX];
	char commandline[DUMPCOUNTERSLINE_MAX];
	char commandlineports[DUMPCOUNTERSLINE_MAX];
	int commandline_ok;
	int numvars;
	int numports;

	int rec_metric_id_port;
	int rec_def_idx;
	int ssport_list_mid;
	size_t rec_heap_sz;
} *slingshot_sw_t;

/* strip leading and trailing whitespace -- TAKEN FROM IBMAD_RECORDS_SAMPLER*/
static void strip_whitespace(char **start)
{
	/* strip leading whitespace */
	while (isspace(**start)) {
		(*start)++;
	}

	/* strip trailing whitespace */
	char * last;
	last = *start + strlen(*start) - 1;
	while (last > *start) {
		if (isspace(last[0])) {
			last--;
		} else {
			break;
		}
	}
	last[1] = '\0';
}

static int buildCommandLinePorts(slingshot_sw_t ss_inst, char* lbuf) {
	char plist[SS_LINE_MAX];
	char *pcpy;
	char *pch = NULL;
	char *saveptr = NULL;
	int n;
	int i;
	int rc;


	rc = sscanf(lbuf, "p=%s\n", plist);
	if (rc != 1) {
		/* then parse for n */
		rc = sscanf(lbuf, "n=%d\n", &n);
		if (rc != 1) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": Bad format in file. The first non-blank line MUST be p=XXX or n=XXX\n");
			return EINVAL;
		}
		if ((n < 1) || (n > SS_PORT_MAX)) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": ERROR: Bad port count '%d'\n", n);
			return EINVAL;
		}
		/* 'dump_counters -n N' outputs counters for N ports */
		ss_inst->numports = n;
		snprintf(ss_inst->commandlineports, sizeof(ss_inst->commandlineports),
			 " -n %d", n );
		return 0;
	}

	/* parse for p */
	strncpy(ss_inst->commandlineports, "", sizeof(ss_inst->commandlineports));
	pcpy = strdup(plist);
	if (!pcpy) {
		ovis_log(ss_inst->log, OVIS_LCRITICAL, SAMP ": Out of memory\n");
		rc = ENOMEM;
		goto err;
	}

	pch = strtok_r(pcpy, ",", &saveptr);
	while (pch != NULL) {
		/* NOTE: concatinates a range expression to the first val only */
		rc = sscanf(pch, "%d", &i);
		if (rc != 1) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": Bad format in file. p has '%s' within\n",
			       pch);
			rc = EINVAL;
			goto err;
		} else if ((i < 0) || (i > SS_PORT_MAX)) {
			ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Bad port value '%d'\n", i);
			rc = EINVAL;
			goto err;
		}
		if (ss_inst->numports >= SS_PORT_MAX) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": More than %d ports in p=\n", SS_PORT_MAX);
			rc = EINVAL;
			goto err;
		}
		snprintf(lbuf, SS_LINE_MAX, " -p %d", i);
		if (strlen(lbuf) + strlen(ss_inst->commandlineports) >=
		    sizeof(ss_inst->commandlineports)) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": port lengths will exceed MAX command line\n");
			rc = EINVAL;
			goto err;
		}
		strcat(ss_inst->commandlineports, lbuf);
		ss_inst->numports++; /* NOTE: not checking for duplicates */
		pch = strtok_r(NULL, ",", &saveptr);
	}
	rc = 0;

 err:
	free(pcpy);
	pcpy = NULL;
	return rc;
}

static int create_metric_set(slingshot_sw_t ss_inst)
{
	ldms_schema_t schema;
	ldms_record_t rec_def;
	size_t heap_sz;
	FILE *mf = NULL;
	char cline[DUMPCOUNTERSLINE_MAX];
	char lbuf[SS_LINE_MAX];
	char varname[SS_VARNAME_MAX];
	int port;
	char* varptr;
	char* s;
	unsigned long v;
	int rc;

	/* make a 1 port output to parse */
	snprintf(cline, sizeof(cline), "dump_counters -p 1");
	if (strlen(cline) + strlen(ss_inst->commandlinevars) >= sizeof(cline)) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       SAMP ": Varname lengths will exceed MAX command line\n");
		return EINVAL;
	}
	strcat(cline, ss_inst->commandlinevars);

	/* Create a metric set of the required size */
	schema = base_schema_new(ss_inst->base);
	if (!schema) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       "%s: The schema '%s' could not be created, errno=%d.\n",
		       __FILE__, ss_inst->base->schema_name, errno);
		rc = EINVAL;
		goto err1;
	}

	rec_def = ldms_record_create("slingshot_port");
	if (!rec_def) {
		rc = EINVAL;
		goto err1;
	}

	/* NOTE: need val 'x' (not 0 nor NULL) */
	ovis_log(ss_inst->log, OVIS_LDEBUG,
	       SAMP ": Adding record %d '%s' type LDMS_V_CHAR_ARRAY \n",
	       0, "port");
	rc = ldms_record_metric_add(rec_def, "port", "x", LDMS_V_U64, 1);
	if (rc < 0) {
		/* errno is already set */
		goto err3;
	}
	ss_inst->rec_metric_id_port = rc;
	ovis_log(ss_inst->log, OVIS_LDEBUG,
	       SAMP ": Port metric id '%d'\n", ss_inst->rec_metric_id_port);
	ovis_log(ss_inst->log, OVIS_LDEBUG,
	       SAMP ": will be executing '%s' to get the var names\n",
	       cline);
	ss_inst->numvars = 0;

	mf = popen(cline, "r");
	if (!mf) {
	ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Could not execute '%s'\n", cline);
		rc = ENOENT;
		goto err3;
	}
	/* first line is just the header */
	s = fgets(lbuf, sizeof(lbuf), mf);
	if (!s) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Could not skip first line.\n");
		rc = EINVAL;
		goto err3;
	}
	ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": Read '%s'\n", lbuf);

	do {
		s = fgets(lbuf, sizeof(lbuf), mf);
		if (!s)
			break;
		ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": Read '%s'\n", lbuf);

		/* 127 == SS_VARNAME_MAX - 1 */
		rc = sscanf(lbuf,"%d,%127[^,],%lu", &port, varname, &v);
		if (rc != 3) {
			/* NOTE: Treating like this is the last line. */
			rc = 0;
			break;
		}
		varptr = varname;
		strip_whitespace(&varptr);

		ovis_log(ss_inst->log, OVIS_LDEBUG,
		       SAMP ": Adding record %d '%s' type U64 \n",
		       ss_inst->numvars++, varptr);
		/* NOTE: need val 'x' (not 0 nor NULL) */
		rc = ldms_record_metric_add(rec_def, varptr, "x",
					    LDMS_V_U64, 1);
		if (rc < 0) {
			/* errno is already set */
			goto err3;
		}
		ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": Added metric id '%d'\n", rc);
	} while(s);
	rc = 0;

	if (ss_inst->numvars == 0) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": No vars!\n");
		rc = EINVAL;
		goto err3;
	} else {
		ovis_log(ss_inst->log, OVIS_LDEBUG,
		       SAMP ": Added %d records + port\n", ss_inst->numvars);
	}

	ss_inst->rec_heap_sz = ldms_record_heap_size_get(rec_def);
	heap_sz = SS_PORT_MAX * ldms_record_heap_size_get(rec_def);

	/* Add record definition into the schema */
	ss_inst->rec_def_idx = ldms_schema_record_add(schema, rec_def);
	if (ss_inst->rec_def_idx < 0) {
		rc =- ss_inst->rec_def_idx;
		goto err3;
	}

	/* Add a list (of records) */
	/* NOTE: if this is being allocated, can unnecessary ones be avoided? */
	ss_inst->ssport_list_mid = ldms_schema_metric_list_add(schema, "slingshot_port_list",
						      NULL, heap_sz);
	if (ss_inst->ssport_list_mid < 0) {
		rc =- ss_inst->ssport_list_mid;
		goto err2;
	}

	base_set_new(ss_inst->base);
	if (!ss_inst->base->set) {
		rc = errno;
		goto err2;
	}

	if (mf)
		pclose(mf);
	mf = NULL;

	return 0;
err3:
	/* Only manually delete rec_def when it has not yet been added
	   to the schema */
	ldms_record_delete(rec_def);
err2:
	base_schema_delete(ss_inst->base);
err1:
	if (mf)
		pclose(mf);
	mf = NULL;

	return rc;
}


/**
 * check for invalid flags, with particular emphasis on warning the user about
 */
static int config_check(slingshot_sw_t ss_inst,
			struct attr_value_list *kwl,
			struct attr_value_list *avl, void *arg)
{
	char *value;
	int i;

	char* deprecated[]={"set"};

	for (i = 0; i < ARRAY_LEN(deprecated); i++) {
		value = av_value(avl, deprecated[i]);
		if (value) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": config argument %s has been deprecated.\n",
			       deprecated[i]);
			return EINVAL;
		}
	}

	return 0;
}

static const char *usage(ldmsd_plug_handle_t handle)
{
	return "config name=" SAMP " conffile=<conffile>\n" \
		BASE_CONFIG_USAGE \
		"    <conffile>     full path for the configuration file\n";
}

static int config(ldmsd_plug_handle_t handle,
		  struct attr_value_list *kwl, struct attr_value_list *avl)
{
	FILE* mf = NULL;
	char* conffile = NULL;
	char lbuf[SS_LINE_MAX];
	char varname[SS_VARNAME_MAX];
	char *s;
	char *ivalue = NULL;
	void *arg = NULL;
	int rc;
	slingshot_sw_t ss_inst = ldmsd_plug_ctxt_get(handle);

	rc = config_check(ss_inst, kwl, avl, arg);
	if (rc != 0) {
		return rc;
	}

	if (ss_inst->base) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Set already created.\n");
		return EBUSY;
	}

	/* process conffile */
	ivalue = av_value(avl, "conffile");
	if (!ivalue) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       SAMP ": A configuration file is required.\n");
		rc = EINVAL;
		goto err1;
	}

	conffile = strdup(ivalue);
	if (!conffile) {
		ovis_log(ss_inst->log, OVIS_LCRITICAL, SAMP ": Out of memory\n");
		rc = ENOMEM;
		goto err1;
	}
	ovis_log(ss_inst->log, OVIS_LDEBUG,
	       SAMP ": Should be trying to process conffile '%s'\n", conffile);
	mf = fopen(conffile, "r");
	if (!mf) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Could not open '%s'\n", conffile);
		rc = ENOENT;
		goto err1;
	 }

	fseek(mf, 0, SEEK_SET); /* seek should work if get to EOF */
	do {
		s = fgets(lbuf, sizeof(lbuf), mf);
		if (!s) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": No p=XXX or n=XXX line found in '%s'\n", conffile);
			rc = EINVAL;
			goto err1;
		}
		/* Skip comment and blank lines */
		if ((lbuf[0] == '#') || (strspn(lbuf, " \t\r\n") == strlen(lbuf))) {
			ovis_log(ss_inst->log, OVIS_LDEBUG,
			       SAMP ": skipping input <%s>\n", lbuf);
			continue;
		}

		break; /* Got a line to parse */
	} while (s);

	/* note command line will be incomplete after this */
	rc = buildCommandLinePorts(ss_inst, lbuf);
	if (rc)
		goto err1;

	/* variables: store them in the slist, then execute
	   a command on a single port to get all the values.  */
	strncpy(ss_inst->commandlinevars, "", sizeof(ss_inst->commandlinevars));
	do {
		s = fgets(lbuf, sizeof(lbuf), mf);
		if (!s)
			break;
		/* 127 == SS_VARNAME_MAX - 1 */
		rc = sscanf(lbuf," %127s", varname); /* NOTE: check for extra whitespace */
		if ((rc != 1) || (strlen(varname) == 0) || (varname[0] == '#')) {
			 ovis_log(ss_inst->log, OVIS_LDEBUG,
				SAMP ": skipping input <%s>\n", lbuf);
			 continue;
		}
		 snprintf(lbuf, sizeof(lbuf), " -s %s", varname);
		 if (strlen(lbuf) + strlen(ss_inst->commandlinevars) >=
		     sizeof(ss_inst->commandlinevars)) {
			 ovis_log(ss_inst->log, OVIS_LERROR,
				SAMP ": varname lengths will exceed MAX command line\n");
			 rc = EINVAL;
			 goto err1;
		 }
		 strcat(ss_inst->commandlinevars, lbuf);
	} while(s);

	if (mf)
		fclose(mf);
	mf = NULL;

	/*
	 * Build the sampling command line before creating the set, so that
	 * a too-long command line does not leave a set behind.
	 */
	snprintf(ss_inst->commandline, sizeof(ss_inst->commandline), "dump_counters");
	if (strlen(ss_inst->commandline) + strlen(ss_inst->commandlineports) +
	    strlen(ss_inst->commandlinevars) >= sizeof(ss_inst->commandline)) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       SAMP ": Ports and vars lengths will exceed MAX command line\n");
		rc = EINVAL;
		goto err1;
	}
	strcat(ss_inst->commandline, ss_inst->commandlineports);
	strcat(ss_inst->commandline, ss_inst->commandlinevars);

	ss_inst->base = base_config(avl, ldmsd_plug_cfg_name_get(handle), SAMP, ss_inst->log);
	if (!ss_inst->base) {
		rc = EINVAL;
		goto err1;
	}

	rc = create_metric_set(ss_inst);
	if (rc) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": failed to create a metric set.\n");
		goto err;
	}

	ss_inst->commandline_ok = 1;

	free(conffile);
	conffile = NULL;
	return 0;

 err:
	base_del(ss_inst->base);
	ss_inst->base = NULL; /* allow config to be retried */

 err1:
	if (mf)
		fclose(mf);
	mf = NULL;
	free(conffile);
	conffile = NULL;
	ss_inst->numvars = 0;
	ss_inst->numports = 0;
	ss_inst->commandline[0] = '\0';
	ss_inst->commandline_ok = 0;
	return rc;
}

static int sample(ldmsd_plug_handle_t handle)
{
	FILE* mf;
	char lbuf[SS_LINE_MAX];
	int port;
	union ldms_value vport;
	char varname[SS_VARNAME_MAX];
	union ldms_value* v;
	char *s;
	int i,j ;
	ldms_mval_t lh, rec_inst;
	size_t heap_sz;
	int rc;
	slingshot_sw_t ss_inst = ldmsd_plug_ctxt_get(handle);


	ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": in sample\n");

	if (!ss_inst->base) {
		ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": plugin not initialized\n");
		return EINVAL;
	}

	mf = popen(ss_inst->commandline, "r");
	if (!mf) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       SAMP ": Could not execute '%s'\n", ss_inst->commandline);
		return ENOENT;
	}

	v = calloc(ss_inst->numvars, sizeof(union ldms_value));
	if (!v) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Out of memory.\n");
		if (mf)
			pclose(mf);
		mf = NULL;
		return ENOMEM;
	}

begin:
	base_sample_begin(ss_inst->base);

	lh = ldms_metric_get(ss_inst->base->set, ss_inst->ssport_list_mid);

	/* reset device data */
	ldms_list_purge(ss_inst->base->set, lh);

	/* first line is just the header */
	s = fgets(lbuf, sizeof(lbuf), mf);
	if (!s) {
		ovis_log(ss_inst->log, OVIS_LERROR, SAMP ": Bad format in command output.\n");
		rc = EINVAL;
		goto ERR;
	}
	ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": Read '%s'\n", lbuf);

	/* for each port for each set of variables..... */
	i = 0; /* ports */
	j = 0; /* vars. NOTE: 'port' is not one of them */
	do {
		s = fgets(lbuf, sizeof(lbuf), mf);
		if (!s)
			break;
		ovis_log(ss_inst->log, OVIS_LDEBUG, SAMP ": Read '%s'\n", lbuf);

		/* 127 == SS_VARNAME_MAX - 1 */
		rc = sscanf(lbuf,"%d,%127[^,],%lu", &port, varname, &v[j].v_u64);
		if (rc != 3) {
			ovis_log(ss_inst->log, OVIS_LERROR,
			       SAMP ": Bad output to command on port %d variable %d (%d): '%s'\n",
			       i, j, rc, lbuf);
			rc = EINVAL;
			goto ERR;
		}
		if (j == (ss_inst->numvars-1)) {
			rec_inst = ldms_record_alloc(ss_inst->base->set, ss_inst->rec_def_idx);
			if (!rec_inst)
				goto resize;
			vport.v_u64 = port;
			ovis_log(ss_inst->log, OVIS_LDEBUG,
			       SAMP ": Should be setting port to %lu\n",
			       vport.v_u64);
			ldms_record_set_u64(rec_inst, ss_inst->rec_metric_id_port,
					    vport.v_u64);
			for (j = 0; j < ss_inst->numvars; j++) {
				ovis_log(ss_inst->log, OVIS_LDEBUG,
				       SAMP ": Should be setting var %d metric %d to %lu\n",
				       j, ss_inst->rec_metric_id_port+j+1, v[j].v_u64);
				ldms_record_set_u64(rec_inst,
						    ss_inst->rec_metric_id_port+j+1,
						    v[j].v_u64);
			}
			ldms_list_append_record(ss_inst->base->set, lh, rec_inst);
			j = 0;
			i++;
		} else {
			j++;
		}
		if (i == ss_inst->numports) {
			ovis_log(ss_inst->log, OVIS_LDEBUG,
			       SAMP ": read everything expected. breaking\n");
			break;
			/* NOTE: not checking if there are extra lines.
			   There will be one extra in the output */
		}
	} while(s);

	base_sample_end(ss_inst->base);
	free(v);
	if (mf)
		pclose(mf);
	mf = NULL;

	return 0;

resize:
	/*
	 * The command output is a pipe and cannot be rewound. Close it
	 * and run the command again once the set has a bigger heap.
	 * 'v' is kept because the retry still needs it.
	 */
	pclose(mf);
	mf = NULL;

	/*
	 * We intend to leave the set in the inconsistent state so that
	 * the aggregators are aware that some metrics have not been newly
	 * sampled.
	 */
	heap_sz = ldms_set_heap_size_get(ss_inst->base->set) + 2*ss_inst->rec_heap_sz;
	base_set_delete(ss_inst->base);
	base_set_new_heap(ss_inst->base, heap_sz);
	if (!ss_inst->base->set) {
		rc = errno;
		ovis_log(ss_inst->log, OVIS_LCRITICAL, SAMP " : Failed to create a set with "
						"a bigger heap. Error %d\n", rc);
		free(v);
		return rc;
	}

	mf = popen(ss_inst->commandline, "r");
	if (!mf) {
		ovis_log(ss_inst->log, OVIS_LERROR,
		       SAMP ": Could not execute '%s'\n", ss_inst->commandline);
		free(v);
		return ENOENT;
	}
	goto begin;

 ERR:
	free(v);
	base_sample_end(ss_inst->base);
	if (mf)
		pclose(mf);
	mf = NULL;

	return rc;

}

static int constructor(ldmsd_plug_handle_t handle)
{
	slingshot_sw_t ss_inst = calloc(1, sizeof(*ss_inst));
	if (!ss_inst)
		return ENOMEM;
	ldmsd_plug_ctxt_set(handle, ss_inst);
	ss_inst->log = ldmsd_plug_log_get(handle);
	return 0;
}

static void destructor(ldmsd_plug_handle_t handle)
{
	slingshot_sw_t ss_inst = ldmsd_plug_ctxt_get(handle);
	if (ss_inst->base) {
		base_set_delete(ss_inst->base);
		base_del(ss_inst->base);
	}
	free(ss_inst);

}

struct ldmsd_sampler ldmsd_plugin_interface = {
	.base.type = LDMSD_PLUGIN_SAMPLER,
	.base.flags = LDMSD_PLUGIN_MULTI_INSTANCE,
	.base.config = config,
	.base.usage = usage,
	.base.constructor = constructor,
	.base.destructor = destructor,

	.sample = sample,
};