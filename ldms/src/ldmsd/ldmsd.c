/* -*- c-basic-offset: 8 -*-
 * Copyright (c) 2010-2019 National Technology & Engineering Solutions
 * of Sandia, LLC (NTESS). Under the terms of Contract DE-NA0003525 with
 * NTESS, the U.S. Government retains certain rights in this software.
 * Copyright (c) 2010-2019 Open Grid Computing, Inc. All rights reserved.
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

#include <unistd.h>
#include <inttypes.h>
#include <stdarg.h>
#include <getopt.h>
#include <stdlib.h>
#include <sys/errno.h>
#include <stdio.h>
#include <syslog.h>
#include <string.h>
#include <sys/queue.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/fcntl.h>
#include <sys/mman.h>
#include <pthread.h>
#include <netinet/in.h>
#include <signal.h>
#include <semaphore.h>
#include <sys/un.h>
#include <ctype.h>
#include <netdb.h>
#include <dlfcn.h>
#include <assert.h>
#include <libgen.h>
#include <float.h>
#include <time.h>
#include <math.h>
#include <coll/rbt.h>
#include <coll/str_map.h>
#include "ovis_ev/ev.h"
#include "ovis_json/ovis_json.h"
#include "ovis_ref/ref.h"
#include "ldms.h"
#include "ldms_rail.h"
#include "ldmsd.h"
#include "ldmsd_plug_api.h"
#include "ldms_xprt.h"
#include "ldmsd_request.h"
#include "config.h"
#include "kldms_req.h"

#include "ovis_event/ovis_event.h"

#ifdef DEBUG
#include <mcheck.h>
#endif /* DEBUG */

#define LDMSD_AUTH_ENV "LDMS_AUTH_FILE"

#define LDMSD_SETFILE "/proc/sys/kldms/set_list"

const char *short_opts = "B:l:s:x:P:m:Fkr:v:Vc:u:a:A:n:L:C:y:W:";

struct option long_opts[] = {
	{ "default_auth_args",     required_argument, 0,  'A' },
	{ "default_auth",          required_argument, 0,  'a' },
	{ "banner",                required_argument, 0,  'B' },
	{ "publish_kernel",        optional_argument, 0,  'k' },
	{ "log_file",              required_argument, 0,  'l' },
	{ "set_memory",            required_argument, 0,  'm' },
	{ "daemon_name",           required_argument, 0,  'n' },
	{ "worker_threads",        required_argument, 0,  'P' },
	{ "pid_file",              required_argument, 0,  'r' },
	{ "kernel_file",           required_argument, 0,  's' },
	{ "log_level",             required_argument, 0,  'v' },
	{ "log_config",            required_argument, 0,  'L' },
	{ "default_quota",         required_argument, 0,  'C' },
	{ "workflow_id",           required_argument, 0,  'W' },
	{ 0,                       0,                 0,  0 }
};

#define LDMSD_KEEP_ALIVE_30MIN 30*60*1000000 /* 30 mins */

#define LDMSD_MEM_SIZE_ENV "LDMSD_MEM_SZ"
#define LDMSD_MEM_SIZE_STR "512kB"
#define LDMSD_MEM_SIZE_DEFAULT 512L * 1024L

ovis_log_t prdcr_log;
ovis_log_t updtr_log;
ovis_log_t store_log;
ovis_log_t stream_log;
ovis_log_t config_log;
ovis_log_t sampler_log;
ovis_log_t fo_log; /* failover */

char *progname;
char myname[512]; /* name to identify ldmsd */
		  /* NOTE: fqdn limit: 255 characters */
		  /* DEFAULT: myhostname:port */
static struct timespec start_time;
char myhostname[80];
char ldmstype[20];
char *workflow_id = NULL;
int cfg_cntr = 0;
pthread_t event_thread = (pthread_t)-1;
char *logfile;
char *pidfile;
char *bannerfile;

#define DEFAULT_BANNER 1
int banner = -1;
size_t max_mem_size;
char *max_mem_sz_str;

#define DEFAULT_AUTH_NAME "none"
const char *auth_name;
struct attr_value_list *auth_opt = NULL;
const int AUTH_OPT_MAX = 128;
int log_level_thr = OVIS_LERROR|OVIS_LCRIT;
int is_loglevel_thr_set; /* set to 1 when the log_level_thr is specified by users */

/* NOTE: For determining version by dumping binary string */
char *_VERSION_STR_ = "LDMSD_VERSION " OVIS_LDMS_VERSION;

mode_t inband_cfg_mask = LDMSD_PERM_FAILOVER_ALLOWED;
	/* LDMSD_PERM_FAILOVER_INTERNAL will be added in `failover_start`
	 * command.
	 *
	 * If failover is not in use, 0777 will later be added after
	 * process_config_file.
	 */
int ldmsd_use_failover = 0;

ldms_t ldms;

int do_kernel = 0;
char *setfile = NULL;

int ldmsd_quota = LDMS_UNLIMITED;

#define DEFAULT_NUM_STRG_WORKERS 1
#define DEFAULT_MAX_STRG_QUEUE_DEPTH -1 /* Unlimited */
unsigned int ldmsd_num_strg_workers = DEFAULT_NUM_STRG_WORKERS;
int ldmsd_max_strg_q_depth = DEFAULT_MAX_STRG_QUEUE_DEPTH;

int find_least_busy_thread();

int passive = 0;

uint8_t is_ldmsd_initialized = 0;

uint8_t ldmsd_is_initialized()
{
	return is_ldmsd_initialized;
}

void ldmsd_sec_ctxt_get(ldmsd_sec_ctxt_t sctxt)
{
	sctxt->crd.gid = getegid();
	sctxt->crd.uid = geteuid();
}

const char *ldmsd_version_get()
{
	return PACKAGE_VERSION;
}

const char *ldmsd_git_sha_get()
{
	return OVIS_GIT_LONG;
}

void ldmsd_plgn_int_version_get(struct ldmsd_version *v)
{
	v->major = LDMSD_VERSION_MAJOR;
	v->minor = LDMSD_VERSION_MINOR;
	v->patch = LDMSD_VERSION_PATCH;
	v->flags = LDMSD_VERSION_FLAGS;
}

void ldmsd_inc_cfg_cntr()
{
	__atomic_fetch_add(&cfg_cntr, 1, __ATOMIC_SEQ_CST);
}

int ldmsd_cfg_cntr_get()
{
	return cfg_cntr;
}

char *ldmsd_workflow_id_get()
{
	return workflow_id;
}

double ldmsd_starttime_get()
{
	return (double)start_time.tv_sec + (double)start_time.tv_nsec / 1e9;
}

double ldmsd_uptime_get()
{
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);

	return (double)(now.tv_sec - start_time.tv_sec) +
		(double)(now.tv_nsec - start_time.tv_nsec) / 1e9;
}

const char *ldmsd_myname_get()
{
	return myname;
}

int ldmsd_myname_set(const char *name)
{
	int len;
	if (myname[0])
		return EEXIST;
	len = strlen(name) + 1;
	if (len > sizeof(myname))
		return ENAMETOOLONG;
	snprintf(myname, sizeof(myname), "%s", name);
	return 0;
}

/*
 * inband_cfg_mask is read by the I/O threads that handle config requests
 * while the main thread (start-up) and failover change it, so access it
 * atomically.
 */
mode_t ldmsd_inband_cfg_mask_get()
{
	return __atomic_load_n(&inband_cfg_mask, __ATOMIC_ACQUIRE);
}

void ldmsd_inband_cfg_mask_set(mode_t mask)
{
	__atomic_store_n(&inband_cfg_mask, mask, __ATOMIC_RELEASE);
}

void ldmsd_inband_cfg_mask_add(mode_t mask)
{
	__atomic_fetch_or(&inband_cfg_mask, mask, __ATOMIC_ACQ_REL);
}

void ldmsd_inband_cfg_mask_rm(mode_t mask)
{
	__atomic_fetch_and(&inband_cfg_mask, ~mask, __ATOMIC_ACQ_REL);
}

extern void ldmsd_strgp_close();

static pthread_mutex_t cleanup_lock = PTHREAD_MUTEX_INITIALIZER;
static int cleanup_started;
__attribute__((noreturn))
void cleanup(int x, const char *reason)
{
        pthread_mutex_lock(&cleanup_lock);
        if (cleanup_started) {
                /*
                 * Another thread is already cleaning up and will call
                 * exit(). exit() is not thread-safe: running the atexit
                 * handlers and library destructors from two threads at
                 * once can double-free. Wait here for the process to end.
                 */
                pthread_mutex_unlock(&cleanup_lock);
                for (;;)
                        pause();
        }
        cleanup_started = 1;
        pthread_mutex_unlock(&cleanup_lock);

	int llevel = OVIS_LINFO;
	if (x)
		llevel = OVIS_LCRITICAL;
	ldmsd_mm_status(OVIS_LDEBUG,"mmap use at exit");
	ldmsd_strgp_close();

	if (llevel & log_level_thr) {
		/*
		 * The logger and the log file may not be created and opened
		 * at the time the cleanup() function is called.
		 */
		ovis_log(NULL, OVIS_LALWAYS, "LDMSD_ LDMS Daemon exiting...status %d, %s\n", x,
			       (reason && x) ? reason : "");
	}

	if (ldms) {
		/* No need to close the xprt. It has never been connected. */
		ldms_xprt_put(ldms, "rail_ref");
		ldms = NULL;
	}

	if (pidfile) {
		unlink(pidfile);
		free(pidfile);
		pidfile = NULL;
		if (bannerfile) {
			if ( banner < 2) {
				unlink(bannerfile);
			}
			free(bannerfile);
			bannerfile = NULL;
		}
	}

	ovis_log(NULL, OVIS_LALWAYS, "LDMSD_ cleanup end.\n");

	if (logfile) {
		free(logfile);
		logfile = NULL;
	}

	av_free(auth_opt);
	auth_opt = NULL;
	exit(x);
}

int ldmsd_logrotate() {
	if (!logfile) {
		ovis_log(NULL, OVIS_LERROR, "Received a logrotate command but "
				"the log messages are printed to the standard out.\n");
		return EINVAL;
	}

	if (0 == strcmp(logfile, "syslog")) {
		/* nothing to do */
		return 0;
	}

	int rc;
	struct timeval tv;
	char ofile_name[PATH_MAX];
	gettimeofday(&tv, NULL);
	sprintf(ofile_name, "%s-%ld", logfile, tv.tv_sec);

	rc = rename(logfile, ofile_name);
	if (rc != 0) {
		rc = errno;
		ovis_log(NULL, OVIS_LERROR, "Failed to rename the log file "
			"%s to %s. (%s) The messages are going to "
			"the old file.\n", logfile, ofile_name, STRERROR(rc));
	}
	rc = ovis_log_open(logfile);
	if (rc) {
		ovis_log(NULL, OVIS_LERROR, "Failed to rotate the log file. "
					"Error %d The messages are going to "
					"the old file.\n", rc);
		return rc;
	}
	return 0;
}

/*
 * Termination signals are handled by a dedicated thread. The signal
 * handler only records the signal and posts a semaphore (both are
 * async-signal-safe). The signal thread then calls cleanup() in normal
 * thread context. This keeps non-async-signal-safe work (logging, free(),
 * exit()) out of signal context, and ensures that exactly one thread
 * performs the shutdown no matter how many signals arrive or which
 * threads they are delivered to.
 *
 * The signals are intentionally not blocked with pthread_sigmask(); a
 * blocked mask would be inherited by child processes started with
 * popen()/system()/fork(), which would then ignore SIGTERM and SIGINT.
 */
static pthread_t sig_thread;
static sem_t sig_sem;
static volatile sig_atomic_t sig_signo;
static volatile sig_atomic_t sig_pid;

static void sig_handler(int signo, siginfo_t *info, void *arg)
{
        if (!sig_signo) {
                sig_pid = info->si_pid;
                sig_signo = signo;
        }
        sem_post(&sig_sem);
}

static void *sig_thread_proc(void *arg)
{
        while (sem_wait(&sig_sem) != 0)
                ; /* EINTR */
        ovis_log(NULL, OVIS_LINFO, "signo : %d\n", (int)sig_signo);
        ovis_log(NULL, OVIS_LINFO, "si_pid: %d\n", (int)sig_pid);
        cleanup(0, "signal to exit caught");
        return NULL;
}

static void signal_init(void)
{
        struct sigaction action;
        int rc;

        if (sem_init(&sig_sem, 0, 0)) {
                printf("sem_init() failed, errno %d\n", errno);
                exit(1);
        }
        rc = pthread_create(&sig_thread, NULL, sig_thread_proc, NULL);
        if (rc) {
                printf("Failed to create the signal thread, error %d\n", rc);
                exit(1);
        }
        pthread_setname_np(sig_thread, "ldmsd_signal");

        memset(&action, 0, sizeof(action));
        action.sa_sigaction = sig_handler;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&action.sa_mask);
        sigaddset(&action.sa_mask, SIGHUP);
        sigaddset(&action.sa_mask, SIGINT);
        sigaddset(&action.sa_mask, SIGTERM);
        sigaction(SIGHUP, &action, NULL);
        sigaction(SIGINT, &action, NULL);
        sigaction(SIGTERM, &action, NULL);
}


void usage(char *argv[])
{
	printf("%s: [%s]\n", argv[0], short_opts);
	printf("  General Options\n");
	printf("    -n name                                       List named plugin if available, and where possible\n");
	printf("                                                  its usage, then exit. Name all, sampler, and store limit output.\n");
	printf("    -m SIZE,     --set_memory SIZE                Maximum size of pre-allocated memory for metric sets.\n"
	       "                                                  The given size must be less than 1 petabytes.\n"
	       "                                                  The default value is %s\n"
	       "                                                  For example, 20M or 20mb are 20 megabytes.\n"
	       "                                                  - The environment variable %s could be set instead of\n"
	       "                                                  giving the -m option. If both are given, the -m option\n"
	       "                                                  takes precedence over the environment variable.\n",
	                                                          LDMSD_MEM_SIZE_STR, LDMSD_MEM_SIZE_ENV);
	printf("    -r PATH,     --pid_file PATH                  The path to a pid file.\n");
	printf("  Log Verbosity Options\n");
	printf("    -l PATH,     --log_file PATH                  The path to the log file for status messages.\n");
	printf("    -v LEVEL,    --log_level LEVEL                The available verbosity levels, in order of decreasing verbosity,\n"
	       "                                                  are DEBUG, INFO, WARN, ERROR, CRITICAL and QUIET.\n"
	       "                                                  The default level is ERROR.\n");
	printf("    -L optlog, --log_config optlog                Log config commands; optlog is INT:PATH\n");
	printf("  Communication Options\n");
	printf("    -x xprt:port:host\n"
	       "                                                  Specifies the transport type to listen on. May be specified\n"
	       "                                                  more than once for multiple transports. The transport string\n"
	       "                                                  is one of 'rdma', 'sock', 'ugni', or 'fabric'.\n"
	       "                                                  A transport specific port number is optionally specified\n"
	       "                                                  following a ':', e.g. rdma:50000. Optional host name\n"
	       "                                                  or address may be given after the port, e.g. rdma:10000:node1-ib,\n"
	       "                                                  to listen to a specific address.\n");
	printf("    -a AUTH,      --default_auth AUTH             Transport authentication plugin (default: 'none')\n");
	printf("    -A KEY=VALUE, --default_auth_args KEY=VALUE   Authentication plugin options (repeatable)\n");
	printf("  Configuration Options\n");
	printf("    -c PATH                                       The path to configuration file (optional, default: <none>).\n");
	printf("    -y PATH                                       Path to YAML configuration file (optional, default: <none>).\n");
	printf("    -V                                            Print LDMS version and exit.\n");
	printf("    -W WORKFLOW_ID                                Define the workflow_id for this ldmsd.\n");
	cleanup(1, "usage provided");
}

#define EVTH_MAX 1024
int ev_thread_count = 0;
ovis_scheduler_t *ovis_scheduler;
pthread_t *ev_thread;		/* sampler threads */
int *ev_count;			/* number of hosts/samplers assigned to each thread */

int find_least_busy_thread()
{
	int i;
	int idx = 0;
	int count = 0x7fffffff;
	struct timespec now;
	struct ovis_scheduler_thrstats *stat;
	double best = 100;
	double active_pc;
	int cnt;

	clock_gettime(CLOCK_REALTIME, &now);

	for (i = 0; i < ev_thread_count; i++) {
		stat = ovis_scheduler_thrstats_get(ovis_scheduler[i], &now, 0);
		if (!stat)
			continue;
		if (0 == stat->stats.dur_tot) {
			/*
			 * This could happen when the total duration time is smaller than 1 microsecond
			 * due to the time difference calculation and unit conversion.
			 *
			 * We determine that the thread is not busy as it just started.
			 */
			active_pc = 0.0;
		} else {
			active_pc = 1.0 * stat->stats.active_tot / stat->stats.dur_tot;
		}
		/*
		 * get_ovis_scheduler() and release_ovis_scheduler() update
		 * ev_count[] atomically without a lock; read it atomically too.
		 * The choice is a heuristic, so a stale value is fine.
		 */
		cnt = __atomic_load_n(&ev_count[i], __ATOMIC_RELAXED);
		if (active_pc < best || (active_pc == best && cnt < count)) {
			idx = i;
			best = active_pc;
			count = cnt;
		}
		ovis_scheduler_thrstats_free(stat);
	}
	return idx;
}

ovis_scheduler_t get_ovis_scheduler(int idx)
{
	__sync_add_and_fetch(&ev_count[idx], 1);
	return ovis_scheduler[idx];
}

void release_ovis_scheduler(int idx)
{
	__sync_sub_and_fetch(&ev_count[idx], 1);
}

pthread_t get_thread(int idx)
{
	return ev_thread[idx];
}

void ldmsd_worker_thrstat_free(struct ldmsd_worker_thrstat_result *res)
{
	if (!res)
		return;

	int i;
	for (i = 0; i < res->count; i++) {
		ovis_scheduler_thrstats_free(res->entries[i]);
	}
	free(res);
}

struct ldmsd_worker_thrstat_result *ldmsd_worker_thrstat_get(uint64_t interval_s)
{
	int i;
	struct ldmsd_worker_thrstat_result *res;
	struct timespec now;

	clock_gettime(CLOCK_REALTIME, &now);
	res = malloc(sizeof(*res) +
			(ev_thread_count * sizeof(struct ovis_scheduler_thrstats *)));
	if (!res) {
		ovis_log(NULL, OVIS_LCRIT, "Memory allocation failure.\n");
		return NULL;
	}
	res->count = 0;
	for (i = 0; i < ev_thread_count; i++) {
		res->entries[i] = ovis_scheduler_thrstats_get(ovis_scheduler[i], &now, interval_s);
		if (!res->entries[i]) {
			ovis_log(NULL, OVIS_LCRIT, "Memory allocation failure.\n");
			goto err;
		}
		res->count++;
	}
	return res;
err:
	ldmsd_worker_thrstat_free(res);
	return NULL;
}

/*
 * A sampler collected by __xthrstat_samplers_get(), with a "thrstat"
 * reference.
 */
struct __xthrstat_samp {
	LIST_ENTRY(__xthrstat_samp) entry;
	ldmsd_cfgobj_sampler_t samp;
};
LIST_HEAD(__xthrstat_samp_list, __xthrstat_samp);

/*
 * Collect the samplers, each with a "thrstat" reference, so that their
 * xthread schedulers can be read with only the sampler lock held.
 *
 * samp->os and samp->use_xthread are protected by the sampler lock, and
 * the sampler lock may not be taken under the SAMPLER tree lock: plugin
 * config() and sample() run with the sampler locked and register sets,
 * which takes the tree lock.
 */
static int __xthrstat_samplers_get(struct __xthrstat_samp_list *lh)
{
	ldmsd_cfgobj_sampler_t samp;
	struct __xthrstat_samp *xs;

	LIST_INIT(lh);
	ldmsd_cfg_lock(LDMSD_CFGOBJ_SAMPLER);
	for (samp = ldmsd_sampler_first(); samp; samp = ldmsd_sampler_next(samp)) {
		xs = calloc(1, sizeof(*xs));
		if (!xs) {
			ldmsd_sampler_put(samp, "iter");
			ldmsd_cfg_unlock(LDMSD_CFGOBJ_SAMPLER);
			return ENOMEM;
		}
		xs->samp = ldmsd_sampler_get(samp, "thrstat");
		LIST_INSERT_HEAD(lh, xs, entry);
	}
	ldmsd_cfg_unlock(LDMSD_CFGOBJ_SAMPLER);
	return 0;
}

static void __xthrstat_samplers_put(struct __xthrstat_samp_list *lh)
{
	struct __xthrstat_samp *xs;
	while ((xs = LIST_FIRST(lh))) {
		LIST_REMOVE(xs, entry);
		ldmsd_sampler_put(xs->samp, "thrstat");
		free(xs);
	}
}

struct ldmsd_worker_thrstat_result *ldmsd_xthrstat_get(uint64_t interval_s)
{
	struct ldmsd_worker_thrstat_result *ret;
	ldmsd_cfgobj_sampler_t samp;
	int count;
	struct __thrstat_ent {
		LIST_ENTRY(__thrstat_ent) entry;
		struct ovis_scheduler_thrstats *stat;
	} *se;
	LIST_HEAD(, __thrstat_ent) lh = LIST_HEAD_INITIALIZER(lh);
	struct __xthrstat_samp_list samps;
	struct __xthrstat_samp *xs;
	struct timespec now;

	count = 0;
	clock_gettime(CLOCK_REALTIME, &now);

	if (__xthrstat_samplers_get(&samps))
		goto err;
	LIST_FOREACH(xs, &samps, entry) {
		samp = xs->samp;
		ldmsd_sampler_lock(samp);
		if (!samp->os || !samp->use_xthread) {
			ldmsd_sampler_unlock(samp);
			continue;
		}
		se = calloc(1, sizeof(*se));
		if (se)
			se->stat = ovis_scheduler_thrstats_get(samp->os, &now, interval_s);
		ldmsd_sampler_unlock(samp);
		if (!se)
			goto err;
		if (!se->stat) {
			free(se);
			goto err;
		}
		LIST_INSERT_HEAD(&lh, se, entry);
		count++;
	}
	__xthrstat_samplers_put(&samps);
	if (!count) {
		errno = ENOENT;
		return NULL;
	}
	ret = malloc(sizeof(*ret) + sizeof(ret->entries[0])*count);
	if (!ret)
		goto err;
	ret->count = 0;
	while ((se = LIST_FIRST(&lh))) {
		LIST_REMOVE(se, entry);
		ret->entries[ret->count++] = se->stat;
		free(se);
	}
	assert(ret->count == count);
	return ret;
 err:
	__xthrstat_samplers_put(&samps);
	while ((se = LIST_FIRST(&lh))) {
		LIST_REMOVE(se, entry);
		ovis_scheduler_thrstats_free(se->stat);
		free(se);
	}
	errno = ENOMEM;
	return NULL;
}

void ldmsd_worker_thrstats_reset(struct timespec *now)
{
	int i;

	for (i = 0; i < ev_thread_count; i++) {
		ovis_scheduler_thrstats_reset(ovis_scheduler[i], now);
	}
}

void ldmsd_xthrstat_reset(struct timespec *now)
{
	struct __xthrstat_samp_list samps;
	struct __xthrstat_samp *xs;
	ldmsd_cfgobj_sampler_t samp;

	/* On ENOMEM, reset the samplers that were collected. */
	(void)__xthrstat_samplers_get(&samps);
	LIST_FOREACH(xs, &samps, entry) {
		samp = xs->samp;
		ldmsd_sampler_lock(samp);
		if (samp->os && samp->use_xthread)
			ovis_scheduler_thrstats_reset(samp->os, now);
		ldmsd_sampler_unlock(samp);
	}
	__xthrstat_samplers_put(&samps);
}

void kpublish(int map_fd, int set_no, int set_size, char *set_name)
{
	ldms_set_t map_set;
	int rc, id = set_no << 13;
	void *meta_addr, *data_addr;
	struct ldms_set_hdr *sh;

	ovis_log(NULL, OVIS_LINFO, "Mapping set %d:%d:%s\n", set_no, set_size, set_name);
	meta_addr = mmap((void *)0, set_size,
			 PROT_READ | PROT_WRITE, MAP_SHARED,
			 map_fd, id);
	if (meta_addr == MAP_FAILED) {
		ovis_log(NULL, OVIS_LERROR, "Error %d mapping %d bytes for kernel "
			     "metric set\n", errno, set_size);
		return;
	}
	sh = meta_addr;
	data_addr = (struct ldms_data_hdr *)((unsigned char*)meta_addr + sh->meta_sz);
	rc = ldms_mmap_set(meta_addr, data_addr, &map_set);
	if (rc) {
		munmap(meta_addr, set_size);
		ovis_log(NULL, OVIS_LERROR, "Error %d mmapping the set '%s'\n", rc, set_name);
		return;
	}
	sh = meta_addr;
	snprintf(sh->producer_name, sizeof(sh->producer_name), "%.63s", ldmsd_myname_get());
}

pthread_t k_thread;
void *k_proc(void *arg)
{
	int rc, map_fd;
	int set_no;
	int set_size;
	char set_name[128];
	FILE *fp;
	union kldms_req k_req;

	fp = fopen(setfile, "r");
	if (!fp) {
		ovis_log(NULL, OVIS_LERROR, "The specified kernel metric set file '%s' "
			     "could not be opened.\n", setfile);
		cleanup(1, "Could not open kldms set file");
	}

	map_fd = open("/dev/kldms0", O_RDWR);
	if (map_fd < 0) {
		ovis_log(NULL, OVIS_LERROR, "Error %d opening the KLDMS device file "
			     "'/dev/kldms0'\n", map_fd);
		cleanup(1, "Could not open the kernel device /dev/kldms0");
	}

	while (3 == fscanf(fp, "%d %d %127s", &set_no, &set_size, set_name)) {
		kpublish(map_fd, set_no, set_size, set_name);
	}

	/* Read from map_fd and process events as they are delivered by the kernel */
	while (0 < (rc = read(map_fd, &k_req, sizeof(k_req)))) {
		switch (k_req.hdr.req_id) {
		case KLDMS_REQ_HELLO:
			ovis_log(NULL, OVIS_LDEBUG, "KLDMS_REQ_HELLO: %s\n", k_req.hello.msg);
			break;
		case KLDMS_REQ_PUBLISH_SET:
			ovis_log(NULL, OVIS_LDEBUG, "KLDMS_REQ_PUBLISH_SET: set_id %d data_len %zu\n",
				     k_req.publish.set_id, k_req.publish.data_len);
			kpublish(map_fd, k_req.publish.set_id, k_req.publish.data_len, "");
			break;
		case KLDMS_REQ_UNPUBLISH_SET:
			ovis_log(NULL, OVIS_LDEBUG, "KLDMS_REQ_UNPUBLISH_SET: set_id %d data_len %zu\n",
				     k_req.unpublish.set_id, k_req.publish.data_len);
			break;
		case KLDMS_REQ_UPDATE_SET:
			ovis_log(NULL, OVIS_LDEBUG, "KLDMS_REQ_UPDATE_SET: set_id %d\n",
				     k_req.update.set_id);
			break;
		default:
			ovis_log(NULL, OVIS_LERROR, "Unrecognized kernel request %d\n",
				     k_req.hdr.req_id);
			break;
		}
	}
	close(map_fd);
	fclose(fp);
	return NULL;
}

/*
 * This function opens the device file specified by 'devname' and
 * mmaps the metric set 'set_no'.
 */
int publish_kernel(const char *setfile)
{
	pthread_create(&k_thread, NULL, k_proc, (void *)setfile);
	return 0;
}

/*
 * Called from plugin_sampler_cb() when sample() fails. Only unschedule
 * the event: this runs on the scheduler thread, which cannot join an
 * exclusive thread. The sampler stays RUNNING, so ldmsd_sampler_stop()
 * still releases the scheduler and the "start" reference.
 */
static void stop_sampler(ldmsd_cfgobj_sampler_t samp)
{
	ovis_scheduler_event_del(samp->os, &samp->oev);
}

/*
 * The sampler's "start" reference keeps samp alive here: it is not put
 * until this callback can no longer run (see ldmsd_sampler_stop()).
 */
void plugin_sampler_cb(ovis_event_t oev)
{
	ldmsd_cfgobj_sampler_t samp = oev->param.ctxt;
	ldmsd_cfgobj_lock(&samp->cfg);
	assert(samp->cfg.type == LDMSD_CFGOBJ_SAMPLER);
	assert(samp->api->base.type == LDMSD_PLUGIN_SAMPLER);
	int rc = 0;
	/*
	 * The event may have been dispatched just before the sampler
	 * was stopped; only sample a running plugin.
	 */
	if (samp->state != LDMSD_SAMP_STATE_RUNNING)
		goto out;
	if (samp->api->sample)
		rc = samp->api->sample((ldmsd_plug_handle_t)samp);
	if (rc) {
		/*
		 * If the sampler reports an error don't reschedule
		 * the timeout. This is an indication of a configuration
		 * error that needs to be corrected.
		*/
		ovis_log(sampler_log, OVIS_LERROR,
			"'%s': failed to sample. Stopping "
			"the plug-in.\n", samp->cfg.name);
		stop_sampler(samp);
	}
out:
	ldmsd_cfgobj_unlock(&samp->cfg);
}

int ldmsd_set_register(ldms_set_t set, const char *cfg_name)
{
	ldmsd_cfgobj_sampler_t samp = NULL;
	ldmsd_sampler_set_t s = NULL, e;
	long interval_us = 0, offset_us = 0;
	int rc = 0;

	if (!set || ! cfg_name)
		return EINVAL;

	/* Find the configuration object */
	samp = ldmsd_sampler_find_get(cfg_name);
	if (!samp) {
		ovis_log(NULL, OVIS_LERROR,
			"The specified sampler configuration '%s' does not exist.\n",
			cfg_name);
		return ENOENT;
	}

	s = calloc(1, sizeof(*s));
	if (!s) {
		rc = ENOMEM;
		goto out;
	}
	s->set = set;
	s->sampler = samp;

	pthread_mutex_lock(&samp->set_list_lock);
	if (samp->set_list_closed) {
		rc = EBUSY;
		goto unlock;
	}
	LIST_FOREACH(e, &samp->set_list, entry) {
		if (e->set == set) {
			rc = EEXIST;
			goto unlock;
		}
	}
	ldms_set_ref_get(set, "ldmsd_set_register");
	LIST_INSERT_HEAD(&samp->set_list, s, entry);
	s = NULL;
	/* Sets created after 'start' (dynamic/job sets) need the hint too */
	interval_us = samp->sample_interval_us;
	offset_us = samp->sample_offset_us;
 unlock:
	pthread_mutex_unlock(&samp->set_list_lock);
	if (!rc && interval_us > 0) {
		int hrc = ldmsd_set_update_hint_set(set, interval_us, offset_us);
		if (hrc)
			ovis_log(sampler_log, OVIS_LWARN,
				"Error %d setting the update hint on set '%s'\n",
				hrc, ldms_set_instance_name_get(set));
	}
 out:
	ldmsd_sampler_find_put(samp);
	free(s);
	return rc;
}

void ldmsd_set_deregister(const char *inst_name, const char *cfg_name)
{
	ldmsd_sampler_set_t s;
	ldmsd_cfgobj_sampler_t samp;

	if (!inst_name || !cfg_name)
		return;
	samp = ldmsd_sampler_find_get(cfg_name);
	if (!samp) {
		ovis_log(NULL, OVIS_LINFO,
			"Deregistering set name '%s' failed because the "
			"sampler config '%s' does not exist.\n",
			inst_name, cfg_name);
		return;
	}
	pthread_mutex_lock(&samp->set_list_lock);
	LIST_FOREACH(s, &samp->set_list, entry) {
		/* s->set is pinned by the registry ref, so this is safe
		 * even if the plugin already called ldms_set_delete(). */
		if (0 == strcmp(ldms_set_instance_name_get(s->set), inst_name)) {
			LIST_REMOVE(s, entry);
			break;
		}
	}
	pthread_mutex_unlock(&samp->set_list_lock);
	if (s) {
		ldms_set_ref_put(s->set, "ldmsd_set_register");
		free(s);
	}
	ldmsd_sampler_find_put(samp);
}

int ldmsd_set_update_hint_set(ldms_set_t set, long interval_us, long offset_us)
{
	char value[128];
	/*
	 * offset_us can be equal to LDMSD_UPDT_HINT_OFFSET_NONE
	 * if the updater is in the asynchronous mode.
	 */
	if (offset_us == LDMSD_UPDT_HINT_OFFSET_NONE)
		snprintf(value, 127, "%ld:", interval_us);
	else
		snprintf(value, 127, "%ld:%ld", interval_us, offset_us);
	return ldms_set_info_set(set, LDMSD_SET_INFO_UPDATE_HINT_KEY, value);
}

int ldmsd_set_update_hint_get(ldms_set_t set, long *interval_us, long *offset_us)
{
	char *value, *tmp, *endptr;
	*interval_us = 0;
	*offset_us = LDMSD_UPDT_HINT_OFFSET_NONE;
	value = ldms_set_info_get(set, LDMSD_SET_INFO_UPDATE_HINT_KEY);
	if (!value)
		return 0;
	tmp = strtok_r(value, ":", &endptr);
	if (!tmp) {
		ovis_log(NULL, OVIS_LERROR, "set '%s': updtr hint found empty\n",
			ldms_set_instance_name_get(set) );
		return EINVAL;
	}
	*interval_us = strtol(tmp, NULL, 0);
	tmp = strtok_r(NULL, ":", &endptr);
	if (tmp)
		*offset_us = strtol(tmp, NULL, 0);
	ovis_log(NULL, OVIS_LDEBUG, "set '%s': getting updtr hint '%s'\n",
			ldms_set_instance_name_get(set), value);
	free(value);
	return 0;
}

static void resched_task(ldmsd_task_t task)
{
	struct timeval new_tv;
	long adj_interval, epoch_us;

	if (task->flags & LDMSD_TASK_F_IMMEDIATE) {
		adj_interval = random() % 1000000;
		task->flags &= ~LDMSD_TASK_F_IMMEDIATE;
	} else if (task->flags & LDMSD_TASK_F_SYNCHRONOUS) {
		gettimeofday(&new_tv, NULL);
		/* The task is already counted when the task is started */
		epoch_us = (1000000 * (long)new_tv.tv_sec) + (long)new_tv.tv_usec;
		adj_interval = task->sched_us -
			(epoch_us % task->sched_us) + task->offset_us;
		if (adj_interval <= 0)
			adj_interval += task->sched_us; /* Guaranteed to be positive */
	} else {
		adj_interval = task->sched_us;
	}
	task->oev.param.timeout.tv_sec = adj_interval / 1000000;
	task->oev.param.timeout.tv_usec = adj_interval % 1000000;
}

static int start_task(ldmsd_task_t task)
{
	int rc = ovis_scheduler_event_add(task->os, &task->oev);
	if (!rc) {
		errno = rc;
		return LDMSD_TASK_STATE_STARTED;
	}
	return LDMSD_TASK_STATE_STOPPED;
}

static void task_cb_fn(ovis_event_t ev)
{
	ldmsd_task_t task = ev->param.ctxt;
	enum ldmsd_task_state next_state = 0;

	pthread_mutex_lock(&task->lock);
	if (task->os) {
		ovis_scheduler_event_del(task->os, ev);
		resched_task(task);
		next_state = start_task(task);
	}
	task->state = LDMSD_TASK_STATE_RUNNING;
	pthread_mutex_unlock(&task->lock);

	task->fn(task, task->fn_arg);

	pthread_mutex_lock(&task->lock);
	if (task->flags & LDMSD_TASK_F_STOP) {
		task->flags &= ~LDMSD_TASK_F_STOP;
		if (task->state != LDMSD_TASK_STATE_STOPPED)
			task->state = LDMSD_TASK_STATE_STOPPED;
	} else
		task->state = next_state;
	if (task->state == LDMSD_TASK_STATE_STOPPED) {
		if (task->os)
			ovis_scheduler_event_del(task->os, &task->oev);
		task->os = NULL;
		release_ovis_scheduler(task->thread_id);
		pthread_cond_signal(&task->join_cv);
	}
	pthread_mutex_unlock(&task->lock);
}

void ldmsd_task_init(ldmsd_task_t task)
{
	memset(task, 0, sizeof *task);
	task->state = LDMSD_TASK_STATE_STOPPED;
	pthread_mutex_init(&task->lock, NULL);
	pthread_cond_init(&task->join_cv, NULL);
}

void ldmsd_task_stop(ldmsd_task_t task)
{

	pthread_mutex_lock(&task->lock);
	if (task->state == LDMSD_TASK_STATE_STOPPED)
		goto out;
	if (task->state != LDMSD_TASK_STATE_RUNNING) {
		ovis_scheduler_event_del(task->os, &task->oev);
		task->os = NULL;
		release_ovis_scheduler(task->thread_id);
		task->state = LDMSD_TASK_STATE_STOPPED;
		pthread_cond_signal(&task->join_cv);
	} else {
		task->flags |= LDMSD_TASK_F_STOP;
	}
out:
	pthread_mutex_unlock(&task->lock);
}

int ldmsd_task_resched(ldmsd_task_t task, int flags, long sched_us, long offset_us)
{
	int rc = 0;
	pthread_mutex_lock(&task->lock);
	if ((task->state != LDMSD_TASK_STATE_RUNNING)
			&& (task->state != LDMSD_TASK_STATE_STARTED))
		goto out;
	ovis_scheduler_event_del(task->os, &task->oev);
	task->flags = flags;
	task->sched_us = sched_us;
	task->offset_us = offset_us;
	resched_task(task);
	rc = ovis_scheduler_event_add(task->os, &task->oev);
out:
	pthread_mutex_unlock(&task->lock);
	return rc;
}

int ldmsd_task_start(ldmsd_task_t task,
		     ldmsd_task_fn_t task_fn, void *task_arg,
		     int flags, long sched_us, long offset_us)
{
	int rc = 0;
	pthread_mutex_lock(&task->lock);
	if (task->state != LDMSD_TASK_STATE_STOPPED) {
		rc = EBUSY;
		goto out;
	}
	task->thread_id = find_least_busy_thread();
	task->os = get_ovis_scheduler(task->thread_id);
	task->fn = task_fn;
	task->fn_arg = task_arg;
	task->flags = flags;
	task->sched_us = sched_us;
	task->offset_us = offset_us;
	OVIS_EVENT_INIT(&task->oev);
	task->oev.param.type = OVIS_EVENT_TIMEOUT;
	task->oev.param.cb_fn = task_cb_fn;
	task->oev.param.ctxt = task;
	resched_task(task);
	task->state = start_task(task);
	if (task->state != LDMSD_TASK_STATE_STARTED)
		rc = errno;
 out:
	pthread_mutex_unlock(&task->lock);
	return rc;
}

void ldmsd_task_join(ldmsd_task_t task)
{
	pthread_mutex_lock(&task->lock);
	while (task->state != LDMSD_TASK_STATE_STOPPED)
		pthread_cond_wait(&task->join_cv, &task->lock);
	pthread_mutex_unlock(&task->lock);
}

void __transaction_end_time_get(struct timespec *start, struct timespec *dur,
							struct timespec *end__)
{
	end__->tv_sec = start->tv_sec + dur->tv_sec;
	end__->tv_nsec = start->tv_nsec + dur->tv_nsec;
	if (end__->tv_nsec > 1000000000) {
		end__->tv_sec += 1;
		end__->tv_nsec -= 1000000000;
	}
}

int __sampler_set_info_add(ldmsd_cfgobj_sampler_t samp, long interval_us, long offset_us)
{
	ldmsd_sampler_set_t sset;
	int rc = 0;

	pthread_mutex_lock(&samp->set_list_lock);
	LIST_FOREACH(sset, &samp->set_list, entry) {
		rc = ldmsd_set_update_hint_set(sset->set, interval_us, offset_us);
		if (rc) {
			ovis_log(sampler_log, OVIS_LERROR,
				"Error %d: Failed to add "
				"the update hint to set '%s'\n",
				rc, ldms_set_instance_name_get(sset->set));
			break;
		}
	}
	pthread_mutex_unlock(&samp->set_list_lock);
	return rc;
}

void *event_proc(void *v);

int ldmsd_sampler_xthread_create(ldmsd_cfgobj_sampler_t samp)
{
	/* Create exclusive thread and scheduler */
	int rc;
	char xname[16];
	samp->os = ovis_scheduler_new();
	if (!samp->os) {
		rc = errno;
		goto out;
	}
	snprintf(xname, sizeof(xname), "x:%s", samp->cfg.name);
	ovis_scheduler_name_set(samp->os, xname);
	rc = pthread_create(&samp->xthread, NULL, event_proc, samp->os);
	if (rc)
		goto err1;
	pthread_setname_np(samp->xthread, xname);
	goto out;

err1:
	ovis_scheduler_free(samp->os);
	samp->os = NULL;
out:
	return rc;
}

int ldmsd_sampler_xthread_delete(ldmsd_cfgobj_sampler_t samp)
{
	assert(samp->os);
	ovis_scheduler_term(samp->os);
	pthread_join(samp->xthread, NULL);
	ovis_scheduler_free(samp->os);
	samp->os = NULL;
	bzero(&samp->xthread, sizeof(samp->xthread));
	return 0;
}

/*
 * Start the sampler
 */
int ldmsd_sampler_start(const char *cfg_name, const char *interval, const char *offset,
			char *exclusive_thread)
{
	int rc = 0;
	long sample_interval;
	long sample_offset = 0;
	ldmsd_cfgobj_sampler_t samp = ldmsd_sampler_find_get(cfg_name);
	if (!samp)
		return ENOENT;

	ldmsd_sampler_lock(samp);
	if (samp->state == LDMSD_SAMP_STATE_RUNNING ||
	    samp->state == LDMSD_SAMP_STATE_STOPPING) {
		rc = EBUSY;
		goto out;
	} else if (samp->state != LDMSD_SAMP_STATE_CONFIGURED) {
		rc = ENOTSUP;
		goto out;
	}

	if (exclusive_thread) {
		samp->use_xthread = atoi(exclusive_thread);
	}

	rc = ovis_time_str2us(interval, &sample_interval);
	if (rc)
		goto out;

	if (sample_interval <= 0) {
		rc = EINVAL;
		goto out;
	}

	samp->sample_interval_us = sample_interval;
	if (offset) {
		rc = ovis_time_str2us(offset, &sample_offset);
		if (rc) {
			rc = EDOM;
			goto out;
		}
		if ( !((sample_interval >= 10) &&
		       (sample_interval >= labs(sample_offset)*2)) ){
			rc = ERANGE;
			goto out;
		}
	}
	samp->sample_offset_us = sample_offset;

	rc = __sampler_set_info_add(samp, sample_interval, sample_offset);
	if (rc)
		goto out;

	OVIS_EVENT_INIT(&samp->oev);
	samp->oev.param.type = OVIS_EVENT_PERIODIC;
	samp->oev.param.periodic.period_us = sample_interval;
	samp->oev.param.periodic.phase_us = sample_offset;
	samp->oev.param.ctxt = samp;
	samp->oev.param.cb_fn = plugin_sampler_cb;

	if (samp->use_xthread) {
		rc = ldmsd_sampler_xthread_create(samp);
		if (rc)
			goto out;
		rc = ovis_scheduler_event_add(samp->os, &samp->oev);
		if (rc) {
			ldmsd_sampler_xthread_delete(samp);
			goto out;
		}
	} else {
		/* Use shared thread */
		samp->thread_id = find_least_busy_thread();
		samp->os = get_ovis_scheduler(samp->thread_id);
		rc = ovis_scheduler_event_add(samp->os, &samp->oev);
		if (rc) {
			release_ovis_scheduler(samp->thread_id);
			samp->os = NULL;
			samp->thread_id = -1;
			goto out;
		}
	}
	samp->state = LDMSD_SAMP_STATE_RUNNING;
	/*
	 * Held while plugin_sampler_cb() may run; put in stop_sampler()
	 * or ldmsd_sampler_stop().
	 */
	ldmsd_sampler_get(samp, "start");
#ifdef _CFG_REF_DUMP_
	ref_dump(&samp->cfg.ref, samp->cfg.name, stderr);
#endif

out:
	ldmsd_sampler_unlock(samp);
	ldmsd_sampler_find_put(samp);
	return rc;
}

struct oneshot {
	ldmsd_cfgobj_sampler_t samp;
	ovis_scheduler_t os;
	int thread_id; /* scheduler index returned by get_ovis_scheduler() */
	struct ovis_event_s oev;
};

void oneshot_sample_cb(ovis_event_t ev)
{
	struct oneshot *os = ev->param.ctxt;
	ldmsd_cfgobj_sampler_t samp = os->samp;
	ovis_scheduler_event_del(os->os, ev);
	ldmsd_sampler_lock(samp);
	/*
	 * The "oneshot" reference keeps the sampler (and so the plugin
	 * library) alive, but the plugin may have been stopped or be
	 * terminating; only sample a running plugin.
	 */
	if (samp->state == LDMSD_SAMP_STATE_RUNNING && samp->api->sample)
		samp->api->sample((ldmsd_plug_handle_t)samp);
	release_ovis_scheduler(os->thread_id);
	free(os);
	ldmsd_sampler_unlock(samp);
	ldmsd_sampler_put(samp, "oneshot");
}

int ldmsd_oneshot_sample(const char *cfg_name, const char *ts,
			char *errstr, size_t errlen)
{
	int rc = 0;
	ldmsd_cfgobj_sampler_t samp;
	time_t now, sched;
	struct timeval tv;

	samp = ldmsd_sampler_find_get(cfg_name);
	if (!samp) {
		snprintf(errstr, errlen, "Sampler not found.");
		return ENOENT;
	}

	if (0 == strncmp(ts, "now", 3)) {
		ts = ts + 4;
		tv.tv_sec = strtoul(ts, NULL, 10);
	} else {
		sched = strtoul(ts, NULL, 10);
		now = time(NULL);
		double diff = difftime(sched, now);
		if (diff < 0) {
			snprintf(errstr, errlen,
				"The schedule time '%s' "
				"is ahead of the current time %jd",
				 ts, (intmax_t)now);
			rc = EINVAL;
			goto put;
		}
		tv.tv_sec = diff;
	}
	tv.tv_usec = 0;

	struct oneshot *ossample = malloc(sizeof(*ossample));
	if (!ossample) {
		snprintf(errstr, errlen, "Out of Memory");
		rc = ENOMEM;
		goto put;
	}

	ldmsd_sampler_lock(samp);
	ossample->samp = samp;
	if (samp->state != LDMSD_SAMP_STATE_RUNNING) {
		snprintf(errstr, errlen,
			"Sampler '%s' not started yet.",
			cfg_name);
		rc = EPERM;
		goto err;
	}
	/*
	 * An exclusive-thread sampler has no shared scheduler, and its own
	 * scheduler is terminated by "stop" without dispatching pending
	 * events, which would leak this event and its "oneshot" reference.
	 * Use a shared scheduler instead; oneshot_sample_cb() takes the
	 * sampler lock, so it does not overlap the periodic sample.
	 */
	if (samp->use_xthread)
		ossample->thread_id = find_least_busy_thread();
	else
		ossample->thread_id = samp->thread_id;
	ossample->os = get_ovis_scheduler(ossample->thread_id);
	OVIS_EVENT_INIT(&ossample->oev);
	ossample->oev.param.type = OVIS_EVENT_TIMEOUT;
	ossample->oev.param.ctxt = ossample;
	ossample->oev.param.cb_fn = oneshot_sample_cb;
	ossample->oev.param.timeout = tv;

	/* put down in oneshot_sample_cb() */
	ldmsd_sampler_get(samp, "oneshot");
	rc = ovis_scheduler_event_add(ossample->os, &ossample->oev);
	if (rc) {
		ldmsd_sampler_put(samp, "oneshot");
		release_ovis_scheduler(ossample->thread_id);
		goto err;
	}
	goto out;
err:
	free(ossample);
out:
	ldmsd_sampler_unlock(samp);
put:
	ldmsd_sampler_find_put(samp);
	return rc;
}

struct sampler_start_put {
	ldmsd_cfgobj_sampler_t samp;
	struct ovis_event_s oev;
};

static void sampler_start_put_cb(ovis_event_t ev)
{
	struct sampler_start_put *sp = ev->param.ctxt;
	ldmsd_sampler_put(sp->samp, "start");
	free(sp);
}

/*
 * ovis_scheduler_event_del() does not wait for a callback that the
 * scheduler has already dispatched, so plugin_sampler_cb() may still be
 * about to run on the shared scheduler 'os'. A scheduler runs its
 * callbacks one at a time, so put the "start" reference from an
 * immediate event on the same scheduler; it runs after any such
 * callback has returned.
 *
 * If the event cannot be scheduled the reference is leaked rather than
 * risk freeing the sampler under a running callback.
 */
static void sampler_start_put_deferred(ldmsd_cfgobj_sampler_t samp,
				       ovis_scheduler_t os)
{
	struct sampler_start_put *sp;
	int rc;

	sp = calloc(1, sizeof(*sp));
	if (!sp) {
		rc = ENOMEM;
		goto err;
	}
	sp->samp = samp;
	OVIS_EVENT_INIT(&sp->oev);
	sp->oev.param.type = OVIS_EVENT_ONESHOT;
	sp->oev.param.ctxt = sp;
	sp->oev.param.cb_fn = sampler_start_put_cb;
	rc = ovis_scheduler_event_add(os, &sp->oev);
	if (rc) {
		free(sp);
		goto err;
	}
	return;
err:
	ovis_log(sampler_log, OVIS_LERROR,
		 "'%s': error %d releasing the sampler; it will not be "
		 "freed.\n", samp->cfg.name, rc);
}

/*
 * Stop the sampler
 */
int ldmsd_sampler_stop(const char *cfg_name)
{
	int rc = 0;
	ldmsd_cfgobj_sampler_t samp;

	samp = ldmsd_sampler_find_get(cfg_name);
	if (!samp)
		return ENOENT;

	ldmsd_sampler_lock(samp);
	if (samp->state != LDMSD_SAMP_STATE_RUNNING) {
		rc = -EBUSY;
		goto out;
	}
	if (samp->os) {
		ovis_scheduler_event_del(samp->os, &samp->oev);
		if (samp->use_xthread) {
			ovis_scheduler_t os = samp->os;
			pthread_t xthread = samp->xthread;
			/*
			 * The exclusive thread may be in plugin_sampler_cb(),
			 * waiting for the sampler lock, so join it without the
			 * lock. STOPPING keeps start, config, term, and oneshot
			 * away meanwhile, and makes the callback skip sampling.
			 * Detach the scheduler first so that thread_stats does
			 * not read it.
			 */
			samp->state = LDMSD_SAMP_STATE_STOPPING;
			samp->os = NULL;
			bzero(&samp->xthread, sizeof(samp->xthread));
			ldmsd_sampler_unlock(samp);

			ovis_scheduler_term(os);
			pthread_join(xthread, NULL);
			ovis_scheduler_free(os);

			ldmsd_sampler_lock(samp);
			samp->state = LDMSD_SAMP_STATE_CONFIGURED;
			ldmsd_sampler_unlock(samp);
			/* The joined thread cannot be running a callback */
			ldmsd_sampler_put(samp, "start");
			goto put;
		} else {
			sampler_start_put_deferred(samp, samp->os);
			samp->os = NULL;
			release_ovis_scheduler(samp->thread_id);
			samp->thread_id = -1;
		}
	}
	samp->state = LDMSD_SAMP_STATE_CONFIGURED;
#ifdef _CFG_REF_DUMP_
	ref_dump(&samp->cfg.ref, samp->cfg.name, stderr);
#endif
out:
	ldmsd_sampler_unlock(samp);
put:
	ldmsd_sampler_find_put(samp);
	return rc;
}

/* a - b */
double ldmsd_ts_diff_usec(struct timespec *a, struct timespec *b)
{
	double aa = a->tv_sec*1e9 + a->tv_nsec;
	double bb = b->tv_sec*1e9 + b->tv_nsec;
	return (aa - bb)/1e3; /* make it usec */
}

void ldmsd_stat_update(struct ldmsd_stat *stat, struct timespec *start, struct timespec *end)
{
	if (start->tv_sec == 0) {
		/*
		 * The counter and the start time got reset to zero, so
		 * the stat cannot be calculated this time.
		 */
		return;
	}

	double dur = ldmsd_ts_diff_usec(end, start);
	stat->count++;
	if (1 == stat->count) {
		stat->avg = stat->min = stat->max = dur;
		stat->min_ts.tv_sec = stat->max_ts.tv_sec = end->tv_sec;
		stat->min_ts.tv_nsec = stat->max_ts.tv_nsec = end->tv_nsec;
	} else {
		stat->avg = (stat->avg * ((stat->count - 1.0)/stat->count)) + (dur/stat->count);
		if (stat->min > dur) {
			stat->min = dur;
			stat->min_ts.tv_sec = end->tv_sec;
			stat->min_ts.tv_nsec = end->tv_nsec;
		} else if (stat->max < dur) {
			stat->max = dur;
			stat->max_ts.tv_sec = end->tv_sec;
			stat->max_ts.tv_nsec = end->tv_nsec;
		}
	}
}

void ldmsd_stat_reset(struct ldmsd_stat *stats, struct timespec *now)
{
	memset(stats, 0, sizeof(*stats));
	stats->start = *now;
	stats->end = *now;
	stats->min_ts = *now;
	stats->max_ts = *now;
	stats->min = DBL_MAX;
	stats->max = DBL_MIN;
}

void *event_proc(void *v)
{
	ovis_scheduler_t os = v;
	ovis_scheduler_loop(os, 0);
	ovis_log(NULL, OVIS_LINFO, "Exiting the sampler thread.\n");
	return NULL;
}

void ev_log_cb(int sev, const char *msg)
{
	const char *sev_s[] = {
		"EV_DEBUG",
		"EV_MSG",
		"EV_WARN",
		"EV_ERR"
	};
	ovis_log(NULL, OVIS_LERROR, "%s: %s\n", sev_s[sev], msg);
}

char *ldmsd_get_max_mem_sz_str()
{
	return max_mem_sz_str;
}

enum ldms_opttype {
	LO_PATH,
	LO_UINT,
	LO_INT,
	LO_NAME,
};

int check_arg(char *c, char *optarg, enum ldms_opttype t)
{
	if (!optarg)
		return 1;
	switch (t) {
	case LO_PATH:
		av_check_expansion((printf_t)printf, c, optarg);
		if ( optarg[0] == '-'  ) {
			printf("option -%s expected path name, not %s\n",
				c,optarg);
			return 1;
		}
		break;
	case LO_UINT:
		if (av_check_expansion((printf_t)printf, c, optarg))
			return 1;
		if ( optarg[0] == '-' || !isdigit(optarg[0]) ) {
			printf("option -%s expected number, not %s\n",c,optarg);
			return 1;
		}
		break;
	case LO_INT:
		if (av_check_expansion((printf_t)printf, c, optarg))
			return 1;
		if ( optarg[0] == '-' && !isdigit(optarg[1]) ) {
			printf("option -%s expected number, not %s\n",c,optarg);
			return 1;
		}
		break;
	case LO_NAME:
		if (av_check_expansion((printf_t)printf, c, optarg))
			return 1;
		if ( !isalnum(optarg[0]) ) {
			printf("option -%s expected name, not %s\n",c,optarg);
			return 1;
		}
		break;
	}
	return 0;
}

void ldmsd_listen___del(ldmsd_cfgobj_t obj)
{
	ldmsd_listen_t listen = (ldmsd_listen_t)obj;
	if (listen->x)
		ldms_xprt_put(listen->x, "rail_ref");
	if (listen->xprt)
		free(listen->xprt);
	if (listen->host)
		free(listen->host);
	if (listen->auth_name)
		free(listen->auth_name);
	if (listen->auth_attrs)
		av_free(listen->auth_attrs);
	ldmsd_cfgobj___del(obj);
}

ldmsd_listen_t ldmsd_listen_new(char *xprt, char *port, char *host, char *auth, char *quota, char *rx_limit)
{
	char *name;
	int len;
	struct ldmsd_listen *listen = NULL;
	ldmsd_auth_t auth_dom = NULL;

	if (!port)
		port = LDMSD_STR_WRAP(LDMS_DEFAULT_PORT);

	len = asprintf(&name, "%s:%s:%s", xprt, port, host?host:"");
	if (len < 0) {
		errno = EINVAL;
		return NULL;
	}
	listen = (struct ldmsd_listen *)
		ldmsd_cfgobj_new_with_auth(name, LDMSD_CFGOBJ_LISTEN,
				sizeof *listen, ldmsd_listen___del,
				getuid(), getgid(), 0550); /* No one can alter it */
	free(name);
	if (!listen) {
		return NULL;
	}

	listen->xprt = strdup(xprt);
	if (!listen->xprt) {
		errno = ENOMEM;
		goto err;
	}
	listen->port_no = atoi(port);
	if (host) {
		listen->host = strdup(host);
		if (!listen->host) {
			errno = ENOMEM;
			goto err;
		}
	}

	if (quota) {
		listen->quota = atoi(quota);
	} else {
		/*
		 * listen->quota will be set to ldmsd_quota (global value) in ldmsd_listen_start().
		 */
		listen->quota = LDMS_UNLIMITED;
	}

	if (rx_limit)
		listen->rx_limit = atoi(rx_limit);
	else
		listen->rx_limit = LDMS_UNLIMITED;

	if (auth) {
		auth_dom = ldmsd_auth_find(auth);
		if (!auth_dom) {
			ovis_log(NULL, OVIS_LERROR, "Auth method '%s' unconfigured\n", auth);
			errno = ENOENT;
			goto err;
		}
		listen->auth_name = strdup(auth_dom->plugin);
		if (!listen->auth_name) {
			errno = ENOMEM;
			goto err;
		}
		listen->auth_dom_name = strdup(auth_dom->obj.name);
		if (!listen->auth_dom_name) {
			errno = ENOMEM;
			goto err;
		}
		if (auth_dom->attrs) {
			listen->auth_attrs = av_copy(auth_dom->attrs);
			if (!listen->auth_attrs) {
				errno = ENOMEM;
				goto err;
			}
		}
		if (auth_dom)
			ldmsd_cfgobj_put(&auth_dom->obj, "find");
	}
#ifdef _CFG_REF_DUMP_
	ref_dump(&listen->obj.ref, listen->obj.name, stderr);
#endif
	ldmsd_cfgobj_unlock(&listen->obj);
	return listen;
err:
	if (auth_dom)
		ldmsd_cfgobj_put(&auth_dom->obj, "find");
	ldmsd_cfgobj_unlock(&listen->obj);
	ldmsd_cfgobj_rm(&listen->obj);
	ldmsd_cfgobj_put(&listen->obj, "init");
	return NULL;
}

int __listen_auth_set(ldmsd_listen_t listen)
{
	listen->auth_name = strdup(auth_name);
	if (!listen->auth_name)
		return ENOMEM;
	listen->auth_attrs = av_copy(auth_opt);
	if (!listen->auth_attrs) {
		free(listen->auth_name);
		return ENOMEM;
	}
	return 0;
}

const char *ldmsd_auth_name_get(ldmsd_listen_t listen)
{
	if (!listen)
		return auth_name;
	if (!listen->auth_name) {
		if (__listen_auth_set(listen))
			return NULL;
	}
	return listen->auth_name;
}

struct attr_value_list *ldmsd_auth_attr_get(ldmsd_listen_t listen)
{
	if (!listen)
		return auth_opt;
	if (!listen->auth_name) {
		if (__listen_auth_set(listen))
			return NULL;
	}
	return listen->auth_attrs;
}

int ldmsd_listen_start(ldmsd_listen_t listen)
{
	int rc = 0;
	assert(NULL == listen->x);
	if (listen->quota == LDMS_UNLIMITED) {
		/*
		 * Set listen->quota here to cover the case that
		 * the global value is set after ldmsd_listen_new() is called.
		 * This happens when the cli-option `-x` is used to
		 * add a listening endpoint.
		 */
		listen->quota = ldmsd_quota;
	}
	listen->x = ldms_xprt_rail_new(listen->xprt, 1,
						((listen->quota>0)?listen->quota:ldmsd_quota),
						((listen->rx_limit>0)?listen->rx_limit:LDMS_UNLIMITED),
						ldmsd_auth_name_get(listen),
						ldmsd_auth_attr_get(listen));
	if (!listen->x) {
		rc = errno;
		char *args = av_to_string(listen->auth_attrs, AV_EXPAND);
		ovis_log(NULL, OVIS_LERROR,
			  "'%s' transport creation with auth '%s' "
			  "failed, error: %s(%d). args='%s'. Please check transport "
			  "configuration, authentication configuration, "
			  "ZAP_LIBPATH (env var), and LD_LIBRARY_PATH. "
			  "If using Munge, please check the Munge daemon.\n",
			  listen->xprt,
			  listen->auth_name,
			  ovis_errno_abbvr(rc),
			  rc, args ? args : "(empty conf=)");
		free(args);
		goto out;
	}

	rc = listen_on_ldms_xprt(listen);
 out:
	return rc;
}

static int __create_default_auth()
{
	ldmsd_auth_t auth_dom;
	int rc = 0;

	auth_dom = ldmsd_auth_find(DEFAULT_AUTH);
	if (auth_dom) {
		ldmsd_cfgobj_put(&auth_dom->obj, "find");
		return 0;
	}

	auth_dom = ldmsd_auth_new_with_auth(DEFAULT_AUTH, auth_name, auth_opt,
					geteuid(), getegid(), 0600);
	if (!auth_dom) {
		ovis_log(NULL, OVIS_LCRITICAL, "Failed to set the default "
				"authentication method, errno %d\n", errno);
		rc = errno;
	}
	return rc;
}

struct ldmsd_str_ent *ldmsd_str_ent_new(char *s)
{
	if (!s)
		cleanup(ENOMEM, "");
	struct ldmsd_str_ent *ent = malloc(sizeof(*ent));
	if (!ent)
		cleanup(ENOMEM, "");
	ent->str = strdup(s);
	if (!ent->str) {
		free(ent);
		cleanup(ENOMEM, "");
	}
	return ent;
}

void ldmsd_str_ent_free(struct ldmsd_str_ent *ent)
{
	free(ent->str);
	free(ent);
}

void ldmsd_str_list_destroy(struct ldmsd_str_list *list)
{
	struct ldmsd_str_ent *ent;

	while ((ent = TAILQ_FIRST(list))) {
		TAILQ_REMOVE(list, ent, entry);
		ldmsd_str_ent_free(ent);
	}
}

/* if path is NULL, close file.
 * if path is not NULL, open the file.
 */
static int reset_log_config_file(const char *path)
{
	if (path) {
		reset_log_config_file(NULL);
		ldmsd_req_debug_file = fopen(path, "a");
		if (ldmsd_req_debug_file) {
			struct tm tm;
			time_t t;
			gettimeofday(&ldmsd_req_last_time, NULL);
			t = time(NULL);
			localtime_r(&t, &tm);
			int e = 0, fe;
			fe = fprintf(ldmsd_req_debug_file, "# log begin:");
			if (fe < 0)
				e |= fe;
			fprintf(ldmsd_req_debug_file, " %lu.%06lu: ",
					ldmsd_req_last_time.tv_sec,
					ldmsd_req_last_time.tv_usec);
			char dtsz[200];
			strftime(dtsz, sizeof(dtsz), "%a %b %d %H:%M:%S %Y",
				&tm);
			fe = fprintf(ldmsd_req_debug_file, " %s", dtsz);
			if (fe < 0)
				e |= fe;
			fe |= fprintf(ldmsd_req_debug_file, "\n");
			if (fe < 0)
				e |= fe;
			e |= fflush(ldmsd_req_debug_file);
			if (e) {
				ldmsd_req_debug = 0;
				fclose(ldmsd_req_debug_file);
				return EBADFD;
			}
			return 0;
		}
		return errno;
	}
	if (ldmsd_req_debug_file) {
		fprintf(ldmsd_req_debug_file,"# log end\n");
		fclose(ldmsd_req_debug_file);
		ldmsd_req_debug_file = NULL;
	}
	return 0;
}
/* if value is integer, convert to bits and log to regular log.
 * if value is a path, set log_config file to path and assume int=1.
 * if value is int:path, log to path per 0-LRD_ALL
 * numbers out of range mean silence is desired.
 * if value is null, it's a recursive call to set default log and req messages.
 */
static int process_log_config(char *value)
{
	if (!value) {
		ldmsd_req_debug = 1;
		reset_log_config_file(NULL);
		return 0;
	}
	if (value[0] == '-') {
		ovis_log(NULL, OVIS_LERROR,
			"-L option is missing an argument. Found %s\n", value);
		return EINVAL;
	}
	int on_off = 0;
	char *path = strdup(value);
	int argc = sscanf(value, "%d:%s", &on_off, path);
	switch (argc) {
	case 0: /* no int: found value is path */
		ldmsd_req_debug = 1;
		free(path);
		return reset_log_config_file(value);
	case 1: /* int only found */
		reset_log_config_file(NULL);
		break;
	case 2: /* both */
		reset_log_config_file(path);
		break;
	default:
		free(path);
		ovis_log(NULL, OVIS_LERROR,
			"-L expected CINT:/path Found %s\n", value);
		return EINVAL;
	}
	if (on_off > 0 && on_off <= LRD_ALL)
		ldmsd_req_debug = on_off;
	else {
		ldmsd_req_debug = 0;
		ovis_log(NULL, OVIS_LERROR,
			"-L expected CINT <= %d. Got %d\n", LRD_ALL, on_off);
		free(path);
		return EINVAL;
	}
	free(path);
	return 0;
}
/*
 * \return EPERM if the value is already given.
 *
 * The command-line options processed in the function
 * can be specified both at the command line and in configuration files.
 */
int ldmsd_process_cmd_line_arg(char opt, char *value)
{
	int rc;
	char *lval, *rval;
	char *dup_auth = NULL;
	switch (opt) {
	case 'B':
		if (check_arg("B", value, LO_UINT))
			return EINVAL;
		if (banner != -1) {
			ovis_log(NULL, OVIS_LERROR, "LDMSD Banner option was already "
				"specified to %d. Ignore the new value %s\n",
							banner, value);
		} else {
			banner = atoi(value);
		}
		break;
	case 'k':
		do_kernel = 1;
		break;
	case 'r':
		if (check_arg("r", value, LO_PATH))
			return EINVAL;
		if (pidfile) {
			ovis_log(NULL, OVIS_LERROR, "The pidfile is already "
					"specified to %s. Ignore the new value %s\n",
							pidfile, value);
		} else {
			pidfile = strdup(value);
			if (!pidfile)
				return ENOMEM;
		}
		break;
	case 'l':
		if (check_arg("l", value, LO_PATH))
			return EINVAL;
		if (logfile) {
			ovis_log(NULL, OVIS_LERROR, "The log path is already "
						"specified to %s. Ignore the new value %s\n",
						logfile, value);
		} else {
			logfile = strdup(value);
			if (!logfile)
				return ENOMEM;
			rc = ovis_log_open(logfile);
			if (rc) {
				return rc;
			}
		}
		break;
	case 'L':
		 return process_log_config(value);
	case 's':
		if (check_arg("s", value, LO_PATH))
			return EINVAL;
		if (setfile) {
			ovis_log(NULL, OVIS_LERROR, "The kernel set file is already "
					"specified to %s. Ignore the new value %s\n",
					setfile, value);
		} else {
			setfile = strdup(value);
			if (!setfile)
				return ENOMEM;
		}
		break;
	case 'v':
		if (check_arg("v", value, LO_NAME))
			return EINVAL;
		if (is_loglevel_thr_set) {
			char *llold =  ovis_log_level_to_str(ovis_log_get_level(NULL));
			ovis_log(NULL, OVIS_LERROR, "The log level was already "
					"specified to %s. Ignore the new value %s\n",
					llold, value);
			free(llold);
		} else {
			log_level_thr = ovis_log_str_to_level(value);
			if (log_level_thr < 0) {
				ovis_log(NULL, OVIS_LERROR, "Unrecognized log level '%s'\n", value);
				log_level_thr = OVIS_LERROR;
				return EINVAL;
			}
			is_loglevel_thr_set = 1;
			ovis_log_default_set_level(log_level_thr);
		}
		break;
	case 'F':
		/*
		 * Must be specified at the command line.
		 * Handle separately in the main() function.
		 */
		break;
	case 'P':
		if (check_arg("P", value, LO_UINT))
			return EINVAL;
		if (ev_thread_count > 0) {
			ovis_log(NULL, OVIS_LERROR, "LDMSD number of worker threads "
					"was already set to %d. Ignore the new value %s\n",
					ev_thread_count, value);
		} else {
			ev_thread_count = atoi(value);
			if (ev_thread_count < 1 )
				ev_thread_count = 1;
			if (ev_thread_count > EVTH_MAX)
				ev_thread_count = EVTH_MAX;
		}
		break;
	case 'm':
		if (max_mem_sz_str) {
			ovis_log(NULL, OVIS_LERROR, "The memory limit was already "
					"set to '%s'. Ignore the new value '%s'\n",
					max_mem_sz_str, value);
		} else {
			max_mem_sz_str = strdup(value);
			if (!max_mem_sz_str)
				return ENOMEM;
			max_mem_size = ovis_get_mem_size(max_mem_sz_str);
			if (!max_mem_size) {
				ovis_log(NULL, OVIS_LCRITICAL,
					 "Invalid memory size '%s'\n.",
					 max_mem_sz_str);
				return EINVAL;
			}
		}
		break;
	case 'W':
		workflow_id = strdup(value);
		break;
	case 'c':
		/*
		 * Must be specified at the command line.
		 * Handle separately in the main() function.
		 */
		break;
	case 'y':
		/*
		 * Must be specified at the command line.
		 * Handle separately in the main() function.
		 */
		break;
	case 'a':
		/* auth name */
		if (auth_name) {
			ovis_log(NULL, OVIS_LERROR, "Default-auth was already "
					"specified to '%s'. Ignore the new value '%s'\n",
					auth_name, value);
			/* Mark 'count' to ignore additional auth arguments */
			auth_opt->count = -1;
		} else {
			auth_name = strdup(value);
			if (!auth_name)
				return ENOMEM;
		}
		break;
	case 'A':
		if (auth_opt->count) {
			ovis_log(NULL, OVIS_LERROR, "Default-auth was already "
					"specified to '%s'. Ignore the additional "
					"auth arguments.\n", auth_name);
		} else {
			/* (multiple) auth options */
			dup_auth = strdup(value);
			if (!dup_auth)
				return ENOMEM;
			lval = strtok(dup_auth, "=");
			if (!lval) {
				ovis_log(NULL, OVIS_LERROR, "Expecting -A name=value. "
								"Got %s\n", value);
				free(dup_auth);
				return EINVAL;
			}
			rval = strtok(NULL, "");
			if (!rval) {
				ovis_log(NULL, OVIS_LERROR,"Expecting -A name=value. "
								"Got %s\n", value);
				free(dup_auth);
				return EINVAL;
			}
			if (auth_opt->count == auth_opt->size) {
				ovis_log(NULL, OVIS_LERROR, "Too many (> %d) auth options %s\n",
							auth_opt->size, value);
				free(dup_auth);
				return EINVAL;
			}
			auth_opt->list[auth_opt->count].name = strdup(lval);
			auth_opt->list[auth_opt->count].value = strdup(rval);
			if (!auth_opt->list[auth_opt->count].name || !auth_opt->list[auth_opt->count].value) {
				free(dup_auth);
				return ENOMEM;
			}
			auth_opt->count++;
			free(dup_auth);
		}
		break;
	case 'n':
		if (myname[0] != '\0') {
			ovis_log(NULL, OVIS_LERROR, "LDMSD daemon name was "
					"already set to %s. Ignore "
					"the new value %s\n", myname, value);
		} else {
			snprintf(myname, sizeof(myname), "%s", value);
		}
		break;
	case 'x':
		if (check_arg("x", value, LO_NAME))
			return EINVAL;
		char *dup_xtuple = strdup(value);
		if (!dup_xtuple)
			return ENOMEM;
		char *_xprt, *_port, *_host;
		_xprt = dup_xtuple;
		_port = strchr(dup_xtuple, ':');
		if (!_port) {
			ovis_log(NULL, OVIS_LERROR, "Bad xprt format, expecting XPRT:PORT, "
						"but got: %s\n", value);
			free(dup_xtuple);
			return EINVAL;
		}
		*_port = '\0';
		_port++;
		/* optional `host` */
		_host = strchr(_port, ':');
		if (_host) {
			*_host = '\0';
			_host++;
		}
		/* Use the default auth domain */
		ldmsd_listen_t listen = ldmsd_listen_new(_xprt, _port, _host, NULL, NULL, NULL);
		free(dup_xtuple);
		if (!listen) {
			ovis_log(NULL, OVIS_LERROR, "Error %d: failed to add listening "
						"endpoint: %s\n", errno, value);
			return ENOMEM;
		}
		break;
	case 'C':
		if (check_arg("C", value, LO_INT))
			return EINVAL;
		ldmsd_quota = atoi(value);
		break;
	default:
		return ENOENT;
	}
	return 0;
}

int ldmsd_strg_worker_num_set(unsigned int v)
{
	if (ldmsd_is_initialized()) {
		/*
		 * ldmsd does not allow users to change the number of
		 * storage workers after the thread pool has been created.
		 */
		return EBUSY;
	}
	ldmsd_num_strg_workers = v;
	return 0;
}

int ldmsd_max_strg_q_depth_set(int v)
{
	if (ldmsd_is_initialized()) {
		/*
		 * ldmsd does not allow users to change the maximum of
		 * storage queue depth after the thread pool has been created.
		 */
		return EBUSY;
	}
	if (v <= 0)
		v = -1;
	ldmsd_max_strg_q_depth = v;
	return 0;
}

void log_init()
{
	int log_mode = 0;
	char *lt;
        int ret;
	/*
	 * TODO: There should be a better way to get this information.
	 */
	lt = getenv("OVIS_LOG_TIME_SEC");
	if (lt)
		log_mode = OVIS_LOG_M_TS;
	lt = getenv("LDMSD_LOG_TIME_SEC");
	if (lt)
		log_mode = OVIS_LOG_M_TS;
	lt = getenv("LDMSD_LOG_DATE_TIME");
	if (lt)
		log_mode = OVIS_LOG_M_DT;
	ret = ovis_log_init("ldmsd", log_level_thr, log_mode);
	if (ret) {
		printf("Memory allocation failure.\n");
		exit(1);
	}

	prdcr_log = ovis_log_register("producer", "Messages for the producer infrastructure");
	updtr_log = ovis_log_register("updater", "Messages for the updater infrastructure");
	store_log = ovis_log_register("store", "Messages for the common storage infrastructure");
	stream_log = ovis_log_register("stream", "Messages for the stream infrastructure");
	config_log = ovis_log_register("config", "Messages for the configuration infrastructure");
	sampler_log = ovis_log_register("sampler", "Messages for the common sampler infrastructure");
	fo_log = ovis_log_register("failover", "Messages for the failover infrastructure");

}

extern int strg_pool_init(unsigned int num_workers, int max_q_depth);

int main(int argc, char *argv[])
{
#ifdef DEBUG
	mtrace();
#endif /* DEBUG */
        signal_init();

	progname = argv[0];
	clock_gettime(CLOCK_REALTIME, &start_time);
	struct ldms_version ldms_version;
	struct ldmsd_version ldmsd_version;
	ldms_version_get(&ldms_version);
	ldmsd_plgn_int_version_get(&ldmsd_version);
	int ret;
	int op, op_idx;

	log_init();

	auth_opt = av_new(AUTH_OPT_MAX);
	if (!auth_opt) {
		printf("Not enough memory!!!\n");
		exit(1);
	}

	opterr = 0;
	while ((op = getopt_long(argc, argv, short_opts, long_opts, NULL)) != -1) {
		switch (op) {
		case 'V':
			printf("LDMSD Version: %s\n", PACKAGE_VERSION);
			printf("LDMS Protocol Version: %hhu.%hhu.%hhu.%hhu\n",
							ldms_version.major,
							ldms_version.minor,
							ldms_version.patch,
							ldms_version.flags);
			printf("LDMSD Plugin Interface Version: %hhu.%hhu.%hhu.%hhu\n",
							ldmsd_version.major,
							ldmsd_version.minor,
							ldmsd_version.patch,
							ldmsd_version.flags);
			printf("git-SHA: %s\n", OVIS_GIT_LONG);
			exit(0);
		case 'c':
			/* Handle below */
			break;
		case 'k':
		case 's':
			ovis_log(NULL, OVIS_LCRIT,
				 "The options `-k` and `-s` are obsolete. "
				 "Please specify `publish_kernel path=<KERNEL_FILE> in a configuration file.\n");
			cleanup(EINVAL, "Received an obsolete command-line option");
		case 'P':
			ovis_log(NULL, OVIS_LCRIT,
				 "The option `-P` is obsolete. "
				 "Please specify `worker_threads num=<NUMBER OF THREADS> in a configuration file.\n");
			cleanup(EINVAL, "Received an obsolete command-line option");
		case 'C':
			ovis_log(NULL, OVIS_LCRIT,
				 "The option `-C` is obsolete. "
				 "Please specify `default_quota quota=<INTEGER> in a configuration file.\n");
			cleanup(EINVAL, "Received an obsolete command-line option");
		case 'B':
			ovis_log(NULL, OVIS_LCRIT,
				"The option `-B` is obsolete. "
				"Please specify `banner mode=<0|1|2>` in a configuration file.");
			cleanup(EINVAL, "Received an obsolete command-line option");
		case 'F':
			/* We will keep this as a warning in v4.5.1 to allow backwards compatibility from v4.4.
			 * This will ease the transition for users since they can update their systemd service
			 * files to use "-F" while still at v4.4.X, and not have to synchronize their configuration
			 * changes at v4.5.1 upgrade time.
			 */
			ovis_log(NULL, OVIS_LWARN,
				"The option `-F` is deprecated. ldmsd now ALWAYS runs in the foreground.\n");
			break;
		default:
			ret = ldmsd_process_cmd_line_arg(op, optarg);
			if (ret) {
				if (ret == ENOENT)
					usage(argv);
				else if (ret == ENOMEM)
					printf("Out of memory\n");
				cleanup(ret, "");
			}
			break;
		}
	}

	/* Disable message traffic by default. */
	ldms_msg_disable();

	/* Process cmd-line options in config files */
	opterr = 0;
	optind = 0;
	struct ldmsd_str_list cfgfile_list;
	struct ldmsd_str_list yamlfile_list; /* conf generated from yaml */
	struct ldmsd_str_list yamlfilename_list; /* matching names of yaml inputs */
	TAILQ_INIT(&cfgfile_list);
	TAILQ_INIT(&yamlfile_list);
	TAILQ_INIT(&yamlfilename_list);
	struct ldmsd_str_ent *cpath;
	struct ldmsd_str_ent *ypath;
	struct ldmsd_str_ent *conf_str;
	char *resp;
	while ((op = getopt_long(argc, argv, short_opts, long_opts, NULL)) != -1) {
		switch (op) {
		case 'c':
			cpath = ldmsd_str_ent_new(optarg);
			TAILQ_INSERT_TAIL(&cfgfile_list, cpath, entry);
			break;
		case 'y':
			resp = process_yaml_config_file(optarg, myname);
			if (!resp)
				cleanup(22, "");
			conf_str = ldmsd_str_ent_new(resp);
			free(resp);
			ypath = ldmsd_str_ent_new(optarg);
			TAILQ_INSERT_TAIL(&yamlfile_list, conf_str, entry);
			TAILQ_INSERT_TAIL(&yamlfilename_list, ypath, entry);
			break;
		}
	}

	/* Process all priority configuration commands. */
	int lln;
	conf_str = TAILQ_FIRST(&yamlfile_list);
	ypath = TAILQ_FIRST(&yamlfilename_list);
	/* yamlfilename_list and yamlfile_list are parallel by construction */
	while (conf_str) {
		lln = -1;
		ret = process_config_str(conf_str->str, &lln, 1);
		if (ret) {
			char errstr[128];
			snprintf(errstr, sizeof(errstr),
				"Error %d processing configuration file '%s'",
				ret, ypath->str);
			ldmsd_str_list_destroy(&yamlfile_list);
			ldmsd_str_list_destroy(&yamlfilename_list);
			cleanup(ret, errstr);
		}
		conf_str = TAILQ_NEXT(conf_str, entry);
		ypath = TAILQ_NEXT(ypath, entry);
	}
	while ((cpath = TAILQ_FIRST(&cfgfile_list))) {
		lln = -1;
		ret = process_config_file(cpath->str, &lln, 1);
		if (ret) {
			char errstr[128];
			snprintf(errstr, sizeof(errstr),
				 "Error %d processing configuration file '%s'",
				 ret, cpath->str);
			ldmsd_str_list_destroy(&cfgfile_list);
			cleanup(ret, errstr);
		}
		TAILQ_REMOVE(&cfgfile_list, cpath, entry);
		ldmsd_str_ent_free(cpath);
	}

	/* Initialize LDMS */
	umask(0);
	if (!auth_name)
		auth_name = DEFAULT_AUTH_NAME;
	if (-1 == banner)
		banner = DEFAULT_BANNER;
	if (0 == ev_thread_count)
		ev_thread_count = 1;
	if (!max_mem_sz_str) {
		max_mem_sz_str = getenv(LDMSD_MEM_SIZE_ENV);
		if (!max_mem_sz_str)
			max_mem_sz_str = LDMSD_MEM_SIZE_STR;
	}
	if ((max_mem_size = ovis_get_mem_size(max_mem_sz_str)) == 0) {
		ovis_log(NULL, OVIS_LCRITICAL, "Invalid memory size '%s'. "
				"See the -m option.\n", max_mem_sz_str);
	}
	if (ldms_init(max_mem_size)) {
		ovis_log(NULL, OVIS_LCRITICAL, "LDMS could not pre-allocate "
				"the memory of size %s.\n", max_mem_sz_str);
		av_free(auth_opt);
		exit(1);
	}

	if (pidfile) {
		if( !access( pidfile, F_OK ) ) {
			ovis_log(NULL, OVIS_LERROR, "Existing pid file named '%s': %s\n",
				pidfile, "overwritten if writable");
		}
		FILE *pfile = fopen_perm(pidfile,"w", LDMSD_DEFAULT_FILE_PERM);
		if (!pfile) {
			int piderr = errno;
			ovis_log(NULL, OVIS_LERROR, "Could not open the pid file named '%s': %s\n",
				pidfile, STRERROR(piderr));
			free(pidfile);
			pidfile = NULL;
		} else {
			pid_t mypid = getpid();
			fprintf(pfile,"%ld\n",(long)mypid);
			fclose(pfile);
		}
	}
	if (pidfile && banner) {
		char *suffix = ".version";
		bannerfile = malloc(strlen(suffix)+strlen(pidfile)+1);
		if (!bannerfile) {
			ovis_log(NULL, OVIS_LCRITICAL, "Memory allocation failure.\n");
			av_free(auth_opt);
			exit(1);
		}
		sprintf(bannerfile, "%s%s", pidfile, suffix);
		if( !access( bannerfile, F_OK ) ) {
			ovis_log(NULL, OVIS_LERROR, "Existing banner file named '%s': %s\n",
				bannerfile, "overwritten if writable");
		}
		FILE *bfile = fopen_perm(bannerfile,"w", LDMSD_DEFAULT_FILE_PERM);
		if (!bfile) {
			int banerr = errno;
			ovis_log(NULL, OVIS_LERROR, "Could not open the banner file named '%s': %s\n",
				bannerfile, STRERROR(banerr));
			free(bannerfile);
			bannerfile = NULL;
		} else {

#define BANNER_PART1_A "Started LDMS Daemon with authentication "
#define BANNER_PART1_NOA "Started LDMS Daemon without authentication "
#define BANNER_PART2 "version %s. LDMSD Interface Version " \
	"%hhu.%hhu.%hhu.%hhu. LDMS Protocol Version %hhu.%hhu.%hhu.%hhu. " \
	"git-SHA %s\n", PACKAGE_VERSION, \
	ldmsd_version.major, ldmsd_version.minor, \
	ldmsd_version.patch, ldmsd_version.flags, \
	ldms_version.major, ldms_version.minor, ldms_version.patch, \
	ldms_version.flags, OVIS_GIT_LONG

#if OVIS_LDMS_HAVE_AUTH
			fprintf(bfile, BANNER_PART1_A
#else /* OVIS_LDMS_HAVE_AUTH */
			fprintf(bfile, BANNER_PART1_NOA
#endif /* OVIS_LDMS_HAVE_AUTH */
				BANNER_PART2);
			fclose(bfile);
		}
	}

	ev_count = calloc(ev_thread_count, sizeof(int));
	if (!ev_count) {
		ovis_log(NULL, OVIS_LCRITICAL, "Memory allocation failure.\n");
		av_free(auth_opt);
		exit(1);
	}
	ovis_scheduler = calloc(ev_thread_count, sizeof(*ovis_scheduler));
	if (!ovis_scheduler) {
		ovis_log(NULL, OVIS_LCRITICAL, "Memory allocation failure.\n");
		av_free(auth_opt);
		exit(1);
	}
	ev_thread = calloc(ev_thread_count, sizeof(pthread_t));
	if (!ev_thread) {
		ovis_log(NULL, OVIS_LCRITICAL, "Memory allocation failure.\n");
		av_free(auth_opt);
		exit(1);
	}
	char tname[256];
	for (op = 0; op < ev_thread_count; op++) {
		snprintf(tname, sizeof(tname), "ldmsd_wkr_%d", op);
		ovis_scheduler[op] = ovis_scheduler_new();
		if (!ovis_scheduler[op]) {
			ovis_log(NULL, OVIS_LERROR, "Error creating an OVIS scheduler.\n");
			cleanup(6, "OVIS scheduler create failed");
		}
		ovis_scheduler_name_set(ovis_scheduler[op], tname);
		ret = pthread_create(&ev_thread[op], NULL, event_proc, ovis_scheduler[op]);
		if (ret) {
			ovis_log(NULL, OVIS_LERROR, "Error %d creating the event "
					"thread.\n", ret);
			cleanup(7, "event thread create fail");
		}
		pthread_setname_np(ev_thread[op], tname);
	}

	if (strg_pool_init(ldmsd_num_strg_workers, ldmsd_max_strg_q_depth)) {
		ovis_log(NULL, OVIS_LERROR, "Error creating the storage thread pool.\n");
		cleanup(7, "storage thread pool create fail");
	}

	if (!setfile)
		setfile = LDMSD_SETFILE;

	if (do_kernel && publish_kernel(setfile))
		cleanup(3, "start kernel sampler failed");

	if (__create_default_auth())
		cleanup(20, "Error creating the default authentication.");

	is_ldmsd_initialized = 1;

	/*
	 * Start listening on ports. Nothing else runs yet, but take the tree
	 * lock for iteration like everywhere else.
	 */
	ldmsd_listen_t listen;
	ldmsd_cfg_lock(LDMSD_CFGOBJ_LISTEN);
	for (listen = (ldmsd_listen_t)ldmsd_cfgobj_first(LDMSD_CFGOBJ_LISTEN);
		listen; listen = (ldmsd_listen_t)ldmsd_cfgobj_next(&listen->obj)) {
		ret = ldmsd_listen_start(listen);
		if (ret) {
			ldmsd_cfgobj_put(&listen->obj, "iter");
			ldmsd_cfg_unlock(LDMSD_CFGOBJ_LISTEN);
			cleanup(7, "error listening on transport");
		}
	}
	ldmsd_cfg_unlock(LDMSD_CFGOBJ_LISTEN);

	/* Process configuration files */
	int has_config_file = 0;
	opterr = 0;
	optind = 0;
	while ((op = getopt_long(argc, argv, short_opts, long_opts, &op_idx)) != -1) {
		char *dup_arg;
		int lln = -1;
		switch (op) {
		case 'c':
			has_config_file = 1;
			dup_arg = strdup(optarg);
			ret = process_config_file(dup_arg, &lln, 1);
			free(dup_arg);
			if (ret) {
				char errstr[128];
				snprintf(errstr, sizeof(errstr),
					 "Error %d processing configuration file '%s'",
					 ret, optarg);
				cleanup(ret, errstr);
			}
			ovis_log(NULL, OVIS_LINFO, "Processing the config file '%s' is done.\n", optarg);
			break;
		case 'y':
			has_config_file = 1;
			while ((conf_str = TAILQ_FIRST(&yamlfile_list))) {
				/* yamlfilename_list and yamlfile_list are parallel by construction */
				struct ldmsd_str_ent *file_str =
					TAILQ_FIRST(&yamlfilename_list);
				char *yf = file_str->str;
				lln = -1;
				ret = process_config_str(conf_str->str, &lln, 1);
				if (ret) {
					char errstr[128];
					snprintf(errstr, sizeof(errstr),
					"Error %d processing configuration file '%s'",
					ret, yf);
					cleanup(ret, errstr);
				}
				TAILQ_REMOVE(&yamlfile_list, conf_str, entry);
				TAILQ_REMOVE(&yamlfilename_list, file_str, entry);
				ldmsd_str_ent_free(conf_str);
				ldmsd_str_ent_free(file_str);
			}
			break;
		}
	}

	if (ldmsd_use_failover) {
		/* failover will be the one starting cfgobjs */
		ret = ldmsd_failover_start();
		if (ret) {
			ovis_log(NULL, OVIS_LERROR,
				  "failover_start failed, rc: %d\n", ret);
			cleanup(100, "failover start failed");
		}
	} else {
		/* we can start cfgobjs right away */
		ret = ldmsd_ourcfg_start_proc();
		if (ret) {
			ovis_log(NULL, OVIS_LERROR,
				  "config start failed, rc: %d\n", ret);
			cleanup(100, "config start failed");
		}
		ovis_log(NULL, OVIS_LINFO, "Enabling in-band config\n");
		ldmsd_inband_cfg_mask_add(0777);
	}

	/* Check for at least a listening port */
	struct ldmsd_listen *_listen;
	ldmsd_cfg_lock(LDMSD_CFGOBJ_LISTEN);
	_listen = (ldmsd_listen_t) ldmsd_cfgobj_first(LDMSD_CFGOBJ_LISTEN);
	if (_listen)
		ldmsd_cfgobj_put(&_listen->obj, "iter");
	ldmsd_cfg_unlock(LDMSD_CFGOBJ_LISTEN);
	if (!_listen && !has_config_file) {
		ovis_log(NULL, OVIS_LCRITICAL,
			"A config file (-c) or listening port (-x) is required."
			" Specify at least one of these. ... exiting\n");
		cleanup(101, "no config files nor listening ports");
	}

	/* Keep the process alive */
	do {
		usleep(LDMSD_KEEP_ALIVE_30MIN);
	} while (1);

	cleanup(0,NULL);
	return 0;
}
