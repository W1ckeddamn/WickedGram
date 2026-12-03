# Universal WickedGram agent access

Expose the existing authenticated desktop bridge to any MCP-capable agent over stdio. Reuse the running client's account; never extract Telegram credentials or create another login session.

## Approach

An MCP adapter over the existing loopback REST/SSE bridge preserves the client's session and works without rebuilding the desktop client. A separate MTProto client would require another login and duplicate account state. GUI automation would depend on window layout. Use the adapter.

## Scope

Provide status, capability discovery, chat listing and details, unread summaries, cached message reading and search, text sending with replies, mark-read, typing, open-chat, and bounded event listening. Search scans at most the latest 100 loaded messages per selected chat, not cloud history. All results disclose these limits. Sending means queued, not delivered. File transfer, cloud history, editing and deletion require new native bridge endpoints and are not advertised as supported.

## Boundaries

Python 3.11+, official MCP v1 SDK pinned below v2, HTTPX. Read token/port from an explicit config file or environment. No token in tool output, URLs or command arguments. Only numeric loopback addresses, no proxies or redirects. Timeouts, response limits and input validation bound work. Optional read-only mode hides and rejects mutations. Do not automatically send messages or modify account data during verification.

## Validation

Test actual adapter calls against an isolated local HTTP server and test MCP initialization, discovery and tool execution through stdio. Run repository Python tests. A live Telegram account check is separate from mock integration tests.
