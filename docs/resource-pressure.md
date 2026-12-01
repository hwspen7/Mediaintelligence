# Resource pressure control

Default shared duplicate I/O admission samples host memory at most once per second. Unknown or critical memory is capped at one active I/O lease; constrained memory is capped at two. Independent configured limits remain authoritative. Worsening is immediate and recovery requires three healthy samples per step. Existing leases are never revoked. A caller-supplied scheduler is not altered.

Host memory is an observation, not an allocation guarantee, and may not reflect container limits. This mechanism is cooperative admission control, not a hard process memory limit. CPU utilization, disk latency, queue priorities and third-party memory tracking remain separate release gates.
