# Resource pressure control

Default shared duplicate I/O admission samples host memory at most once per second. Unknown or critical memory is capped at one active I/O lease; constrained memory is capped at two. Independent configured limits remain authoritative. Worsening is immediate and recovery requires three healthy samples per step. Existing leases are never revoked. A caller-supplied scheduler is not altered.

Host memory is an observation, not an allocation guarantee, and may not reflect container limits. This mechanism is cooperative admission control, not a hard process memory limit. CPU utilization, disk latency, queue priorities and third-party memory tracking remain separate release gates.

External duplicate scans use independent per-job I/O limits from their persisted settings in addition to the global shared I/O scheduler. Both hash and byte verification phases respect these limits. The scan captures source and workspace volume identities and available physical mappings, then rechecks them during candidate ingestion and before committing. A changed known mapping or volume identity aborts publication. Unknown physical mappings are not treated as known. This is sampled fail-closed observation, not hotplug notification, kernel device reservation or a real hardware-removal test.
