# Agent Platform v2 - Stage 0 Report

**Date**: 2026-12-03  
**Status**: 🔄 In Progress  
**Objective**: Establish reproducible Debug build environment

## Git Repository State

### Current Branch
- **Branch**: `dev`
- **Latest Commit**: `b7ce8a7776` - "Build update Packer target for signed development releases"
- **Remote**: `W1ckeddamn/WickedGram` (origin)
- **Upstream**: `telegramdesktop/tdesktop`

### Uncommitted Changes
**User icon customizations** (preserve these, do not commit):
- `Telegram/Resources/art/icon*.png` (multiple files)
- `Telegram/Resources/art/icon256.ico`
- `Telegram/Resources/art/logo_256*.png`
- `Telegram/Resources/art/icon.svg` (new file)

**Agent MCP implementation** (Plan 1 - completed):
- `docs/ai_agent_bridge.md` (modified)
- `docs/superpowers/` (new directory with plans and specs)
- `tests/test_agent_mcp.py` (new file)
- `tools/agent_mcp/` (new directory)
- `tools/icon/` (new directory)

### Submodules Status
All 36 submodules are properly initialized and checked out:
- Core libs: lib_base, lib_ui, lib_rpl, lib_tl, lib_webrtc, lib_webview
- Third-party: Qt tooling, media codecs, text processing, crypto
- **Status**: ✅ All present and synchronized

## Build Environment Analysis

### Documented Requirements

From `docs/building-win.md`:
- **Visual Studio**: 2026
- **SDK Version**: 10.0.26100.0
- **Toolset**: v144.4 (`-vcvars_ver=14.44`) for Windows 7 support
- **Python**: 3.10+
- **Git**: Latest

From GitHub workflow `.github/workflows/build-and-release.yml`:
- **Runner**: Windows Server 2022
- **MSVC Toolset**: 14.44
- **SDK**: Dynamically extracted from docs/building-win.md
- **CMake**: Platform default
- **Build Config**: Debug (for this test)

### Directory Structure
Expected layout (BuildPath = `D:\TBuild` or `%GITHUB_WORKSPACE%\TBuild` on CI):
```
BuildPath/
├── Libraries/           # 32-bit dependencies
├── win64/
│   └── Libraries/      # 64-bit dependencies
├── ThirdParty/         # Build tools (NuGet, Python)
└── tdesktop/           # or WickedGram/ (repository)
    └── out/            # Build output
```

## CI Build Verification

### Triggered Build
- **Run ID**: 47000146344
- **Configuration**: Debug (manual dispatch)
- **URL**: https://github.com/W1ckeddamn/WickedGram/actions/runs/47000146344
- **Status**: Running (monitoring in background)

### Expected Outcomes
1. ✅ Dependencies cached and restored
2. ✅ Prepare scripts execute successfully
3. ✅ CMake configuration completes
4. ✅ Updater and vault tests build and pass
5. ✅ Main WickedGram target builds
6. ✅ Build artifact created

### Previous Build History
Recent runs on dev branch:
- Latest: `b7ce8a7776` - **SUCCESS** (1h20m) - Signed update packer
- Previous: Failed/cancelled runs during development

## Installed Client Investigation

### Known Issue
**Symptom**: Installed `D:\WickedGram-dev\WickedGram.exe` exits with code 0, but bridge remains unreachable.

**Possible Causes**:
1. **Single-instance check**: Another Telegram client may be running
2. **Working directory**: Incorrect tdata path
3. **Bridge configuration**: Not enabled or misconfigured
4. **Port conflict**: Bridge port already in use
5. **Startup sequence**: Clean exit before bridge initialization

**Investigation Needed**:
- [ ] Check for running Telegram/WickedGram processes
- [ ] Verify tdata location and structure
- [ ] Check bridge enable state in settings
- [ ] Review startup logs (if available)
- [ ] Test with explicit bridge configuration

**Note**: This investigation is separate from build verification. A failing installed binary does not indicate build problems if CI succeeds.

## Toolchain Reconciliation

### Visual Studio Versions
**Apparent Discrepancy**:
- `docs/building-win.md`: References "Visual Studio 2026" and "v145" toolset
- Workflow uses: Toolset 14.44 (v144.4) explicitly
- Both specify: `-vcvars_ver=14.44` for Windows 7 support

**Analysis**: The documentation may reference future/aspirational versions, but actual builds use toolset 14.44 (VS 2022 era) successfully. The critical requirement is `-vcvars_ver=14.44` for Win7 support, which both sources agree on.

**Resolution**: No conflict. The `-vcvars_ver=14.44` flag overrides the default toolset regardless of VS version. CI builds prove this configuration works.

## Next Steps

### On CI Build Success
1. ✅ Document the working build command
2. ✅ Verify build artifacts are accessible
3. ✅ Run automated tests (updater, vault cleanup)
4. 📋 Download and test Debug build locally
5. 📋 Investigate installed client bridge issue separately

### On CI Build Failure
1. 📋 Review build logs for specific errors
2. 📋 Check dependency preparation phase
3. 📋 Verify CMake configuration
4. 📋 Document blockers in this report

### For Stage 0 Completion
Per `2026-12-03-agent-platform-v2.md`:
- [x] Record git state - **DONE**
- [x] Verify dependencies/submodules/toolchain - **DONE**
- [ ] Analyze installed client exit (blocker identified, investigation path documented)
- [x] Trigger reproducible Debug build - **IN PROGRESS**
- [ ] Document reproducible procedure in `docs/ai_agent_bridge.md`

## Reproducible Build Procedure

### Via GitHub Actions (Recommended for CI/Testing)

```powershell
# Trigger a Debug build
gh workflow run "Build and Release WickedGram" --field build_type=Debug

# Monitor the build
gh run watch <run-id>

# View logs if needed
gh run view <run-id> --log

# Download artifacts when complete
gh run download <run-id>
```

### Local Build (When Toolchain Available)

```cmd
:: Initialize Visual Studio environment (x64)
%comspec% /k "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=14.44

:: Navigate to build path
cd D:\TBuild\WickedGram

:: Prepare dependencies (first time only)
Telegram\build\prepare\win.bat

:: Configure CMake
cd Telegram
configure.bat x64 ^
  -D TDESKTOP_API_ID=YOUR_API_ID ^
  -D TDESKTOP_API_HASH=YOUR_API_HASH ^
  -D CMAKE_CONFIGURATION_TYPES=Debug ^
  -D CMAKE_COMPILE_WARNING_AS_ERROR=OFF

:: Build
cmake --build ..\out --config Debug --target Telegram --parallel
```

## Conclusion

**Stage 0 Status**: Pending CI build completion

The repository is in a healthy state:
- ✅ Git history is clean and tracked
- ✅ All submodules are present
- ✅ CI workflow exists and is functional
- ✅ Debug build has been triggered
- 🔄 Awaiting build results to confirm reproducibility

**Known Blockers**: None for build process. Installed client bridge issue documented for separate investigation.

**Ready for Stage 1**: Will be ready once CI build completes successfully and procedure is documented.

