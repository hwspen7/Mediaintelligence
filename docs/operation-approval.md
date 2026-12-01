# Operation approval and evidence

The trusted application can compute a canonical batch or transfer plan digest, request explicit approval and invoke the approved execution entrypoint. The engine verifies the approved action and digest before creating the journal, records an exclusive DPAPI-protected claim and persists a matching completion only after execution returns. Interrupted execution leaves a claim without completion. Inspection validates the exact action, digest, journal and completion pair.

The raw execution functions remain internal compatibility primitives; no user-facing mutation command is enabled. Receipts are not a substitute for OS-level access isolation and cannot prevent same-user forgery or deletion/rollback of the receipt directory. A full externally anchored audit history and mandatory application-layer routing remain release gates.
