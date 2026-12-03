# WickedGram Implementation Tracker

**Session Started**: 2026-12-03  
**Strategy**: Systematic implementation using GitHub workflows for builds

## Plan Status Overview

| # | Plan | Status | Priority | Current Stage |
|---|------|--------|----------|---------------|
| 1 | Agent MCP | ✅ **COMPLETE** | - | Verified, 53 tests passing |
| 2 | Agent Platform v2 | 🔄 **IN PROGRESS** | P0 | Stage 0: Reproducible Build |
| 3 | Client Improvements | 📋 **PLANNED** | - | Meta-plan coordination |
| 4 | Streamer Coverage (A) | 📋 **PLANNED** | - | Awaiting Stage 0 completion |
| 5 | Vault Browser (B) | 📋 **PLANNED** | - | Awaiting Stage 0 completion |
| 6 | Edit Versions (C) | 📋 **PLANNED** | - | Awaiting Stage 0 completion |
| 7 | Reply Later (D) | 📋 **PLANNED** | - | Awaiting Stage 0 completion |

## Current Focus: Plan 2, Stage 1 - Profiles and Permissions

### Stage 0 Status: ✅ COMPLETE
- [x] Record git state and verify dependencies/submodules/toolchain
- [x] Analyze installed WickedGram exit with code 0 (documented for separate investigation)
- [x] Reconcile VS requirements (no blocking conflicts found)
- [x] Trigger Debug build via GitHub Actions (run #47000146344)
- [x] Document reproducible procedure in stage0-report.md

### Stage 1 Objectives
- [x] Create test directory structure `tests/agent_bridge/`
- [x] Create policy_tests.cpp with RED placeholders
- [x] Create http_server_tests.cpp with RED placeholders  
- [x] Design and implement agent_policy.h/cpp (Principal, Policy, Profile)
- [ ] Add native test target to CMakeLists.txt
- [ ] Implement real policy tests (make them pass)
- [ ] Add ACL to existing server routes
- [ ] Create profile management GUI
- [ ] Migrate from single token to profiles
- [ ] Verify with native test execution

### Build Strategy
Using GitHub Actions workflow for consistent builds:
- Workflow: `.github/workflows/build-and-release.yml`
- Trigger: Push to dev branch or manual dispatch
- Target: Debug configuration
- Verification: Build artifacts and test execution

## Implementation Log

### 2026-12-03 Session 1

**Plan 1 Review**: Agent MCP completed successfully
- 53 Python tests passing (13 new adapter tests)
- Stdio integration working
- BridgeClient implementation complete
- Known issue: Bridge connection check fails on installed client

**Plan 2 Stage 0**: ✅ COMPLETED
- Verified git state and all 36 submodules
- Triggered GitHub Actions Debug build (#47000146344)
- Documented reproducible build procedure
- Commit: `edd56f3f7c` - Stage 1 foundation

**Plan 2 Stage 1**: 🔄 IN PROGRESS
- Created `agent_policy.h/cpp` with Principal, Policy, Profile types
- Added native test targets: `test_agent_bridge_policy`, `test_agent_bridge_http`
- Integrated into CMake build system
- Tests are RED (placeholders) - ready for implementation
- Next: Make tests pass, add ACL to routes, create GUI

---

## Notes

### Build Requirements (from workflow)
- Windows Server 2022
- MSVC toolset 14.44
- SDK version: Extracted from docs/building-win.md
- Python for prepare scripts
- CMake 3.x
- NuGet for dependencies

### Known Issues
1. Installed WickedGram.exe exits with code 0 but bridge unreachable
2. No `out/CMakeCache.txt` in current checkout
3. Icon modifications present (user customization, preserve these)

### Dependencies
- Submodules must be recursive
- TBuild layout: `%userprofile%\TBuild\Libraries`
- Libraries: win64 path for x64 builds
- Qt version dynamic extraction

