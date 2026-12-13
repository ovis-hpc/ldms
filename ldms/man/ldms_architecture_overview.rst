.. _ldms_architecture_overview:

==========================
LDMS Architecture Overview
==========================

------------------------------------------------------
Components, data model and data flow of LDMS and ldmsd
------------------------------------------------------

:Date: 2026-12-07
:Manual section: 7
:Manual group: LDMS

PURPOSE AND SCOPE
=================

LDMS (the Lightweight Distributed Metric Service, part of the OVIS project)
collects system data at high frequency from many nodes, moves it over RDMA or
sockets to aggregators, and hands it to storage. Periodic measurements, mostly
numeric, are carried in metric sets. Event data, such as strings and JSON, is
carried by the LDMS Message publish/subscribe service. One daemon, ``ldmsd``,
plays every role; plugins supply what is sampled and where it is stored.

This overview describes the published upstream code. It covers the core library,
the daemon, the data model, how the parts interact, configuration, timing,
deployment and extension points. It does not describe individual sampler or
storage plugins beyond examples, and it does not cover site-specific plugins
that are not in the upstream tree. Paths are relative to the repository root.
Each topic points to the man page that holds the details; see `SEE ALSO`_.

DESIGN GOALS AND PRINCIPLES
===========================

LDMS is built to sample every node of a large machine at intervals of a second
or less without perturbing the applications running there.

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Principle
     - How the design meets it
   * - Low overhead on sampled nodes
     - A sampler writes values in place into a metric set that is allocated once. The sampled node does not format, send or store metric data on its own.
   * - Separate metadata from data
     - Names, types and units are read once at lookup and again only when metadata changes. Each update reads only the data chunk.
   * - Pull by default
     - Aggregators read sets on their own schedule. With an RDMA transport, the read is one-sided, so the sampled node's CPU does no work for it. Push is optional.
   * - Separate path for event data
     - Metric sets carry periodic, schema-described values. Variable-length events (string, JSON or Avro-serialized) travel as LDMS Message, which pushes each message to the subscribers of its tag instead of storing it in a set.
   * - One daemon, many roles
     - The same ``ldmsd`` binary is a sampler daemon or an aggregator, depending only on its configuration.
   * - Plugins at three points
     - Sampler plugins (what is collected), decomposition plugins (how a set becomes rows) and storage plugins (where rows go) are shared libraries loaded at run time.
   * - Transport independence
     - The zap layer hides sockets, RDMA verbs, libfabric and Cray uGNI behind one API.
   * - Hierarchical fan-in
     - An aggregator's mirror sets can be read by another aggregator, so a few storage nodes can serve many sampler nodes.
   * - Self-describing, consistent snapshots
     - Every set carries its schema, generation numbers and a transaction header, so a reader can tell a complete sample from one that was being written.

ARCHITECTURE AT A GLANCE
========================

LDMS is a tree of ``ldmsd`` daemons: sampler daemons at the leaves hold metric
sets in memory, and aggregators read those sets and hand them to storage.

.. figure:: ../../images/ldms_architecture/architecture.png
   :alt: LDMS architecture: sampler daemons, aggregator tiers, storage, messages and the control plane
   :align: center

   LDMS architecture: sampler daemons, aggregator tiers, storage, messages and the control plane

An aggregator's updater reads each set's data chunk on a schedule into a local
mirror. When a read returns a complete, new sample, the storage policies that
match the set pass a snapshot of it to storage worker threads, which call the
storage plugin. A higher-tier aggregator treats the mirror sets as ordinary
sets, so the same pattern scales by adding tiers.

Messages use the same producer connections but travel by push: an aggregator
subscribes to message tags on its producers, and each daemon forwards matching
messages as they arrive.

KEY COMPONENTS
==============

LDMS has three layers: the core libraries (``libldms`` and zap), the ``ldmsd``
daemon (scheduling, configuration, plugin hosting), and plugins.

.. list-table::
   :header-rows: 1
   :widths: 16 8 38 38

   * - Component
     - Layer
     - Source
     - Responsibility
   * - ``libldms``
     - Core
     - ``ldms/src/core``
     - Metric set creation, dir, lookup, update, push, transactions, set registry, rail transport handles
   * - zap
     - Core
     - ``lib/src/zap``
     - Pluggable transports ``sock``, ``rdma``, ``fabric``, ``ugni``: connect, send, RDMA read and write, memory registration
   * - Authentication
     - Core
     - ``ldms/src/auth``, ``ldms/src/core/ldms_auth.c``
     - Per-connection auth plugins ``none``, ``ovis`` (shared secret), ``munge``, ``naive`` (testing); per-set UID/GID/permission checks
   * - LDMS Message
     - Core
     - ``ldms/src/core/ldms_msg.c``, ``ldms_msg_chan.c``
     - Publish/subscribe of string, JSON or Avro-serialized messages by tag, with per-message permissions
   * - ``ldmsd``
     - Daemon
     - ``ldms/src/ldmsd/ldmsd.c``
     - Hosts all objects below; worker threads; configuration processing
   * - Sampler plugin
     - Plugin
     - ``ldms/src/sampler/*``
     - Creates sets and fills them each interval (``meminfo``, ``vmstat``, ``procstat2``, ``lustre``, ...)
   * - Sampler policy (``smplrp``)
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_smplrp.c``
     - Loads, terminates or re-schedules sampler instances on Slurm job start and end
   * - Producer (``prdcr``)
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_prdcr.c``
     - An aggregator's connection to one remote daemon: connect, reconnect, dir, message subscriptions
   * - Updater (``updtr``)
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_updtr.c``
     - Looks up matching sets and schedules their updates (or registers for pushes)
   * - Storage policy (``strgp``)
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_strgp.c``
     - Binds a schema (exact or regex) and a producer list to a store instance, with optional decomposition
   * - Storage plugin
     - Plugin
     - ``ldms/src/store/*``
     - Writes to a backend: ``store_csv``, ``store_sos``, ``store_kafka``, ``store_avro_kafka``, ``store_flatfile``, ...
   * - Decomposition
     - Daemon + plugin
     - ``ldms/src/ldmsd/ldmsd_decomp.c``, ``ldms/src/decomp/{static,as_is,flex}``
     - Converts a set, including lists and records, into typed rows for row-oriented stores
   * - Streams (legacy)
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_stream.c``
     - The older ``ldmsd_stream`` publish/subscribe API; LDMS Message is its replacement
   * - Advertiser / producer listener
     - Daemon
     - ``ldms/src/ldmsd/ldmsd_prdcr.c``, ``ldmsd_request.c``
     - Sampler daemons announce themselves; aggregators create producers for them on demand
   * - Tools
     - Clients
     - ``ldms/python/ldmsd/ldmsd_controller``, ``ldms/src/ldmsd/ldms_ls.c``, ``ldms/python/ldms.pyx``
     - Configure a running daemon; list and dump sets; Python bindings

ldmsd
-----

``ldmsd`` is the only server process. It reads configuration commands from files
at start (``-c`` for the text format, ``-y`` for YAML) or from clients over a
transport (``ldmsd_controller`` or Maestro; see `CONTROL PLANE`_), loads
plugins, and runs timers on a pool of worker threads. The same commands exist in
every role; a daemon is a "sampler daemon" only because it loads samplers and
defines no producers. A daemon stores only sets that it reads from its
producers, never its own sets, so every deployment that stores data has at least
one aggregator.

``ldmsd`` carries out its tasks on four kinds of threads.

.. list-table::
   :header-rows: 1
   :widths: 25 35 40

   * - Thread
     - Created by
     - Runs
   * - Worker threads (``-P``, ``worker_threads``)
     - ``ldmsd``
     - Sampler and updater timers; ``sample()``; commands from configuration files
   * - Exclusive sampler thread
     - ``ldmsd``, for an instance started with ``exclusive_thread=1``
     - That instance's ``sample()`` only
   * - IO threads
     - zap
     - Network events: dir replies, lookup and update completions, messages and commands from remote clients. Decomposition also runs here.
   * - Storage worker threads (``storage_threads``)
     - ``ldmsd``
     - Storage plugin ``store()``, ``flush()`` and ``commit()``

libldms and zap
---------------

``libldms`` owns the set registry. Set memory comes from a pool whose size is
set with ``ldmsd -m``, and it is registered with the transport, so an RDMA peer
can read a set without involving the owner's CPU. With the socket transport,
reads are carried out with messages handled by the owner's IO thread.

zap provides one endpoint API for every transport. The transport is chosen per
listener (``listen xprt=rdma port=411``, or ``-x rdma:411``) and per producer. A
transport handle (``ldms_t``) is a rail bundle of one or more parallel
connections to the same peer (``rail=`` on ``prdcr_add``).

Plugins
-------

A plugin is a shared library ``lib<plugin>.so`` found on
``LDMSD_PLUGIN_LIBPATH``. It is loaded under an instance name
(``load name=mem0 plugin=meminfo``), configured with key=value pairs
(``config name=mem0 ...``), and, for a sampler, scheduled with ``start``.
Several instances of one plugin can run in one daemon when the plugin declares
``LDMSD_PLUGIN_MULTI_INSTANCE``.

Producers, updaters and storage policies
----------------------------------------

These three objects make an aggregator. A producer holds the connection to one
remote daemon and the list of sets that daemon offers. An updater selects
producers by regex and, optionally, sets by instance or schema name, then looks
up those sets and schedules their updates. A storage policy selects sets by
schema name or regex, and producers by regex, and passes each new snapshot to a
store instance.

THE METRIC SET DATA MODEL
=========================

A metric set is a self-describing block of memory: a metadata chunk that rarely
changes and a data chunk that changes with every sample.

.. list-table::
   :header-rows: 1
   :widths: 9 45 45

   * - Part
     - Contents
     - When a reader gets it
   * - Schema
     - Schema name; ordered metric descriptors (name, type, unit, meta or data flag, array length); a digest of the schema
     - Inside the metadata
   * - Metadata chunk
     - Descriptors; values of meta metrics (for example ``component_id``); instance name; producer name; UID, GID and permission; meta generation number (MGN); set array cardinality
     - At lookup, and again at the next update after the MGN changes
   * - Data chunk
     - Values of data metrics; data generation number (DGN); transaction header (``trans.ts``, ``trans.dur``, begin/end flag); a copy of the MGN
     - Every update
   * - Heap
     - Area at the end of the data chunk for list entries and record instances
     - With the data chunk
   * - Set info
     - Key/value strings attached to the set, such as the update hint ``updt_hint_us``
     - In the dir reply, and in a dir update when they change
   * - Set array
     - With a cardinality N > 1, the set keeps a ring of N data chunks
     - A reader that falls behind can collect several snapshots in one update

**Metric types.** Scalars (``char``, ``u8`` to ``u64``, ``s8`` to ``s64``,
``f32``, ``d64``), fixed-length arrays of each, timestamps, record types (a
struct of named fields), record arrays, and lists in the heap. Lists and records
let one set carry a variable number of rows, such as one per network port or per
process.

**Generation numbers.** The DGN increments on every write of a data metric and
at the end of each transaction. A reader that sees the same DGN as at its
previous update knows that no new sample arrived. The MGN increments when a meta
metric value changes; the next update then re-reads the metadata. The list of
metrics is fixed when the set is created: a sampler that needs a different list
creates a new set.

**Transactions.** A sampler brackets its writes with
``ldms_transaction_begin()`` and ``ldms_transaction_end()``. Begin marks the set
as being written. End records the end time in ``trans.ts`` and the time the
transaction was open in ``trans.dur``, marks the set consistent, and increments
the DGN. A reader checks the mark with ``ldms_set_is_consistent()``; ``ldmsd``
does not store a snapshot that is not consistent.

**Identity metrics.** Samplers built on ``sampler_base`` add ``component_id`` (a
meta metric), ``job_id`` and ``app_id``, so stored rows can be joined with
scheduler data.

**Ownership.** Each set records a UID, GID and permission. A peer sees, in the
dir reply, only the sets it is allowed to read.

COMPONENT INTERACTIONS
======================

Every stored row is the end of the same chain: a sampler fills a set, an
aggregator's updater reads the data chunk, and a storage policy passes the
snapshot to a store.

.. figure:: ../../images/ldms_architecture/set_lifecycle.png
   :alt: Set lifecycle: setup once per connection, then sample, update and store each interval
   :align: center

   Set lifecycle: setup once per connection, then sample, update and store each interval

Setup (once per connection)
---------------------------

1. **Listen and publish.** The sampler daemon listens
   (``listen xprt=sock port=411``). Its sampler plugins create and publish their
   sets, usually in ``config()``, and register them with ``ldmsd``, which
   records the sampling schedule in each set's update hint once the instance is
   started.
2. **Connect.** The aggregator's producer connects, retrying every ``reconnect``
   period until it succeeds. The auth plugins on both sides authenticate the
   connection.
3. **Dir.** The producer sends a dir request that asks for dir updates. The dir
   reply lists every set the peer may read, with its schema name and set info.
   Later, dir updates report sets added (``DIR_ADD``), deleted (``DIR_DEL``) or
   with changed set info (``DIR_UPD``).
4. **Lookup.** For each set an updater selects, the aggregator issues a lookup.
   ``libldms`` creates a local mirror set and reads the metadata and data into
   it.
5. **Bind.** When the lookup completes, the updater attaches the mirror to a
   schedule (its own interval and offset, or the set's update hint when
   ``auto_interval=true``). Storage policies whose producer and schema match
   attach to the mirror; a policy without decomposition opens its store
   container at this point if it has none yet.

Each interval (steady state)
----------------------------

1. **Sample.** The sampler instance's timer fires on a worker thread (or its
   exclusive thread). The plugin's ``sample()`` reads its source and writes
   values between ``ldms_transaction_begin()`` and ``ldms_transaction_end()``.
2. **Update.** The updater's timer fires on the aggregator.
   ``ldms_xprt_update()`` reads the data chunk into the mirror and also reads
   the metadata when the MGN has changed.
3. **Check.** The update completes on an IO thread. A snapshot that is not
   consistent, or whose DGN equals the previous one, is skipped.
4. **Store.** For each attached storage policy, ``ldmsd`` takes a snapshot of
   the mirror, runs the decomposition if one is configured, and posts a storage
   event. A storage worker thread then calls the storage plugin (see `Storage
   path`_).
5. **Forward.** A higher-tier aggregator, if there is one, sees the mirror as an
   ordinary set and repeats steps 2 to 4 against this aggregator. At this point,
   peers registered for pushes on the mirror receive it.

Storage path
------------

Storage is decoupled from the network threads. The IO thread that completed the
update takes the snapshot, runs any decomposition, posts the event and then
returns. Events are handed to the storage workers in turn. Without
decomposition, the worker calls ``store()`` with the snapshot and the policy's
metric list, then ``flush()`` when the policy's ``flush`` interval has passed.
With decomposition, it calls ``commit()`` with the rows. By default, the worker
queues have no limit; with ``storage_queue depth=N``, an IO thread waits when
every worker already holds N events. Details are in
:ref:`ldmsd_event_based_storage(7) <ldmsd_event_based_storage>`.

Push mode
---------

With ``updtr_add ... push=onchange`` or ``push=true``, the updater registers for
pushes instead of scheduling reads. With ``onchange``, the sampler daemon pushes
the data chunk at each ``ldms_transaction_end()``; with ``true``, it pushes only
when ``ldms_xprt_push()`` is called. Steps 3 and 4 are the same. ``push`` cannot
be combined with ``auto_interval=true``.

Set deletion and reconnect
--------------------------

When a sampler deletes a set, a ``DIR_DEL`` dir update arrives, and the producer
removes the mirror and its storage policy attachments. If the connection drops,
the producer moves to ``DISCONNECTED``, removes all of that producer's mirrors,
and retries the connection every ``reconnect`` period, repeating setup.

Messages
--------

LDMS Message bypasses metric sets. A publisher calls ``ldms_msg_publish()`` with
a tag, a type (``LDMS_MSG_STRING``, ``LDMS_MSG_JSON`` or ``LDMS_MSG_AVRO_SER``),
a permission and the data. A daemon delivers each message to its local clients
that subscribed to a matching tag (``ldms_msg_subscribe()``) and forwards it to
remote peers that subscribed. An aggregator subscribes on its producers with
``prdcr_subscribe regex=<producers> message_tag=<tag or regex>``. Subscriptions
and messages travel in opposite directions: ``prdcr_subscribe`` sends a
subscription request to each matching producer, and messages then flow back
toward the aggregator one daemon at a time. :ref:`ldms_msg(7) <ldms_msg>`
describes the message paths, the credential and permission checks, and the
client API with examples. :ref:`ldms_msg_chan(7) <ldms_msg_chan>` describes
message channels, which publish and subscribe over connections that they
re-establish after a peer disconnects. The older ``ldmsd_stream`` API still
exists;
:ref:`ldmsd_stream_ldms_msg_conversion_guide(7) <ldmsd_stream_ldms_msg_conversion_guide>`
maps it to LDMS Message.

CONTROL PLANE
=============

``ldmsd`` is configured entirely by commands, from files at start or over a
transport from ``ldmsd_controller`` or Maestro.

.. list-table::
   :header-rows: 1
   :widths: 15 36 49

   * - Command family
     - Creates or changes
     - Typical commands
   * - Daemon initialization
     - Thread counts, set memory, default auth, daemon name
     - ``worker_threads``, ``set_memory``, ``default_auth``, ``storage_threads``, ``storage_queue``, ``option``
   * - Transport and auth
     - Listeners, auth domains, set permissions
     - ``listen``, ``auth_add``, ``metric_sets_default_authz``, ``set_sec_mod``
   * - Samplers
     - Plugin instances and their schedule
     - ``load``, ``config``, ``start``, ``stop``, ``term``; ``smplrp_add`` for job-driven policies
   * - Producers
     - Outbound connections, message subscriptions
     - ``prdcr_add``, ``prdcr_start``, ``prdcr_start_regex``, ``prdcr_stop``, ``prdcr_subscribe``
   * - Updaters
     - Lookup and update schedules
     - ``updtr_add``, ``updtr_prdcr_add``, ``updtr_match_add``, ``updtr_start``, ``updtr_stop``
   * - Storage
     - Store instances and policies
     - ``load`` (store), ``config``, ``strgp_add``, ``strgp_prdcr_add``, ``strgp_metric_add``, ``strgp_start``
   * - Discovery
     - Self-announcing sampler daemons
     - ``advertiser_add``, ``advertiser_start`` (sampler side); ``prdcr_listen_add``, ``prdcr_listen_start`` (aggregator side)
   * - Messages
     - Message service
     - ``msg_enable``, ``msg_disable``
   * - Introspection
     - —
     - ``prdcr_status``, ``prdcr_set_status``, ``updtr_status``, ``strgp_status``, ``plugn_status``, ``daemon_status``, ``thread_stats``, ``xprt_stats``, ``update_time_stats``, ``store_time_stats``, ``msg_stats``, ``dump_cfg``

Initialization commands, ``env``, ``listen``, ``auth_add``, ``stream_enable``
and ``msg_enable`` are processed before all other commands, wherever they appear
in the configuration files.

A sampler daemon that samples memory statistics every second:

::

   listen xprt=sock port=411
   load name=meminfo plugin=meminfo
   config name=meminfo producer=node1 instance=node1/meminfo component_id=1
   start name=meminfo interval=1s offset=0

An aggregator that reads it and stores CSV:

::

   listen xprt=sock port=10001
   prdcr_add name=node1 host=node1 port=411 xprt=sock type=active reconnect=20s
   prdcr_start name=node1
   updtr_add name=all interval=1s offset=100ms
   updtr_prdcr_add name=all regex=.*
   updtr_start name=all
   load name=csv plugin=store_csv
   config name=csv path=/var/lib/ldms/csv
   strgp_add name=meminfo plugin=csv container=meminfo schema=meminfo
   strgp_prdcr_add name=meminfo regex=.*
   strgp_start name=meminfo

In ``strgp_add``, ``plugin=`` names the store instance created by ``load``, not
the plugin library.

**Object lifecycle.** Producers, updaters and storage policies are created
stopped and started explicitly. Their producer, match and metric lists can be
changed only while they are stopped. Stopping an updater stops its updates;
stopping a producer closes its connection and removes its mirrors.

**Saving a running configuration.** ``dump_cfg path=<dir>`` writes the daemon's
live listeners, plugin instances, producers, updaters and storage policies as
commands to a file named after the host and port.

**Command-line client.** ``ldmsd_controller`` configures one daemon. It runs
interactively, or non-interactively with ``--cmd <command>``,
``--source <file>`` (replay a command file) or ``--script <program>`` (send the
program's output as commands).

**Maestro.** Maestro (``ovis-hpc/maestro``) is a separate Python service that
configures a whole LDMS cluster rather than one daemon. ``maestro_ctrl`` loads a
YAML description of the cluster into an etcd key-value store, and the
``maestro`` daemon sends the resulting commands to the running ``ldmsd``
processes. Aggregators are organized in groups and levels; Maestro distributes
the sampler daemons, or their metric sets, across the aggregators of each group.
It monitors the aggregators and, when one fails, rebalances that aggregator's
share across the remaining aggregators of its group. Several Maestro instances
can share this work by using the RAFT protocol. Maestro is the recommended way
to keep aggregation running through the loss of an aggregator.

TIMING AND SYNCHRONIZATION
==========================

Samples line up across nodes, and updates read complete samples, only when both
sides use wall-clock-aligned schedules and the updater runs after the sampler
finishes.

**Sampler schedule.** ``start name=X interval=1s offset=0``. Times accept a unit
(``us``, ``ms``, ``s``, ``m``, ...); a bare number is microseconds. Samples fire
at wall-clock times where ``t mod interval = offset``, so nodes with
synchronized clocks sample at the same instant. The offset defaults to 0, and
its magnitude must not exceed half the interval.

**Update hint.** When a sampler instance starts, ``ldmsd`` writes its interval
and offset, in microseconds, into the set info of each registered set as
``updt_hint_us=<interval>:<offset>``. An aggregator can follow it.

**Updater schedule.**
``updtr_add name=U interval=... offset=... auto_interval=true|false``. Updates
are aligned to wall-clock boundaries in the same way; the offset defaults to 0,
and its magnitude must not exceed half the interval. For example, with samplers
at ``interval=1s offset=0``, an updater at ``interval=1s offset=100ms`` reads
each set 100 ms after the sample, which leaves time for ``sample()`` to finish.

.. list-table::
   :header-rows: 1
   :widths: 17 54 29

   * - ``auto_interval``
     - Sets with a hint
     - Sets without a hint
   * - ``false`` (default)
     - Updater's own interval and offset
     - Updater's own interval and offset
   * - ``true``
     - Hint's interval; hint's offset + ``LDMSD_UPDTR_OFFSET_INCR``
     - Updater's own interval and offset

``LDMSD_UPDTR_OFFSET_INCR`` is an environment variable (default 100000 µs) that
delays the read so it lands after the sample. A hint whose offset is not smaller
than its interval is ignored. The schedule wraps within one interval, so, when
the interval is not larger than the increment, the read falls on a sampling
instant; lower the increment for such intervals.

**Consistency.** A read that overlaps a sampler's transaction returns a snapshot
that is not consistent; a read that arrives before the next sample returns the
same DGN. Both are skipped, not stored. Repeated skips mean the updater offset
is too close to the sampler's offset plus the time ``sample()`` takes.

**What the timestamp means.** ``trans.ts`` is when the transaction ended;
``trans.dur`` is how long it was open.

DEPLOYMENT TOPOLOGIES
=====================

The topology is a tree of ``ldmsd`` processes: samplers at the leaves,
aggregators above them, and stores in whichever aggregators load them.

.. list-table::
   :header-rows: 1
   :widths: 11 44 44

   * - Topology
     - Shape
     - When to use
   * - One tier
     - N sampler daemons, one aggregator with stores
     - Small and medium clusters
   * - Two tier
     - Sampler daemons → first-level aggregators without stores (for example, one per rack) → second-level aggregators with stores
     - Large clusters: the first level absorbs connection count, the second owns storage
   * - Several backends
     - One aggregator with several storage policies, to different stores
     - Several consumers of the same data
   * - Managed by Maestro
     - Maestro distributes sampler daemons or metric sets across groups of aggregators and rebalances them when an aggregator fails
     - Large clusters; aggregation must continue through the loss of an aggregator
   * - Discovery
     - Sampler daemons run ``advertiser_add``; aggregators run ``prdcr_listen_add`` with a hostname regex or IP range
     - Node sets that change, or many nodes that are tedious to list

Example: cluster monitoring
---------------------------

.. list-table::
   :header-rows: 1
   :widths: 21 15 64

   * - Role
     - Host
     - Runs
   * - Sampler daemon
     - Each compute node
     - ``meminfo``, ``vmstat``, ``procstat2``, ``procnetdev2``; the Slurm job notifier publishing job messages
   * - First-level aggregator
     - One per rack
     - One producer per compute node; updater with ``auto_interval=true``; ``prdcr_subscribe`` for job messages
   * - Second-level aggregator
     - Monitoring node
     - One producer per first-level aggregator; storage policies to ``store_sos`` and ``store_avro_kafka``

PERFORMANCE, SCALING AND FAILURE BEHAVIOR
=========================================

On a sampled node, the cost is the sampler's own read and write plus, with the
socket transport, the handling of read requests from aggregators. With RDMA,
reads do not use the sampled node's CPU. Everything else is paid by aggregators.

.. list-table::
   :header-rows: 1
   :widths: 14 30 56

   * - Concern
     - Where the cost lands
     - Controls
   * - Sampling cost
     - Sampler node CPU, per interval
     - Interval; ``exclusive_thread=1`` to keep a slow sampler off the shared worker threads
   * - Update traffic
     - Network; aggregator CPU
     - Data chunk size × number of sets × rate
   * - Connection count
     - Aggregator memory and file descriptors
     - Two-tier fan-in
   * - Storage throughput
     - Storage node CPU and I/O
     - Store choice; ``storage_threads``; ``storage_queue``; decomposition only where rows are needed
   * - Worker threads
     - Every daemon
     - ``-P`` / ``worker_threads``; ``thread_stats`` reports their load
   * - Set memory
     - Every daemon
     - ``-m`` / ``set_memory``; a lookup fails with ``ENOMEM`` when the pool is exhausted
   * - Message traffic
     - Network
     - ``quota`` and ``rx_rate`` on ``listen`` and ``prdcr_add``

For monitoring, ``update_time_stats``, ``store_time_stats``, ``thread_stats``
and ``xprt_stats`` report update and store latency, thread utilization and
transport operations.

**Failure behavior.**

- *Sampler daemon stops.* The producer moves to ``DISCONNECTED``, removes its
  mirrors and retries every ``reconnect`` period. Nothing from that node is
  stored until the daemon returns and setup repeats; data from the outage is not
  collected.
- *Aggregator stops.* Sampler daemons are unaffected, and their sets keep
  changing in memory. Samples taken during the outage are not stored unless
  another aggregator takes over the producers, which Maestro does by
  rebalancing. A set array (``set_array_card=N`` in ``sampler_base``) keeps the
  last N samples on the sampler node, but this overview does not assume they are
  recovered after a reconnect.
- *Slow store.* Updates are not delayed directly, because storage plugin calls
  run on storage workers. With unlimited queues, memory grows on the aggregator;
  with ``storage_queue``, IO threads wait for a free slot, which then delays
  updates.
- *Skipped sample.* Inconsistent or unchanged snapshots are skipped and logged
  at the info level. A later updater offset fixes repeated skips.
- *Schema change.* A sampler that needs a different metric list creates a new
  set. A storage policy without decomposition ignores sets whose schema digest
  differs from the one it opened with.

EXTENSION POINTS
================

A plugin is a shared library that exports one symbol,
``ldmsd_plugin_interface``: a ``struct ldmsd_sampler`` or ``struct ldmsd_store``
whose ``.base`` (``struct ldmsd_plugin``) carries the type, flags and common
entry points, or, for a generic plugin (``LDMSD_PLUGIN_GENERIC``), a bare
``struct ldmsd_plugin``. A generic plugin is neither scheduled to sample nor
used by storage policies; it suits plugins that do all their work from
``config()``, a message subscription or their own threads. The definitions
are in ``ldms/src/ldmsd/ldmsd.h``; the helper API is in ``ldmsd_plug_api.h``.

.. list-table::
   :header-rows: 1
   :widths: 34 6 6 6 48

   * - Entry point
     - Sampler
     - Storage
     - Generic
     - Called when
   * - ``constructor(handle)``
     - yes
     - yes
     - yes
     - ``load``; allocate per-instance context with ``ldmsd_plug_ctxt_set()``
   * - ``config(handle, kwl, avl)``
     - yes
     - yes
     - yes
     - ``config``; samplers usually create their schema and sets here
   * - ``usage(handle)``
     - yes
     - yes
     - yes
     - ``usage`` command; returns a constant string
   * - ``sample(handle)``
     - yes
     - —
     - —
     - Each sampling interval
   * - ``open(handle, container, schema, metric_list)``
     - —
     - yes
     - —
     - Without decomposition: the first time a matching set is attached while the policy runs; returns a store handle
   * - ``store(handle, sh, set, metric_ids, count)``
     - —
     - yes
     - —
     - Without decomposition: each new snapshot, on a storage worker
   * - ``flush(handle, sh)``
     - —
     - yes
     - —
     - After ``store()``, when the policy's ``flush`` interval has passed
   * - ``commit(handle, strgp, set, row_list, row_count)``
     - —
     - yes
     - —
     - With decomposition: each new snapshot, on a storage worker
   * - ``close(handle, sh)``
     - —
     - yes
     - —
     - Storage policy stop, or daemon exit
   * - ``stats_get(handle, strgp)``
     - —
     - optional
     - —
     - Plugin-specific statistics for a storage policy
   * - ``destructor(handle)``
     - yes
     - yes
     - yes
     - When the last reference to the instance is released (``term``, daemon exit)

Set ``LDMSD_PLUGIN_MULTI_INSTANCE`` in ``.base.flags`` so several instances can
load. Use ``ldmsd_plug_log_get(handle)`` for logging.

The ``start`` and ``stop`` commands do nothing for a generic plugin instance
except log a deprecation warning, so older configurations that still start a
plugin that has since become generic keep working. Likewise, ``strgp_add``
with a generic plugin creates no storage policy and only logs a deprecation
warning, and the other ``strgp_*`` commands for that policy name do the same.

**Sampler pattern.** In ``config``: build a schema (``ldms_schema_new``,
``ldms_schema_metric_add``, ``ldms_schema_meta_add``, and the record and list
helpers), create the set (``ldms_set_new``), set the producer name, publish it
(``ldms_set_publish``), and register it (``ldmsd_set_register``) so it receives
the update hint. ``sampler_base`` (``base_config``, ``base_schema_new``,
``base_set_new``, ``base_sample_begin``, ``base_sample_end``) does all of this
and adds the identity metrics. In ``sample``: read the source, then write
metrics inside a transaction. Keep ``sample`` short, or run the instance with
``exclusive_thread=1``.

**Storage plugin pattern.** New storage plugins implement ``commit()`` and are
used with a decomposition, which separates the plugin from the set layout.
``commit()`` must not free the row list; ``ldmsd`` releases it. Calls for
different storage policies can run at the same time as each other and as
``config()``, so shared plugin state needs a lock.

**Decomposition.** ``strgp_add ... decomposition=<file.json>`` selects a
decomposition plugin by the JSON's ``type``: ``static`` (rows defined
explicitly), ``as_is`` (every metric as is) or ``flex`` (applies other
decompositions chosen by schema digest or match rules).

**Messages in plugins.** A plugin can subscribe to message tags with
``ldms_msg_subscribe()`` and receives the messages in a callback on an IO
thread.

GLOSSARY
========

.. list-table::
   :header-rows: 1
   :widths: 33 67

   * - Term
     - Meaning
   * - Aggregator
     - An ``ldmsd`` with producers and updaters; mirrors remote sets
   * - Advertiser
     - A sampler daemon's announcement to an aggregator, which then creates a producer for it
   * - Decomposition (decomp)
     - A mapping from a set to typed rows for a store (``static``, ``as_is``, ``flex``)
   * - DGN / MGN
     - Data / meta generation number of a set
   * - Dir request, dir reply, dir update
     - The request for a daemon's set list, the list itself, and later notices of sets added, deleted or changed
   * - Instance name
     - A set's unique name, conventionally ``<producer>/<plugin>``
   * - Lookup
     - Fetching a remote set's metadata and creating its local mirror
   * - Maestro
     - A separate service (``ovis-hpc/maestro``) that configures a cluster of ``ldmsd`` processes and rebalances aggregators when one fails
   * - Message (LDMS Message)
     - A tagged string, JSON or Avro-serialized payload delivered by publish/subscribe
   * - Mirror set
     - An aggregator's local copy of a remote set
   * - Producer (prdcr)
     - An aggregator's connection to one remote ``ldmsd``; also the name a sampler daemon stamps on its sets
   * - Rail
     - A transport handle made of one or more parallel connections to one peer
   * - Schema
     - A named list of metric descriptors; sets of one schema share a store container
   * - Set array
     - A set that keeps the last N data chunks
   * - Storage policy (strgp)
     - Binding of a schema, producers and optional decomposition to a store instance
   * - Storage worker
     - A thread that calls storage plugins for queued storage events
   * - Transaction
     - The begin/end bracket around a sample's writes, marking it consistent
   * - Update
     - Reading a set's current data chunk into its mirror
   * - Update hint
     - The ``updt_hint_us`` set info entry holding the sampler's interval and offset
   * - Updater (updtr)
     - Schedule that drives lookups and updates for matching producers and sets
   * - zap
     - LDMS's transport abstraction (``sock``, ``rdma``, ``fabric``, ``ugni``)

SEE ALSO
========

Daemon options and configuration
   - :ref:`ldmsd(8) <ldmsd>`
   - :ref:`ldmsd_config_files(7) <ldmsd_config_files>`
   - :ref:`ldmsd_yaml_parser(8) <ldmsd_yaml_parser>`
   - :ref:`ldmsd_controller(8) <ldmsd_controller>`
   - :ref:`ldmsd_communicator(8) <ldmsd_communicator>`

Threading
   - :ref:`ldms_xprt_threading_model <ldms_xprt_threading_model>`
   - :ref:`ldmsd_config_threading <ldmsd_config_threading>`
   - :ref:`ldms_python_threading_model <ldms_python_threading_model>`

Storage
   - :ref:`ldmsd_event_based_storage(7) <ldmsd_event_based_storage>`
   - :ref:`ldmsd_decomposition(7) <ldmsd_decomposition>`
   - The ``ldms-store_*`` page of each storage plugin

Messages
   - :ref:`ldms_msg(7) <ldms_msg>`
   - :ref:`ldms_msg_chan(7) <ldms_msg_chan>`
   - :ref:`ldmsd_stream_ldms_msg_conversion_guide(7) <ldmsd_stream_ldms_msg_conversion_guide>`

Discovery
   - :ref:`ldmsd_peer_daemon_advertisement(7) <ldmsd_peer_daemon_advertisement>`

Sampler policy
   - :ref:`ldmsd_smplrp(7) <ldmsd_smplrp>`

Authentication
   - :ref:`ldms_authentication(8) <ldms_authentication>`
   - :ref:`ldms_auth_none <ldms_auth_none>`
   - :ref:`ldms_auth_ovis <ldms_auth_ovis>`
   - :ref:`ldms_auth_munge <ldms_auth_munge>`
   - :ref:`ldms_auth_naive <ldms_auth_naive>`

Plugin development
   - :ref:`Sampler Plugin Developer Documentation <sampler_plugin_developer_documentation>`
   - :ref:`Storage Plugin Developer Documentation <storage_plugin_developer_documentation>`
   - :ref:`ldms_sampler_base(7) <ldms_sampler_base>`

Set inspection
   - :ref:`ldms_ls(7) <ldms_ls>`
