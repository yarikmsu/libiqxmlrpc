# Project Rules

## Overview

Libiqxmlrpc is a C++17 XML-RPC library (client + server) with HTTP/HTTPS support.
Dependencies: Boost (thread), libxml2, OpenSSL.

## Build Commands

```bash
mkdir build && cd build && cmake .. && make -j4   # Build
make check                                         # Build + run tests
make perf-test                                     # Run benchmarks
./tests/integration-test --run_test=<suite>        # Run specific test
```

## Git Workflow

- Create feature branches for all changes
- Write descriptive commit messages explaining "why" not just "what"
- Create PRs and merge after CI passes
- Never force push to main/master
- Rebase on the latest master before the first push of a branch: `git fetch origin master && git rebase origin/master`
- To rebase a branch that is already pushed, save its old tip before fetching (`old=$(git rev-parse origin/<branch>)`), then push with an explicit lease and target: `git push --force-with-lease=<branch>:$old origin <branch>`. Never use bare `--force`
- Check CI: `gh pr view <PR> --json statusCheckRollup`

## Release Process

1. Branch from the latest master: `git fetch origin && git switch --no-track -c release/X.Y.Z origin/master`
   (`--no-track` stops the branch from tracking master, so a plain `git push` cannot land on master)
2. Bump `Libiqxmlrpc_VERSION` in `CMakeLists.txt`. In `NEWS`, finish the top `<prev> - X.Y.Z` section (user-facing changes only): add it if none is open, and fix its header if the version changed
3. Commit as `chore: Bump version to X.Y.Z`, push with `git push -u origin release/X.Y.Z`, open a PR to master, wait for CI
4. Merge the PR, then tag its merge commit by SHA, so the tag does not depend on what is checked out:
   `git fetch origin && git tag -a X.Y.Z "$(gh pr view <PR> --json mergeCommit -q .mergeCommit.oid)" -m "Release X.Y.Z"`
5. Push the tag: `git push origin X.Y.Z`
6. Create the GitHub release. Write the notes (`## What's Changed`, grouped by type) from the NEWS section, plus a `### CI / Build` list from `git log`, because NEWS leaves CI changes out:
   `gh release create X.Y.Z --verify-tag --title "X.Y.Z" --notes-file <notes.md>`
   (`--verify-tag` stops it from creating a new tag at master HEAD if step 5 did not happen)

These steps cover releases from master only. A release on an older line (the last one was 0.12.12.2, in 2015) does not merge to master and needs its own plan; pass `--latest=false` to `gh release create` for it, so the newest line stays "Latest".

## CI Checks

PRs must pass: ubuntu-24.04, ubi8, macos | ASan/UBSan | TSan | Valgrind | Fuzz | coverage | cppcheck | clang-tidy | CodeQL | Benchmark

Also on PRs: ClusterFuzzLite PR fuzzing (ASan + UBSan, `.clusterfuzzlite/`)

Additional (non-blocking): Coverity Scan - weekly deep static analysis, results reviewed periodically; ClusterFuzzLite daily batch fuzzing, corpus pruning and coverage

Note: Benchmark CI detects performance regressions >20% by comparing PR against master branch in the same CI environment.

## Architecture

| Component | Files | Purpose |
|-----------|-------|---------|
| Value System | `value.h`, `value_type.h` | XML-RPC types (int, string, array, struct, etc.) |
| Server | `server.h`, `http_server.h`, `https_server.h` | Method dispatch, connection handling |
| Client | `client.h`, `http_client.h`, `https_client.h` | RPC calls via `execute()` |
| Network | `acceptor.h`, `connection.h`, `reactor.h` | Reactor pattern (poll/select) |
| HTTP | `http.h`, `http_errors.h` | Headers, packets, parsing |

### Key Classes
- `Value` — proxy for all XML-RPC types; uses `ValueTypeTag` for O(1) type checks
- `Method` — base class for RPC methods; register via `register_method()`
- `Executor_factory_base` — threading model (Serial or Pool)

## Reference Docs

| Topic | File |
|-------|------|
| C++ style & patterns | `docs/CPP_STYLE.md` |
| Coding standards | `docs/CODING_STANDARDS.md` |
| Testing & coverage | `docs/COVERAGE_GUIDE.md` |
| Performance rules | `docs/PERFORMANCE_GUIDE.md` |
| Optimization history | `docs/PERFORMANCE_OPTIMIZATION_LOG.md` |
| SSL/HTTPS testing | `docs/SSL_TESTING.md` |
| Debugging tips | `docs/DEBUGGING.md` |
| Coverity Scan setup | `docs/COVERITY_SETUP.md` |
| Security checklist | `docs/SECURITY_CHECKLIST.md` |
| Code review checklist | `docs/CODE_REVIEW_CHECKLIST.md` |
| Code simplification | `docs/CODE_SIMPLIFICATION.md` |
| CI troubleshooting | `docs/CI_TROUBLESHOOTING.md` |

## Development Workflow

### Pre-Commit Checklist
- [ ] `make check` passes
- [ ] No compiler warnings
- [ ] No untracked files forgotten (`git status`)
- [ ] No debug code (`cout`, `printf`, `TODO`)

### Quality Checklists
- **Code Review**: `docs/CODE_REVIEW_CHECKLIST.md`
- **Security**: `docs/SECURITY_CHECKLIST.md`
- **Simplicity**: `docs/CODE_SIMPLIFICATION.md`
- **Performance**: `docs/PERFORMANCE_GUIDE.md` (for hot path changes)

### Done When
- [ ] All local tests pass
- [ ] CI checks pass
- [ ] Quality checklists reviewed
