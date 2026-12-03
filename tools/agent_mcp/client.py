"""Validated local REST/SSE access to a running WickedGram client."""

import asyncio
from dataclasses import dataclass, field
import ipaddress
import json
import os
from pathlib import Path
import re
from typing import Callable
import uuid

import httpx


class BridgeError(RuntimeError):
    def __init__(self, message: str, *, status_code: int | None = None,
                 code: str | None = None, retry_after_seconds: int | None = None):
        super().__init__(message)
        self.status_code = status_code
        self.code = code
        self.retry_after_seconds = retry_after_seconds


def integer(value: int, name: str, low: int, high: int) -> int:
    if type(value) is not int or not low <= value <= high:
        raise ValueError(f"{name} must be an integer between {low} and {high}")
    return value


def operation_id_value(value: str) -> str:
    if not isinstance(value, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,128}", value):
        raise ValueError("operation_id must be 1–128 alphanumeric, '_' or '-' characters")
    return value


def wait_timeout_value(value: float, maximum: float = 300.0) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value <= maximum:
        raise ValueError(f"wait_seconds must be between 0 and {int(maximum)}")
    return float(value)


def peer_id(value: str) -> str:
    if not isinstance(value, str) or not re.fullmatch(r"[1-9][0-9]{0,19}", value):
        raise ValueError("chat_id must be a positive decimal ID from list_chats")
    if int(value) > 2**64 - 1:
        raise ValueError("chat_id exceeds uint64")
    return value


@dataclass(frozen=True)
class Settings:
    host: str = "127.0.0.1"
    port: int = 40404
    token: str = field(default="", repr=False)
    read_only: bool = False

    def __post_init__(self):
        try:
            address = ipaddress.ip_address(self.host)
        except ValueError:
            raise ValueError("WICKEDGRAM_HOST must be a numeric loopback address") from None
        if not address.is_loopback:
            raise ValueError("WICKEDGRAM_HOST must be a loopback address")
        integer(self.port, "port", 1, 65535)
        if not isinstance(self.token, str) or not self.token or any(
            ord(char) < 33 or ord(char) > 126 for char in self.token
        ):
            raise ValueError("A nonempty printable ASCII bridge token is required")

    @property
    def base_url(self) -> str:
        host = f"[{self.host}]" if ":" in self.host else self.host
        return f"http://{host}:{self.port}"

    @classmethod
    def from_env(cls):
        config = {}
        path = os.environ.get("WICKEDGRAM_CONFIG")
        if path:
            try:
                config = json.loads(Path(path).read_text(encoding="utf-8-sig"))
            except (OSError, ValueError):
                raise ValueError("Cannot read WICKEDGRAM_CONFIG as a JSON object") from None
            if not isinstance(config, dict):
                raise ValueError("WICKEDGRAM_CONFIG must contain a JSON object")
            if config.get("enabled") is False:
                raise ValueError("The WickedGram bridge is disabled in its configuration")
        raw_port = os.environ.get("WICKEDGRAM_PORT", config.get("port", 40404))
        try:
            if isinstance(raw_port, bool) or not re.fullmatch(r"[0-9]+", str(raw_port)):
                raise ValueError
            port = int(raw_port)
        except (ValueError, TypeError):
            raise ValueError("WICKEDGRAM_PORT must be an integer") from None
        mode = os.environ.get("WICKEDGRAM_READ_ONLY", "false").lower()
        if mode not in ("true", "false", "1", "0"):
            raise ValueError("WICKEDGRAM_READ_ONLY must be true or false")
        return cls(
            host=os.environ.get("WICKEDGRAM_HOST", "127.0.0.1"),
            port=port,
            token=os.environ.get("WICKEDGRAM_TOKEN", config.get("token", "")),
            read_only=mode in ("true", "1"),
        )


class BridgeClient:
    MAX_RESPONSE = 4 * 1024 * 1024
    MAX_ERROR_BODY = 64 * 1024
    V2_OPERATION_ROUTES = {
        "history": ("/api/v2/history", "cloud_history"),
        "search": ("/api/v2/search", "cloud_search"),
        "files.download": ("/api/v2/files/download", "file_download"),
        "files.send": ("/api/v2/files/send", "file_send"),
    }

    def __init__(self, settings: Callable[[], Settings] = Settings.from_env):
        self.settings = settings

    def http(self, settings: Settings):
        return httpx.AsyncClient(
            base_url=settings.base_url,
            headers={"Authorization": f"Bearer {settings.token}"},
            timeout=httpx.Timeout(10, connect=3),
            trust_env=False,
            follow_redirects=False,
        )

    def _raise_http_error(self, status_code: int, raw_body: bytes):
        advice = {
            401: "Check the bridge token or config path.",
            403: "This action or path is not allowed by the bridge profile.",
            404: "Chat/history is not loaded or the endpoint is unavailable.",
            409: "Operation conflict or idempotency parameter mismatch.",
            429: "Bridge concurrency limit reached.",
            503: "Sign in to WickedGram first.",
        }.get(status_code, "The desktop bridge rejected the request.")
        code = None
        retry_after = None
        detail = None
        if raw_body:
            try:
                payload = json.loads(raw_body)
            except (ValueError, UnicodeError):
                payload = None
            if isinstance(payload, dict):
                err = payload.get("error") if isinstance(payload.get("error"), dict) else payload
                raw_code = err.get("code")
                raw_message = err.get("message")
                raw_retry = err.get("retry_after_seconds", payload.get("retry_after_seconds"))
                if isinstance(raw_code, str) and raw_code:
                    code = raw_code
                if isinstance(raw_message, str) and raw_message:
                    detail = raw_message
                if isinstance(raw_retry, int) and not isinstance(raw_retry, bool) and raw_retry >= 0:
                    retry_after = raw_retry
        prefix = f"Bridge HTTP {status_code}"
        if code:
            prefix += f" ({code})"
        text = f"{prefix}: {detail}" if detail else f"{prefix}. {advice}"
        if retry_after is not None:
            text += f" Retry after {retry_after}s."
        raise BridgeError(
            text, status_code=status_code, code=code, retry_after_seconds=retry_after,
        )

    def check_status(self, response):
        if response.status_code != 200:
            self._raise_http_error(response.status_code, b"")

    async def request(
        self,
        method: str,
        path: str,
        *,
        params=None,
        body=None,
        allow_in_read_only: bool = False,
        expected_statuses: tuple[int, ...] = (200,),
    ) -> dict:
        settings = self.settings()
        if settings.read_only and method != "GET" and not allow_in_read_only:
            raise BridgeError("Mutations are disabled by WICKEDGRAM_READ_ONLY")
        try:
            async with self.http(settings) as http:
                async with http.stream(method, path, params=params, json=body) as response:
                    data = bytearray()
                    limit = self.MAX_RESPONSE if response.status_code in expected_statuses else self.MAX_ERROR_BODY
                    async for chunk in response.aiter_bytes():
                        remaining = limit - len(data)
                        if response.status_code in expected_statuses and len(data) + len(chunk) > limit:
                            raise BridgeError("Bridge response exceeds 4 MiB")
                        if remaining > 0:
                            data.extend(chunk[:remaining])
                    if response.status_code not in expected_statuses:
                        self._raise_http_error(response.status_code, bytes(data))
            result = json.loads(data)
        except BridgeError:
            raise
        except httpx.HTTPError:
            message = "Cannot reach the local WickedGram bridge. Check client, port and bridge settings."
            if method != "GET" and not allow_in_read_only:
                message += " A write may have been queued; do not retry it blindly."
            raise BridgeError(message) from None
        except (ValueError, UnicodeError):
            raise BridgeError("Bridge returned invalid JSON") from None
        if not isinstance(result, dict):
            raise BridgeError("Bridge returned a non-object JSON response")
        if result.get("status") == "error":
            self._raise_http_error(200, json.dumps(result).encode("utf-8"))
        return result

    async def chats(self, limit=50, query="", unread_only=False, offset=0):
        integer(limit, "limit", 1, 200)
        integer(offset, "offset", 0, 199)
        if len(query) > 256:
            raise ValueError("query must be at most 256 characters")
        result = await self.request("GET", "/api/chats", params={"limit": 200, "query": query})
        chats = result.get("chats", [])
        if unread_only:
            chats = [chat for chat in chats if chat.get("unread_count", 0) > 0]
        selected = chats[offset:offset + limit]
        return {"status": "ok", "chats": selected, "count": len(selected),
                "has_more": len(chats) > offset + limit, "scope": "loaded_chat_list",
                "scan_limit": 200, "complete_chat_list": False}

    async def messages(self, chat_id, limit=30, query="", before_id=None, after_id=None):
        peer_id(chat_id)
        integer(limit, "limit", 1, 100)
        for name, value in (("before_id", before_id), ("after_id", after_id)):
            if value is not None:
                integer(value, name, 1, 2**53 - 1)
        if len(query) > 1024:
            raise ValueError("query must be at most 1024 characters")
        result = await self.request("GET", f"/api/chats/{chat_id}/messages", params={"limit": 100})
        loaded = result.get("messages", [])
        messages = [message for message in loaded if message["id"] > 0]
        matched = [message for message in messages
                   if (before_id is None or message["id"] < before_id)
                   and (after_id is None or message["id"] > after_id)
                   and query.casefold() in message.get("text", "").casefold()]
        selected = matched[-limit:]
        return {"status": "ok", "chat_id": chat_id, "messages": selected,
                "count": len(selected), "has_more": len(matched) > limit,
                "next_before_id": selected[0]["id"] if len(matched) > limit else None,
                "omitted_pending_count": len(loaded) - len(messages),
                "scope": "loaded_messages", "scan_limit": 100, "complete_history": False}

    async def send_message(self, chat_id, text, reply_to=None):
        peer_id(chat_id)
        if not text.strip() or len(text) > 4096:
            raise ValueError("text must contain 1–4096 characters and not be blank")
        body = {"text": text}
        if reply_to is not None:
            body["reply_to"] = integer(reply_to, "reply_to", 1, 2**31 - 1)
        result = await self.request("POST", f"/api/chats/{chat_id}/messages", body=body)
        result.pop("sent", None)
        result["delivery_status"] = "queued"
        result["note"] = "The desktop client trims surrounding whitespace. Telegram delivery is not confirmed."
        return result

    async def action(self, chat_id, action):
        peer_id(chat_id)
        if action not in ("read", "typing", "open"):
            raise ValueError("Unknown chat action")
        if action == "open":
            return await self.request("POST", "/api/ui/open_chat", body={"chat_id": chat_id})
        return await self.request("POST", f"/api/chats/{chat_id}/{action}", body={})

    async def wait_events(self, timeout_seconds=15, max_events=20):
        if isinstance(timeout_seconds, bool) or not 0 < timeout_seconds <= 30:
            raise ValueError("timeout_seconds must be greater than 0 and at most 30")
        integer(max_events, "max_events", 1, 100)
        settings = self.settings()
        events = []
        total = 0
        try:
            async with asyncio.timeout(timeout_seconds):
                async with self.http(settings) as http:
                    async with http.stream("GET", "/api/events", timeout=httpx.Timeout(
                        connect=3, read=None, write=10, pool=10,
                    )) as response:
                        self.check_status(response)
                        if "text/event-stream" not in response.headers.get("content-type", ""):
                            raise BridgeError("Bridge did not return an event stream")
                        buffer = ""
                        fields = []
                        async for chunk in response.aiter_text():
                            total += len(chunk.encode("utf-8"))
                            if total > self.MAX_RESPONSE:
                                raise BridgeError("Event stream exceeds 4 MiB")
                            buffer += chunk
                            while "\n" in buffer:
                                line, buffer = buffer.split("\n", 1)
                                line = line.removesuffix("\r")
                                if not line and fields:
                                    try:
                                        event = json.loads("\n".join(fields))
                                    except ValueError:
                                        raise BridgeError("Invalid event JSON") from None
                                    if not isinstance(event, dict):
                                        raise BridgeError("Invalid event payload")
                                    events.append(event)
                                    fields = []
                                    if len(events) >= max_events:
                                        return {"events": events, "replay_available": False}
                                elif line.startswith("data:"):
                                    fields.append(line[5:].removeprefix(" "))
        except TimeoutError:
            pass
        except httpx.HTTPError:
            raise BridgeError("Local bridge event connection failed") from None
        return {"events": events, "replay_available": False}

    async def capabilities(self) -> dict:
        try:
            result = await self.request("GET", "/api/v2/capabilities")
        except BridgeError as error:
            if error.status_code == 404:
                return {"api_version": 1, "v2_supported": False, "features": {}}
            raise
        caps = dict(result)
        caps.setdefault("api_version", 2)
        caps["v2_supported"] = True
        return caps

    async def probe_v2_capabilities(self) -> dict | None:
        try:
            return await self.capabilities()
        except (BridgeError, ValueError):
            return None

    async def start_operation(self, kind: str, body: dict, *, allow_in_read_only: bool = False) -> dict:
        if kind not in self.V2_OPERATION_ROUTES:
            raise ValueError(f"Unsupported v2 operation kind: {kind}")
        if self.settings().read_only and not allow_in_read_only:
            raise BridgeError("Mutations are disabled by WICKEDGRAM_READ_ONLY")
        caps = await self.capabilities()
        if not caps.get("v2_supported"):
            raise BridgeError(
                "Desktop bridge supports API v1 only; v2 operations are unavailable (no cache fallback)."
            )
        route, feature_key = self.V2_OPERATION_ROUTES[kind]
        features = caps.get("features") if isinstance(caps.get("features"), dict) else {}
        if features.get(feature_key) is False:
            raise BridgeError(f"Bridge profile does not allow '{feature_key}'")
        return await self.request(
            "POST", route, body=body,
            allow_in_read_only=allow_in_read_only, expected_statuses=(202, 200),
        )

    async def get_operation(self, operation_id: str) -> dict:
        op_id = operation_id_value(operation_id)
        return await self.request("GET", f"/api/v2/operations/{op_id}")

    async def cancel_operation(self, operation_id: str) -> dict:
        op_id = operation_id_value(operation_id)
        return await self.request(
            "POST", f"/api/v2/operations/{op_id}/cancel",
            body={}, allow_in_read_only=True, expected_statuses=(200, 202),
        )

    async def wait_operation(self, operation_id: str, wait_seconds: float = 15.0) -> dict:
        timeout = wait_timeout_value(wait_seconds)
        loop = asyncio.get_running_loop()
        deadline = loop.time() + timeout
        delay = 0.05
        op = await self.get_operation(operation_id)
        while op.get("state") in ("queued", "running"):
            remaining = deadline - loop.time()
            if remaining <= 0:
                return op
            await asyncio.sleep(min(delay, remaining))
            delay = min(delay * 1.5, 0.25)
            op = await self.get_operation(operation_id)
        return op

    async def _run_v2_operation(
        self, kind: str, body: dict, *, allow_in_read_only: bool, wait_seconds: float,
    ) -> dict:
        timeout = wait_timeout_value(wait_seconds)
        started = await self.start_operation(kind, body, allow_in_read_only=allow_in_read_only)
        if started.get("state") not in ("queued", "running"):
            return started
        op_id = started.get("operation_id")
        if not isinstance(op_id, str) or not op_id or timeout == 0:
            return started
        return await self.wait_operation(op_id, wait_seconds=timeout)

    async def cloud_history(
        self, chat_id: str, limit: int = 50, cursor: str | None = None, wait_seconds: float = 15.0,
    ) -> dict:
        peer_id(chat_id)
        integer(limit, "limit", 1, 100)
        body: dict = {"chat_id": chat_id, "limit": limit}
        if cursor is not None:
            if not isinstance(cursor, str) or not cursor or len(cursor) > 2048:
                raise ValueError("cursor must be a non-empty string up to 2048 characters")
            body["cursor"] = cursor
        return await self._run_v2_operation(
            "history", body, allow_in_read_only=True, wait_seconds=wait_seconds,
        )

    async def search_cloud_messages(
        self, chat_id: str, query: str, limit: int = 50, cursor: str | None = None,
        wait_seconds: float = 15.0,
    ) -> dict:
        peer_id(chat_id)
        if not isinstance(query, str) or not query.strip() or len(query) > 1024:
            raise ValueError("query must contain 1–1024 characters and not be blank")
        integer(limit, "limit", 1, 100)
        body: dict = {"chat_id": chat_id, "query": query, "limit": limit}
        if cursor is not None:
            if not isinstance(cursor, str) or not cursor or len(cursor) > 2048:
                raise ValueError("cursor must be a non-empty string up to 2048 characters")
            body["cursor"] = cursor
        return await self._run_v2_operation(
            "search", body, allow_in_read_only=True, wait_seconds=wait_seconds,
        )

    async def download_attachment(
        self, chat_id: str, message_id: int, media_kind: str = "document",
        wait_seconds: float = 30.0,
    ) -> dict:
        peer_id(chat_id)
        integer(message_id, "message_id", 1, 2**31 - 1)
        if media_kind not in ("photo", "document", "video", "audio", "voice"):
            raise ValueError("media_kind must be photo, document, video, audio or voice")
        body = {
            "chat_id": chat_id,
            "message_id": message_id,
            "media_kind": media_kind,
        }
        return await self._run_v2_operation(
            "files.download", body, allow_in_read_only=True, wait_seconds=wait_seconds,
        )

    async def send_file(
        self, chat_id: str, source_path: str, kind: str = "document", caption: str = "",
        reply_to: int | None = None, client_request_id: str | None = None,
        wait_seconds: float = 30.0,
    ) -> dict:
        peer_id(chat_id)
        if not isinstance(source_path, str) or not source_path.strip() or "\x00" in source_path:
            raise ValueError("source_path must be a valid local file path on the client machine")
        if kind not in ("document", "photo", "video", "audio"):
            raise ValueError("kind must be document, photo, video or audio")
        if not isinstance(caption, str) or len(caption) > 4096:
            raise ValueError("caption must be at most 4096 characters")
        if client_request_id is None:
            request_id = str(uuid.uuid4())
        else:
            try:
                request_id = str(uuid.UUID(client_request_id))
            except (ValueError, TypeError, AttributeError):
                raise ValueError("client_request_id must be a valid UUID string") from None
        body: dict = {
            "chat_id": chat_id,
            "source_path": source_path,
            "kind": kind,
            "client_request_id": request_id,
        }
        if caption:
            body["caption"] = caption
        if reply_to is not None:
            body["reply_to"] = integer(reply_to, "reply_to", 1, 2**31 - 1)
        return await self._run_v2_operation(
            "files.send", body, allow_in_read_only=False, wait_seconds=wait_seconds,
        )
