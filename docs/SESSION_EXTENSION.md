# Session extension — full-app branch only

Opt-in guest_login with Boolean resume=true returns resume_token (32 OS-random
bytes encoded as 64 hex characters), heartbeat_seconds=10, idle_seconds=30,
resume_seconds=60. Legacy guest login and ACK shape remain unchanged; legacy
clients are exempt from heartbeat expiry for compatibility.

Authenticated ping -> success ACK. Recognized well-formed requests also renew
the lease. After 30 seconds of inactivity the connection is closed, matchmaking
and room queue positions are lost, idle readiness is reset. The existing
60-second disconnect grace period and chess-clock/deadline policies apply.

New unauthenticated connection sends type=resume, token=<opaque credential>.
The previous connection must be offline. session_online is retryable; do not
replay other requests. On success, pid is preserved and token rotates. ACK
includes room/game (or null), history, history_revision, pending_requests
(owner only), queued=false and new timing fields. Room events may precede ACK.
A single event loop produces a consistent snapshot. Old assistance and post-game
jobs are cancelled on disconnect. AI moves and chess clocks continue. Finished
games are not revived, missed events are not replayed. Losing a successful
rotated-token ACK can require fresh login after expiry. Logout revokes token.

Never log/persist/display token. Plain TCP is still insecure on untrusted
networks: TLS and rate limiting are necessary before public deployment.

Tests (fresh development server):
    python3 server/tests/test_resume.py -v
    NETCHESS_RESUME_SLOW=1 python3 server/tests/test_resume.py -v

These supplement the original server suite. Results are not claimed until run.
