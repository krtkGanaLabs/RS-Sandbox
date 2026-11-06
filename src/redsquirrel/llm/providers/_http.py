"""HTTP(S) plumbing shared by provider modules: proxy, retries, JSON.

Standard library only. ``http://`` is allowed for a model server on the local
network (e.g. a GPU box running llama.cpp server); everything else is HTTPS.
"""

from __future__ import annotations

import http.client
import json
import os
import ssl
import time
from typing import Any
from urllib.parse import urlsplit

from redsquirrel.errors import ModelUnavailable
from redsquirrel.logging import get_logger

log = get_logger(__name__)

RETRY_STATUSES = {429, 500, 502, 503, 504, 529}


class HttpClient:
    def __init__(self, base_url: str, timeout_seconds: float, max_retries: int) -> None:
        parts = urlsplit(base_url)
        self.base_url = base_url
        self.scheme = parts.scheme or "https"
        self.host = parts.hostname or ""
        self.port = parts.port or (443 if self.scheme == "https" else 80)
        self.prefix = parts.path.rstrip("/")
        self.timeout = timeout_seconds
        self.max_retries = max_retries

    def _connection(self) -> http.client.HTTPConnection:
        if self.scheme == "http":
            return http.client.HTTPConnection(self.host, self.port, timeout=self.timeout)
        context = ssl.create_default_context()
        proxy = (os.environ.get("HTTPS_PROXY") or os.environ.get("https_proxy") or "").strip()
        if proxy:
            via = urlsplit(proxy if "://" in proxy else f"http://{proxy}")
            connection = http.client.HTTPSConnection(via.hostname, via.port or 8080,
                                                     timeout=self.timeout, context=context)
            connection.set_tunnel(self.host, self.port)
            return connection
        return http.client.HTTPSConnection(self.host, self.port, timeout=self.timeout,
                                           context=context)

    def open(self, path: str, body: dict[str, Any], headers: dict[str, str]
             ) -> tuple[http.client.HTTPConnection, http.client.HTTPResponse]:
        """POST with bounded retries on overload and rate limits."""
        payload = json.dumps(body).encode("utf-8")
        delay = 1.0
        for attempt in range(self.max_retries + 1):
            connection = self._connection()
            try:
                connection.request("POST", self.prefix + path, body=payload, headers=headers)
                response = connection.getresponse()
            except OSError as exc:
                connection.close()
                if attempt == self.max_retries:
                    raise ModelUnavailable(f"cannot reach {self.base_url}: {exc}") from exc
            else:
                if response.status < 400:
                    return connection, response
                detail = response.read(400).decode("utf-8", "replace")
                connection.close()
                if response.status not in RETRY_STATUSES or attempt == self.max_retries:
                    raise ModelUnavailable(f"{response.status}: {detail}")
                log.warning("%s returned %s, retrying in %.0fs", self.host, response.status, delay)
            time.sleep(delay)
            delay = min(delay * 2, 16.0)
        raise ModelUnavailable("unreachable")

    def post_json(self, path: str, body: dict[str, Any], headers: dict[str, str]) -> dict[str, Any]:
        connection, response = self.open(path, body, headers)
        try:
            return json.loads(response.read().decode("utf-8"))
        finally:
            connection.close()


def sse_events(response: http.client.HTTPResponse):
    """Yield the JSON payload of each ``data:`` line of a server-sent event stream."""
    for raw in response:
        line = raw.decode("utf-8", "replace").strip()
        if not line.startswith("data:"):
            continue
        data = line[5:].strip()
        if not data or data == "[DONE]":
            continue
        yield json.loads(data)
