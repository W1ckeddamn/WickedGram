# Stage 1: Профили, права и закрытие обходов

**Status**: 🔄 Implemented locally, awaiting CI/native build verification
**Priority**: P0
**Dependencies**: Stage 0 complete

## Objectives

- [x] Create native test target `agent_bridge_tests` (`test_agent_bridge_policy`, `test_agent_bridge_http`)
- [x] Implement Principal and Policy system
- [x] Create versioned profile configuration (`QSaveFile`) and legacy token migration
- [x] Add profile-based token authentication (SHA-256 `token_hash`)
- [x] Close query-token and wildcard CORS bypasses; reject `Origin`; enforce 16 KiB/64 KiB/5s limits
- [x] Add ACL checks to all existing routes (`404 not_found` on forbidden chats, `403 unsupported_for_agent` on regdate/backup, per-subscriber SSE filtering)
- [x] Create GUI for profile management (`agent_bridge_box.cpp`, `agent_bridge.style`, `lang.strings`)
- [x] Update atlas (`Telegram/SourceFiles/AGENTS.md`) and documentation (`docs/ai_agent_bridge.md`)
- [ ] Run native tests and Debug build in CI / local MSVC environment

## File Structure (Proposed)

```
Telegram/SourceFiles/agent_bridge/
├── agent_policy.h              # NEW - ACL and Principal resolution
├── agent_policy.cpp
├── agent_settings.h            # EXISTS - Extend for profiles
├── agent_settings.cpp
├── agent_server.h              # EXISTS - Add ACL middleware
├── agent_server.cpp
├── agent_bridge.h              # EXISTS
├── agent_bridge.cpp
├── agent_bridge_box.h          # EXISTS - Extend GUI
├── agent_bridge_box.cpp
└── agent_bridge.style          # NEW - Profile UI styles

tests/agent_bridge/
├── policy_tests.cpp            # NEW
├── http_server_tests.cpp       # NEW
└── CMakeLists.txt              # NEW

Telegram/Resources/langs/lang.strings  # Add profile strings
Telegram/CMakeLists.txt                # Add test target
```

## Implementation Plan

### Step 1: Native Test Target
Create `tests/agent_bridge/CMakeLists.txt` and integrate into main build.

### Step 2: Policy Tests (RED)
Write failing tests for:
- Deny by default
- Different profile/account separation
- Read permission without send
- Filtering before limit
- Malformed JSON/Content-Length
- Request size limits (16 KiB headers, 64 KiB JSON, 5s timeout)
- No secrets in responses

### Step 3: Implement Principal & Policy
Core types:
```cpp
struct Principal {
    QString profileId;
    QString accountId;
};

enum class ChatPermission {
    HistoryRead,
    MessagesSearch,
    AttachmentsRead,
    MessagesSend,
    FilesSend,
    ChatsMarkRead,
    PresenceTyping,
    UiOpen,
};

class Policy {
public:
    [[nodiscard]] Result<Principal> resolvePrincipal(
        const QString &tokenHash) const;
    
    [[nodiscard]] bool authorize(
        const Principal &principal,
        uint64 peerId,
        ChatPermission permission) const;
};
```

### Step 4: Configuration Migration
- Atomic migration from single token to profile-based config
- Store token hashes, not plain tokens
- Version the configuration format
- Show migration UI when needed

### Step 5: Close Bypasses
- Remove query-token support
- Remove wildcard CORS
- Reject Origin headers
- Apply ACL to all routes including SSE
- Filter SSE events per subscriber's principal

### Step 6: GUI Implementation
Profile management UI in BridgeBox:
- Create/select profile
- Choose account
- Select allowed chats
- Configure permissions per chat
- Set upload roots
- Disable/rotate/export token

### Step 7: Verification
Run native tests:
```cmd
cmake --build out --config Debug --target agent_bridge_tests
out\Debug\agent_bridge_tests.exe --group policy
out\Debug\agent_bridge_tests.exe --group http
```

## Current Step: Starting Test Target Setup

