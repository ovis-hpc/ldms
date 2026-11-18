.. _linux_perf:

==========
linux_perf
==========

------------------------------------------------------
ldmsd plugin for source-instance Linux perf PMU events
------------------------------------------------------

:Date: 03 Jul 2026
:Manual section: 7
:Manual group: LDMS sampler

SYNOPSIS
========

``ldmsd`` configuration commands:

.. parsed-literal::

   ``load`` ``name``\ =\ *PLUG_INST_NAME* ``plugin``\ =\ **linux_perf**

   ``config`` ``name``\ =\ *PLUG_INST_NAME* ``producer``\ =\ *PRODUCER*
          ``instance``\ =\ *INSTANCE* ``conf``\ =\ *PERF_SOURCE_JSON*

   ``start`` ``name``\ =\ *PLUG_INST_NAME* ``interval``\ =\ *INTERVAL*

DESCRIPTION
===========

``linux_perf`` samples one exact Linux perf PMU selected from
``/sys/bus/event_source/devices``. The sampler creates one LDMS source instance
for each selected PMU binding CPU, rather than creating dense arrays sized by
the total number of online CPUs. This keeps uncore PMU data compact and avoids
unused CPU slots.

The recommended LDMS set instance namespace is
``<producer>/linux_perf/<pmu-or-role>``, for example
``node01/linux_perf/amd_l3``.

The sampler records raw perf counts and the kernel timing fields
``time_enabled`` and ``time_running``. It does not publish scaled or
multiplex-corrected counter values. Consumers may compute those values from the
raw fields when needed.

CONFIGURATION FILE
==================

The ``conf`` parameter names a JSON file with a ``source`` object and an
``events`` list.

.. code:: json

   {
     "source": {
       "pmu": "power",
       "cpus": "0,64"
     },
     "events": [
       { "name": "energy-pkg" }
     ]
   }

``source.pmu`` is required and must be an exact PMU name under
``/sys/bus/event_source/devices``. PMU globbing, PMU lists, and automatic PMU
family expansion are not supported.

``source.cpus`` is optional. When present, it is a CPU-list filter applied to
the PMU binding CPUs.

Each event has a required ``name`` field. Without ``raw``, the name must resolve
to ``/sys/bus/event_source/devices/<pmu>/events/<name>``.

An event may instead provide explicit raw PMU format fields:

.. code:: json

   {
     "source": {
       "pmu": "amd_l3"
     },
     "events": [
       {
         "name": "l3_lookup_all_requests",
         "raw": {
           "event": "0x04",
           "umask": "0xff"
         }
       }
     ]
   }

For raw events, ``name`` is the LDMS event label and does not need to exist in
the PMU ``events`` directory. Every raw field must exist in the selected PMU's
``format`` directory.

SET FORMAT
==========

The default schema name is ``linux_perf_<source.pmu>`` (for example
``linux_perf_amd_l3``) because the shape of the set depends on the PMU
instance count and event list. Override it with ``schema=``. Sets whose event
lists differ must use distinct schema names.

The set includes base sampler metrics and two list metrics. The records are
kept small because they are part of every set update; strings that do not fit
the limits below make ``config`` fail instead of being truncated. The one
exception is the ``l3_cpus`` label, which is omitted with a warning when it
does not fit.

``instances``
   List of source instance records, one per selected PMU binding CPU. Each
   record has ``name`` (63 characters), ``binding_cpu``, and ``labels`` (127
   characters; ``package_id``, ``numa_node_id`` and ``l3_cpus`` of the
   binding CPU). The PMU name is the set schema suffix and is not repeated.

``events``
   List of event records. Each record has ``name`` (63 characters), ``unit``
   (31 characters), ``scale``, ``counts[]``, ``time_enabled[]``, and
   ``time_running[]`` fields.

For every event record, array slot ``i`` corresponds to ``instances[i]`` (the
position in the list is the instance id). A slot whose ``time_running`` is zero
may be invalid; see `ERRORS AND PARTIAL FAILURE`_.

Binding CPUs are the CPUs in the PMU ``cpumask`` file. PMUs without a
``cpumask`` (core PMUs such as ``cpu``, ``cpu_core``, ``cpu_atom`` and
``armv8_pmuv3_*``) use the CPUs in their ``cpus`` file, or all online CPUs if
there is none; instances of those PMUs are named ``cpu:<N>``. CPUs listed in
those files that are offline are ignored.

ERRORS AND PARTIAL FAILURE
==========================

``config`` fails if the PMU ``cpumask`` or ``cpus`` file selects no online CPU
(``ENODEV``), or if an event cannot be opened on any instance. If an event
cannot be opened on only some instances, ``config`` succeeds and logs one error
for each failed instance. Those slots are published with ``time_enabled`` and
``time_running`` of zero and are not retried.

If reading a counter fails while sampling, the last good ``counts`` value is
kept and ``time_enabled`` and ``time_running`` are set to zero until reads
succeed again. Consumers must check ``time_running`` before using ``counts``.

One file descriptor is used for each event on each instance. ``config`` fails
with ``EMFILE`` if the soft ``RLIMIT_NOFILE`` limit cannot hold that many
descriptors plus 64 spare ones. The limit is reported, not raised; reduce the
number of events or ``source.cpus``, or raise the limit for ``ldmsd``.

STORING DATA
============

The set contains LDMS lists of records. Stores that cannot write lists or
records (for example ``store_avro_kafka``) require an ``ldmsd`` decomposition
that flattens the set. Use one decomposition row per event with the
``counts``, ``time_enabled`` and ``time_running`` arrays; look up
``instances[i]`` by the array index when interpreting the arrays. See
``ldmsd_decomposition`` for the row syntax.

EXAMPLES
========

LDMS configuration for AMD L3:

.. code:: text

   load name=linux_perf_amd_l3 plugin=linux_perf
   config name=linux_perf_amd_l3 producer=node01 \
          instance=node01/linux_perf/amd_l3 conf=/etc/ldms/linux_perf/amd_l3.json
   start name=linux_perf_amd_l3 interval=1s offset=0

Package energy:

.. code:: json

   {
     "source": {
       "pmu": "power"
     },
     "events": [
       { "name": "energy-pkg" }
     ]
   }

One IOMMU PMU device:

.. code:: json

   {
     "source": {
       "pmu": "amd_iommu_0"
     },
     "events": [
       { "name": "mem_trans_total" },
       { "name": "cmd_processed" }
     ]
   }

CPU PMU filtered to CPUs 0 through 15:

.. code:: json

   {
     "source": {
       "pmu": "cpu",
       "cpus": "0-15"
     },
     "events": [
       { "name": "instructions" }
     ]
   }

NOTES
=====

Numeric raw field values are decimal or ``0x``-prefixed hexadecimal. A value
with a leading zero (for example ``"010"``) is rejected rather than parsed as
octal.

Counters are read before each set update begins and then copied into the set,
so the set is inconsistent only while the values are copied, not while the
counters are read. The set timestamp is taken after the reads.
``time_enabled`` and ``time_running`` are cumulative nanoseconds since the
counters were enabled when ``config`` finished; for a rate, divide the change
in ``counts`` by the change in ``time_enabled`` between two samples.

Binding CPUs are read once when ``config`` runs. CPU hotplug is not tracked;
reconfigure the sampler after changing the set of online CPUs.

The process running ``ldmsd`` must have permission to open perf events. On
Linux systems this is controlled by settings such as
``/proc/sys/kernel/perf_event_paranoid`` and capabilities such as
``CAP_PERFMON``.

The sampler is built by default and is independent of ``--enable-perfevent``.
Configure with ``--disable-linux_perf`` to skip it. It is also skipped, with a
configure warning, if ``linux/perf_event.h`` is not available.
