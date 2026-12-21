.. _opa_pma:

=======
opa_pma
=======

---------------------------------------
Man page for the LDMS opa_pma plugin
---------------------------------------

:Date:   28 Oct 2026
:Manual section: 7
:Manual group: LDMS sampler

SYNOPSIS
========

| Within ldmsd_controller or a configuration file:
| config name=opa_pma [ports=<list>] [metrics=<list>] [portmap=<file>]
|        [all_ports_set=0|1] [ca=<device>] [ca_port=<n>] [lid=<lid>]
|        [timeout_ms=<ms>] [retries=<n>] [bundle=<n>] [ <attr>=<value> ]

DESCRIPTION
===========

The opa_pma plugin reads Omni-Path switch port counters directly from
the switch's Performance Management Agent (PMA). Every sample sends one
Omni-Path ``PortStatus`` query (a performance management MAD, class
0x04, class version 0x80) per configured port through libibumad
(``/dev/infiniband/umadN``), and stores the counters selected with
``metrics``. With ``bundle``, it instead reads many ports per query with
``DataPortCounters`` and ``ErrorPortCounters``, which between them hold
the same counters. It only reads counters: it never clears them.

On a Cornelis CN5000 switch, the BMC's RDMA device (``myr_vpd0``) is the
switch's management port 0, so by default the queries go to the switch
itself. No D-Bus service or fabric statistics daemon is involved.

The ports are stored in one of two layouts. By default every port is
one LDMS set. With ``all_ports_set=1`` the whole switch is one set,
holding a record array with one record per port. Both layouts cost the
same: one query per port per sample, or with ``bundle`` one query per
group of ports.

This plugin is multi-instance capable. ldmsd must run as root, to open
the umad device.

CONFIGURATION ATTRIBUTE SYNTAX
==============================

The plugin uses the sampler_base base class; see
:ref:`ldms_sampler_base(7) <ldms_sampler_base>` for the common
attributes. ``producer`` and ``instance`` are required.

**config**
   | name=opa_pma [ports=<list>] [metrics=<list>] [portmap=<file>]
   | [all_ports_set=0|1] [ca=<device>] [ca_port=<n>] [lid=<lid>]
   | [timeout_ms=<ms>] [retries=<n>] [bundle=<n>]
   | producer=<name> instance=<name> [schema=<name>]
   | [component_id=<uint64>] [job_set=<name>]

   ports=<list>
      |
      | The switch ports to query, by PMA port number: numbers and
        ranges separated by commas, for example ``1-48`` or
        ``1,3,9-16,21``. Ports are stored in the order given; a port
        may not be listed twice. If omitted, the ports in the port map
        are queried, in the order of the file. One of ``ports`` and
        ``portmap`` is required.

   metrics=<list>
      |
      | The counters to collect, separated by commas, in any case (see
        METRICS). Default: all of them.

   portmap=<file>
      |
      | Optional file giving ports their front panel names. See PORT MAP
        FILE.

   all_ports_set=0|1
      |
      | 0 (default): one set per port. 1: one set for the switch, with
        one record per port.

   ca=<device>, ca_port=<n>
      |
      | The local RDMA device and port to send the queries from.
        Default: the first device and its first active port (on the
        CN5000 BMC, ``myr_vpd0`` port 1).

   lid=<lid>
      |
      | The LID of the switch to query. Default: the LID of the local
        port, which on the CN5000 BMC is the switch. The LID is read
        again whenever the plugin reopens the device, so a LID changed
        by the fabric manager is picked up.

   timeout_ms=<ms>
      |
      | How long to wait for each reply, in milliseconds. Default 500.

   retries=<n>
      |
      | How many times to resend a query that got no reply, 0 to 10.
        Default 0.

   bundle=<n>
      |
      | Ports per query, 1 to 20. The data, packet and congestion
        counters and ``LinkQualityIndicator`` are read with
        ``DataPortCounters``, which holds at most 14 ports per query; the
        error counters with ``ErrorPortCounters``, up to 20. Only the
        queries the selected ``metrics`` need are sent. 0 (default): one
        ``PortStatus`` query per port. The stored metrics are the same
        either way. See BEHAVIOR.

   instance=<name>
      |
      | The set instance name, or its prefix. With one set per port,
        each set is named ``<instance>/<port name>``, where the port
        name is its front panel name from the port map, or else its
        port number. With ``all_ports_set=1`` the set is named
        ``<instance>``.

   schema=<name>
      |
      | The schema name. Default ``opa_pma``, or ``opa_pma_switch`` with
        ``all_ports_set=1``. Use a different schema name for each
        ``metrics`` list.

PORT MAP FILE
=============

Optional. Each non-blank line not starting with ``#`` has two
comma-separated fields:

``pma_port,front_panel_name``

for example ``25,13A``: PMA port 25 is front panel port 13A, so it is
stored in the set ``<instance>/13A``, and its ``port_name`` metric is
``13A``. Names must be 1 to 31 characters, without spaces or ``/``.
Malformed lines, and ports or names that appear twice, are logged and
skipped. Ports without an entry are named by their number.

METRICS
=======

The counters, as named by ``metrics`` and stored, are those of the
Omni-Path PortStatus reply (as shown by ``opapmaquery -o
getportstatus``). All are U64.

   ================================  =====================================
   Metric                            Meaning
   ================================  =====================================
   PortXmitData, PortRcvData         data sent and received, in flits
                                     (8 bytes)
   PortXmitPkts, PortRcvPkts         packets sent and received
   PortMulticastXmitPkts,            multicast packets sent and received
   PortMulticastRcvPkts
   PortXmitWait                      time the port had data to send but
                                     no credits
   SwPortCongestion                  congestion events
   PortRcvFECN, PortRcvBECN          packets received with FECN/BECN set
   PortXmitTimeCong                  time spent in congestion
   PortXmitWastedBW,                 bandwidth lost waiting
   PortXmitWaitData
   PortRcvBubble                     idle gaps in received packets
   PortMarkFECN                      packets this port marked with FECN
   PortRcvConstraintErrors,          packets dropped by partition or
   PortXmitConstraintErrors          other constraints
   PortRcvSwitchRelayErrors          packets the switch could not forward
   PortXmitDiscards                  packets discarded on send
   PortRcvRemotePhysicalErrors       packets marked bad by the sender
   LocalLinkIntegrityErrors          link integrity errors
   PortRcvErrors                     malformed packets received
   ExcessiveBufferOverruns           receive buffer overruns
   FMConfigErrors                    configuration errors
   LinkErrorRecovery                 link error recoveries
   LinkDowned                        times the link went down
   UncorrectableErrors               uncorrectable errors
   LinkQualityIndicator              link quality, 0 (down) to 5 (best);
                                     a level, not a counter
   ================================  =====================================

**One set per port.** Besides the sampler_base metrics and the selected
counters, every set contains:

port_name (meta)
   The port's front panel name from the port map, or its number.

port_number (meta)
   The PMA port number.

lid
   The LID the counters were read from.

pma_read_ok
   1 if the port was read in the last sample, otherwise 0.

pma_read_failures
   Number of samples since the set was created in which the port could
   not be read.

pma_read_usec
   How long, in microseconds, the last sample spent querying the PMA
   for all ports (the same value in every port's set). The set's
   transaction duration (``ldms_ls -v``) includes this time, and also
   reopening the device and writing the values.

**One set per switch** (``all_ports_set=1``). The set contains the
sampler_base metrics and:

ports (record array)
   One record per port, in the order of ``ports`` (or of the port map).
   Each record holds ``port_name``, ``port_number``, ``pma_read_ok`` and
   ``pma_read_failures`` (as above, for that port), followed by the
   selected counters.

lid
   As above.

pma_read_ok
   1 if every port was read in the last sample, otherwise 0. Each
   record's own pma_read_ok shows which ports failed.

pma_read_failures
   Number of samples in which any port failed.

pma_read_usec
   As above.

port_count
   The number of records in the array.

All ports of the switch set are read in one transaction, so they share
one timestamp.

Each sample begins the transactions of its sets before it queries the
PMA and ends them after writing the values. So a set's timestamp is when
the sample started, its duration covers the whole sample, and the set
is inconsistent while the queries run: about 7 ms for 80 ports with
``bundle=14``, about 45 ms with PortStatus. An update that arrives
in that time is marked inconsistent and not stored.

BEHAVIOR
========

**Startup.** At config time the plugin opens the device, registers for
Omni-Path performance MADs and sends a ClassPortInfo query to check that
the agent answers. If that fails (no device yet, no LID yet, no reply),
config still succeeds: the sets are created, and every sample tries
again until the agent answers. The first failure is logged as an error,
repeats of the same failure only at debug level.

**Read failures.** When a port can't be read, its counters keep their
last values and its pma_read_ok is 0. A port the agent refuses (for
example a port number the switch doesn't have) is logged once as a
warning. After two queries in a row get no reply, the rest of the sample
is skipped, so an unresponsive agent delays a sample by about
2 x ``timeout_ms``, and the device is reopened at the next sample.

**Cost.** A sample of N ports takes N round trips to the agent,
normally well under a millisecond each, or with ``bundle`` one round trip
per group of ports and query type. On a CN5000, a query takes about
0.5 ms however many ports it asks for, so for 80 ports ``bundle=14``
takes 11 queries (about 7 ms) instead of 80 (about 45 ms), and 6 if only
data counters are selected. On the switch, the queries are
handled by the same agent that answers the fabric manager and
cn-fabric-stats; ``opa_pma_probe -p <ports> -i <interval> -q`` measures
how quickly it answers before choosing a sampling interval, and
``opa_pma_probe -p <ports> -b 14 -s`` measures the gain from bundling.

**Bundled queries.** The ports are queried in groups in ascending port
number, and stored in the order of ``ports`` (or of the port map). A
port's data and error counters come from two queries, sent a few
milliseconds apart; with ``PortStatus`` they are read at once. A group
that fails (for example, no reply) fails all its ports, which keep their
last values. If the agent refuses a bundled query, the plugin logs a
warning and uses ``PortStatus`` from then on, until ldmsd restarts.

**Several instances.** Load the plugin several times under different
names to collect different counters at different rates. Each instance
opens the device itself, and needs its own ``instance`` value, because
set names are built from it; ``config`` fails if a set name is already
in use.

EXAMPLES
========

All counters of 48 ports, one set per port, named by front panel port:

::

   load name=opa_pma
   config name=opa_pma producer=CNEdge instance=CNEdge \
          ports=1-48 portmap=/etc/ldms/opa_pma_portmap
   start name=opa_pma interval=10s exclusive_thread=1

with ``/etc/ldms/opa_pma_portmap``:

::

   # pma_port,front_panel_name
   25,13A
   26,13B

PMA port 25 is stored in the set ``CNEdge/13A``.

The ports listed in the port map only, as one set for the switch, read
14 ports per query:

::

   config name=opa_pma producer=CNEdge instance=CNEdge \
          portmap=/etc/ldms/opa_pma_portmap all_ports_set=1 bundle=14

Traffic every second and errors every minute, with two instances:

::

   load name=pma_traffic plugin=opa_pma
   config name=pma_traffic producer=CNEdge instance=CNEdge/traffic \
          schema=opa_pma_traffic portmap=/etc/ldms/opa_pma_portmap \
          metrics=PortXmitData,PortRcvData,PortXmitPkts,PortRcvPkts,PortXmitWait
   start name=pma_traffic interval=1s exclusive_thread=1

   load name=pma_errors plugin=opa_pma
   config name=pma_errors producer=CNEdge instance=CNEdge/errors \
          schema=opa_pma_errors portmap=/etc/ldms/opa_pma_portmap \
          metrics=PortRcvErrors,LinkDowned,LinkErrorRecovery,LocalLinkIntegrityErrors,UncorrectableErrors,LinkQualityIndicator
   start name=pma_errors interval=60s

**Storing the switch set.** Record arrays need a decomposition to be
stored, for example in store_csv. The ``as_is`` decomposition writes one
row per port per sample, with columns named ``ports.<metric>``:

::

   strgp_add name=switch_csv plugin=store_csv container=switch \
             schema=opa_pma_switch decomposition=/etc/ldms/as_is.json

with ``/etc/ldms/as_is.json``:

::

   { "type": "as_is", "indices": [ { "name": "time", "cols": [ "timestamp" ] } ] }

See :ref:`ldmsd_decomposition(7) <ldmsd_decomposition>` and the
``opa_pma_decomp.json.example`` file shipped with this plugin.

SEE ALSO
========

:ref:`ldmsd(8) <ldmsd>`, :ref:`ldmsd_controller(8) <ldmsd_controller>`,
:ref:`ldms_sampler_base(7) <ldms_sampler_base>`,
:ref:`ldmsd_decomposition(7) <ldmsd_decomposition>`,
:ref:`dbus_sets(7) <dbus_sets>`, opapmaquery(8)
