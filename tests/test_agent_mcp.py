import asyncio
import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest.mock import patch

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "agent_mcp"))
AVAILABLE = importlib.util.find_spec("client") is not None
if AVAILABLE:
    from client import BridgeClient, BridgeError, Settings


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.append((self.command, self.path, None))
        if self.headers.get("Authorization") != "Bearer test-secret":
            return self.respond(401, {"error": "test-secret"})
        if self.path == "/api/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            try:
                if self.server.silent_seconds:
                    time.sleep(self.server.silent_seconds)
                for _ in range(50):
                    self.wfile.write(b": ping\n\n")
                    self.wfile.flush()
                    if self.server.emit_events:
                        self.wfile.write(b'event: message\ndata: {"chat_id":"42","text":"new"}\n\n')
                        self.wfile.flush()
                    time.sleep(0.02)
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                pass
            self.close_connection = True
            return
        if self.path.startswith("/api/chats/42/messages"):
            return self.respond(200, {"status": "ok", "messages": [
                {"id": 1, "text": "Привет МИР", "date": 10},
                {"id": 2, "text": "other", "date": 20},
                {"id": 3, "text": "мир снова", "date": 30},
            ] + ([{"id": -288230376151711743, "text": "pending", "date": 40}]
                 if self.server.include_pending else [])})
        if self.path.startswith("/api/chats?"):
            return self.respond(200, {"status": "ok", "chats": [
                {"id": "42", "title": "Work", "unread_count": 2},
                {"id": "43", "title": "Other", "unread_count": 0},
            ]})
        if self.path == "/api/bad-json":
            return self.respond(200, [1, 2])
        if self.path == "/api/v2/capabilities":
            if self.server.v1_only:
                return self.respond(404, {"status": "error", "code": "not_found", "message": "Not found"})
            return self.respond(200, {
                "status": "ok",
                "api_version": 2,
                "profile_id": "p1",
                "account_id": "10001",
                "allowed_chat_count": 1,
                "permissions": ["history.read", "messages.search", "attachments.read", "messages.send", "files.send"],
                "features": {
                    "operations": True,
                    "cloud_history": True,
                    "cloud_search": True,
                    "files_download": True,
                    "files_send": True,
                },
                "limits": {
                    "page_messages_max": 100,
                    "response_json_max_bytes": 4194304,
                    "active_operations_per_profile": 8,
                    "active_operations_total": 32,
                },
            })
        if self.path.startswith("/api/v2/operations/"):
            op_id = self.path.split("/api/v2/operations/", 1)[1]
            if op_id not in self.server.ops:
                return self.respond(404, {"status": "error", "code": "not_found", "message": "Operation not found"})
            entry = self.server.ops[op_id]
            entry["polls"] += 1
            if entry["polls"] >= entry.get("succeed_on_poll", 2) and entry["state"] == "running":
                entry["state"] = "succeeded"
            payload = {
                "status": "ok",
                "operation_id": op_id,
                "kind": entry["kind"],
                "state": entry["state"],
                "created_at_ms": 1000,
                "updated_at_ms": 2000,
            }
            if entry["state"] == "succeeded":
                payload["result"] = entry["result"]
                if "server_message_id" in entry["result"]:
                    payload["server_message_id"] = entry["result"]["server_message_id"]
            return self.respond(200, payload)
        if self.path == "/api/redirect":
            self.send_response(302)
            self.send_header("Location", "http://example.invalid/")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.respond(200, {"status": "ok", "logged_in": True})

    def do_POST(self):
        if self.headers.get("Authorization") != "Bearer test-secret":
            return self.respond(401, {"status": "error", "code": "invalid_token", "message": "Unauthorized"})
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length) if length > 0 else b"{}"
        payload = json.loads(raw)
        self.server.requests.append((self.command, self.path, payload))

        if self.path == "/api/v2/busy":
            return self.respond(429, {
                "status": "error",
                "code": "busy",
                "message": "Too many active operations",
                "retry_after_seconds": 1,
            })

        if self.path == "/api/v2/history":
            op_id = f"op_hist_{len(self.server.ops) + 1}"
            self.server.ops[op_id] = {
                "kind": "history.read",
                "state": "running",
                "polls": 0,
                "result": {
                    "source": "telegram",
                    "chat_id": payload["chat_id"],
                    "count": 1,
                    "messages": [{"id": 101, "text": "cloud msg", "date": 1000}],
                    "next_cursor": "cur_1",
                    "exhausted": False,
                    "complete_history": False,
                },
            }
            return self.respond(202, {"status": "ok", "operation_id": op_id, "kind": "history.read", "state": "running"})

        if self.path == "/api/v2/search":
            op_id = f"op_srch_{len(self.server.ops) + 1}"
            self.server.ops[op_id] = {
                "kind": "messages.search",
                "state": "running",
                "polls": 0,
                "result": {
                    "source": "telegram",
                    "chat_id": payload["chat_id"],
                    "count": 1,
                    "messages": [{"id": 55, "text": f"found {payload['query']}", "date": 500}],
                    "next_cursor": None,
                    "exhausted": True,
                    "complete_history": False,
                },
            }
            return self.respond(202, {"status": "ok", "operation_id": op_id, "kind": "messages.search", "state": "running"})

        if self.path == "/api/v2/files/download":
            op_id = f"op_dl_{len(self.server.ops) + 1}"
            self.server.ops[op_id] = {
                "kind": "files.download",
                "state": "running",
                "polls": 0,
                "result": {
                    "artifact": {
                        "artifact_id": "art_1",
                        "size": 12,
                        "file_name": "note.txt",
                        "mime_type": "text/plain",
                        "sha256": "deadbeef",
                        "absolute_path": "C:/staging/note.txt",
                    },
                },
            }
            return self.respond(202, {"status": "ok", "operation_id": op_id, "kind": "files.download", "state": "running"})

        if self.path == "/api/v2/files/send":
            req_uuid = payload.get("client_request_id", "")
            if req_uuid in self.server.seen_uuids:
                existing_id = self.server.seen_uuids[req_uuid]
                return self.respond(202, {
                    "status": "ok",
                    "operation_id": existing_id,
                    "kind": "files.send",
                    "state": "succeeded",
                    "idempotent_replay": True,
                    "server_message_id": 777,
                })
            op_id = f"op_send_{len(self.server.ops) + 1}"
            self.server.seen_uuids[req_uuid] = op_id
            self.server.ops[op_id] = {
                "kind": "files.send",
                "state": "running",
                "polls": 0,
                "result": {
                    "server_message_id": 777,
                    "accepted_by_telegram": True,
                    "client_request_id": req_uuid,
                },
            }
            return self.respond(202, {"status": "ok", "operation_id": op_id, "kind": "files.send", "state": "running"})

        if self.path.startswith("/api/v2/operations/") and self.path.endswith("/cancel"):
            op_id = self.path.split("/api/v2/operations/", 1)[1][:-7]
            if op_id not in self.server.ops:
                return self.respond(404, {"status": "error", "code": "not_found", "message": "Operation not found"})
            self.server.ops[op_id]["state"] = "cancelled"
            return self.respond(200, {
                "status": "ok",
                "operation_id": op_id,
                "kind": self.server.ops[op_id]["kind"],
                "state": "cancelled",
            })

        self.respond(200, {"status": "ok", "sent": True})

    def respond(self, status, value):
        data = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class MCPClientTests(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        cls.httpd.requests = []
        cls.httpd.emit_events = True
        cls.httpd.silent_seconds = 0
        cls.httpd.include_pending = False
        cls.httpd.v1_only = False
        cls.httpd.ops = {}
        cls.httpd.seen_uuids = {}
        cls.thread = threading.Thread(target=cls.httpd.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.httpd.shutdown()
        cls.httpd.server_close()
        cls.thread.join()

    def setUp(self):
        self.assertTrue(AVAILABLE, "MCP bridge client has not been implemented")
        self.settings = Settings(port=self.httpd.server_port, token="test-secret")
        self.client = BridgeClient(lambda: self.settings)
        self.httpd.requests.clear()
        self.httpd.emit_events = True
        self.httpd.silent_seconds = 0
        self.httpd.include_pending = False
        self.httpd.v1_only = False
        self.httpd.ops.clear()
        self.httpd.seen_uuids.clear()

    async def test_unicode_search_and_pagination_disclose_cache(self):
        result = await self.client.messages("42", query="МИР", limit=1)
        self.assertEqual([m["id"] for m in result["messages"]], [3])
        self.assertEqual(result["scope"], "loaded_messages")
        self.assertFalse(result["complete_history"])
        self.assertTrue(result["has_more"])
        older = await self.client.messages("42", query="мир", before_id=3)
        self.assertEqual([m["id"] for m in older["messages"]], [1])

    async def test_pending_ids_are_explicitly_omitted_not_used_as_cursors(self):
        self.httpd.include_pending = True
        result = await self.client.messages("42", limit=1)
        self.assertEqual([m["id"] for m in result["messages"]], [3])
        self.assertEqual(result["omitted_pending_count"], 1)
        self.assertEqual(result["next_before_id"], 3)

    async def test_unread_filter_runs_before_limit(self):
        result = await self.client.chats(limit=1, unread_only=True)
        self.assertEqual([c["id"] for c in result["chats"]], ["42"])
        self.assertIn("limit=200", self.httpd.requests[0][1])

    async def test_send_preserves_whitespace_and_does_not_claim_delivery(self):
        result = await self.client.send_message("42", "  Привет\n", reply_to=7)
        self.assertEqual(self.httpd.requests[-1][2], {"text": "  Привет\n", "reply_to": 7})
        self.assertEqual(result["delivery_status"], "queued")
        self.assertNotIn("sent", result)

    async def test_invalid_arguments_never_reach_http(self):
        for value in ("../status", "42?token=x", "0", "-1", "18446744073709551616"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                await self.client.messages(value)
        with self.assertRaises(ValueError):
            await self.client.send_message("42", "   ")
        with self.assertRaises(ValueError):
            await self.client.messages("42", limit=101)
        self.assertEqual(self.httpd.requests, [])

    async def test_read_only_rejects_posts(self):
        self.settings = Settings(port=self.httpd.server_port, token="test-secret", read_only=True)
        with self.assertRaises(BridgeError):
            await self.client.send_message("42", "hello")
        self.assertEqual(self.httpd.requests, [])

    async def test_errors_do_not_echo_token(self):
        self.settings = Settings(port=self.httpd.server_port, token="bad-secret")
        with self.assertRaises(BridgeError) as caught:
            await self.client.request("GET", "/api/status")
        self.assertIn("401", str(caught.exception))
        self.assertNotIn("secret", str(caught.exception))

    async def test_rejects_redirect_and_non_object_json(self):
        for path in ("/api/redirect", "/api/bad-json"):
            with self.subTest(path=path), self.assertRaises(BridgeError):
                await self.client.request("GET", path)

    async def test_sse_event_limit_and_heartbeat_deadline(self):
        result = await self.client.wait_events(timeout_seconds=1, max_events=2)
        self.assertEqual(len(result["events"]), 2)
        self.assertEqual(result["events"][0]["text"], "new")
        self.httpd.emit_events = False
        start = time.monotonic()
        result = await self.client.wait_events(timeout_seconds=0.15)
        self.assertEqual(result["events"], [])
        self.assertLess(time.monotonic() - start, 0.8)

    async def test_sse_wait_survives_gap_longer_than_rest_read_timeout(self):
        self.httpd.silent_seconds = 10.2
        result = await self.client.wait_events(timeout_seconds=11, max_events=1)
        self.assertEqual(result["events"][0]["text"], "new")

    def test_config_rotation_and_environment_overrides(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "bridge.json"
            with patch.dict(os.environ, {"WICKEDGRAM_CONFIG": str(path)}, clear=True):
                path.write_text('{"port":40404,"token":"first"}')
                self.assertEqual(Settings.from_env().token, "first")
                path.write_text('{"port":40405,"token":"second"}')
                self.assertEqual(Settings.from_env().port, 40405)
                os.environ["WICKEDGRAM_TOKEN"] = "override"
                self.assertEqual(Settings.from_env().token, "override")

    def test_remote_and_invalid_configuration_is_rejected(self):
        for host in ("example.com", "0.0.0.0", "127.0.0.1@evil.com", "localhost"):
            with self.subTest(host=host), self.assertRaises(ValueError):
                Settings(host=host, token="secret")
        self.assertNotIn("secret", repr(self.settings))
        with self.assertRaises(ValueError):
            Settings(token="x\r\ny")

    async def test_stdio_discovery_calls_validation_and_read_only(self):
        for read_only in ("false", "true"):
            params = StdioServerParameters(
                command=sys.executable,
                args=[str(ROOT / "tools" / "agent_mcp" / "server.py")],
                env={**os.environ, "WICKEDGRAM_TOKEN": "test-secret",
                     "WICKEDGRAM_PORT": str(self.httpd.server_port),
                     "WICKEDGRAM_READ_ONLY": read_only, "WICKEDGRAM_CONFIG": ""},
            )
            async with stdio_client(params) as (read, write):
                async with ClientSession(read, write) as session:
                    await session.initialize()
                    tools = {tool.name: tool for tool in (await session.list_tools()).tools}
                    self.assertIn("search_messages", tools)
                    self.assertEqual("send_message" in tools, read_only == "false")
                    self.assertTrue(tools["get_messages"].annotations.readOnlyHint)
                    result = await session.call_tool("get_status", {})
                    self.assertFalse(result.isError)
                    self.assertIn('"logged_in": true', result.content[0].text)
                    result = await session.call_tool("get_messages", {"chat_id": "../bad"})
                    self.assertTrue(result.isError)
                    if read_only == "false":
                        result = await session.call_tool("send_message", {"chat_id": "42", "text": "Тест"})
                        self.assertFalse(result.isError)
                        self.assertIn('"delivery_status": "queued"', result.content[0].text)

    async def test_v2_capabilities_and_202_polling(self):
        caps = await self.client.capabilities()
        self.assertEqual(caps["api_version"], 2)
        self.assertTrue(caps["features"]["cloud_history"])

        hist = await self.client.cloud_history("42", limit=10, wait_seconds=5)
        self.assertEqual(hist["state"], "succeeded")
        self.assertEqual(hist["result"]["source"], "telegram")
        self.assertEqual(hist["result"]["messages"][0]["id"], 101)

    async def test_v2_read_only_allows_download_but_blocks_send_file(self):
        self.settings = Settings(port=self.httpd.server_port, token="test-secret", read_only=True)
        dl = await self.client.download_attachment("42", 101, "document", wait_seconds=5)
        self.assertEqual(dl["state"], "succeeded")
        self.assertEqual(dl["result"]["artifact"]["artifact_id"], "art_1")

        with self.assertRaises(BridgeError):
            await self.client.send_file("42", "C:/allowed/doc.txt", "document")

    async def test_v2_typed_429_error_and_single_uuid_generation(self):
        with self.assertRaises(BridgeError) as caught:
            await self.client.request("POST", "/api/v2/busy", body={})
        self.assertIn("busy", str(caught.exception))
        self.assertIn("429", str(caught.exception))

        fixed_uuid = str(uuid.uuid4())
        sent = await self.client.send_file(
            "42", "C:/allowed/doc.txt", "document",
            caption="hi", client_request_id=fixed_uuid, wait_seconds=5)
        self.assertEqual(sent["state"], "succeeded")
        self.assertEqual(sent["result"]["server_message_id"], 777)
        send_reqs = [r for r in self.httpd.requests if r[1] == "/api/v2/files/send"]
        self.assertEqual(len(send_reqs), 1)
        self.assertEqual(send_reqs[0][2]["client_request_id"], fixed_uuid)

    async def test_v2_stdio_tools_discovery_and_v1_hides_v2_tools(self):
        # On v2 bridge: all 6 new tools exposed when read_only=false; send_file hidden when read_only=true
        for read_only in ("false", "true"):
            params = StdioServerParameters(
                command=sys.executable,
                args=[str(ROOT / "tools" / "agent_mcp" / "server.py")],
                env={**os.environ, "WICKEDGRAM_TOKEN": "test-secret",
                     "WICKEDGRAM_PORT": str(self.httpd.server_port),
                     "WICKEDGRAM_READ_ONLY": read_only, "WICKEDGRAM_CONFIG": ""},
            )
            async with stdio_client(params) as (read, write):
                async with ClientSession(read, write) as session:
                    await session.initialize()
                    tools = {tool.name: tool for tool in (await session.list_tools()).tools}
                    for name in ("get_cloud_history", "search_cloud_messages",
                                 "download_attachment", "get_operation", "cancel_operation"):
                        self.assertIn(name, tools)
                    self.assertEqual("send_file" in tools, read_only == "false")
                    self.assertTrue(tools["get_cloud_history"].annotations.readOnlyHint)
                    self.assertTrue(tools["download_attachment"].annotations.readOnlyHint)

                    srch = await session.call_tool("search_cloud_messages", {
                        "chat_id": "42", "query": "release", "wait_seconds": 5,
                    })
                    self.assertFalse(srch.isError)
                    self.assertIn('"found release"', srch.content[0].text)

                    dl = await session.call_tool("download_attachment", {
                        "chat_id": "42", "message_id": 101, "media_kind": "document", "wait_seconds": 5,
                    })
                    self.assertFalse(dl.isError)
                    self.assertIn('"art_1"', dl.content[0].text)

                    dl_data = json.loads(dl.content[0].text)
                    op = await session.call_tool("get_operation", {"operation_id": dl_data["operation_id"]})
                    self.assertFalse(op.isError)
                    self.assertIn('"succeeded"', op.content[0].text)

                    canceled = await session.call_tool("cancel_operation", {"operation_id": dl_data["operation_id"]})
                    self.assertFalse(canceled.isError)
                    self.assertIn('"cancelled"', canceled.content[0].text)

                    if read_only == "false":
                        sf = await session.call_tool("send_file", {
                            "chat_id": "42", "source_path": "C:/allowed/doc.txt",
                            "kind": "document", "wait_seconds": 5,
                        })
                        self.assertFalse(sf.isError)
                        self.assertIn('"server_message_id": 777', sf.content[0].text)

        # On v1 bridge: v2 tools MUST NOT be advertised
        self.httpd.v1_only = True
        params_v1 = StdioServerParameters(
            command=sys.executable,
            args=[str(ROOT / "tools" / "agent_mcp" / "server.py")],
            env={**os.environ, "WICKEDGRAM_TOKEN": "test-secret",
                 "WICKEDGRAM_PORT": str(self.httpd.server_port),
                 "WICKEDGRAM_READ_ONLY": "false", "WICKEDGRAM_CONFIG": ""},
        )
        async with stdio_client(params_v1) as (read, write):
            async with ClientSession(read, write) as session:
                await session.initialize()
                tools_v1 = {tool.name: tool for tool in (await session.list_tools()).tools}
                for name in ("get_cloud_history", "search_cloud_messages",
                             "download_attachment", "send_file",
                             "get_operation", "cancel_operation"):
                    self.assertNotIn(name, tools_v1)
                self.assertIn("get_messages", tools_v1)


if __name__ == "__main__":
    unittest.main()
