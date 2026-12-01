# Candidate cache trust policy

A syntactically valid but wrong cached SHA-256 can split equal files into separate buckets, causing false negatives even when byte verification rejects false positives. Exact duplicate search therefore rehashes all equal-size candidates by default, including cache hits. An inconsistent hint is replaced. The report separates cache hits whose digest was independently verified from unverified hint hits. The older direct cache lookup is still a derived-data hint API.

The explicit performance-hint option is suitable only when a caller accepts potential cache-induced misses. It cannot authorize mutation. Benchmark results from the earlier hint-only implementation are not comparable to verified-cache results without specifying the policy.

Native file readers reserve all required directory/file handles before opening them, fail rather than waiting while holding nested resources, reject excessive path depth, and release reservations after closing native handles. This is a cooperative reader bound, not a process-wide OS handle count.