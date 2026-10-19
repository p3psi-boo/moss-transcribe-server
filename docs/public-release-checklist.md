# Public repository checklist

Repository name: **moss-transcribe-server**. Suggested description:

> A C++ transcription and speaker diarization server for MOSS, powered by ggml,
> with a durable job queue and asynchronous HTTP API.

Suggested topics: `speech-recognition`, `speaker-diarization`, `cpp`, `ggml`,
`asr`, `moss`, `cuda`, `transcription`.

## Source preparation

- [x] Replace the mixed upstream/local README with an English project entry and Chinese summary.
- [x] Retain the inherited MIT license verbatim and add project/dependency notices.
- [x] Separate generic operations, API, execution design and hardware observations.
- [x] Remove personal home paths, infrastructure addresses and unrelated workload names.
- [x] Ignore weights, credentials, runtime databases, recordings, raw evidence and build trees.
- [x] Add model-free native service CI, CPU inference CI and source hygiene checks.
- [x] Add contribution guidance, changelog, issue/PR templates and security-reporting policy.

## Before the first public push

1. Select the owner/account and create the remote repository only after review.
   Repository creation and publication are separate from local preparation.
2. Preserve upstream attribution/history. This working checkout may be shallow;
   inspect `git rev-parse --is-shallow-repository` and, when preserving history,
   fetch the missing public history from the upstream remote before pushing.
3. Run `python3 scripts/check-public.py --history`; review a Git-visible source
   manifest with `--manifest artifacts/public-source-manifest.json`. This checks
   working files, including untracked non-ignored files, not ignored local data.
   For deployment-specific checks, pass `--private-markers LOCAL_FILE`; keep that
   marker file in an ignored directory rather than embedding private identifiers
   in public audit code.
4. Run an independent secret scanner against both the proposed tree and reachable
   Git history. Never publish scanner reports with secret values. Review what will
   actually be staged/committed: the checker is targeted, not proof of absence.
5. Run the README's native tests and CPU/model-independent tests from a clean
   checkout; verify vendored headers and the ggml revision. No GPU/model test is
   implied by the default GitHub-hosted CI.
6. Review inherited audio/media provenance and applicable redistribution terms;
   source definitions alone do not grant rights to redistribute podcast content.
   Model weights and downloaded recordings are not included in the source release.
7. Enable private vulnerability reporting and secret scanning/push protection,
   where available, when setting up the public repository. Verify the reporting channel
   before advertising it as operational. Configure branch protection
   and required CI checks after their first successful hosted runs.
8. Review commit author/email identity. Commit only reviewed public source changes;
   never add the whole workspace without inspecting the staged diff.
9. Add the new origin, push the reviewed branch, and verify recursive cloning and
   GitHub-hosted CI. No remote repository or successful hosted CI run is claimed by
   this preparation document.

## Release scope

Start with an unreleased development branch. There is no tagged binary release,
service SLA or universal GPU compatibility claim. Keep legacy runtime paths
stable unless a separate migration is designed and tested. Maintain the explicit
experimental status of quantized KV and the single-request nature of benchmarks.


## Local preparation record (2026-10-19)

- Upstream history has been fetched in full; the working repository is no longer shallow.
- The Git-visible source tree passed the targeted hygiene/dependency/link checks.
- Gitleaks 8.30.1 scanned the proposed source tree and all reachable history.
  One inherited tensor-name false positive was reviewed: the exact
  `qwen3.blk.0.attn_q.weight` value in `tests/python/check_convert.py` is narrowly
  allowlisted for the generic API-key rule. No file-wide or commit-wide suppression
  is used. Scans with that reviewed configuration reported zero findings.
- Two historical upstream design documents contain their original author's home
  paths in old commits. Current documents use `WORKSPACE`; the already-public
  upstream history is preserved, and the audit reports those exact inherited blobs
  separately rather than silently rewriting history or suppressing credentials.
- A clean source export built successfully in a separate temporary directory:
  18 native service integration tests and 6 CPU model-independent inference tests
  passed, without downloading a model. Workflow syntax passed actionlint.
- Raw audit reports and source previews stay in ignored local artifacts.
- Remote repository creation, publication, private-reporting settings and hosted CI
  remain separate actions after maintainer review.
