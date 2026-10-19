# Security

This is an early-stage, single-trusted-principal service. The default deployment
listens on loopback and requires a bearer token for task and readiness endpoints.
It does not implement tenant separation, OAuth, native TLS termination, or a
comprehensive edge rate limiter. API and worker share a trusted local service
account and state directory; process separation is not a tenant security boundary.

Keep credentials in restricted runtime files. Configure routing, TLS and access
control before exposing the listener beyond the intended service network. Keep
API processes separated from GPU access and preserve the worker's process lock.

## Reporting

Use GitHub private vulnerability reporting from the repository's Security tab.
Maintainers must enable and verify that channel when setting up the public repository.
Include affected revision, a minimal reproduction and impact, without real
credentials, personal audio or private infrastructure identifiers. No response-time
or support SLA is currently promised.

Only the current development branch is maintained; versioned support windows will
be documented when releases begin.
