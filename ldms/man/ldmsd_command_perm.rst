.. _ldmsd_command_perm:

==================
ldmsd_command_perm
==================

--------------------------------------------------------
Permissions of ldmsd configuration commands sent in-band
--------------------------------------------------------

:Date:   13 Dec 2026
:Manual section: 7
:Manual group: LDMSD

DESCRIPTION
===========

**ldmsd** accepts configuration commands from two sources:

- **Configuration files** given at start-up with **-c** or **-y**. These
  commands are not permission-checked. Whoever can write the
  configuration file, or start the daemon, controls the daemon.
- **In-band requests**, i.e. commands sent over an LDMS transport by
  **ldmsd_controller**, **ldmsctl**, the Python **ldmsd_communicator**
  module, maestro, or another **ldmsd**. Each in-band command is checked
  against the credential (uid and gid) that the transport's authentication
  plugin established for the client.

This page describes how in-band commands are authorized, the permission
of every command, and how a system administrator changes those
permissions with **command_perm**.

PERMISSION LEVELS
=================

Each command has exactly one permission. In the descriptions below, the
*daemon's user* and the *daemon's group* are the effective uid and gid of
the **ldmsd** process.

``none``
   The command is disabled in-band. Every client gets EPERM with the
   message "The command '*NAME*' is disabled on this daemon.", including
   root. The command still works in a configuration file.
``user``
   The daemon's user, and root.
``ug``
   The daemon's user, members of the daemon's group, and root.
``all``
   Any authenticated client.
``user_noroot``
   The daemon's user only. Root is refused, unless **ldmsd** itself runs
   as root.
``ug_noroot``
   The daemon's user and members of the daemon's group. Root is refused,
   unless **ldmsd** runs as root or root is a member of the daemon's
   group.

``user_noroot`` and ``ug_noroot`` are an exception to the usual LDMS rule
that root may access everything. They are meant to stop root, or a
root-run tool on any node in the authentication domain, from changing a
daemon by mistake. They are not a strong security boundary: root can
usually act as the daemon's user (e.g. with ``sudo -u``), and the
**naive** and **ovis** authentication plugins let a client claim any uid.
Denials for these levels are logged at INFO.

What "authenticated" means depends on the authentication plugin. With
**none**, every client that can reach the port is authenticated, with the
uid and gid of the daemon. See
:ref:`ldms_authentication(7) <ldms_authentication>`.

HOW A REQUEST IS CHECKED
========================

For an in-band request, **ldmsd** applies these checks in order:

1. If the command belongs to the stream service and streams are disabled
   (**stream_disable**), the reply is ENOSYS.
2. If the command is unknown or has no handler, the reply is ENOSYS.
3. If the command's permission is ``none``, the reply is EPERM.
4. If in-band configuration is not yet enabled, or failover is active,
   the command must be allowed in that state, or the reply is EBUSY (see
   **FAILOVER** below).
5. The client's credential is checked against the command's permission.
   If it fails, the reply is EPERM.

**include** sent in-band is a special case. Each command in the included
file is checked as if the client that sent the **include** had sent it
directly, with the same credential. So **include** cannot be used to run
a disabled command, or to run **command_perm**. Start-up commands (those
marked *S* in the tables below) are ignored in any file included after
start-up.

THE command_perm COMMAND
========================

::

   command_perm name=NAME[,NAME,...] perm=PERM

**command_perm** sets the permission of one or more commands. *NAME* is a
command name as used in configuration files, and *PERM* is one of the
levels above. It is accepted only in configuration files given at
start-up. It is processed with the other start-up commands, before any
in-band request is accepted. Sent in-band, or from a file included
in-band, it is refused with EPERM.

Every name on the line is checked before any change is applied. If one
name is unknown, names a failover-internal request, or is
**command_perm** itself, the line fails and nothing changes. A WARNING
is logged when a command that changes the daemon's configuration is set
to ``all``.

Some commands have more than one name. The names share one permission,
so setting one sets them all. Each alias is listed with its command in
the tables below.

**dump_cfg** writes a **command_perm** line for each command whose
permission was changed.

Some requests are sent by programs and are not configuration-file
commands. **command_perm** accepts names for them, listed in
**REQUESTS THAT ARE NOT COMMANDS**. These names work only with
**command_perm**. They cannot be used as commands in a configuration file.

DEFAULT POLICY
==============

The defaults follow these rules:

- Start-up options, and commands that change the daemon's environment or
  how clients connect and authenticate, are ``none``. Most start-up
  options are ignored after start-up anyway. **env** in particular could
  point **load** at a library of the client's choosing.
- Commands that change the daemon's configuration or state are
  ``user_noroot``. With munge, root on every node in the domain is
  otherwise trusted by every **ldmsd** in the domain.
- Read-only status and statistics queries are ``ug``.
- Requests that **ldmsd** daemons send to each other are ``ug``, because
  the peers often run as different users, e.g. a root sampler daemon and
  a non-root aggregator.
- Only **version** and **daemon_status** are ``all``.

COMMAND REFERENCE
=================

In the tables below:

- **Default** is the built-in permission.
- **Notes** may include:

  *S*
     Start-up command. It is processed in the first pass over the
     configuration files, before **ldmsd** is initialized, and ignored in
     files included after start-up.
  *F*
     Allowed while failover is active, and before in-band configuration is
     enabled.
  *P*
     Sent by one **ldmsd** to another. Restricting it can break
     communication between daemons.
  *M*
     A successful call increments the configuration counter.

- **Risk if loosened** describes what a client could do if the command
  were opened to more users than the default allows.

Start-up and connection commands
--------------------------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``option``
     - none
     - S
     - Set command-line options from a configuration file.
     - Options already set are ignored. An option that was never set,
       e.g. the log file, could still be set by a client.
   * - ``log_file``
     - none
     - S
     - Set the log file path.
     - Makes the daemon open the named file for writing, if no log file
       was set.
   * - ``pid_file``
     - none
     - S
     - Set the PID file path.
     - Writes a file at a path of the client's choosing.
   * - ``memory``, ``set_memory``
     - none
     - S
     - Set the size of the metric set memory pool.
     - Ignored after start-up.
   * - ``default_auth``
     - none
     - S
     - Set the default authentication domain.
     - Ignored after start-up, because a default is always set at
       start-up.
   * - ``daemon_name``
     - none
     - S
     - Set the daemon's name.
     - Ignored after start-up, because a default name is always set at
       start-up.
   * - ``worker_threads``
     - none
     - S
     - Set the number of worker threads.
     - Ignored after start-up.
   * - ``default_quota``
     - none
     - S
     - Set the default receive quota.
     - Changes resource limits for later connections.
   * - ``storage_threads``
     - none
     - S
     - Set the number of storage threads.
     - Refused after start-up (EBUSY).
   * - ``storage_queue``
     - none
     - S
     - Set the maximum storage queue depth.
     - Refused after start-up (EBUSY).
   * - ``banner``
     - none
     - S
     - Set the banner mode.
     - Ignored after start-up.
   * - ``publish_kernel``
     - none
     - S
     - Publish kernel metric sets.
     - Ignored after start-up.
   * - ``env``
     - none
     - S, M
     - Set environment variables in the daemon.
     - Can set e.g. ``LDMSD_PLUGIN_LIBPATH`` or ``ZAP_LIBPATH``, so that a
       later **load** runs the client's own library as the daemon.
   * - ``listen``
     - none
     - S, M
     - Add a listening endpoint.
     - Can open a port with a weaker authentication domain, e.g. **none**
       or **naive**.
   * - ``auth_add``
     - none
     - S, M
     - Create an authentication domain.
     - Can create a weak domain for later listeners or producers.
   * - ``auth_del``
     - none
     - M
     - Delete an authentication domain.
     - Can break later connections.
   * - ``metric_sets_default_authz``
     - none
     - M
     - Set the default uid, gid, and permission of new metric sets.
     - Can make new metric sets readable by everyone.
   * - ``command_perm``
     - (config file only)
     - S, M
     - Set command permissions.
     - Always refused in-band. Its own permission cannot be changed.

Producers and bridges
---------------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``prdcr_add``
     - user_noroot
     - M
     - Add a producer.
     - Makes the daemon connect to any host and port, and collect from it.
   * - ``bridge_add``
     - user_noroot
     - M
     - Add a bridge producer.
     - Makes the daemon connect out to any host and port.
   * - ``prdcr_del``, ``bridge_del``
     - user_noroot
     - M
     - Delete a producer.
     - Stops data collection.
   * - ``prdcr_start``, ``bridge_start``
     - user_noroot
     - M
     - Start a producer.
     - Starts outbound connections.
   * - ``prdcr_stop``, ``bridge_stop``
     - user_noroot
     - M
     - Stop a producer.
     - Stops data collection.
   * - ``prdcr_start_regex``
     - user_noroot
     - M
     - Start the producers that match a regular expression.
     - As **prdcr_start**, for many producers at once.
   * - ``prdcr_stop_regex``
     - user_noroot
     - M
     - Stop the producers that match a regular expression.
     - As **prdcr_stop**, for many producers at once.
   * - ``prdcr_subscribe``
     - user_noroot
     - F, M
     - Subscribe a producer to streams or LDMS messages on its peer.
     - Pulls peer data into this daemon's stores.
   * - ``prdcr_unsubscribe``
     - user_noroot
     - F, M
     - Remove a producer's subscription.
     - Stops stream or message collection.
   * - ``prdcr_status``
     - ug
     - F
     - Report producers.
     - Reveals peer hosts, ports, and state.
   * - ``prdcr_set_status``
     - ug
     - F
     - Report the sets of producers.
     - Reveals set names and schemas.
   * - ``prdcr_hint_tree``
     - ug
     - F
     - Report the update hints of producer sets.
     - Reveals set names and schedules.
   * - ``prdcr_stream_status``
     - ug
     - F
     - Report stream statistics from producers.
     - Reveals stream names and rates. Also makes the daemon query its
       peers.
   * - ``prdcr_stats``
     - ug
     -
     - Report producer statistics.
     - Reveals the topology.

Updaters
--------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``updtr_add``
     - user_noroot
     - M
     - Add an updater.
     - Changes what is collected and how often, which affects load.
   * - ``updtr_del``
     - user_noroot
     - M
     - Delete an updater.
     - Stops collection.
   * - ``updtr_prdcr_add``
     - user_noroot
     - M
     - Add producers to an updater.
     - Changes what is collected.
   * - ``updtr_prdcr_del``
     - user_noroot
     - M
     - Remove producers from an updater.
     - Stops collection.
   * - ``updtr_match_add``
     - user_noroot
     - M
     - Add a set or schema match to an updater.
     - Changes what is collected.
   * - ``updtr_match_del``
     - user_noroot
     - M
     - Remove a match from an updater.
     - Stops collection.
   * - ``updtr_start``
     - user_noroot
     - M
     - Start an updater.
     - Starts collection.
   * - ``updtr_stop``
     - user_noroot
     - M
     - Stop an updater.
     - Stops collection.
   * - ``updtr_status``
     - ug
     - F
     - Report updaters.
     - Reveals the configuration.
   * - ``updtr_task``
     - ug
     - F
     - Report updater tasks.
     - Reveals schedules.
   * - ``updtr_match_list``
     - ug
     -
     - Report updater match lists.
     - Reveals the configuration.
   * - ``update_time_stats``
     - ug
     -
     - Report update timing statistics.
     - Reveals performance data.
   * - ``update_time_stats_reset``
     - user_noroot
     -
     - Reset update timing statistics.
     - Destroys diagnostic data.

Storage policies
----------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``strgp_add``
     - user_noroot
     - M
     - Add a storage policy.
     - Makes the daemon write data with any loaded store plugin.
   * - ``strgp_del``
     - user_noroot
     - M
     - Delete a storage policy.
     - Stops storage.
   * - ``strgp_prdcr_add``
     - user_noroot
     - M
     - Add producers to a storage policy.
     - Changes what is stored.
   * - ``strgp_prdcr_del``
     - user_noroot
     - M
     - Remove producers from a storage policy.
     - Stops storage of their data.
   * - ``strgp_metric_add``
     - user_noroot
     - M
     - Add a metric to a storage policy.
     - Changes what is stored.
   * - ``strgp_metric_del``
     - user_noroot
     - M
     - Remove a metric from a storage policy.
     - Changes what is stored.
   * - ``strgp_start``
     - user_noroot
     - M
     - Start a storage policy.
     - Starts writing data.
   * - ``strgp_stop``
     - user_noroot
     - M
     - Stop a storage policy.
     - Stops storage.
   * - ``strgp_status``
     - ug
     - F
     - Report storage policies.
     - Reveals store plugins and containers.

Plugins
-------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``load``
     - user_noroot
     - M
     - Load a plugin.
     - Runs code from the plugin path in the daemon.
   * - ``term``
     - user_noroot
     - M
     - Unload a plugin.
     - Stops sampling or storage.
   * - ``config``
     - user_noroot
     - M
     - Configure a plugin.
     - Plugin options include file paths, e.g. a store's ``path``, so the
       client can make the daemon write files where it can.
   * - ``start``
     - user_noroot
     - M
     - Start a sampler plugin.
     - Starts sampling, which adds load.
   * - ``stop``
     - user_noroot
     - M
     - Stop a sampler plugin.
     - Stops sampling.
   * - ``oneshot``
     - user_noroot
     - M
     - Make a sampler take one sample at a given time.
     - Adds load.
   * - ``plugn_status``
     - ug
     - F
     - Report loaded plugins.
     - Reveals plugin configuration.
   * - ``usage``
     - ug
     -
     - Report plugin usage text.
     - Reveals which plugins are installed.
   * - ``plugn_sets``
     - ug
     -
     - Report the sets that each plugin provides.
     - Reveals set names.

Metric sets and set groups
--------------------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``udata``
     - user_noroot
     - M
     - Set the user data of a metric.
     - Corrupts metadata, e.g. a component ID.
   * - ``udata_regex``
     - user_noroot
     - M
     - Set user data for the metrics that match a regular expression.
     - As **udata**.
   * - ``set_sec_mod``
     - user_noroot
     - M
     - Change the uid, gid, or permission of matching sets.
     - Can make sets readable by everyone.
   * - ``setgroup_add``
     - user_noroot
     - M
     - Create a set group.
     - Changes what is published.
   * - ``setgroup_del``
     - user_noroot
     - M
     - Delete a set group.
     - Changes what is published.
   * - ``setgroup_ins``
     - user_noroot
     - M
     - Add sets to a set group.
     - Changes what is published.
   * - ``setgroup_rm``
     - user_noroot
     - M
     - Remove sets from a set group.
     - Changes what is published.
   * - ``set_stats``
     - ug
     -
     - Report set memory and update statistics.
     - Reveals resource usage.

Streams and LDMS messages
-------------------------

These commands control the stream service and the LDMS message service.
Publishing and subscribing to LDMS messages do not use configuration
commands. They are LDMS transport operations, and **command_perm** does
not control them. See :ref:`ldms_msg_chan(7) <ldms_msg_chan>`.

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``subscribe``
     - ug
     - P, M
     - Subscribe the client's connection to a stream. In-band only;
       refused in configuration files.
     - Sends stream data to the client.
   * - ``stream_enable``
     - user_noroot
     - S, M
     - Enable the stream service.
     - Accepts stream data.
   * - ``stream_disable``
     - user_noroot
     - S, M
     - Disable the stream service.
     - Stops stream collection.
   * - ``stream_status``
     - ug
     -
     - Report stream statistics.
     - Reveals stream names and sources.
   * - ``stream_status_reset``
     - user_noroot
     -
     - Reset stream statistics.
     - Destroys diagnostic data.
   * - ``stream_client_dump``
     - ug
     -
     - Report stream clients.
     - Reveals subscribers.
   * - ``stream_client_dump_reset``
     - user_noroot
     -
     - Reset stream client statistics.
     - Destroys diagnostic data.
   * - ``msg_enable``
     - user_noroot
     - S, M
     - Enable the LDMS message service.
     - Accepts messages from any authenticated client.
   * - ``msg_disable``
     - user_noroot
     - S, M
     - Disable the LDMS message service.
     - Stops message collection.
   * - ``msg_stats``
     - ug
     -
     - Report message channel statistics.
     - Reveals channel names and sources.
   * - ``msg_stats_reset``
     - user_noroot
     -
     - Reset message channel statistics.
     - Destroys diagnostic data.
   * - ``msg_client_stats``
     - ug
     -
     - Report message clients.
     - Reveals subscribers.
   * - ``msg_client_stats_reset``
     - user_noroot
     -
     - Reset message client statistics.
     - Destroys diagnostic data.

Peer discovery and quota groups
-------------------------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``advertiser_add``
     - user_noroot
     - M
     - Add an advertiser, which announces this daemon to an aggregator.
     - Makes the daemon connect out to any host and port.
   * - ``advertiser_start``
     - user_noroot
     - M
     - Start an advertiser.
     - Starts outbound connections.
   * - ``advertiser_stop``
     - user_noroot
     - M
     - Stop an advertiser.
     - Stops discovery.
   * - ``advertiser_del``
     - user_noroot
     - M
     - Delete an advertiser.
     - Stops discovery.
   * - ``prdcr_listen_add``
     - user_noroot
     - M
     - Accept advertisements that match a host regex or CIDR.
     - Makes the aggregator add producers for any daemon that
       advertises.
   * - ``prdcr_listen_del``
     - user_noroot
     - M
     - Delete a producer listener.
     - Stops discovery.
   * - ``prdcr_listen_start``
     - user_noroot
     - M
     - Start a producer listener.
     - As **prdcr_listen_add**.
   * - ``prdcr_listen_stop``
     - user_noroot
     - M
     - Stop a producer listener.
     - Stops discovery.
   * - ``qgroup_config``
     - user_noroot
     - M
     - Configure the quota group.
     - Changes resource limits.
   * - ``qgroup_member_add``
     - user_noroot
     - M
     - Add a quota group member.
     - Changes resource limits.
   * - ``qgroup_member_del``
     - user_noroot
     - M
     - Remove a quota group member.
     - Changes resource limits.
   * - ``qgroup_start``
     - user_noroot
     - M
     - Start the quota group.
     - Changes resource limits.
   * - ``qgroup_stop``
     - user_noroot
     - M
     - Stop the quota group.
     - Changes resource limits.
   * - ``qgroup_info``
     - ug
     -
     - Report the quota group.
     - Reveals peers.

Sampler policies
----------------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``smplrp_add``
     - user_noroot
     - M
     - Add a sampler policy from a JSON file or string.
     - The policy loads, configures, and starts plugins, and reads a file
       at a path of the client's choosing.
   * - ``smplrp_del``
     - user_noroot
     - M
     - Delete a sampler policy.
     - Stops sampling.
   * - ``smplrp_start``
     - user_noroot
     - M
     - Start a sampler policy.
     - Starts plugins.
   * - ``smplrp_stop``
     - user_noroot
     - M
     - Stop a sampler policy.
     - Stops sampling.

Failover
--------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``failover_config``
     - user_noroot
     - M
     - Configure failover.
     - Points the daemon at a peer of the client's choosing.
   * - ``failover_start``
     - user_noroot
     - M
     - Start failover.
     - Limits in-band commands to the failover-allowed ones.
   * - ``failover_stop``
     - user_noroot
     - F, M
     - Stop failover.
     - Removes redundancy.
   * - ``failover_peercfg_start``
     - user_noroot
     - F, M
     - Start the failover peer's configuration on this daemon.
     - Takes over the peer's producers.
   * - ``failover_peercfg_stop``
     - user_noroot
     - F, M
     - Stop the failover peer's configuration on this daemon.
     - Stops collection for the peer.
   * - ``failover_status``
     - ug
     - F
     - Report failover state.
     - Reveals the peer.

Daemon
------

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Command
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``version``
     - all
     -
     - Report the LDMS version.
     - Reveals the version.
   * - ``daemon_status``, ``daemon``
     - all
     - F
     - Report the daemon's state.
     - Little.
   * - ``greeting``
     - ug
     -
     - Echo a test string.
     - Little.
   * - ``include``
     - user_noroot
     - S, M
     - Process a configuration file.
     - Reads any file the daemon can read. Commands in the file are
       checked as the client.
   * - ``dump_cfg``
     - user_noroot
     -
     - Write the configuration to *PATH*/*HOST*-*PORT*.conf. In-band
       only; refused in configuration files.
     - Writes a file in any directory the daemon can write.
   * - ``log_level``, ``loglevel``
     - user_noroot
     - S
     - Set log levels.
     - Can hide events, or fill the disk with debug output.
   * - ``log_status``
     - ug
     -
     - Report loggers and their levels.
     - Little.
   * - ``logrotate``
     - user_noroot
     - M
     - Rotate the log file.
     - Creates log files.
   * - ``daemon_exit``, ``exit``
     - user_noroot
     - M
     - Stop the daemon.
     - Denial of service.
   * - ``xprt_stats``
     - ug
     -
     - Report transport statistics.
     - Reveals client and peer addresses.
   * - ``xprt_stats_reset``
     - user_noroot
     -
     - Reset transport statistics.
     - Destroys diagnostic data.
   * - ``thread_stats``
     - ug
     -
     - Report thread utilization.
     - Reveals load.
   * - ``thread_stats_reset``
     - user_noroot
     -
     - Reset thread statistics.
     - Destroys diagnostic data.
   * - ``profiling``
     - ug
     -
     - Report profiling data.
     - Reveals performance data.
   * - ``profiling_enable``
     - user_noroot
     - M
     - Enable profiling.
     - Adds overhead and memory use.
   * - ``profiling_disable``
     - user_noroot
     - M
     - Disable profiling.
     - Stops data collection for diagnosis.
   * - ``profiling_reset``
     - user_noroot
     -
     - Reset profiling data.
     - Destroys diagnostic data.

REQUESTS THAT ARE NOT COMMANDS
==============================

These requests are sent by programs, not written in configuration files.
The names in the first column can be given to **command_perm**, e.g.
``command_perm name=stream_publish perm=all``, but they cannot be used as
configuration-file commands.

.. list-table::
   :header-rows: 1
   :widths: 22 10 8 30 30

   * - Name
     - Default
     - Notes
     - Purpose
     - Risk if loosened
   * - ``stream_publish``
     - ug
     - P
     - Publish data to a stream. Sent by **ldmsd_stream_publish**, the
       **ldmsd_stream** C API, the kokkos connector, and an **ldmsd** that
       forwards stream data.
     - Any client could inject data into streams that feed stores and
       decomposers. Publishers that run as another user need ``all``.
   * - ``stream_new``
     - ug
     - P, M
     - Announce a stream. Sent with stream publishing.
     - As **stream_publish**.
   * - ``stream_unsubscribe``
     - ug
     - P, M
     - Remove a stream subscription. Sent by an aggregator to a sampler
       daemon.
     - Removes only the sender's own subscription.
   * - ``advertise``
     - ug
     - P
     - Announce a sampler daemon to an aggregator. Sent by an
       advertiser.
     - Makes the aggregator add a producer for the advertised host, if a
       producer listener matches it. Samplers that run as another user
       need ``all``.
   * - ``prdcr_listen_status``
     - ug
     -
     - Report producer listeners.
     - Reveals discovered hosts.
   * - ``store_time_stats``
     - ug
     -
     - Report storage timing statistics.
     - Reveals performance data.
   * - ``store_time_stats_reset``
     - user_noroot
     -
     - Reset storage timing statistics.
     - Destroys diagnostic data.
   * - ``strgp_pi_stats``
     - ug
     -
     - Report storage plugin instance statistics.
     - Reveals performance data.
   * - ``cfg_cntr``
     - ug
     -
     - Report the configuration counter.
     - Little.
   * - ``setgroup_mod``
     - user_noroot
     - M
     - Change the interval and offset of a set group.
     - Changes update schedules.
   * - ``stats_reset``
     - user_noroot
     -
     - Reset several statistics at once.
     - Destroys diagnostic data.
   * - ``example``
     - none
     -
     - A test request.
     - None.

The failover-internal requests (failover pair, reset, ping, peer
configuration, and the configuration transfer requests) are exchanged
only between failover peers. They are allowed only while failover is
active, and **command_perm** refuses to change them.

FAILOVER
========

Before in-band configuration is enabled at the end of start-up, and while
failover is active, only the commands marked *F* and the failover-internal
requests are accepted in-band. All others get EBUSY. When failover stops,
all commands are accepted again, subject to their permissions.

Failover peers authenticate to each other like any other client. If the
two daemons of a failover pair run as different users, the ``user_noroot``
default on **failover_stop**, **failover_peercfg_start**, and
**failover_peercfg_stop** refuses the peer's requests. Set those
commands to ``ug`` or ``user``.

EXAMPLES
========

Let stream publishers and advertising samplers that run as any user reach
the daemon:

::

   command_perm name=stream_publish,stream_new,advertise perm=all

Let any authenticated user query an aggregator's status:

::

   command_perm name=prdcr_status,updtr_status,strgp_status,set_stats perm=all

Let root and members of the daemon's group manage producers and updaters
in-band, e.g. with maestro running as root:

::

   command_perm name=prdcr_add,prdcr_del,prdcr_start,prdcr_stop perm=ug
   command_perm name=updtr_add,updtr_del,updtr_prdcr_add,updtr_start,updtr_stop perm=ug

Allow listeners to be added in-band:

::

   command_perm name=listen perm=user_noroot

Make a daemon read-only in-band:

::

   command_perm name=prdcr_add,prdcr_del,prdcr_start,prdcr_stop perm=none
   command_perm name=updtr_add,updtr_del,updtr_start,updtr_stop perm=none
   command_perm name=strgp_add,strgp_del,strgp_start,strgp_stop perm=none
   command_perm name=load,term,config,start,stop,include perm=none

Do not allow even the daemon's own user to stop it in-band:

::

   command_perm name=daemon_exit perm=none

SECURITY CONSIDERATIONS
=======================

- Be careful with ``all`` on any command marked *M*. With the **none**
  authentication plugin, ``all`` means anyone who can reach the port.
- Restricting a command marked *P* can break communication between
  daemons. Restricting a read-only query can break monitoring tools,
  health checks, and **ldmsd_controller** scripts.
- Command permissions control configuration requests only. They do not
  control access to metric sets (see **set_sec_mod** and
  **metric_sets_default_authz**), and they do not control LDMS message
  publishing or subscription (see :ref:`ldms_msg_chan(7) <ldms_msg_chan>`).
- Permissions are only as strong as the authentication plugin. Use
  **munge** or another plugin that verifies identity.

SEE ALSO
========

:ref:`ldmsd_config_files(7) <ldmsd_config_files>`,
:ref:`ldms_authentication(8) <ldms_authentication>`,
:ref:`ldmsd_controller(8) <ldmsd_controller>`,
:ref:`ldms_msg_chan(7) <ldms_msg_chan>`,
:ref:`ldmsd_yaml_parser(8) <ldmsd_yaml_parser>`
